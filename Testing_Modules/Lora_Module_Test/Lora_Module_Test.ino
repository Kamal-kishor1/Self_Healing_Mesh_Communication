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
// HARDWARE PINS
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
// MESH CONFIGURATION
// ==========================================
#define NODE_ID "Node_2"  // 🚨 DUSRE BOARD PAR ISKO "Node_2" KAR DENA!
#define MESH_SYNC_WORD 0xF3 

unsigned long lastHelloTime = 0;
unsigned long lastSensorTime = 0;
int msgCounter = 0;

String recentMessages[10];
int msgIndex = 0;

const int SOIL_DANGER = 85; 
const int RAIN_DANGER = 70; 

String partnerID = "";
String partnerAlert = "NONE";

unsigned char aes_key[16] = {'T','H','D','C','_','I','H','E','T','_','2','0','2','6','_','K'};

bool isNewMessage(String msgID) {
  for(int i=0; i<10; i++) {
    if(recentMessages[i] == msgID) return false; 
  }
  recentMessages[msgIndex] = msgID;
  msgIndex = (msgIndex + 1) % 10;
  return true;
}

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

  digitalWrite(LED_BLUE, LOW); 
  display.clearDisplay(); display.setTextColor(SSD1306_WHITE); display.setTextSize(1);
  display.setCursor(0,0); display.print("ID: "); display.println(NODE_ID); display.println("SYSTEM READY"); display.display();
  
  Serial.println("GATEWAY_READY"); 
}

void loop() {
  unsigned long currentMillis = millis();
  while (GPS_Serial.available() > 0) gps.encode(GPS_Serial.read());

  if (LoRa.parsePacket()) receiveAndRelayPacket();

  if (digitalRead(BUTTON_PIN) == LOW) {
    digitalWrite(LED_RED, HIGH);
    String msgID = String(NODE_ID) + "_" + String(msgCounter++);
    // FIX: Hop cost "0" added at the absolute END of the string
    String payload = "3|" + msgID + "|" + String(NODE_ID) + "|MANUAL SOS: EVACUATE NOW|" + getSoilPercent() + "|" + getRainPercent() + "|0";
    transmitPacket(payload, msgID);
    delay(1000); 
  }

  if (currentMillis - lastHelloTime >= 10000) {
    lastHelloTime = currentMillis;
    String msgID = String(NODE_ID) + "_" + String(msgCounter++);
    String payload = "1|" + msgID + "|" + String(NODE_ID) + "|" + getBatteryPercent() + "|" + getGPS() + "|0";
    transmitPacket(payload, msgID);
    checkEnvironmentalThreats(); 
  }

  if (currentMillis - lastSensorTime >= 20000) {
    lastSensorTime = currentMillis;
    String msgID = String(NODE_ID) + "_" + String(msgCounter++);
    String payload = "2|" + msgID + "|" + String(NODE_ID) + "|" + String(dht.readTemperature(),1) + "|" + getSoilPercent() + "|" + getRainPercent() + "|" + getGPS() + "|0";
    transmitPacket(payload, msgID);
  }
}

void transmitPacket(String payload, String msgID) {
  isNewMessage(msgID); 
  digitalWrite(LED_GREEN, HIGH); 
  String encryptedPacket = encryptAES(payload);
  LoRa.beginPacket(); LoRa.print(encryptedPacket); LoRa.endPacket();
  Serial.println("DATA|" + encryptedPacket + "|RSSI:-1");
  renderDashboard(payload, false);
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

  if (originNode != NODE_ID && isNewMessage(msgID)) {
    Serial.println("DATA|" + incomingHex + "|RSSI:" + String(rssi));

    if (type == "3") {
      partnerID = originNode; partnerAlert = getValue(decryptedPacket, '|', 3); digitalWrite(LED_RED, HIGH); 
    } else if (originNode == partnerID) { partnerAlert = "NONE"; digitalWrite(LED_RED, LOW); }

    renderDashboard(decryptedPacket, true);

    // FIX: Dynamic Dijkstra Hop Incrementor (Doesn't break indexing)
    int lastPipe = decryptedPacket.lastIndexOf('|');
    if (lastPipe != -1) {
        String baseStr = decryptedPacket.substring(0, lastPipe);
        int hopCost = decryptedPacket.substring(lastPipe + 1).toInt();
        String newPayload = baseStr + "|" + String(hopCost + 1);
        
        delay(random(50, 150)); 
        String reEncrypted = encryptAES(newPayload);
        LoRa.beginPacket(); LoRa.print(reEncrypted); LoRa.endPacket();
    }
  }
  digitalWrite(LED_BLUE, LOW); 
}

void checkEnvironmentalThreats() {
  int soil = getSoilPercent().toInt(), rain = getRainPercent().toInt();
  if (soil > SOIL_DANGER && rain > RAIN_DANGER) {
    String msgID = String(NODE_ID) + "_" + String(msgCounter++);
    String payload = "3|" + msgID + "|" + String(NODE_ID) + "|CRITICAL: FLOOD DETECTED|" + String(soil) + "|" + String(rain) + "|0";
    transmitPacket(payload, msgID);
    digitalWrite(LED_RED, HIGH); 
  } else if (partnerAlert == "NONE") { digitalWrite(LED_RED, LOW); }
}

String getSoilPercent() { return String(constrain(map(analogRead(SOIL_PIN), 4095, 1500, 0, 100), 0, 100)); }
String getRainPercent() { return String(constrain(map(analogRead(RAIN_PIN), 0, 3000, 0, 100), 0, 100)); }
String getBatteryPercent() { return String(constrain(map((int)((analogRead(BATTERY_PIN)/4095.0)*660), 320, 420, 0, 100), 0, 100)); }
String getGPS() { return gps.location.isValid() ? (String(gps.location.lat(), 6) + "N," + String(gps.location.lng(), 6) + "E") : "30.316542N,78.032215E"; }

String getValue(String data, char separator, int index) {
  int found = 0, strIndex[] = { 0, -1 }, maxIndex = data.length() - 1;
  for (int i = 0; i <= maxIndex && found <= index; i++) {
    if (data.charAt(i) == separator || i == maxIndex) { found++; strIndex[0] = strIndex[1] + 1; strIndex[1] = (i == maxIndex) ? i + 1 : i; }
  }
  return found > index ? data.substring(strIndex[0], strIndex[1]) : "";
}

void renderDashboard(String data, bool isRX) {
  String type = getValue(data, '|', 0);
  String originNode = getValue(data, '|', 2);
  
  display.clearDisplay(); display.setTextColor(SSD1306_WHITE); display.setTextSize(1); display.setCursor(0,0);
  display.println(isRX ? "RX: " + originNode : "TX: " + originNode);
  display.drawLine(0, 8, 127, 8, SSD1306_WHITE); display.setCursor(0, 11);

  if (partnerAlert != "NONE") { display.setTextColor(SSD1306_BLACK, SSD1306_WHITE); display.println("! ALERT !"); display.setTextColor(SSD1306_WHITE); }

  if (type == "1") { display.println("BAT: " + getValue(data, '|', 3) + "%"); } 
  else if (type == "2") { display.println("T:" + getValue(data, '|', 3) + "C S:" + getValue(data, '|', 4) + "%"); } 
  else if (type == "3") { display.println("EMERGENCY SOS"); }
  
  display.display();
}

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