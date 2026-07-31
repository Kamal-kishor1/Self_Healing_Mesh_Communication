"""
app.py
Production-ready Flask Backend for MeshCom.
Features: Thread-safe data structures, robust AES-GCM decryption, 
logging, and automatic serial port recovery.
"""

from flask import Flask, jsonify, render_template, send_file
from Crypto.Cipher import AES
import threading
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
# In production, use environment variables. Fallbacks provided here.
SERIAL_PORT = os.getenv('MESH_SERIAL_PORT', 'COM28') 
BAUD_RATE = 115200
AES_KEY = b'THDC_IHET_2026_K' 
CSV_FILENAME = "UTU_Mesh_DataLog.csv"

# ==========================================
# LOGGING SETUP
# ==========================================
logging.basicConfig(
    level=logging.INFO,
    format='%(asctime)s [%(levelname)s] %(message)s',
    handlers=[logging.StreamHandler()]
)
logger = logging.getLogger(__name__)

# ==========================================
# GLOBAL STATE & THREAD LOCKS
# ==========================================
app = Flask(__name__)

nodes_data = {}
messages_log = []
data_lock = threading.Lock()  # PREVENTS RACE CONDITIONS

# ==========================================
# DATA PERSISTENCE
# ==========================================
def save_to_excel(node_id, pkt_type, temp, soil, rain, lat, lng, rssi, hop_cost, alert_msg="NONE"):
    timestamp = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    file_exists = os.path.isfile(CSV_FILENAME)
    
    try:
        with open(CSV_FILENAME, mode='a', newline='') as file:
            writer = csv.writer(file)
            if not file_exists:
                writer.writerow(["Timestamp", "Node ID", "Type", "Alert Status", "Path Cost", "Temp (C)", "Soil (%)", "Rain (%)", "Latitude", "Longitude", "RSSI"])
            writer.writerow([timestamp, node_id, pkt_type, alert_msg, hop_cost, temp, soil, rain, lat, lng, rssi])
    except IOError as e:
        logger.error(f"Failed to write to CSV: {e}")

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
        return decrypted_bytes.decode('utf-8').strip('\x00')
    except ValueError:
        logger.warning("SECURITY ALERT: Packet Authentication Failed! (Tampering Detected)")
        return None
    except Exception as e:
        logger.error(f"Decryption error: {e}")
        return None

# ==========================================
# GATEWAY WATCHDOG (SMART DIAGNOSTICS)
# ==========================================
def monitor_network_health():
    while True:
        time.sleep(5)
        current_time = time.time()
        
        with data_lock:
            for node_id, data in nodes_data.items():
                if data['status'] == 'online' and (current_time - data.get('last_seen', current_time) > 45):
                    data['status'] = 'offline'
                    
                    bat = int(data.get('BAT', 100) if data.get('BAT') != '--' else 100)
                    soil = int(data.get('SOIL', 0) if data.get('SOIL') != '--' else 0)
                    rain = int(data.get('RAIN', 0) if data.get('RAIN') != '--' else 0)
                    gps_stat = data.get('GPS_STAT', 'OK')
                    
                    if node_id == "Gateway_Node":
                        full_alert = "DIAGNOSIS [Gateway_Node]: PC Link Severed."
                    else:
                        diagnosis = f"DIAGNOSIS [{node_id}]: "
                        if bat < 15: diagnosis += "Power Failure."
                        elif soil > 80 or rain > 70: diagnosis += "Flood Damage."
                        elif gps_stat == "INV": diagnosis += "GPS Hardware Failure."
                        else: diagnosis += "Signal Loss."
                        full_alert = f"{diagnosis} Rerouting..."
                        
                        # Wipe ghost data
                        data['BAT'], data['TEMP'], data['SOIL'], data['RAIN'] = "--", "--", "--", "--"
                    
                    data['alert'] = full_alert
                    
                    timestamp = datetime.datetime.now().strftime("%H:%M:%S")
                    messages_log.append({
                        "time": timestamp, "node": "SYSTEM", "is_alert": True, 
                        "data": full_alert, "rssi": "N/A"
                    })

# ==========================================
# SERIAL LISTENER & AUTO-RECOVERY ENGINE
# ==========================================
def read_serial():
    was_connected = False
    
    while True: 
        try:
            ser = serial.Serial(SERIAL_PORT, BAUD_RATE, timeout=1)
            logger.info(f"Mesh Gateway Synchronized on {SERIAL_PORT}...")
            
            with data_lock:
                timestamp = datetime.datetime.now().strftime("%H:%M:%S")
                messages_log.append({"time": timestamp, "node": "SYSTEM", "is_alert": False, "data": f"Gateway Link Established ({SERIAL_PORT})", "rssi": "N/A"})
            
            was_connected = True
            last_data_rx = time.time() 

            while True: 
                try:
                    if ser.in_waiting > 0:
                        line = ser.readline().decode('utf-8', errors='ignore').strip()
                        last_data_rx = time.time() 
                        
                        if line.startswith("DATA|"):
                            parts = line.split('|')
                            if len(parts) >= 3:
                                decrypted_str = decrypt_aes_gcm(parts[1])
                                if decrypted_str: 
                                    process_packet(decrypted_str, parts[2].replace("RSSI:", ""))
                    
                    # Watchdog: 30s timeout for silent drops
                    if time.time() - last_data_rx > 30:
                        raise serial.SerialException("Silent USB/Bluetooth Drop")

                except (serial.SerialException, OSError) as e:
                    logger.warning(f"Serial connection dropped: {e}")
                    if ser.is_open: 
                        ser.close() 
                    break 

        except Exception as e:
            if was_connected:
                with data_lock:
                    timestamp = datetime.datetime.now().strftime("%H:%M:%S")
                    messages_log.append({"time": timestamp, "node": "SYSTEM", "is_alert": True, "data": "GATEWAY LINK LOST. Searching...", "rssi": "N/A"})
                logger.error(f"Link Lost on {SERIAL_PORT}. Waiting for device...")
                was_connected = False
            time.sleep(5)

def process_packet(data_str, rssi):
    parts = data_str.split('|')
    if len(parts) < 4: return
    
    p_type = parts[0]
    node_id = parts[2]
    hop_cost = parts[-1] 
    
    with data_lock:
        if node_id not in nodes_data:
            nodes_data[node_id] = {
                "status": "online", "alert": "NONE", "rssi": rssi, 
                "TEMP": "--", "BAT": "--", "SOIL": "--", "RAIN": "--", 
                "LAT": "--", "LNG": "--", "GPS_STAT": "OK"
            }
        
        node = nodes_data[node_id]
        node["rssi"] = rssi
        node["last_seen"] = time.time()
        node["status"] = "online"
        timestamp = datetime.datetime.now().strftime("%H:%M:%S")

        try:
            if p_type == "0":
                node["BAT"], node["SOIL"], node["RAIN"], node["GPS_STAT"] = parts[4], parts[5], parts[6], parts[7]
                messages_log.append({"time": timestamp, "node": node_id, "is_alert": False, "data": f"Health Sync | Cost: {parts[3]}", "rssi": rssi})

            elif p_type == "1":
                node["BAT"] = parts[3]
                latlng = parts[4].split(',')
                if len(latlng) == 2:
                    node["LAT"], node["LNG"] = latlng[0].replace('N',''), latlng[1].replace('E','')
                messages_log.append({"time": timestamp, "node": node_id, "is_alert": False, "data": f"Heartbeat | Hops: {hop_cost}", "rssi": rssi})
                save_to_excel(node_id, "Heartbeat", "--", "--", "--", node["LAT"], node["LNG"], rssi, hop_cost)

            elif p_type == "2":
                node["TEMP"], node["SOIL"], node["RAIN"] = parts[3], parts[4], parts[5]
                latlng = parts[6].split(',')
                if len(latlng) == 2:
                    node["LAT"], node["LNG"] = latlng[0].replace('N',''), latlng[1].replace('E','')
                node["alert"] = "NONE"
                messages_log.append({"time": timestamp, "node": node_id, "is_alert": False, "data": f"Telemetry | Hops: {hop_cost} | T:{parts[3]}C", "rssi": rssi})
                save_to_excel(node_id, "Telemetry", parts[3], parts[4], parts[5], node["LAT"], node["LNG"], rssi, hop_cost)

            elif p_type == "3":
                alert_msg = parts[3]
                node["SOIL"], node["RAIN"] = parts[4], parts[5]
                node["alert"] = alert_msg 
                messages_log.append({"time": timestamp, "node": node_id, "is_alert": True, "data": f"⚠️ {alert_msg} (Hops: {hop_cost})", "rssi": rssi})
                save_to_excel(node_id, "ALERT", "--", parts[4], parts[5], node["LAT"], node["LNG"], rssi, hop_cost, alert_msg)
        except IndexError as e:
            logger.error(f"Malformed packet avoided: {e}")

        # Keep log size manageable
        if len(messages_log) > 50: 
            messages_log.pop(0)

# ==========================================
# FLASK API ROUTING
# ==========================================
@app.route('/')
def index(): 
    return render_template('index.html')

@app.route('/api/nodes')
def get_nodes(): 
    with data_lock:
        return jsonify(nodes_data)

@app.route('/api/messages')
def get_messages(): 
    with data_lock:
        return jsonify(messages_log)

@app.route('/api/download_csv')
def download_csv():
    if os.path.exists(CSV_FILENAME): 
        return send_file(CSV_FILENAME, as_attachment=True)
    return "No logs found.", 404

if __name__ == '__main__':
    # Start background threads as daemons
    threading.Thread(target=read_serial, daemon=True).start()
    threading.Thread(target=monitor_network_health, daemon=True).start()
    
    # Run the Flask app
    app.run(host='0.0.0.0', port=5000, debug=False, use_reloader=False)
