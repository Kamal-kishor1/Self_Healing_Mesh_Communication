"""
app.py
Production-ready Flask Backend for MeshCom.
Features: Thread-safe state, AES-128 GCM decryption, async CSV writer queue,
USB auto-recovery with startup diagnostics, crash-proof gateway-link-aware
watchdog, instant recovery banner clearing, and protected SOS alert lifecycle.
"""

from flask import Flask, jsonify, render_template, send_file
from Crypto.Cipher import AES
import threading
import queue
import binascii
import serial
import logging
import time
import csv
import datetime
import os

# ==========================================
# SYSTEM CONFIGURATION
# ==========================================
SERIAL_PORT = os.getenv("MESH_SERIAL_PORT", "COM25")
BAUD_RATE = 115200
AES_KEY = b"THDC_IHET_2026_K"
CSV_FILENAME = "UTU_Mesh_DataLog.csv"
MANUAL_SOS_HOLD_SECONDS = 30
MAX_LOG_ENTRIES = 50

# ==========================================
# LOGGING SETUP
# ==========================================
logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s [%(levelname)s] %(message)s",
    handlers=[logging.StreamHandler()],
)
logger = logging.getLogger(__name__)

# ==========================================
# GLOBAL STATE, LOCKS & ASYNC CSV QUEUE
# ==========================================
app = Flask(__name__)

nodes_data = {}
messages_log = []
data_lock = threading.Lock()
csv_queue = queue.Queue()


def safe_int(val, default):
    try:
        return int(val)
    except (ValueError, TypeError):
        return default


def append_log(node, data_text, is_alert=False, rssi="N/A"):
    """Must be called while holding data_lock."""
    timestamp = datetime.datetime.now().strftime("%H:%M:%S")
    messages_log.append(
        {
            "time": timestamp,
            "node": node,
            "is_alert": is_alert,
            "data": data_text,
            "rssi": rssi,
        }
    )
    if len(messages_log) > MAX_LOG_ENTRIES:
        messages_log.pop(0)


# ==========================================
# ASYNC DATA PERSISTENCE WORKER
# ==========================================
def csv_writer_worker():
    while True:
        row = csv_queue.get()
        try:
            file_exists = os.path.isfile(CSV_FILENAME)
            with open(CSV_FILENAME, mode="a", newline="") as file:
                writer = csv.writer(file)
                if not file_exists:
                    writer.writerow(
                        [
                            "Timestamp",
                            "Node ID",
                            "Type",
                            "Alert Status",
                            "Path Cost",
                            "Temp (C)",
                            "Soil (%)",
                            "Rain (%)",
                            "Latitude",
                            "Longitude",
                            "RSSI",
                        ]
                    )
                writer.writerow(row)
        except IOError as e:
            logger.error(f"Failed to write to CSV: {e}")
        finally:
            csv_queue.task_done()


def enqueue_csv(
    node_id, pkt_type, temp, soil, rain, lat, lng, rssi, hop_cost, alert_msg="NONE"
):
    timestamp = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    csv_queue.put(
        [
            timestamp,
            node_id,
            pkt_type,
            alert_msg,
            hop_cost,
            temp,
            soil,
            rain,
            lat,
            lng,
            rssi,
        ]
    )


# ==========================================
# SECURITY: AES-128 GCM
# ==========================================
def decrypt_aes_gcm(hex_input):
    if len(hex_input) < 56:
        return None
    try:
        packet_bytes = binascii.unhexlify(hex_input)
        nonce = packet_bytes[:12]
        auth_tag = packet_bytes[12:28]
        ciphertext = packet_bytes[28:]

        cipher = AES.new(AES_KEY, AES.MODE_GCM, nonce=nonce)
        decrypted_bytes = cipher.decrypt_and_verify(ciphertext, auth_tag)
        return decrypted_bytes.decode("utf-8").strip("\x00")
    except ValueError:
        logger.warning(
            "SECURITY ALERT: Packet Authentication Failed! (Tampering Detected)"
        )
        return None
    except Exception as e:
        logger.error(f"Decryption error: {e}")
        return None


def parse_gps_coords(coord_str, node):
    if not coord_str or coord_str == "NO_FIX":
        return
    latlng = coord_str.split(",")
    if len(latlng) != 2:
        return
    lat_raw, lng_raw = latlng[0].strip(), latlng[1].strip()
    lat_val = ("-" + lat_raw[:-1]) if lat_raw.endswith("S") else lat_raw.rstrip("N")
    lng_val = ("-" + lng_raw[:-1]) if lng_raw.endswith("W") else lng_raw.rstrip("E")
    node["LAT"] = lat_val
    node["LNG"] = lng_val
    node["GPS_LAST_FIX"] = datetime.datetime.now().strftime("%H:%M:%S")
    if node.get("GPS_STAT") == "INV":
        node["GPS_STAT"] = "CACHED"


# ==========================================
# GATEWAY WATCHDOG & ALERT EXPIRY
# ==========================================
def monitor_network_health():
    while True:
        time.sleep(5)
        current_time = time.time()

        with data_lock:
            gw_offline = "Gateway_Node" in nodes_data and (
                current_time - nodes_data["Gateway_Node"].get("last_seen", current_time)
                > 45
            )

            for node_id, data in nodes_data.items():
                if data.get("alert_type") == "MANUAL_SOS" and current_time > data.get(
                    "alert_expires_at", 0
                ):
                    data["alert"] = "NONE"
                    data["alert_type"] = "NONE"

                if data["status"] == "online" and (
                    current_time - data.get("last_seen", current_time) > 45
                ):
                    data["status"] = "offline"

                    if gw_offline:
                        full_alert = f"DIAGNOSIS [{node_id}]: USB Link Severed. Paused."
                    else:
                        bat = safe_int(data.get("BAT"), 100)
                        soil = safe_int(data.get("SOIL"), 0)
                        rain = safe_int(data.get("RAIN"), 0)
                        gps_stat = data.get("GPS_STAT", "OK")

                        diagnosis = f"DIAGNOSIS [{node_id}]: "
                        if bat < 15:
                            diagnosis += "Power Failure."
                        elif soil > 80 or rain > 70:
                            diagnosis += "Flood Damage."
                        elif gps_stat == "INV":
                            diagnosis += "GPS Hardware Failure."
                        else:
                            diagnosis += "Signal Loss."
                        full_alert = f"{diagnosis} Rerouting..."

                        # Wipe stale sensor readings while preserving last-known GPS coordinates
                        data["BAT"], data["TEMP"], data["SOIL"], data["RAIN"] = (
                            "--",
                            "--",
                            "--",
                            "--",
                        )

                    data["alert"] = full_alert
                    data["alert_type"] = "SYSTEM_DIAG"
                    append_log("SYSTEM", full_alert, is_alert=True)


# ==========================================
# SERIAL LISTENER & AUTO-RECOVERY ENGINE
# ==========================================
def read_serial():
    was_connected = False
    last_error_log = 0

    while True:
        try:
            ser = serial.Serial(SERIAL_PORT, BAUD_RATE, timeout=1)
            logger.info(f"Mesh Gateway Synchronized on USB {SERIAL_PORT}...")

            with data_lock:
                append_log(
                    "SYSTEM",
                    f"USB Gateway Link Established ({SERIAL_PORT})",
                    is_alert=False,
                )

            was_connected = True
            last_error_log = 0
            last_data_rx = time.time()

            while True:
                try:
                    if ser.in_waiting > 0:
                        line = ser.readline().decode("utf-8", errors="ignore").strip()
                        last_data_rx = time.time()

                        if line.startswith("DATA|"):
                            parts = line.split("|")
                            if len(parts) >= 3:
                                decrypted_str = decrypt_aes_gcm(parts[1])
                                if decrypted_str:
                                    process_packet(
                                        decrypted_str, parts[2].replace("RSSI:", "")
                                    )

                    if time.time() - last_data_rx > 30:
                        raise serial.SerialException("Silent USB Drop")

                except (serial.SerialException, OSError) as e:
                    logger.warning(f"Serial connection dropped: {e}")
                    if ser.is_open:
                        ser.close()
                    break

        except Exception as e:
            now = time.time()
            if was_connected:
                with data_lock:
                    append_log("SYSTEM", "USB LINK LOST. Check cable...", is_alert=True)
                logger.error(
                    f"Link Lost on {SERIAL_PORT} ({e}). Waiting for USB device..."
                )
                was_connected = False
                last_error_log = now
            elif now - last_error_log >= 30:
                logger.error(f"Cannot open {SERIAL_PORT}: {e}. Retrying...")
                last_error_log = now
            time.sleep(5)


def process_packet(data_str, rssi):
    parts = data_str.split("|")
    if len(parts) < 4:
        return

    p_type = parts[0]
    node_id = parts[2]
    hop_cost = parts[-1]
    csv_row = None

    with data_lock:
        if node_id not in nodes_data:
            nodes_data[node_id] = {
                "status": "online",
                "alert": "NONE",
                "alert_type": "NONE",
                "alert_expires_at": 0,
                "rssi": rssi,
                "TEMP": "--",
                "BAT": "--",
                "SOIL": "--",
                "RAIN": "--",
                "LAT": "--",
                "LNG": "--",
                "GPS_STAT": "INV",
                "GPS_LAST_FIX": "--",
            }

        node = nodes_data[node_id]
        node["rssi"] = rssi
        node["last_seen"] = time.time()
        node["status"] = "online"

        # Immediately clear stale offline/USB-drop diagnostic banners on reconnect
        if node.get("alert_type") == "SYSTEM_DIAG":
            node["alert"] = "NONE"
            node["alert_type"] = "NONE"

        try:
            if p_type == "0":
                # 0|msgID|origin|cost|bat|soil|rain|gpsStat
                node["BAT"], node["SOIL"], node["RAIN"], node["GPS_STAT"] = (
                    parts[4],
                    parts[5],
                    parts[6],
                    parts[7],
                )
                append_log(
                    node_id,
                    f"Health Sync | Cost: {parts[3]} | GPS: {parts[7]}",
                    is_alert=False,
                    rssi=rssi,
                )

            elif p_type == "1":
                # 1|msgID|origin|targetHop|bat|gpsCoords|hopCost
                node["BAT"] = parts[4]
                parse_gps_coords(parts[5], node)
                append_log(
                    node_id, f"Heartbeat | Hops: {hop_cost}", is_alert=False, rssi=rssi
                )
                csv_row = (
                    node_id,
                    "Heartbeat",
                    "--",
                    "--",
                    "--",
                    node["LAT"],
                    node["LNG"],
                    rssi,
                    hop_cost,
                    "NONE",
                )

            elif p_type == "2":
                # 2|msgID|origin|targetHop|temp|soil|rain|gpsCoords|hopCost
                node["TEMP"], node["SOIL"], node["RAIN"] = parts[4], parts[5], parts[6]
                parse_gps_coords(parts[7], node)

                if node.get("alert_type") != "MANUAL_SOS":
                    node["alert"] = "NONE"
                    node["alert_type"] = "NONE"

                append_log(
                    node_id,
                    f"Telemetry | Hops: {hop_cost} | T:{parts[4]}C",
                    is_alert=False,
                    rssi=rssi,
                )
                csv_row = (
                    node_id,
                    "Telemetry",
                    parts[4],
                    parts[5],
                    parts[6],
                    node["LAT"],
                    node["LNG"],
                    rssi,
                    hop_cost,
                    "NONE",
                )

            elif p_type == "3":
                # 3|msgID|origin|targetHop|alertMsg|soil|rain|hopCost
                alert_msg = parts[4]
                node["SOIL"], node["RAIN"] = parts[5], parts[6]
                now = time.time()

                if "MANUAL SOS" in alert_msg:
                    node["alert"] = alert_msg
                    node["alert_type"] = "MANUAL_SOS"
                    node["alert_expires_at"] = now + MANUAL_SOS_HOLD_SECONDS
                elif node.get("alert_type") != "MANUAL_SOS" or now > node.get(
                    "alert_expires_at", 0
                ):
                    node["alert"] = alert_msg
                    node["alert_type"] = "WEATHER_WARN"

                append_log(
                    node_id,
                    f"⚠️ {alert_msg} (Hops: {hop_cost})",
                    is_alert=True,
                    rssi=rssi,
                )
                csv_row = (
                    node_id,
                    "ALERT",
                    "--",
                    parts[5],
                    parts[6],
                    node["LAT"],
                    node["LNG"],
                    rssi,
                    hop_cost,
                    alert_msg,
                )
        except IndexError as e:
            logger.error(f"Malformed packet avoided: {e}")

    if csv_row:
        enqueue_csv(*csv_row)


# ==========================================
# FLASK API ROUTING
# ==========================================
@app.route("/")
def index():
    return render_template("index.html")


@app.route("/api/nodes")
def get_nodes():
    with data_lock:
        return jsonify(nodes_data)


@app.route("/api/messages")
def get_messages():
    with data_lock:
        return jsonify(messages_log)


@app.route("/api/clear_alert/<node_id>", methods=["POST"])
def clear_alert(node_id):
    with data_lock:
        if node_id in nodes_data:
            nodes_data[node_id]["alert"] = "NONE"
            nodes_data[node_id]["alert_type"] = "NONE"
            nodes_data[node_id]["alert_expires_at"] = 0
            return jsonify({"status": "cleared", "node_id": node_id})
    return jsonify({"error": "Node not found"}), 404


@app.route("/api/download_csv")
def download_csv():
    if os.path.exists(CSV_FILENAME):
        return send_file(CSV_FILENAME, as_attachment=True)
    return "No logs found.", 404


if __name__ == "__main__":
    threading.Thread(target=csv_writer_worker, daemon=True).start()
    threading.Thread(target=read_serial, daemon=True).start()
    threading.Thread(target=monitor_network_health, daemon=True).start()
    app.run(host="0.0.0.0", port=5000, debug=False, use_reloader=False)
