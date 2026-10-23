#include "Adafruit_seesaw.h"
#include <Arduino.h>
#include <Arduino_JSON.h>
#include "arduino_secrets.h"
#include "esp_wpa2.h" 
#include <WiFi.h>
#include <HTTPClient.h>
// #include esp_eap_client.h



struct VesselSensorData{
  String sensor_id;
  float soil_temperature;
  uint16_t ss_capread;
  int moisture_percent;
};

struct ZoneSensorData{
  String sensor_id;
  float ambient_temperature;
  float ambient_humidity;
  float lux;
};

const int SENSOR_PIN = 4;
const int DRY_VAL = 350;
const int WET_VAL = 990;
int interval = 1000;

Adafruit_seesaw ss;
String node_mac_address;

String serializeSensorData(const VesselSensorData& data) {
  JSONVar doc;

  doc["sensorId"] = data.sensor_id;
  doc["soilTemperature"] = data.soil_temperature; // Fixed spelling if needed
  doc["rawMoisture"] = data.ss_capread;
  doc["moisturePercent"] = data.moisture_percent;

  return JSON.stringify(doc);
}

void sendVesselPostRequest(const VesselSensorData& data) {
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(5000);
  if (http.begin(client, vessel_url)) {
    http.addHeader("Content-Type", "application/json");
    String payload = serializeSensorData(data);
    int httpResponseCode = http.POST(payload);
    Serial.println("ResponseCode");
    Serial.println(httpResponseCode);
    if (httpResponseCode < 0){
      Serial.println(HTTPClient::errorToString(httpResponseCode));
    }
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

  //WiFi.begin(ssid, password);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println("");
  Serial.println("Wi-Fi connected successfully!");
  node_mac_address = WiFi.macAddress();

  
}



void loop() {
  VesselSensorData current_data;
  current_data.sensor_id = node_mac_address;
  current_data.ss_capread = ss.touchRead(0);
  current_data.soil_temperature = ss.getTemp();
  current_data.moisture_percent = map(current_data.ss_capread, DRY_VAL, WET_VAL, 0, 100);
  current_data.moisture_percent = constrain(current_data.moisture_percent, 0, 100);



  Serial.print("Temperature: ");
  Serial.print(current_data.soil_temperature);
  Serial.print(" °C  |  Moisture: ");
  Serial.println(current_data.ss_capread);
  sendPostRequest(current_data);

  delay(interval);

}
