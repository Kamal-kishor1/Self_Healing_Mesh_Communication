#include <SPI.h>
#include <LoRa.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// LoRa pins
#define SS    5
#define RST   14
#define DIO0  2

// OLED
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
Adafruit_SSD1306 display(SCREEN_WIDTH, 
                          SCREEN_HEIGHT, 
                          &Wire, -1);

int packetCount = 0;
String lastMessage = "";
int lastRSSI = 0;

void updateDisplay() {
  display.clearDisplay();
  
  // Header
  display.setTextSize(1);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.println("=== NODE 1 ===");
  display.drawLine(0, 9, 127, 9, WHITE);
  
  // Status
  display.setCursor(0, 12);
  display.print("Status: ");
  display.println("ONLINE");
  
  // Packet count
  display.print("Packets RX: ");
  display.println(packetCount);
  
  // RSSI
  display.print("RSSI: ");
  display.print(lastRSSI);
  display.println(" dBm");
  
  // Last message
  display.drawLine(0, 40, 127, 40, WHITE);
  display.setCursor(0, 43);
  display.println("Last msg:");
  display.println(lastMessage.substring(0, 20));
  
  display.display();
}

void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);

  // OLED init
  display.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.println("Node 1 starting...");
  display.display();
  delay(1000);

  // LoRa init
  SPI.begin(18, 19, 23, 5);
  LoRa.setPins(SS, RST, DIO0);

  if (!LoRa.begin(433E6)) {
    display.println("LoRa FAILED!");
    display.display();
    while (1);
  }

  LoRa.setSpreadingFactor(7);

  display.println("LoRa OK!");
  display.println("Waiting for msgs");
  display.display();
  
  Serial.println("Node 1 ready!");
}

void loop() {
  int packetSize = LoRa.parsePacket();

  if (packetSize) {
    lastMessage = "";

    while (LoRa.available()) {
      lastMessage += (char)LoRa.read();
    }

    lastRSSI = LoRa.packetRssi();
    packetCount++;

    Serial.println("Received: " + lastMessage);
    Serial.print("RSSI: ");
    Serial.println(lastRSSI);

    updateDisplay();
  }
}