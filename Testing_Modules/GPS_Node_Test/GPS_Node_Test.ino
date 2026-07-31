#include <HardwareSerial.h>
#include <TinyGPSPlus.h>

TinyGPSPlus gps;
HardwareSerial GPS_Serial(2);

void setup() {
  Serial.begin(115200);
  GPS_Serial.begin(9600, SERIAL_8N1, 16, 17);
  Serial.println("GPS Test starting...");
  Serial.println("Take device outside or near window");
  Serial.println("Waiting for satellite fix...");
}

void loop() {
  while (GPS_Serial.available() > 0) {
    gps.encode(GPS_Serial.read());
  }

  if (gps.location.isUpdated()) {
    Serial.println("─────────────────────");
    Serial.print("Latitude : ");
    Serial.println(gps.location.lat(), 6);
    Serial.print("Longitude: ");
    Serial.println(gps.location.lng(), 6);
    Serial.print("Satellites: ");
    Serial.println(gps.satellites.value());
    Serial.print("Altitude : ");
    Serial.println(gps.altitude.meters());
    Serial.println("─────────────────────");
  } else {
    Serial.print(".");
    delay(500);
  }
}