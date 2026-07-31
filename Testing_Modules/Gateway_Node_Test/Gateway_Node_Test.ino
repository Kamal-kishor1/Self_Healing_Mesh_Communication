#include <SPI.h>
#include <LoRa.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <HardwareSerial.h>
#include <TinyGPSPlus.h>
#include "DHT.h"
#include "mbedtls/aes.h"

// ==========================================
// HARDWARE PINS & CONFIG
// ==========================================
#define SS_PIN    5
#define RST_PIN   14
#define DIO0_PIN  2
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

#define DHTPIN 27      
#define DHTTYPE DHT22  
DHT dht(DHTPIN, DHTTYPE);

#define SOIL_PIN 34    
#define RAIN_PIN 35    
#define BATTERY_PIN 36 

TinyGPSPlus gps;
HardwareSerial GPS_Serial(2); 

#define LED_RED 32
#define LED_GREEN 33
#define LED_BLUE 25
#define BUTTON_PIN 26

// ==========================================
// MESH & ROUTING CONFIGURATION
// ==========================================
#define NODE_ID "Node_1"       // CHANGE FOR EACH NODE
#define IS_GATEWAY false       // SET TO 'true' ONLY FOR THE USB-CONNECTED GATEWAY
#define MESH_SYNC_WORD 0xF3 

unsigned long lastHelloTime = 0;
unsigned long lastSensorTime = 0;
unsigned long lastDisplayUpdate = 0;
int msgCounter = 0;

String recentMessages[15];
int msgIndex = 0;

const int SOIL_DANGER = 85; 
const int RAIN_DANGER = 70; 

String partnerAlert = "NONE";
String lastEventLog = "SYSTEM BOOT";

unsigned char aes_key[16] = {'T','H','D','C','_','I','H','E','T','_','2','0','2','6','_','K'};

// --- ROUTING TABLE (SELF-HEALING) ---
#define MAX_NEIGHBORS 10
struct RouteNode {
  String id;
  int costToGW;
  unsigned long lastSeen;
};
RouteNode routingTable[MAX_NEIGHBORS];
int myCostToGW = IS_GATEWAY ? 0 : 999; // 999 = Disconnected
String nextHopGW = IS_GATEWAY ? NODE_ID : "";

// ==========================================
// HELPER FUNCTIONS
// ==========================================
bool isNewMessage(String msgID) {
  for(int i=0; i<15; i++) {
    if(recentMessages[i] == msgID) return false; 
  }
  recentMessages[msgIndex] = msgID;
  msgIndex = (msgIndex + 1) % 15;
  return true;
}

String getValue(String data, char separator, int index) {
  int found = 0, strIndex[] = { 0, -1 }, maxIndex = data.length() - 1;
  for (int i = 0; i <= maxIndex && found <= index; i++) {
    if (data.charAt(i) == separator || i == maxIndex) { found++; strIndex[0] = strIndex[1] + 1; strIndex[1] = (i == maxIndex) ? i + 1 : i; }
  }
  return found > index ? data.substring(strIndex[0], strIndex[1]) : "";
}

String getSoilPercent() { return String(constrain(map(analogRead(SOIL_PIN), 4095, 1500, 0, 100), 0, 100)); }
String getRainPercent() { return String(constrain(map(analogRead(RAIN_PIN), 0, 3000, 0, 100), 0, 100)); }
String getBatteryPercent() { return String(constrain(map((int)((analogRead(BATTERY_PIN)/4095.0)*660), 320, 420, 0, 100), 0, 100)); }
String getGPS() { return gps.location.isValid() ? (String(gps.location.lat(), 6) + "N," + String(gps.location.lng(), 6) + "E") : "30.316542N,78.032215E"; }

// ==========================================
// MESH ROUTING LOGIC
// ==========================================
void updateRoutingTable(String neighborID, int neighborCost) {
  bool found = false;
  unsigned long now = millis();
  
  // Update existing or add new neighbor
  for(int i=0; i<MAX_NEIGHBORS; i++) {
    if(routingTable[i].id == neighborID) {
      routingTable[i].costToGW = neighborCost;
      routingTable[i].lastSeen = now;
      found = true; break;
    } else if(routingTable[i].id == "") {
      routingTable[i].id = neighborID;
      routingTable[i].costToGW = neighborCost;
      routingTable[i].lastSeen = now;
      found = true; break;
    }
  }

  // Self-Healing Recalculation (Partial Dijkstra / Distance Vector)
  if (!IS_GATEWAY) {
    int bestCost = 999;
    String bestHop = "";
    for(int i=0; i<MAX_NEIGHBORS; i++) {
      if(routingTable[i].id != "" && routingTable[i].costToGW < bestCost) {
        bestCost = routingTable[i].costToGW;
        bestHop = routingTable[i].id;
      }
    }
    
    // Update my cost (Neighbor cost + 1)
    if (bestCost != 999) {
      myCostToGW = bestCost + 1;
      nextHopGW = bestHop;
    } else {
      myCostToGW = 999;
      nextHopGW = "";
    }
  }
}

void purgeDeadRoutes() {
  unsigned long now = millis();
  bool changed = false;
  for(int i=0; i<MAX_NEIGHBORS; i++) {
    // If neighbor unseen for 45s, drop them (Self-Healing)
    if(routingTable[i].id != "" && (now - routingTable[i].lastSeen > 45000)) {
      routingTable[i].id = "";
      routingTable[i].costToGW = 999;
      changed = true;
    }
  }
  if (changed) updateRoutingTable("SYS_PURGE", 999); // Force recalculation
}

// ==========================================
// CORE SETUP & LOOP
// ==========================================
void setup() {
  Serial.begin(115200);
  delay(1000); 
  
  pinMode(LED_RED, OUTPUT); pinMode(LED_GREEN, OUTPUT); pinMode(LED_BLUE, OUTPUT); pinMode(BUTTON_PIN, INPUT_PULLUP); 
  digitalWrite(LED_BLUE, HIGH); 

  if(!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println(F("OLED FAILED!"));
  } else {
    display.clearDisplay(); display.setTextColor(SSD1306_WHITE); display.setTextSize(1);
    display.setCursor(0, 0); display.println(F("MESH ONLINE")); display.display();
  }
  delay(1000);

  SPI.begin(18, 19, 23, 5); 
  LoRa.setPins(SS_PIN, RST_PIN, DIO0_PIN);
  if (!LoRa.begin(433E6)) { digitalWrite(LED_RED, HIGH); while (1); }
  
  LoRa.setSyncWord(MESH_SYNC_WORD); LoRa.setTxPower(20);    
  dht.begin(); GPS_Serial.begin(9600, SERIAL_8N1, 16, 17);

  // Initialize Route Table
  for(int i=0; i<MAX_NEIGHBORS; i++) routingTable[i].id = "";

  digitalWrite(LED_BLUE, LOW); 
  
  if (IS_GATEWAY) Serial.println("GATEWAY_READY"); 
}

void loop() {
  unsigned long currentMillis = millis();
  while (GPS_Serial.available() > 0) gps.encode(GPS_Serial.read());

  // 1. Process Incoming LoRa
  if (LoRa.parsePacket()) receiveAndRelayPacket();

  // 2. Self-Healing Route Maintenance
  purgeDeadRoutes();

  // 3. Persistent OLED Update Loop
  if (currentMillis - lastDisplayUpdate >= 2000) {
    lastDisplayUpdate = currentMillis;
    updateOLED();
  }

  // 4. Manual SOS Button
  if (digitalRead(BUTTON_PIN) == LOW) {
    digitalWrite(LED_RED, HIGH);
    String msgID = String(NODE_ID) + "_E" + String(msgCounter++);
    String payload = "3|" + msgID + "|" + String(NODE_ID) + "|MANUAL SOS: EVACUATE NOW|" + getSoilPercent() + "|" + getRainPercent() + "|0";
    lastEventLog = "TX SOS BROADCAST";
    transmitPacket(payload, msgID);
    delay(1000); 
  }

  // 5. Neighbor Discovery (Type 0 HELLO) & Heartbeat (Type 1)
  if (currentMillis - lastHelloTime >= 10000) {
    lastHelloTime = currentMillis;
    
    // Broadcast Routing State
    String rMsgID = String(NODE_ID) + "_R" + String(msgCounter++);
    String rPayload = "0|" + rMsgID + "|" + String(NODE_ID) + "|" + String(myCostToGW);
    transmitPacket(rPayload, rMsgID);
    delay(100);

    // Send Normal Heartbeat
    String msgID = String(NODE_ID) + "_H" + String(msgCounter++);
    String payload = "1|" + msgID + "|" + String(NODE_ID) + "|" + getBatteryPercent() + "|" + getGPS() + "|0";
    transmitPacket(payload, msgID);
    
    checkEnvironmentalThreats(); 
  }

  // 6. Sensor Telemetry (Type 2)
  if (currentMillis - lastSensorTime >= 20000) {
    lastSensorTime = currentMillis;
    String msgID = String(NODE_ID) + "_S" + String(msgCounter++);
    String payload = "2|" + msgID + "|" + String(NODE_ID) + "|" + String(dht.readTemperature(),1) + "|" + getSoilPercent() + "|" + getRainPercent() + "|" + getGPS() + "|0";
    lastEventLog = "TX TELEMETRY";
    transmitPacket(payload, msgID);
  }
}

// ==========================================
// TRANSMIT & RECEIVE
// ==========================================
void transmitPacket(String payload, String msgID) {
  isNewMessage(msgID); 
  digitalWrite(LED_GREEN, HIGH); 
  String encryptedPacket = encryptAES(payload);
  LoRa.beginPacket(); LoRa.print(encryptedPacket); LoRa.endPacket();
  
  // Only push to Python backend if this board is the Gateway
  if(IS_GATEWAY) Serial.println("DATA|" + encryptedPacket + "|RSSI:-1");
  
  digitalWrite(LED_GREEN, LOW); 
}

void receiveAndRelayPacket() {
  digitalWrite(LED_BLUE, HIGH); 
  String incomingHex = "";
  while (LoRa.available()) incomingHex += (char)LoRa.read();
  int rssi = LoRa.packetRssi();

  String decryptedPacket = decryptAES(incomingHex);
  String type = getValue(decryptedPacket, '|', 0);
  String msgID = getValue(decryptedPacket, '|', 1);
  String originNode = getValue(decryptedPacket, '|', 2);

  // Parse Routing HELLO Packets
  if (type == "0") {
    int neighborCost = getValue(decryptedPacket, '|', 3).toInt();
    updateRoutingTable(originNode, neighborCost);
  }

  if (originNode != NODE_ID && isNewMessage(msgID)) {
    // If Gateway, push to Python. Do not relay data back out.
    if (IS_GATEWAY) {
       if (type != "0") Serial.println("DATA|" + incomingHex + "|RSSI:" + String(rssi));
    } 
    else {
      // Mesh Relay Logic (Flood & Hop Increment)
      if (type == "3") {
        partnerAlert = getValue(decryptedPacket, '|', 3); digitalWrite(LED_RED, HIGH); 
      } else { 
        partnerAlert = "NONE"; digitalWrite(LED_RED, LOW); 
      }

      lastEventLog = "RELAY: " + originNode;

      int lastPipe = decryptedPacket.lastIndexOf('|');
      if (lastPipe != -1 && type != "0") {
          String baseStr = decryptedPacket.substring(0, lastPipe);
          int hopCost = decryptedPacket.substring(lastPipe + 1).toInt();
          String newPayload = baseStr + "|" + String(hopCost + 1);
          
          delay(random(50, 150)); // Collision avoidance
          String reEncrypted = encryptAES(newPayload);
          LoRa.beginPacket(); LoRa.print(reEncrypted); LoRa.endPacket();
      }
    }
  }
  digitalWrite(LED_BLUE, LOW); 
}

void checkEnvironmentalThreats() {
  int soil = getSoilPercent().toInt(), rain = getRainPercent().toInt();
  if (soil > SOIL_DANGER && rain > RAIN_DANGER) {
    String msgID = String(NODE_ID) + "_E" + String(msgCounter++);
    String payload = "3|" + msgID + "|" + String(NODE_ID) + "|CRITICAL: FLOOD DETECTED|" + String(soil) + "|" + String(rain) + "|0";
    lastEventLog = "TX FLOOD ALARM";
    transmitPacket(payload, msgID);
    digitalWrite(LED_RED, HIGH); 
  } else if (partnerAlert == "NONE") { digitalWrite(LED_RED, LOW); }
}

// ==========================================
// OLED DISPLAY RENDERER (FIXED)
// ==========================================
void updateOLED() {
  display.clearDisplay(); 
  display.setTextColor(SSD1306_WHITE); 
  display.setTextSize(1); 
  display.setCursor(0,0);
  
  // Header: ID and Routing Cost
  display.print("ID: "); display.print(NODE_ID);
  display.print(" GW:"); display.println(myCostToGW == 999 ? "X" : String(myCostToGW));
  display.drawLine(0, 9, 127, 9, SSD1306_WHITE); 
  
  // Last Action
  display.setCursor(0, 13);
  display.println(lastEventLog);

  // Telemetry
  display.setCursor(0, 30);
  display.print("T:"); display.print(dht.readTemperature(),1); display.print("C");
  display.print(" S:"); display.print(getSoilPercent()); display.println("%");
  display.print("Bat: "); display.print(getBatteryPercent()); display.println("%");

  // Emergency Banner
  if (partnerAlert != "NONE") { 
    display.setCursor(0, 55);
    display.setTextColor(SSD1306_BLACK, SSD1306_WHITE); 
    display.print("! MESH ALERT !"); 
    display.setTextColor(SSD1306_WHITE); 
  }
  
  display.display();
}

// ==========================================
// ENCRYPTION
// ==========================================
String encryptAES(String plainText) {
  mbedtls_aes_context aes; mbedtls_aes_init(&aes); mbedtls_aes_setkey_enc(&aes, aes_key, 128);
  int len = plainText.length(), paddedLen = ((len / 16) + 1) * 16;
  unsigned char plainBuffer[paddedLen], cipherBuffer[paddedLen]; memset(plainBuffer, 0, paddedLen); plainText.getBytes(plainBuffer, len + 1);
  for(int i = 0; i < paddedLen; i += 16) mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_ENCRYPT, plainBuffer + i, cipherBuffer + i);
  mbedtls_aes_free(&aes);
  String hexOutput = "";
  for(int i = 0; i < paddedLen; i++) { if(cipherBuffer[i] < 16) hexOutput += "0"; hexOutput += String(cipherBuffer[i], HEX); }
  hexOutput.toUpperCase(); return hexOutput;
}

String decryptAES(String hexInput) {
  mbedtls_aes_context aes; mbedtls_aes_init(&aes); mbedtls_aes_setkey_dec(&aes, aes_key, 128);
  int paddedLen = hexInput.length() / 2; unsigned char cipherBuffer[paddedLen], plainBuffer[paddedLen];
  for(int i = 0; i < paddedLen; i++) cipherBuffer[i] = (char) strtol(hexInput.substring(i*2, i*2 + 2).c_str(), NULL, 16);
  for(int i = 0; i < paddedLen; i += 16) mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_DECRYPT, cipherBuffer + i, plainBuffer + i);
  mbedtls_aes_free(&aes);
  String result = "";
  for(int i = 0; i < paddedLen; i++) { if(plainBuffer[i] != 0) result += (char)plainBuffer[i]; }
  return result;
}