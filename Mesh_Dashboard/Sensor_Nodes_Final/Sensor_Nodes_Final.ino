/**
 * Mesh Sensor Node
 * Features 96-bit TRNG AES-128 GCM nonces, zero-allocation hex encoding/decoding,
 * fixed-size crypto buffers, NVS-backed GPS persistence, cached DHT22 reads,
 * hybrid unicast/flood routing with count-to-infinity cap, rollover-safe timers,
 * and a priority non-blocking TX queue.
 */

#include <SPI.h>
#include <LoRa.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <HardwareSerial.h>
#include <TinyGPSPlus.h>
#include <Preferences.h>
#include "DHT.h"
#include "mbedtls/gcm.h"
#include "esp_system.h"

// ==========================================
// SYSTEM & DEPLOYMENT CONFIGURATION
// ==========================================
#define NODE_ID "Node_1"       // CHANGE FOR EACH SENSOR NODE
#define IS_GATEWAY false
#define MESH_SYNC_WORD 0xF3
#define MAX_CRYPTO_LEN 220
#define MAX_HOP_COUNT 5
#define MAX_ROUTE_COST 5       // Prevents count-to-infinity routing loops

const unsigned char AES_KEY[16] = {'T','H','D','C','_','I','H','E','T','_','2','0','2','6','_','K'};
const char HEX_CHARS[] = "0123456789ABCDEF";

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
#define BATTERY_PIN 36 // Bypassed (5V regulated input)

#define LED_RED 32
#define LED_GREEN 33
#define LED_BLUE 25
#define BUTTON_PIN 26

// ==========================================
// OBJECTS & NVS STORAGE
// ==========================================
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
DHT dht(DHTPIN, DHTTYPE);
TinyGPSPlus gps;
HardwareSerial GPS_Serial(2);
Preferences prefs;

// ==========================================
// NON-BLOCKING PRIORITY TX QUEUE
// ==========================================
#define TX_QUEUE_SIZE 8
struct TxItem {
  bool active;
  String payload;
  String msgID;
  unsigned long sendAt;
};
TxItem txQueue[TX_QUEUE_SIZE];

// ==========================================
// NEIGHBOR TABLE & ROUTING STATE
// ==========================================
#define MAX_NEIGHBORS 10
#define NEIGHBOR_TIMEOUT_MS 35000

struct Neighbor {
  String id;
  int costToGW;
  unsigned long lastSeen;
};

Neighbor neighbors[MAX_NEIGHBORS];
int myCostToGW = 999;
String nextHopGW = "NONE";

// ==========================================
// GPS PERSISTENCE STATE
// ==========================================
double lastValidLat = 0.0;
double lastValidLng = 0.0;
bool hasValidFix = false;
unsigned long lastNvsGpsWrite = 0;
const unsigned long NVS_GPS_INTERVAL_MS = 900000UL; // 15 minutes
const double NVS_MOVE_THRESHOLD_M = 40.0;           // 40 meters

// ==========================================
// RUNTIME STATE
// ==========================================
unsigned long lastHelloTime = 0;
unsigned long lastSensorTime = 5000;
unsigned long lastDisplayUpdate = 0;
unsigned long lastButtonPress = 0;
unsigned long manualSosTimeout = 0;
bool manualSosActive = false;

uint32_t msgCounter = 0;
String recentMessages[20];
int msgIndex = 0;

float lastTemp = NAN;
String localDiagnosis = "SYSTEM NOMINAL";
int lastRssi = 0;

// ==========================================
// SECURITY: AES-128 GCM (ZERO-ALLOC HEX + TRNG)
// ==========================================
int hexCharToVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

void appendHexBytes(String& out, const unsigned char* buf, int len) {
  for (int i = 0; i < len; i++) {
    out += HEX_CHARS[(buf[i] >> 4) & 0x0F];
    out += HEX_CHARS[buf[i] & 0x0F];
  }
}

String encryptAES_GCM(const String& plainText) {
  int len = plainText.length();
  if (len <= 0 || len > MAX_CRYPTO_LEN) return "";

  unsigned char plainBuffer[MAX_CRYPTO_LEN + 1];
  unsigned char cipherBuffer[MAX_CRYPTO_LEN];
  plainText.getBytes(plainBuffer, len + 1);

  unsigned char iv[12];
  esp_fill_random(iv, 12);
  unsigned char tag[16];

  mbedtls_gcm_context ctx;
  mbedtls_gcm_init(&ctx);
  mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, AES_KEY, 128);
  mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, len, iv, 12, NULL, 0, plainBuffer, cipherBuffer, 16, tag);
  mbedtls_gcm_free(&ctx);

  String hexOutput;
  hexOutput.reserve((12 + 16 + len) * 2);
  appendHexBytes(hexOutput, iv, 12);
  appendHexBytes(hexOutput, tag, 16);
  appendHexBytes(hexOutput, cipherBuffer, len);
  return hexOutput;
}

String decryptAES_GCM(const String& hexInput) {
  int hexLen = hexInput.length();
  if (hexLen < 56 || (hexLen % 2 != 0)) return "AUTH_FAIL";

  int totalLen = hexLen / 2;
  int cipherLen = totalLen - 28;
  if (cipherLen <= 0 || cipherLen > MAX_CRYPTO_LEN) return "AUTH_FAIL";

  unsigned char iv[12], tag[16];
  unsigned char cipherBuffer[MAX_CRYPTO_LEN];
  unsigned char plainBuffer[MAX_CRYPTO_LEN];

  for (int i = 0; i < totalLen; i++) {
    int hi = hexCharToVal(hexInput.charAt(i * 2));
    int lo = hexCharToVal(hexInput.charAt(i * 2 + 1));
    if (hi < 0 || lo < 0) return "AUTH_FAIL";
    unsigned char b = (unsigned char)((hi << 4) | lo);

    if (i < 12) iv[i] = b;
    else if (i < 28) tag[i - 12] = b;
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
  for (int i = 0; i < cipherLen; i++) result += (char)plainBuffer[i];
  return result;
}

// ==========================================
// GPS TWO-TIER PERSISTENCE
// ==========================================
void updateGpsCache(unsigned long now) {
  if (!gps.location.isValid()) return;

  double curLat = gps.location.lat();
  double curLng = gps.location.lng();
  bool shouldSaveToNvs = false;

  if (!hasValidFix) {
    shouldSaveToNvs = true;
  } else {
    double dist = TinyGPSPlus::distanceBetween(lastValidLat, lastValidLng, curLat, curLng);
    if (dist >= NVS_MOVE_THRESHOLD_M || (now - lastNvsGpsWrite >= NVS_GPS_INTERVAL_MS)) {
      shouldSaveToNvs = true;
    }
  }

  lastValidLat = curLat;
  lastValidLng = curLng;
  hasValidFix = true;

  if (shouldSaveToNvs) {
    prefs.putDouble("lat", lastValidLat);
    prefs.putDouble("lng", lastValidLng);
    prefs.putBool("hasFix", true);
    lastNvsGpsWrite = now;
  }
}

String getGPSStatus() {
  if (gps.location.isValid()) return "OK";
  if (hasValidFix) return "CACHED";
  return "INV";
}

String getGPSCoords() {
  if (!hasValidFix) return "NO_FIX";
  String latDir = (lastValidLat >= 0) ? "N" : "S";
  String lngDir = (lastValidLng >= 0) ? "E" : "W";
  return String(fabs(lastValidLat), 6) + latDir + "," + String(fabs(lastValidLng), 6) + lngDir;
}

// ==========================================
// SELF-HEALING ROUTING HELPERS
// ==========================================
bool isNumericString(const String& s) {
  if (s.length() == 0) return false;
  for (unsigned int i = 0; i < s.length(); i++) {
    if (!isDigit(s.charAt(i))) return false;
  }
  return true;
}

void recalculateRoute(unsigned long now) {
  int bestCost = 999;
  String bestHop = "NONE";

  for (int i = 0; i < MAX_NEIGHBORS; i++) {
    if (neighbors[i].id == "") continue;
    if (now - neighbors[i].lastSeen > NEIGHBOR_TIMEOUT_MS) {
      neighbors[i].id = "";
      neighbors[i].costToGW = 999;
      continue;
    }
    if (neighbors[i].costToGW < MAX_ROUTE_COST && (neighbors[i].costToGW + 1) < bestCost) {
      bestCost = neighbors[i].costToGW + 1;
      bestHop = neighbors[i].id;
    }
  }

  myCostToGW = bestCost;
  nextHopGW = bestHop;
}

void updateNeighbor(const String& id, int cost, unsigned long now) {
  int emptySlot = -1;
  for (int i = 0; i < MAX_NEIGHBORS; i++) {
    if (neighbors[i].id == id) {
      neighbors[i].costToGW = cost;
      neighbors[i].lastSeen = now;
      recalculateRoute(now);
      return;
    }
    if (neighbors[i].id == "" && emptySlot == -1) emptySlot = i;
  }

  if (emptySlot != -1) {
    neighbors[emptySlot].id = id;
    neighbors[emptySlot].costToGW = cost;
    neighbors[emptySlot].lastSeen = now;
  }
  recalculateRoute(now);
}

String getRoutineTargetHop() {
  return (nextHopGW == "NONE") ? "ALL" : nextHopGW;
}

// ==========================================
// NON-BLOCKING PRIORITY TX QUEUE
// ==========================================
void enqueuePacket(const String& payload, const String& msgID, unsigned long delayMs) {
  int slot = -1;
  for (int i = 0; i < TX_QUEUE_SIZE; i++) {
    if (!txQueue[i].active) {
      slot = i;
      break;
    }
  }

  // If queue is full and this is a Type 3 Alert/SOS, evict any non-Type 3 slot
  if (slot == -1 && payload.startsWith("3|")) {
    for (int i = 0; i < TX_QUEUE_SIZE; i++) {
      if (!txQueue[i].payload.startsWith("3|")) {
        slot = i;
        break;
      }
    }
  }

  if (slot != -1) {
    txQueue[slot].active = true;
    txQueue[slot].payload = payload;
    txQueue[slot].msgID = msgID;
    txQueue[slot].sendAt = millis() + delayMs;
  }
}

void processTxQueue(unsigned long now) {
  for (int i = 0; i < TX_QUEUE_SIZE; i++) {
    if (txQueue[i].active && (long)(now - txQueue[i].sendAt) >= 0) {
      txQueue[i].active = false;
      transmitPacketNow(txQueue[i].payload, txQueue[i].msgID);
      return;
    }
  }
}

// ==========================================
// HELPER FUNCTIONS
// ==========================================
bool isNewMessage(const String& msgID) {
  for (int i = 0; i < 20; i++) {
    if (recentMessages[i] == msgID) return false;
  }
  recentMessages[msgIndex] = msgID;
  msgIndex = (msgIndex + 1) % 20;
  return true;
}

String getValue(const String& data, char separator, int index) {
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

String getSoil() { return String(constrain(map(analogRead(SOIL_PIN), 4095, 1500, 0, 100), 0, 100)); }
String getRain() { return String(constrain(map(analogRead(RAIN_PIN), 0, 3000, 0, 100), 0, 100)); }
String getBat()  { return "100"; }

// ==========================================
// SYSTEM SETUP
// ==========================================
void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);

  pinMode(LED_RED, OUTPUT);
  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_BLUE, OUTPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);

  prefs.begin("mesh_node", false);
  hasValidFix = prefs.getBool("hasFix", false);
  if (hasValidFix) {
    lastValidLat = prefs.getDouble("lat", 0.0);
    lastValidLng = prefs.getDouble("lng", 0.0);
  }

  for (int i = 0; i < TX_QUEUE_SIZE; i++) txQueue[i].active = false;
  for (int i = 0; i < MAX_NEIGHBORS; i++) {
    neighbors[i].id = "";
    neighbors[i].costToGW = 999;
    neighbors[i].lastSeen = 0;
  }

  if (display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0, 0);
    display.println(F("BOOTING MESH NODE..."));
    display.display();
  }

  SPI.begin(18, 19, 23, 5);
  LoRa.setPins(SS_PIN, RST_PIN, DIO0_PIN);
  if (!LoRa.begin(433E6)) {
    digitalWrite(LED_RED, HIGH);
    while (1) { yield(); }
  }

  LoRa.setSyncWord(MESH_SYNC_WORD);
  LoRa.setTxPower(20);
  dht.begin();
  lastTemp = dht.readTemperature();
  GPS_Serial.begin(9600, SERIAL_8N1, 16, 17);
}

// ==========================================
// MAIN EVENT LOOP (NON-BLOCKING)
// ==========================================
void loop() {
  unsigned long currentMillis = millis();

  while (GPS_Serial.available() > 0) {
    if (gps.encode(GPS_Serial.read())) {
      updateGpsCache(currentMillis);
    }
    yield();
  }

  if (LoRa.parsePacket()) {
    receiveAndRelayPacket(currentMillis);
  }

  processTxQueue(currentMillis);

  if (manualSosActive && (long)(currentMillis - manualSosTimeout) >= 0) {
    manualSosActive = false;
  }

  // Manual SOS Button -> Emergency Flood (targetHop = ALL)
  if (digitalRead(BUTTON_PIN) == LOW && (currentMillis - lastButtonPress > 3000)) {
    lastButtonPress = currentMillis;
    manualSosActive = true;
    manualSosTimeout = currentMillis + 20000;

    digitalWrite(LED_RED, HIGH);
    localDiagnosis = "CRIT: MANUAL SOS";

    String msgID = String(NODE_ID) + "_E" + String(msgCounter++);
    String payload = "3|" + msgID + "|" + String(NODE_ID) + "|ALL|MANUAL SOS: EVACUATE NOW|" + getSoil() + "|" + getRain() + "|0";
    enqueuePacket(payload, msgID, 0);
  }

  if (currentMillis - lastDisplayUpdate >= 2000) {
    lastDisplayUpdate = currentMillis;
    recalculateRoute(currentMillis);
    updateOLED();
  }

  // Mesh Discovery & Directed Heartbeat (10s)
  if (currentMillis - lastHelloTime >= 10000) {
    lastHelloTime = currentMillis;
    recalculateRoute(currentMillis);

    String rMsgID = String(NODE_ID) + "_R" + String(msgCounter++);
    String rPayload = "0|" + rMsgID + "|" + String(NODE_ID) + "|" + String(myCostToGW) + "|" + getBat() + "|" + getSoil() + "|" + getRain() + "|" + getGPSStatus();
    enqueuePacket(rPayload, rMsgID, 0);

    String msgID = String(NODE_ID) + "_H" + String(msgCounter++);
    String payload = "1|" + msgID + "|" + String(NODE_ID) + "|" + getRoutineTargetHop() + "|" + getBat() + "|" + getGPSCoords() + "|0";
    enqueuePacket(payload, msgID, 150);
  }

  // Directed Telemetry & Threat Analysis (20s)
  if (currentMillis - lastSensorTime >= 20000) {
    lastSensorTime = currentMillis;

    float t = dht.readTemperature();
    if (!isnan(t)) lastTemp = t;
    String tempStr = isnan(lastTemp) ? "--" : String(lastTemp, 1);

    String msgID = String(NODE_ID) + "_S" + String(msgCounter++);
    String payload = "2|" + msgID + "|" + String(NODE_ID) + "|" + getRoutineTargetHop() + "|" + tempStr + "|" + getSoil() + "|" + getRain() + "|" + getGPSCoords() + "|0";
    enqueuePacket(payload, msgID, 0);

    analyzeThreats();
  }
}

// ==========================================
// LOCAL THREAT ANALYSIS
// ==========================================
void analyzeThreats() {
  if (manualSosActive) return;

  int s = getSoil().toInt();
  int r = getRain().toInt();
  bool triggerAlert = false;
  String alertMsg = "";

  if (s >= 80 && r >= 80) {
    alertMsg = "EVACUATE: CRITICAL FLOOD";
    localDiagnosis = "CRIT: EVACUATE";
    triggerAlert = true;
  } else if (s >= 50 && r >= 50) {
    alertMsg = "WARNING: FLOOD RISK";
    localDiagnosis = "WARN: FLOOD RISK";
    triggerAlert = true;
  } else if ((s > 60 && r < 50) || (r > 60 && s < 50)) {
    alertMsg = "WARNING: HIGH MOISTURE";
    localDiagnosis = "WARN: METRIC HIGH";
    triggerAlert = true;
  } else {
    if (!localDiagnosis.startsWith("SEC:")) localDiagnosis = "SYSTEM NOMINAL";
    digitalWrite(LED_RED, LOW);
  }

  if (triggerAlert) {
    digitalWrite(LED_RED, HIGH);
    String warnID = String(NODE_ID) + "_W" + String(msgCounter++);
    String warnPayload = "3|" + warnID + "|" + String(NODE_ID) + "|ALL|" + alertMsg + "|" + String(s) + "|" + String(r) + "|0";
    enqueuePacket(warnPayload, warnID, 150);
  }
}

// ==========================================
// TX / RX & HYBRID MESH RELAY LOGIC
// ==========================================
void transmitPacketNow(const String& payload, const String& msgID) {
  isNewMessage(msgID);
  digitalWrite(LED_GREEN, HIGH);

  String encryptedPacket = encryptAES_GCM(payload);
  if (encryptedPacket.length() > 0) {
    LoRa.beginPacket();
    LoRa.print(encryptedPacket);
    LoRa.endPacket();
  }

  digitalWrite(LED_GREEN, LOW);
}

void receiveAndRelayPacket(unsigned long currentMillis) {
  digitalWrite(LED_BLUE, HIGH);

  String incomingHex;
  incomingHex.reserve(256);
  while (LoRa.available()) {
    if (incomingHex.length() < (MAX_CRYPTO_LEN + 28) * 2) {
      incomingHex += (char)LoRa.read();
    } else {
      LoRa.read();
    }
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

  if (originNode != NODE_ID && isNewMessage(msgID)) {
    if (type == "0") {
      String costStr = getValue(decryptedPacket, '|', 3);
      if (isNumericString(costStr)) {
        updateNeighbor(originNode, costStr.toInt(), currentMillis);
      }
    } else {
      String targetHop = getValue(decryptedPacket, '|', 3);

      // Relay only if addressed to us (unicast) or emergency flood (ALL)
      if (targetHop == NODE_ID || targetHop == "ALL") {
        int thirdPipe = -1, pipeCount = 0;
        for (int i = 0; i < decryptedPacket.length(); i++) {
          if (decryptedPacket.charAt(i) == '|') {
            pipeCount++;
            if (pipeCount == 3) { thirdPipe = i; break; }
          }
        }
        int fourthPipe = decryptedPacket.indexOf('|', thirdPipe + 1);
        int lastPipe = decryptedPacket.lastIndexOf('|');

        if (thirdPipe != -1 && fourthPipe != -1 && lastPipe > fourthPipe) {
          int hopCost = decryptedPacket.substring(lastPipe + 1).toInt();
          if (hopCost < MAX_HOP_COUNT) {
            String prefix = decryptedPacket.substring(0, thirdPipe + 1);
            String newTarget = (type == "3") ? "ALL" : getRoutineTargetHop();
            String middle = decryptedPacket.substring(fourthPipe, lastPipe);

            String newPayload = prefix + newTarget + middle + "|" + String(hopCost + 1);
            unsigned long jitterMs = 50 + (esp_random() % 150);
            enqueuePacket(newPayload, msgID, jitterMs);
          }
        }
      }
    }
  }
  digitalWrite(LED_BLUE, LOW);
}

// ==========================================
// OLED DISPLAY RENDERER
// ==========================================
void updateOLED() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0);

  display.print("ID:"); display.print(NODE_ID);
  display.print(" C:"); display.print(myCostToGW == 999 ? "X" : String(myCostToGW));
  display.drawLine(0, 9, 127, 9, SSD1306_WHITE);

  display.setCursor(0, 13);
  display.print("Sig:"); display.print(lastRssi); display.print("dBm");

  display.setCursor(0, 30);
  display.print("T:"); display.print(isnan(lastTemp) ? "--" : String(lastTemp, 1)); display.print("C");
  display.print(" Bat:"); display.print(getBat()); display.println("%");
  display.print("GPS:"); display.print(getGPSStatus());
  display.print(" S:"); display.print(getSoil()); display.println("%");

  display.setCursor(0, 55);
  if (localDiagnosis.startsWith("CRIT") || localDiagnosis.startsWith("WARN")) {
    display.setTextColor(SSD1306_BLACK, SSD1306_WHITE);
  }
  display.print(localDiagnosis);
  display.setTextColor(SSD1306_WHITE);
  display.display();
}