#include <WiFi.h>
#include <HTTPClient.h>
#include "arduino_secrets.h"


int interval = 5000;

int sensor_val;
const int DRY_VAL = 2650;
const int WET_VAL = 925;

const int SAMPLES = 64;

#define SENSOR_IN A0

void setup() {
  // Open Serial Monitor
  Serial.begin(115200);

  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print("...Connnecting");
  }
  Serial.println(WiFi.status());



}

int readSmooth( int pin){
  long sum = 0;
  for(int i = 0; i < SAMPLES; i++){
    sum += analogRead(pin);
    delayMicroseconds(150);
  }
  return sum / SAMPLES;
}

void sendPostRequest(String payload) {

  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;
    http.begin(url); 
    http.addHeader("Content-Type", "application/json");
    int httpResponseCode = http.POST(payload);
    Serial.println("ResponseCode");
    Serial.println(httpResponseCode);
    http.end();
  }
}

void loop() {
  // read sensor
  sensor_val = readSmooth(SENSOR_IN);
  // print to serial monitor
  Serial.println(sensor_val);
  int moisturePercent = map(sensor_val, DRY_VAL, WET_VAL, 0, 100);
  moisturePercent = constrain(moisturePercent, 0, 100);
  char buffer[128];
  snprintf(buffer, sizeof(buffer), "{\"zoneId\":1,\"sensorId\":1,\"rawValue\":%d, \"convertedValue\":%d}",sensor_val, moisturePercent);
  sendPostRequest(buffer);

  
  delay(interval);

}
