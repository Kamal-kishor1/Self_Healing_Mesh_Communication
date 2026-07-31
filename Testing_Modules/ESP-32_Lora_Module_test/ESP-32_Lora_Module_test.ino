#include <SPI.h>
#include <LoRa.h>

#define SS    5
#define RST   14
#define DIO0  2

void setup() {
  Serial.begin(115200);
  delay(2000);
  Serial.println("Testing LoRa Ra-02...");

  SPI.begin(18, 19, 23, 5);
  LoRa.setPins(SS, RST, DIO0);

  if (!LoRa.begin(433E6)) {
    Serial.println("LoRa FAILED - check wiring!");
  } else {
    Serial.println("LoRa SUCCESS - Node 1 ready!");
  }
}

void loop() {}