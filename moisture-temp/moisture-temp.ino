#include "Adafruit_seesaw.h"
#include <OneWire.h>
#include <DallasTemperature.h>
#include <Arduino.h>
#include "arduino_secrets.h"
#include "esp_wpa2.h" 
#include <WiFi.h>
#include <HTTPClient.h>




struct SensorData{
  int sensor_id;
  uint16_t ss_capread;
  float tempC;
  int moisture_percent
};

const int SENSOR_PIN = 4;
const int DRY_VAL = 350;
const int WET_VAL = 990;
int interval = 500;

Adafruit_seesaw ss;
OneWire oneWire(SENSOR_PIN);
DallasTemperature sensors(&oneWire);
String node_mac_address;

String serializeSensorData(const SensorData& data) {
  StaticJsonDocument<256> doc;

  doc["deviceId"] = data.sensor_id;
  doc["soilTemperature"] = data.soilTemperature;
  doc["rawMoisture"] = data.ss_capread;
  doc["moisturePercent"] = data.moisture_percent;

  String jsonOutput;
  serializeJson(doc, jsonOutput);
  return jsonOutput;
}

void sendPostRequest(const SensorData& data) {

  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;
    http.begin(url); 
    http.addHeader("Content-Type", "application/json");
    String payload = serializeSensorData(data);
    int httpResponseCode = http.POST(payload);
    //Serial.println("ResponseCode");
    //Serial.println(httpResponseCode);
    http.end();
  }
}

void setup() {
  Serial.begin(115200);


  if (!ss.begin(0x36)) {
    Serial.println("ERROR! seesaw not found");
    while(1) delay(1);
  } else {
    Serial.print("seesaw started! version: ");
    Serial.println(ss.getVersion(), HEX);
  }
  sensors.begin();


  // 1. Disconnect and change Wi-Fi mode to Station
  WiFi.disconnect(true);
  WiFi.mode(WIFI_STA);
  node_mac_address = WiFi.macAddress();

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

  
}



void loop() {
  SensorData current_data;
  current_data.sensor_id = node_mac_address;
  current_data.ss_capread = ss.touchRead(0);
  current_data.tempC = sensors.getTempCByIndex(0);
  current_data.moisture_percent = map(sensor_val, DRY_VAL, WET_VAL, 0, 100);
  current_data.moisture_percent = constrain(current_data.moisture_percent, 0, 100);


  if(tempC != DEVICE_DISCONNECTED_C) {
    Serial.print("Temperature: ");
    Serial.print(tempC);
    Serial.print(" °C  |  Moisture: ");
    Serial.println(ss_capread);
    sendPostRequest(current_data);
  } else {
    Serial.println("Error: Could not read temperature data");
  }
  delay(interval);

}
