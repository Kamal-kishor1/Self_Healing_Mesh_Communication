#include <SPI.h>
#include <LoRa.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <HardwareSerial.h>
#include <TinyGPSPlus.h>

// LoRa pins
#define SS    5
#define RST   14
#define DIO0  4

// OLED
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
Adafruit_SSD1306 display(SCREEN_WIDTH,
                          SCREEN_HEIGHT,
                          &Wire, -1);

// GPS
TinyGPSPlus gps;
HardwareSerial GPS_Serial(2);

// Node identity
#define NODE_ID 1
int packetCount = 0;
int receivedCount = 0;

void updateDisplay(float lat, float lng,
                   int sats, int txRSSI,
                   String lastRx) {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(WHITE);

  // Header
  display.setCursor(0, 0);
  display.println("==== NODE 1 ====");
  display.drawLine(0, 9, 127, 9, WHITE);

  // GPS info
  display.setCursor(0, 12);
  if (sats > 0) {
    display.print("LAT:");
    display.println(lat, 3);
    display.print("LNG:");
    display.println(lng, 3);
    display.print("SAT:");
    display.println(sats);
  } else {
    display.println("GPS:Searching..");
  }

  // LoRa stats
  display.drawLine(0, 45, 127, 45, WHITE);
  display.setCursor(0, 48);
  display.print("TX:");
  display.print(packetCount);
  display.print(" RX:");
  display.println(receivedCount);

  display.display();
}

void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);
  GPS_Serial.begin(9600, SERIAL_8N1, 16, 17);

  // OLED
  display.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  display.clearDisplay();
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.setTextSize(1);
  display.println("Node 1 Starting...");
  display.display();
  delay(1000);

  // LoRa
  SPI.begin(18, 19, 23, 5);
  LoRa.setPins(SS, RST, DIO0);

  if (!LoRa.begin(433E6)) {
    display.println("LoRa FAILED!");
    display.display();
    while (1);
  }

  LoRa.setTxPower(20);
  LoRa.setSpreadingFactor(7);
  LoRa.setSignalBandwidth(125E3);

  display.println("LoRa OK!");
  display.println("All systems ready!");
  display.display();
  delay(1000);

  Serial.println("Node 1 fully ready!");
}

void loop() {
  Serial.println("Node 1 loop running");
  delay(1000);
  // Read GPS
  while (GPS_Serial.available()) {
    gps.encode(GPS_Serial.read());
  }

  float lat = gps.location.isValid() ?
              gps.location.lat() : 0.0;
  float lng = gps.location.isValid() ?
              gps.location.lng() : 0.0;
  int sats  = gps.satellites.isValid() ?
              gps.satellites.value() : 0;

  // Check for incoming LoRa messages
  String lastRx = "";
  int packetSize = LoRa.parsePacket();
  if (packetSize) {
    while (LoRa.available()) {
      lastRx += (char)LoRa.read();
    }
    int rxRSSI = LoRa.packetRssi();
    receivedCount++;
    Serial.println("Received: " + lastRx);
    Serial.print("RSSI: ");
    Serial.println(rxRSSI);
  }

  // Send LoRa packet every 5 seconds
  static unsigned long lastSend = 0;
  if (millis() - lastSend > 5000) {
    String message = "N" + String(NODE_ID) +
                     ",LAT:" + String(lat, 4) +
                     ",LNG:" + String(lng, 4) +
                     ",SAT:" + String(sats) +
                     ",PKT:" + String(packetCount);

    LoRa.beginPacket();
    LoRa.print(message);
    LoRa.endPacket();

    Serial.println("Sent: " + message);
    packetCount++;
    lastSend = millis();
  }

  // Update display every second
  static unsigned long lastDisplay = 0;
  if (millis() - lastDisplay > 1000) {
    updateDisplay(lat, lng, sats, 0, lastRx);
    lastDisplay = millis();
  }
}