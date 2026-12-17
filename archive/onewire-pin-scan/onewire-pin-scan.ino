// Scans every Arduino Nano ESP32 header pin for OneWire devices (e.g. DS18B20) and
// reports the idle level of each pin.
//
// Build with Tools > Pin Numbering > "By GPIO number (legacy)" so the raw GPIO numbers
// below are used as-is.
//
// Reading the output:
//   idle HIGH + device found   the sensor is on this pin.
//   idle HIGH, no device       pull-up present but nothing answers (bad sensor or wrong wire).
//   idle LOW on the data pin   the line is shorted to GND or the pull-up is missing.
//
// Each OneWire reset pulls a pin low for about 0.5 ms. That is harmless for normal
// sensor outputs.

#include <OneWire.h>

struct HeaderPin {
  const char* label;
  uint8_t gpio;
};

const HeaderPin PINS[] = {
  {"D0", 44}, {"D1", 43}, {"D2", 5},   {"D3", 6},   {"D4", 7},   {"D5", 8},
  {"D6", 9},  {"D7", 10}, {"D8", 17},  {"D9", 18},  {"D10", 21}, {"D11", 38},
  {"D12", 47}, {"D13", 48},
  {"A0", 1},  {"A1", 2},  {"A2", 3},   {"A3", 4},   {"A4", 11},  {"A5", 12},
  {"A6", 13}, {"A7", 14},
};

void scanPin(const HeaderPin& p) {
  pinMode(p.gpio, INPUT);
  delay(2);
  int idle = digitalRead(p.gpio);

  OneWire bus(p.gpio);
  uint8_t addr[8];
  int found = 0;
  bus.reset_search();
  while (bus.search(addr)) {
    found++;
    Serial.printf("  %-4s (GPIO %2u) device:", p.label, p.gpio);
    for (int i = 0; i < 8; i++) Serial.printf(" %02X", addr[i]);
    bool crcOk = OneWire::crc8(addr, 7) == addr[7];
    Serial.printf("%s%s\n", crcOk ? "" : " (bad CRC)", addr[0] == 0x28 ? " DS18B20" : "");
  }
  if (found == 0) {
    Serial.printf("  %-4s (GPIO %2u) idle %s, no device\n", p.label, p.gpio, idle ? "HIGH" : "LOW");
  }
  pinMode(p.gpio, INPUT);
}

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 5000) {}
}

void loop() {
  Serial.println("\nScanning header pins for OneWire devices...");
  for (const HeaderPin& p : PINS) scanPin(p);
  delay(5000);
}
