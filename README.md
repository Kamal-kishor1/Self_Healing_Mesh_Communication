<div align="center">

<img src="./Images/Self-Healing%20Mesh%20Radio%20Network.png" alt="Self-Healing Mesh Radio Network Banner" width="100%" />

# Self-Healing Mesh Radio Network for Disaster Management

**Off-grid ESP32 + LoRa (433 MHz) disaster-monitoring mesh with AES-128 GCM encryption, dynamic self-healing routing, NVS-persisted GPS tracking, and a real-time Flask command dashboard.**

[![MCU](https://img.shields.io/badge/MCU-ESP32-E7352C?style=for-the-badge&logo=espressif&logoColor=white)](https://www.espressif.com/)
[![Radio](https://img.shields.io/badge/Radio-LoRa%20SX1278%20(433MHz)-0078D7?style=for-the-badge)](https://www.semtech.com/lora)
[![Security](https://img.shields.io/badge/Encryption-AES--128%20GCM-2EA44F?style=for-the-badge&logo=letsencrypt&logoColor=white)](#security-architecture)
[![Firmware](https://img.shields.io/badge/Firmware-C%2B%2B%20%2F%20Arduino-00979D?style=for-the-badge&logo=arduino&logoColor=white)](#firmware--deployment)
[![Backend](https://img.shields.io/badge/Backend-Python%20%2F%20Flask-3776AB?style=for-the-badge&logo=flask&logoColor=white)](#web-command-dashboard)
[![Map](https://img.shields.io/badge/Mapping-Leaflet.js-199900?style=for-the-badge&logo=leaflet&logoColor=white)](#web-command-dashboard)

[Overview](#-project-overview) •
[Architecture](#-system-architecture) •
[Protocol](#-mesh-protocol--routing) •
[Hardware](#-hardware--pinout) •
[Dashboard](#-web-command-dashboard) •
[Quick Start](#-getting-started) •
[Gallery](#-hardware-gallery)

</div>

---

##  Project Overview

Natural disasters such as floods, landslides, earthquakes, and forest fires frequently destroy cellular towers, power grids, and internet backhaul. This project implements a decentralized, infrastructure-independent **Self-Healing Mesh Radio Network** built on **ESP32** microcontrollers and **Ai-Thinker Ra-02 (SX1278)** LoRa transceivers.

Each field node operates simultaneously as an environmental sensor station, GPS tracker, manual SOS beacon, and multi-hop wireless relay. If an intermediate node fails due to power loss, water damage, or signal obstruction, neighboring nodes expire the dead link and automatically reroute traffic through alternate paths to the USB-tethered Gateway and real-time command dashboard.

### Key Capabilities

* **Hybrid Self-Healing Routing:** Combines neighbor-table shortest-cost directed unicast for routine telemetry (`Type 1`/`Type 2`) with emergency controlled flooding (`targetHop = ALL`) for critical flood warnings and Manual SOS alerts (`Type 3`), protected by a `MAX_ROUTE_COST = 5` count-to-infinity cap and `MAX_HOP_COUNT = 5` TTL.
* **Authenticated AES-128 GCM Security:** End-to-end encryption using hardware TRNG 96-bit nonces (`esp_fill_random`) and 16-byte authentication tags across `mbedtls` (ESP32) and `pycryptodome` (Python), immediately rejecting tampered or malformed frames.
* **Non-Blocking Firmware Engine:** Replaces blocking `delay()` calls with a priority `millis()` TX queue (allowing `Type 3` SOS frames to preempt routine traffic), zero-allocation hex encoding/decoding, fixed-size crypto buffers, and cached DHT22 polling.
* **Two-Tier GPS Persistence (RAM + NVS):** Stores the last valid NEO-6M fix in RAM and writes to ESP32 flash (`Preferences`) only on movement ≥ 40 m or every 15 minutes—preventing flash wear while tagging indoor/cached fixes honestly as `CACHED` instead of hardcoding fake coordinates.
* **Hardwired USB Gateway & Resilient Backend:** Thread-safe Flask backend with a 30-second silent-drop USB auto-recovery loop, async `queue.Queue` CSV logger, gateway-aware 45-second failure diagnostics, stale-data wiping (`--`) on true node disconnects, and a protected 30-second Manual SOS alert lifecycle.

---

##  System Architecture

```mermaid
flowchart LR
    subgraph Field["Field Mesh Layer (433 MHz LoRa • AES-128 GCM)"]
        N2["Node 2 (Field)<br/>ESP32 + Ra-02 + Sensors<br/>Cost: 2 → NextHop: Node_1"]
        N1["Node 1 (Relay / Field)<br/>ESP32 + Ra-02 + Sensors<br/>Cost: 1 → NextHop: Gateway"]
        N3["Node 3 (Backup Path)<br/>ESP32 + Ra-02 + Sensors<br/>Cost: 1 → NextHop: Gateway"]

        N2 -- "Unicast / Emergency Flood" --> N1
        N2 -. "Self-Healing Reroute<br/>(if Node_1 fails)" .-> N3
    end

    subgraph Base["Command Center (Offline-Capable)"]
        GW["Gateway Node (Cost: 0)<br/>ESP32 + Ra-02 + OLED<br/>Decrypt & Deduplicate"]
        PY["Flask Backend (app.py)<br/>Serial Watchdog • Thread Lock<br/>Async CSV Queue"]
        UI["Web Dashboard (Leaflet.js)<br/>Live Map • Telemetry • Alerts"]
        CSV[("UTU_Mesh_DataLog.csv")]

        N1 --> GW
        N3 --> GW
        GW == "USB Serial (115200 baud)<br/>DATA|HEX|RSSI" ==> PY
        PY --> UI
        PY --> CSV
    end
```

### Data & Security Pipeline

```mermaid
sequenceDiagram
    participant Node as Field Node (ESP32)
    participant Relay as Relay Node (ESP32)
    participant GW as Gateway Node (ESP32)
    participant App as Flask Server (app.py)

    Node->>Node: Read Sensors & Cached GPS
    Node->>Node: Encrypt (AES-128 GCM + 96-bit TRNG IV)
    Node->>Relay: LoRa TX (433 MHz, SyncWord 0xF3)
    Relay->>Relay: Verify Tag & Check 20-Entry msgID Ring Buffer
    Relay->>Relay: Increment HopCost + Queue (50–200ms Jitter)
    Relay->>GW: Re-Encrypted LoRa Relay
    GW->>GW: Verify Tag & Deduplicate (No Echo Loop)
    GW->>App: USB Serial ("DATA|<HEX>|RSSI:<dBm>")
    App->>App: Decrypt + Update Locked State + Async CSV Queue
```

---

##  Mesh Protocol & Routing

All packets are pipe-delimited plaintext payloads encrypted with AES-128 GCM and formatted on the wire as `HEX(12B IV || 16B Auth Tag || Ciphertext)`:

| Type | Name | Interval | Routing Mode | Payload Schema |
| :---: | :--- | :---: | :--- | :--- |
| **`0`** | Health Sync / Route | 10 s | 1-hop broadcast | `0\|msgID\|origin\|cost\|bat\|soil\|rain\|gpsStat` |
| **`1`** | Heartbeat | 10 s (+150 ms) | Directed Unicast (`nextHopGW`) | `1\|msgID\|origin\|targetHop\|bat\|gpsCoords\|hopCost` |
| **`2`** | Sensor Telemetry | 20 s (+5 s phase offset) | Directed Unicast (`nextHopGW`) | `2\|msgID\|origin\|targetHop\|temp\|soil\|rain\|gpsCoords\|hopCost` |
| **`3`** | Emergency / SOS | Event-driven | Controlled Flood (`ALL`) | `3\|msgID\|origin\|ALL\|alertMsg\|soil\|rain\|hopCost` |

### Self-Healing & Anti-Collision Mechanisms

* **Neighbor Expiration:** Each field node maintains a 10-slot neighbor table fed by `Type 0` packets. Neighbors silent for **35 seconds** are purged and `myCostToGW` / `nextHopGW` immediately recalculate.
* **Loop & Storm Prevention:** A 20-entry `recentMessages[]` ring buffer drops duplicate `msgID`s, `50–200 ms` hardware-random relay jitter avoids simultaneous re-transmission collisions, and a **5-second phase offset** (`lastSensorTime = 5000`) prevents Heartbeat and Telemetry windows from colliding.
* **3-Tier Edge Threat Logic:**
  * `Soil ≥ 80%` and `Rain ≥ 80%` → `EVACUATE: CRITICAL FLOOD`
  * `Soil ≥ 50%` and `Rain ≥ 50%` → `WARNING: FLOOD RISK`
  * `Soil > 60%` or `Rain > 60%` (single metric spike) → `WARNING: HIGH MOISTURE`
  * Physical SOS Button → `MANUAL SOS: EVACUATE NOW` (locks out automated weather alerts for 20 s on-node and holds for 30 s on the dashboard).

---

##  Hardware & Pinout

### Bill of Materials

| Component | Role in System |
| :--- | :--- |
| **ESP32 DevKit V1** | Main controller handling SPI/I2C/UART peripherals, AES-128 GCM crypto, routing, and NVS persistence. |
| **Ai-Thinker Ra-02 (SX1278)** | 433 MHz long-range, low-power LoRa transceiver (`20 dBm` TX power). |
| **NEO-6M GPS Module** | Satellite positioning providing 6-decimal-place coordinates (`HardwareSerial2`). |
| **DHT22 Sensor** | Digital ambient temperature and humidity monitoring (cached every 20 s). |
| **Soil Moisture & Rain Sensors** | Analog flood and landslide saturation sensing (12-bit ADC inputs). |
| **0.96" SSD1306 OLED (I2C)** | Local diagnostic display (`0x3C`) showing Node ID, hop cost, RSSI/USB link, telemetry, and security alerts. |
| **RGB Status LEDs + SOS Switch** | Visual status (`Green` TX, `Blue` RX, `Red` Alert) with 220 Ω resistors and hardware Emergency SOS trigger. |

### ESP32 Pin Mapping

| Peripheral | Module Pin | ESP32 GPIO | Bus / Notes |
| :--- | :--- | :--- | :--- |
| **Ra-02 LoRa** | `SCK` / `MISO` / `MOSI` | `18` / `19` / `23` | VSPI (`3.3V` power only) |
| **Ra-02 LoRa** | `NSS` / `RST` / `DIO0` | `5` / `14` / `2` | Control & interrupt lines |
| **SSD1306 OLED** | `SDA` / `SCL` | `21` / `22` | I2C (`0x3C`, `3.3V`) |
| **NEO-6M GPS** | `TX` / `RX` | `16` / `17` | UART2 (`9600 baud`, `3.3V`) |
| **DHT22** | `DATA` | `27` | Digital single-wire |
| **Soil / Rain** | `AO` / `AO` | `34` / `35` | ADC1 input-only pins |
| **RGB LEDs** | `R` / `G` / `B` | `32` / `33` / `25` | Via `220 Ω` series resistors |
| **Manual SOS** | Switch / Button | `26` | `INPUT_PULLUP` to `GND` |
| **Battery Monitor** | Voltage Divider *(Optional)* | `36` | `100 kΩ + 100 kΩ` to `BAT+`/`GND` (bypassed to `100%` on direct 5V/USB) |

---

##  Solar Power Supply System

```mermaid
flowchart LR
    SP["Solar Panel<br/>(5–6V, ~1W)"] --> BUCK["5V Pre-Regulator<br/>(Buck / Clamp)*"]
    BUCK --> D["1N5819 Schottky<br/>(Reverse-Current Block)"]
    D --> TP["TP4056 Charger<br/>(CC/CV Li-ion)"]
    TP --> BAT["18650 Li-ion<br/>(3.7V / 4.2V max)"]
    BAT --> BOOST["MT3608 Boost<br/>(Locked to 5.00V)"]
    BOOST --> ESP["ESP32 5V Pin<br/>(+ Decoupling Caps)"]
```

> **Hardware Engineering Note:** During outdoor field testing, direct sunlight caused unclamped solar panel voltages to climb above the TP4056 safe input range once the 18650 approached full charge (the 1N5819 only drops ~0.3 V and serves as reverse-current protection at night). Adding a **5 V buck pre-regulator** ahead of the TP4056 and decoupling capacitors across the output rail protects downstream 3.3 V peripherals during `20 dBm` LoRa TX bursts. For production builds, a dedicated solar MPPT charger IC (e.g., CN3791) is recommended.

---

##  Security Architecture

Every LoRa frame is authenticated and encrypted using **AES-128 GCM** with a shared 128-bit key, a 12-byte hardware-TRNG IV (`esp_fill_random`), and a 16-byte GMAC tag. Any corrupted packet, wrong key, or tampered payload fails tag verification before reaching the routing layer or backend—triggering `SEC: PACKET REJECTED` on the local OLED and a security alert in the Python logs.

<div align="center">
  <img src="./Images/Image_3.jpeg" alt="OLED Displaying SEC: PACKET REJECTED" width="520" />
  <br />
  <sub><b>Local Security Verification:</b> Gateway OLED rejecting an unauthenticated LoRa frame in real time.</sub>
</div>

---

##  Web Command Dashboard

The Flask backend (`app.py`) bridges the USB-connected Gateway to a dark-mode Leaflet.js dashboard with live map markers, node telemetry cards, audio/voice alert notifications, failure diagnostics (`Power Failure`, `Flood Damage`, `GPS Hardware Failure`, `Signal Loss`, or `USB Link Severed`), and downloadable CSV event logs.

<div align="center">
  <img src="./Images/Image_5.jpeg" alt="Web Command Dashboard Interface" width="95%" />
  <br />
  <sub><b>Live Command Center:</b> Mesh Topology Map, Node Health Diagnostics, and AES-128 Encrypted Event Log.</sub>
</div>

### Backend API Endpoints

| Method | Endpoint | Description |
| :---: | :--- | :--- |
| `GET` | `/` | Renders the live Leaflet.js monitoring dashboard (`templates/index.html`). |
| `GET` | `/api/nodes` | Returns thread-safe JSON state for all discovered mesh nodes. |
| `GET` | `/api/messages` | Returns the rolling 50-entry encrypted event and diagnostic log. |
| `POST` | `/api/clear_alert/<node_id>` | Manually acknowledges and clears an active `MANUAL_SOS` or alert banner. |
| `GET` | `/api/download_csv` | Downloads the asynchronously logged `UTU_Mesh_DataLog.csv` telemetry file. |

---

##  Getting Started

### Prerequisites

* **Arduino IDE** (with ESP32 Board Package installed) and libraries: `LoRa`, `Adafruit GFX`, `Adafruit SSD1306`, `TinyGPSPlus`, `DHT sensor library`.
* **Python 3.9+** with `flask`, `pyserial`, and `pycryptodome`:

```bash
pip install flask pyserial pycryptodome
```

### Phase 1: Component-Level Verification

Verify each hardware subsystem independently using the included test sketches before flashing the integrated mesh firmware:

1. **OLED Display:** Flash `Oled_Display_Node_Test` to confirm I2C initialization on GPIO `21`/`22` (`0x3C`).
2. **GPS Module:** Flash `GPS_Node_Test` to verify NEO-6M NMEA parsing on UART2 (`16`/`17`).
3. **LoRa Radio:** Flash `Lora_Module_Test` / `ESP-32_Lora_Module_test` (`Sender_Node` + `Recevier_Node`) to validate 433 MHz point-to-point TX/RX and RSSI.

### Phase 2: Full Mesh Deployment

1. **Flash Field Nodes:** Open `Sensor_Nodes_Final.ino` (or `Complete_Node_1_Test` / `Complete_Node_2_Test`), set a unique `#define NODE_ID "Node_1"`, `"Node_2"`, etc., and upload to each field ESP32.
2. **Flash Gateway Node:** Open `Gateway_Node_Final.ino` (or `Gateway_Node_Test`) and upload to the USB-tethered Gateway ESP32.
3. **Launch the Dashboard:** Set your Gateway's USB COM port (default `COM25`) and start Flask inside `mesh_dashboard`:

```bash
# Windows PowerShell
$env:MESH_SERIAL_PORT="COM25"
python app.py
```

Open `http://localhost:5000` in your browser.

---

##  Repository Structure

```text
Self-Healing-Mesh-Radio-Network/
├── Gateway_Node_Test/          # USB-only Gateway firmware (Gateway_Node_Final.ino)
├── Complete_Node_1_Test/       # Field Sensor Node 1 firmware (Sensor_Nodes_Final.ino)
├── Complete_Node_2_Test/       # Field Sensor Node 2 firmware
├── mesh_dashboard/             # Python Flask backend (app.py) & Leaflet templates/
├── Oled_Display_Node_Test/     # Standalone SSD1306 I2C test
├── GPS_Node_Test/              # Standalone NEO-6M UART2 test
├── Lora_Module_Test/           # Standalone Ra-02 SX1278 radio tests
├── ESP-32_Lora_Module_test/    # Sender_Node & Recevier_Node RF pair tests
└── Images/                     # Hardware prototypes, OLED alerts, and dashboard captures
```

---

##  Hardware Gallery

<table>
  <tr>
    <td align="center" width="50%">
      <img src="./Images/Image_1.jpeg" alt="Complete Hardware Setup" width="100%" />
      <br />
      <b>Complete Dual-Node Prototype &amp; Solar Unit</b>
    </td>
    <td align="center" width="50%">
      <img src="./Images/image_2.jpeg" alt="Opened Gateway and Field Node" width="100%" />
      <br />
      <b>Field Node (Left) &amp; USB Gateway COM25 (Right)</b>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="./Images/Image_6.jpeg" alt="Field Sensor Node Internals" width="100%" />
      <br />
      <b>Field Sensor Node Assembly (Sensors, GPS, Ra-02, OLED)</b>
    </td>
    <td align="center" width="50%">
      <img src="./Images/Image_4.jpeg" alt="Gateway Node Internals" width="100%" />
      <br />
      <b>Gateway Node Enclosure (USB Serial Link + External Antenna)</b>
    </td>
  </tr>
</table>

---

##  Team & Academic Context

Developed as a B.Tech Final-Year Major Project (**Batch 2022–2026**) in Electronics & Communication Engineering at **THDC Institute of Hydropower Engineering and Technology (VMSB Uttarakhand Technical University)**.

* **Kamal Kishor**
* **Ashish Singh Airy**
* **Subham Kothari**