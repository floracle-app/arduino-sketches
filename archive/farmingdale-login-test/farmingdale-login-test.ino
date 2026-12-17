#include <Arduino.h>
#include "arduino_secrets.h"
#include "esp_wpa2.h" 
#include <WiFi.h>
#include <HTTPClient.h>

int interval = 5000;

int sensor_val;
const int DRY_VAL = 2590;
const int WET_VAL = 1630;

const int SAMPLES = 64;

#define SENSOR_IN A0

void setup() {
  Serial.begin(115200);
  delay(10);

  Serial.println();
  Serial.print("Connecting to network: ");
  Serial.println(ssid);

  // 1. Disconnect and change Wi-Fi mode to Station
  WiFi.disconnect(true);
  WiFi.mode(WIFI_STA);

  // 2. Configure ESP32 for WPA2 Enterprise
  esp_wifi_sta_wpa2_ent_set_identity((uint8_t *)username, strlen(username));
  esp_wifi_sta_wpa2_ent_set_username((uint8_t *)username, strlen(username));
  esp_wifi_sta_wpa2_ent_set_password((uint8_t *)password, strlen(password));
  
  // Enable the Enterprise configuration
  //esp_wpa2_config_t config = WPA2_CONFIG_INIT_DEFAULT();
  esp_wifi_sta_wpa2_ent_enable();

  // 3. Initiate connection
  WiFi.begin(ssid);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println("");
  Serial.println("Wi-Fi connected successfully!");
  Serial.print("IP address: ");
  Serial.println(WiFi.localIP());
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
    //Serial.println("ResponseCode");
    //Serial.println(httpResponseCode);
    http.end();
  }
}

void loop() {
  // Your project code here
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
