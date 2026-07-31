/**
 * Mesh Sensor Node 
 * @details Features AES-128 GCM encryption, self-healing mesh routing,
 * non-blocking telemetry loops, and optimized memory management.
 */

#include <SPI.h>
#include <LoRa.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <HardwareSerial.h>
#include <TinyGPSPlus.h>
#include "DHT.h"
#include "mbedtls/gcm.h"

// ==========================================
// SYSTEM & DEPLOYMENT CONFIGURATION
// ==========================================
#define NODE_ID "Node_1"       // UNIQUE ID FOR THIS BOARD
#define IS_GATEWAY false       // ALWAYS FALSE FOR SENSOR NODES
#define MESH_SYNC_WORD 0xF3 

// Secure AES-128 Key (Must match Gateway and Python Backend)
const unsigned char AES_KEY[16] = {'T','H','D','C','_','I','H','E','T','_','2','0','2','6','_','K'};

// ==========================================
// HARDWARE PINS
// ==========================================
#define SS_PIN    5
#define RST_PIN   14
#define DIO0_PIN  2
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64

#define DHTPIN 27      
#define DHTTYPE DHT22  

#define SOIL_PIN 34    
#define RAIN_PIN 35    
#define BATTERY_PIN 36 // Hardwired to 5V USB in this build

#define LED_RED 32
#define LED_GREEN 33
#define LED_BLUE 25
#define BUTTON_PIN 26

// ==========================================
// OBJECT INSTANTIATION
// ==========================================
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
DHT dht(DHTPIN, DHTTYPE);
TinyGPSPlus gps;
HardwareSerial GPS_Serial(2); 

// ==========================================
// STATE VARIABLES
// ==========================================
unsigned long lastHelloTime = 0;
unsigned long lastSensorTime = 5000; 
unsigned long lastDisplayUpdate = 0;
unsigned long lastButtonPress = 0; 
unsigned long manualSosTimeout = 0; 

int msgCounter = 0;
String recentMessages[20]; 
int msgIndex = 0;

String localDiagnosis = "SYSTEM NOMINAL";
int lastRssi = 0;
int myCostToGW = 999; 

// ==========================================
// SECURITY: AES-128 GCM
// ==========================================
String encryptAES_GCM(String plainText) {
  mbedtls_gcm_context ctx; 
  mbedtls_gcm_init(&ctx); 
  mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, AES_KEY, 128);
  
  int len = plainText.length(); 
  unsigned char plainBuffer[len], cipherBuffer[len]; 
  plainText.getBytes(plainBuffer, len + 1);
  
  unsigned char iv[12]; 
  for(int i = 0; i < 12; i++) iv[i] = random(0, 256);
  unsigned char tag[16]; 
  
  mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, len, iv, 12, NULL, 0, plainBuffer, cipherBuffer, 16, tag);
  mbedtls_gcm_free(&ctx);
  
  // Pre-allocate memory to prevent heap fragmentation
  String hexOutput;
  hexOutput.reserve((12 + 16 + len) * 2);
  
  for(int i = 0; i < 12; i++) { if(iv[i] < 16) hexOutput += "0"; hexOutput += String(iv[i], HEX); }
  for(int i = 0; i < 16; i++) { if(tag[i] < 16) hexOutput += "0"; hexOutput += String(tag[i], HEX); }
  for(int i = 0; i < len; i++) { if(cipherBuffer[i] < 16) hexOutput += "0"; hexOutput += String(cipherBuffer[i], HEX); }
  
  hexOutput.toUpperCase(); 
  return hexOutput;
}

String decryptAES_GCM(const String& hexInput) {
  if (hexInput.length() < 56) return "AUTH_FAIL"; 
  
  int totalLen = hexInput.length() / 2;
  int cipherLen = totalLen - 28; 
  unsigned char iv[12], tag[16], cipherBuffer[cipherLen], plainBuffer[cipherLen];
  
  for(int i = 0; i < totalLen; i++) {
    unsigned char b = (char) strtol(hexInput.substring(i*2, i*2 + 2).c_str(), NULL, 16);
    if(i < 12) iv[i] = b; 
    else if(i < 28) tag[i - 12] = b; 
    else cipherBuffer[i - 28] = b;
  }
  
  mbedtls_gcm_context ctx; 
  mbedtls_gcm_init(&ctx); 
  mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, AES_KEY, 128);
  
  int ret = mbedtls_gcm_auth_decrypt(&ctx, cipherLen, iv, 12, NULL, 0, tag, 16, cipherBuffer, plainBuffer);
  mbedtls_gcm_free(&ctx);
  
  if (ret != 0) return "AUTH_FAIL"; 
  
  String result;
  result.reserve(cipherLen);
  for(int i = 0; i < cipherLen; i++) result += (char)plainBuffer[i]; 
  return result;
}

// ==========================================
// HELPER FUNCTIONS
// ==========================================
bool isNewMessage(const String& msgID) {
  for(int i = 0; i < 20; i++) { 
    if(recentMessages[i] == msgID) return false; 
  }
  recentMessages[msgIndex] = msgID; 
  msgIndex = (msgIndex + 1) % 20; 
  return true;
}

String getValue(String data, char separator, int index) {
  int found = 0, strIndex[] = { 0, -1 }, maxIndex = data.length() - 1;
  for (int i = 0; i <= maxIndex && found <= index; i++) {
    if (data.charAt(i) == separator || i == maxIndex) { 
      found++; 
      strIndex[0] = strIndex[1] + 1; 
      strIndex[1] = (i == maxIndex) ? i + 1 : i; 
    }
  }
  return found > index ? data.substring(strIndex[0], strIndex[1]) : "";
}

// Sensor Readings with safety constraints
String getSoil() { return String(constrain(map(analogRead(SOIL_PIN), 4095, 1500, 0, 100), 0, 100)); }
String getRain() { return String(constrain(map(analogRead(RAIN_PIN), 0, 3000, 0, 100), 0, 100)); }
String getGPSStatus() { return gps.location.isValid() ? "OK" : "INV"; }
String getGPSCoords() { 
  return gps.location.isValid() ? (String(gps.location.lat(), 6) + "N," + String(gps.location.lng(), 6) + "E") : "30.3165N,78.0322E"; 
}

// Hardwired power bypass for node
String getBat() { return "100"; } 

// ==========================================
// SYSTEM SETUP
// ==========================================
void setup() {
  Serial.begin(115200);
  
  pinMode(LED_RED, OUTPUT); 
  pinMode(LED_GREEN, OUTPUT); 
  pinMode(LED_BLUE, OUTPUT); 
  pinMode(BUTTON_PIN, INPUT_PULLUP); 
  
  if(display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    display.clearDisplay(); 
    display.setTextColor(SSD1306_WHITE); 
    display.setCursor(0, 0); 
    display.println(F("BOOTING MESH NODE...")); 
    display.display(); 
  } else {
    Serial.println(F("OLED FAILED!"));
  }
  delay(1000);

  SPI.begin(18, 19, 23, 5); 
  LoRa.setPins(SS_PIN, RST_PIN, DIO0_PIN);
  
  if (!LoRa.begin(433E6)) { 
    digitalWrite(LED_RED, HIGH); 
    while (1) { yield(); } // Prevent Watchdog reset on failure
  }
  
  LoRa.setSyncWord(MESH_SYNC_WORD); 
  LoRa.setTxPower(20);    
  dht.begin(); 
  GPS_Serial.begin(9600, SERIAL_8N1, 16, 17);
}

// ==========================================
// MAIN EVENT LOOP
// ==========================================
void loop() {
  unsigned long currentMillis = millis();
  
  // Non-blocking GPS processing
  while (GPS_Serial.available() > 0) {
    gps.encode(GPS_Serial.read());
    yield(); 
  }

  // 1. Process Incoming LoRa Packets
  int packetSize = LoRa.parsePacket();
  if (packetSize) {
    receiveAndRelayPacket();
  }

  // 2. Manual SOS Button Handling (Debounced)
  if (digitalRead(BUTTON_PIN) == LOW && (currentMillis - lastButtonPress > 3000)) {
    lastButtonPress = currentMillis;
    manualSosTimeout = currentMillis + 20000; 
    
    digitalWrite(LED_RED, HIGH);
    localDiagnosis = "CRIT: MANUAL SOS";
    
    String msgID = String(NODE_ID) + "_E" + String(msgCounter++);
    String payload = "3|" + msgID + "|" + String(NODE_ID) + "|MANUAL SOS: EVACUATE NOW|" + getSoil() + "|" + getRain() + "|0";
    transmitPacket(payload, msgID);
  }

  // 3. UI Updates
  if (currentMillis - lastDisplayUpdate >= 2000) {
    lastDisplayUpdate = currentMillis; 
    updateOLED();
  }

  // 4. Mesh Discovery & Heartbeat (10s interval)
  if (currentMillis - lastHelloTime >= 10000) {
    lastHelloTime = currentMillis;
    
    // Routing Advertisement
    String rMsgID = String(NODE_ID) + "_R" + String(msgCounter++);
    String rPayload = "0|" + rMsgID + "|" + String(NODE_ID) + "|" + String(myCostToGW) + "|" + getBat() + "|" + getSoil() + "|" + getRain() + "|" + getGPSStatus();
    transmitPacket(rPayload, rMsgID);
    delay(150); // Small offset to avoid collision

    // Standard Heartbeat
    String msgID = String(NODE_ID) + "_H" + String(msgCounter++);
    String payload = "1|" + msgID + "|" + String(NODE_ID) + "|" + getBat() + "|" + getGPSCoords() + "|0";
    transmitPacket(payload, msgID);
  }

  // 5. Sensor Telemetry & Threat Analysis (20s interval)
  if (currentMillis - lastSensorTime >= 20000) {
    lastSensorTime = currentMillis;
    
    String msgID = String(NODE_ID) + "_S" + String(msgCounter++);
    String payload = "2|" + msgID + "|" + String(NODE_ID) + "|" + String(dht.readTemperature(), 1) + "|" + getSoil() + "|" + getRain() + "|" + getGPSCoords() + "|0";
    transmitPacket(payload, msgID);
    
    delay(150); 
    analyzeThreats(currentMillis);
  }
}

// ==========================================
// LOCAL THREAT ANALYSIS
// ==========================================
void analyzeThreats(unsigned long currentMillis) {
    int s = getSoil().toInt(); 
    int r = getRain().toInt();
    bool triggerAlert = false; 
    String alertMsg = "";

    // Suppress automated alerts if manual SOS is active
    if (currentMillis > manualSosTimeout) {
        if (s >= 80 && r >= 80) { 
            alertMsg = "EVACUATE: CRITICAL FLOOD"; 
            localDiagnosis = "CRIT: EVACUATE"; 
            triggerAlert = true; 
        } 
        else if (s >= 50 && r >= 50) { 
            alertMsg = "WARNING: FLOOD RISK"; 
            localDiagnosis = "WARN: FLOOD RISK"; 
            triggerAlert = true; 
        } 
        else if ((s > 60 && r < 50) || (r > 60 && s < 50)) { 
            alertMsg = "WARNING: HIGH MOISTURE"; 
            localDiagnosis = "WARN: METRIC HIGH"; 
            triggerAlert = true; 
        } 
        else { 
            if (!localDiagnosis.startsWith("SEC:")) {
                localDiagnosis = "SYSTEM NOMINAL"; 
            }
            digitalWrite(LED_RED, LOW); 
        }

        if (triggerAlert) {
            digitalWrite(LED_RED, HIGH);
            String warnID = String(NODE_ID) + "_W" + String(msgCounter++);
            String warnPayload = "3|" + warnID + "|" + String(NODE_ID) + "|" + alertMsg + "|" + String(s) + "|" + String(r) + "|0";
            transmitPacket(warnPayload, warnID);
        }
    }
}

// ==========================================
// TX / RX & MESH LOGIC
// ==========================================
void transmitPacket(const String& payload, const String& msgID) {
  isNewMessage(msgID); // Register our own message
  digitalWrite(LED_GREEN, HIGH); 
  
  String encryptedPacket = encryptAES_GCM(payload);
  LoRa.beginPacket(); 
  LoRa.print(encryptedPacket); 
  LoRa.endPacket();
  
  digitalWrite(LED_GREEN, LOW); 
}

void receiveAndRelayPacket() {
  digitalWrite(LED_BLUE, HIGH); 
  
  String incomingHex;
  incomingHex.reserve(256); // Prevent fragmentation
  
  while (LoRa.available()) {
    incomingHex += (char)LoRa.read();
    yield();
  }
  lastRssi = LoRa.packetRssi();

  String decryptedPacket = decryptAES_GCM(incomingHex);
  if (decryptedPacket == "AUTH_FAIL") { 
    localDiagnosis = "SEC: PACKET REJECTED"; 
    digitalWrite(LED_BLUE, LOW); 
    return; 
  }

  String type = getValue(decryptedPacket, '|', 0);
  String msgID = getValue(decryptedPacket, '|', 1);
  String originNode = getValue(decryptedPacket, '|', 2);

  // Relay logic (Flood routing with hop count increment)
  if (originNode != NODE_ID && isNewMessage(msgID)) {
      int lastPipe = decryptedPacket.lastIndexOf('|');
      
      // Do not relay Type 0 (Routing Advertisement) to save bandwidth
      if (lastPipe != -1 && type != "0") {
          String baseStr = decryptedPacket.substring(0, lastPipe);
          int hopCost = decryptedPacket.substring(lastPipe + 1).toInt();
          
          String newPayload = baseStr + "|" + String(hopCost + 1);
          
          // CSMA/CA style random delay to avoid collision storms
          delay(random(50, 200)); 
          
          String reEncrypted = encryptAES_GCM(newPayload);
          LoRa.beginPacket(); 
          LoRa.print(reEncrypted); 
          LoRa.endPacket();
      }
  }
  digitalWrite(LED_BLUE, LOW); 
}

// ==========================================
// UI / OLED DISPLAY RENDERER
// ==========================================
void updateOLED() {
  display.clearDisplay(); 
  display.setTextColor(SSD1306_WHITE); 
  display.setTextSize(1); 
  display.setCursor(0,0);
  
  // Header
  display.print("ID:"); display.print(NODE_ID);
  display.print(" C:"); display.print(myCostToGW == 999 ? "X" : String(myCostToGW));
  display.drawLine(0, 9, 127, 9, SSD1306_WHITE); 
  
  // Signal Status
  display.setCursor(0, 13);
  display.print("Sig: " + String(lastRssi) + "dBm"); 

  // Telemetry 
  display.setCursor(0, 30);
  display.print("T:"); display.print(dht.readTemperature(), 1); display.print("C");
  display.print(" Bat:"); display.print(getBat()); display.println("%");
  display.print("GPS:"); display.print(getGPSStatus());
  display.print(" S:"); display.print(getSoil()); display.println("%");

  // Alert Banner
  display.setCursor(0, 55);
  if (localDiagnosis.startsWith("CRIT") || localDiagnosis.startsWith("WARN")) {
    display.setTextColor(SSD1306_BLACK, SSD1306_WHITE); 
  }
  display.print(localDiagnosis);
  display.setTextColor(SSD1306_WHITE); 
  
  display.display();
}