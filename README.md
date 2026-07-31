# Self-Healing Mesh Radio Network for Disaster Management

![Complete Hardware Setup](./Images/Image_1.jpeg)

## Project Overview

Communication networks are frequently disrupted during natural disasters like floods, earthquakes, and landslides[cite: 7]. Conventional systems rely on centralized infrastructure, which is highly vulnerable during such events[cite: 7]. To overcome this, this project introduces a Self-Healing Mesh Radio Network built on ESP32 microcontrollers and LoRa technology[cite: 7]. 

The system utilizes multiple decentralized wireless nodes that function as both communication endpoints and relays[cite: 7]. The network features self-healing capabilities, allowing it to automatically identify alternative communication routes if a node fails, ensuring uninterrupted connectivity[cite: 7]. 

---

## Key Features

*   **Decentralized Architecture:** Nodes exchange information independently without relying on cellular towers or a central hub[cite: 7].
*   **Self-Healing Routing:** The network automatically reroutes messages when a node fails or communication paths are interrupted[cite: 7].
*   **Long-Range Communication:** LoRa technology enables data transmission over several kilometers while consuming minimal power[cite: 7].
*   **Secure Data Transmission:** Environmental data and locations are encrypted using AES-128 to ensure confidentiality[cite: 7].
*   **Environmental Monitoring:** Nodes continuously monitor temperature, rainfall, and soil moisture to aid in disaster prediction[cite: 7].
*   **Real-Time Tracking:** GPS modules provide accurate location tracking for emergency response[cite: 7].

---

## System Architecture

The architecture consists of multiple interconnected nodes communicating via a LoRa mesh network[cite: 7]. 

*   **Sensing Unit:** Collects data from environmental sensors[cite: 7].
*   **Processing Unit:** An ESP32 microcontroller manages routing decisions, data collection, and system operations[cite: 7].
*   **Communication Unit:** LoRa transceivers enable multi-hop wireless communication[cite: 7].
*   **Location Tracking Unit:** A GPS module embeds geographic coordinates into data packets[cite: 7].
*   **Gateway & Monitoring Unit:** A gateway node forwards mesh data to a cloud server, where it is visualized on a real-time web dashboard[cite: 7].

![Network Gateway and Nodes](./Images/image_2.jpeg)

---

## Hardware Components

| Component | Function within System |
| :--- | :--- |
| **ESP32 Development Board** | Acts as the central controller for data acquisition, processing, and routing[cite: 7]. |
| **Ai-Thinker Ra-02 LoRa Module** | Provides long-range, low-power wireless communication based on the SX1278 transceiver[cite: 7]. |
| **NEO-6M GPS Module** | Supplies real-time latitude and longitude coordinates for node tracking[cite: 7]. |
| **DHT22 Sensor** | Measures ambient temperature and relative humidity[cite: 7]. |
| **Soil Moisture Sensor** | Detects excessive soil saturation to warn of potential landslides or floods[cite: 7]. |
| **Rain Sensor** | Detects rainfall intensity to provide early flood warnings[cite: 7]. |
| **Toggle Switch** | Serves as a manual Emergency SOS activation switch[cite: 7]. |
| **I2C OLED Display Module** | Provides local visual output for sensor readings, network status, and alerts[cite: 7]. |

![Node Internals Overview](./Images/Image_6.jpeg)
![Node Hardware Layout](./Images/Image_4.jpeg)

---

## Security and Local Monitoring

The network integrates AES-128 encryption to prevent unauthorized access to the transmitted disaster telemetry[cite: 7]. The local I2C OLED screens on the field units display critical status updates, including packet rejection warnings if unauthenticated data is detected by the system[cite: 7].

![OLED Security Alert](./Images/Image_3.jpeg)

---

## Solar Power Supply System

The system relies on a solar-powered energy unit designed for remote deployment[cite: 7]. The power stages are defined as follows:

*   **Solar Panel:** A 5-6V, ~1W panel converts sunlight to DC[cite: 7].
*   **Schottky Diode (1N5819):** Blocks reverse discharge with a forward voltage of $Vf \approx 0.3V$ and power loss of 1A = 0.3W[cite: 7].
*   **TP4056 Li-ion Charger:** Charges the battery using a constant-current phase set by I = 1200/RPROG[cite: 7].
*   **18650 Li-ion Cell:** A 3.7V battery with a voltage divider feeding the ESP32 calculated as VBAT = (analogRead(36)/4095.0) * 3.3 * 2[cite: 7].
*   **MT3608 Boost Converter:** Steps up the discharging battery voltage to a stable 5.0V output for the system[cite: 7].

---

## Web Monitoring Dashboard

The gateway node feeds data to a centralized web application for disaster management authorities[cite: 7]. 

*   **Mesh Topology Map:** Visualizes the geographical locations of active nodes using NEO-6M coordinates[cite: 7].
*   **Network Telemetry:** Continuously displays live temperature, battery level, soil moisture, rainfall, and signal strength (RSSI) for each node[cite: 7].
*   **Dijkstra Self-Healing Routing:** Automatically calculates alternative paths if a node fails and updates the dashboard[cite: 7].
*   **AES-128 Encrypted Log:** Records all network events, heartbeat packets, routing changes, and manual SOS evacuation alerts[cite: 7].

![Web Dashboard Interface](./Images/Image_5.jpeg)

---

## Testing Workflow

To ensure smooth operation and easier debugging, it is highly recommended to test each hardware component individually before deploying the full self-healing mesh network. The project repository is organized into specific test folders for this purpose.

![Project Directory Structure](./Images/Image_6.jpeg)

### Phase 1: Individual Component Testing
Before flashing the final mesh code, use the provided test directories to verify each module independently:
*   **OLED Display:** Run the code in the `Oled_Display_Node_Test` folder to ensure the screen initializes properly and renders text over I2C.
*   **GPS Module:** Use the `GPS_Node_Test` folder to confirm the NEO-6M module can successfully acquire a satellite lock and output valid coordinates.
*   **LoRa Transceivers:** Use `Lora_Module_Test`, `ESP-32_Lora_Module_test`, `Sender_Node`, and `Recevier_Node` to verify basic point-to-point radio communication and signal strength between two ESP32 boards before introducing mesh routing logic.

### Phase 2: Full System Integration
Once all individual hardware components are verified to be working correctly, you can proceed to flash the complete system code:
1.  **Field Nodes:** Flash the sensor node firmware located in `Complete_Node_1_Test` and `Complete_Node_2_Test` to your field devices.
2.  **Master Node:** Flash the gateway firmware from the `Gateway_Node_Test` folder to your central gateway board.
3.  **Dashboard:** Launch the Python backend inside the `mesh_dashboard` folder to start the live web monitoring interface.
