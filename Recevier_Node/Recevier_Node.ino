#include <SPI.h>
#include <LoRa.h>

// Explicitly define the ESP32 VSPI Pins
#define SCK_PIN   18
#define MISO_PIN  19
#define MOSI_PIN  23

// Define the LoRa Control Pins
#define SS_PIN    5
#define RST_PIN   14
#define DIO0_PIN  4

void setup() {
  Serial.begin(115200);
  while (!Serial);

  Serial.println("Initializing Receiver Node...");

  // Manually start the SPI bus on our exact physical pins
  SPI.begin(SCK_PIN, MISO_PIN, MOSI_PIN, SS_PIN);
  
  // Tell the LoRa library to use this specific SPI bus
  LoRa.setSPI(SPI);
  LoRa.setPins(SS_PIN, RST_PIN, DIO0_PIN);
  LoRa.setSPIFrequency(1E6); // Throttled for stable jumper wire connection

  // Initialize at 433 MHz
  if (!LoRa.begin(433E6)) {
    Serial.println("Starting LoRa failed! SPI Register 0x42 not found.");
    while (1) {
      delay(10); // Prevent FreeRTOS crash loop
    }
  }
  
  // Network parameters (Must match sender exactly)
  LoRa.setSpreadingFactor(7);
  LoRa.setSyncWord(0xF3);
  
  Serial.println("SUCCESS! Receiver Module is Ready. Listening for packets...");
}

void loop() {
  // Check if a packet has arrived
  int packetSize = LoRa.parsePacket();
  
  if (packetSize) {
    // We received a packet
    Serial.print("Received: '");

    // Read the packet contents
    while (LoRa.available()) {
      String loRaData = LoRa.readString();
      Serial.print(loRaData); 
    }

    // Print the RSSI (Received Signal Strength Indicator)
    Serial.print("' | Signal Strength (RSSI): ");
    Serial.print(LoRa.packetRssi());
    Serial.println(" dBm");
  }
}