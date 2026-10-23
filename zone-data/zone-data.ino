#include <Arduino.h>
#include <Arduino_JSON.h>
#include "arduino_secrets.h"
#include "esp_wpa2.h" 
#include <WiFi.h>
#include <HTTPClient.h>
#include <Adafruit_AHTX0.h>
#include "Adafruit_VEML7700.h"

Adafruit_VEML7700 veml = Adafruit_VEML7700();

Adafruit_AHTX0 aht;
// #include esp_eap_client.h


struct SensorData{
  String sensor_id;
  float ambient_temperature;
  float ambient_humidity;
  float lux;
};


int interval = 1000;


String node_mac_address;

String serializeSensorData(const SensorData& data) {
  JSONVar doc;

  doc["sensorId"] = data.sensor_id;
  doc["ambientTemperature"] = data.ambient_temperature; // Fixed spelling if needed
  doc["ambientHumidity"] = data.ambient_humidity;
  doc["lux"] = data.lux;

  return JSON.stringify(doc);
}

void sendPostRequest(const SensorData& data) {
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(5000);
  if (http.begin(client, url)) {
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


  if (!aht.begin()) {
    Serial.println("Could not find AHT? Check wiring");
    while (1)
      delay(10);
  }
  Serial.println("AHT10 or AHT20 found");


  if (!veml.begin()) {
    Serial.println("Sensor not found");
    while (1);
  }
  Serial.println("Sensor found");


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

  Serial.print(F("Gain: "));
  switch (veml.getGain()) {
    case VEML7700_GAIN_1: Serial.println("1"); break;
    case VEML7700_GAIN_2: Serial.println("2"); break;
    case VEML7700_GAIN_1_4: Serial.println("1/4"); break;
    case VEML7700_GAIN_1_8: Serial.println("1/8"); break;
  }

  Serial.print(F("Integration Time (ms): "));
  switch (veml.getIntegrationTime()) {
    case VEML7700_IT_25MS: Serial.println("25"); break;
    case VEML7700_IT_50MS: Serial.println("50"); break;
    case VEML7700_IT_100MS: Serial.println("100"); break;
    case VEML7700_IT_200MS: Serial.println("200"); break;
    case VEML7700_IT_400MS: Serial.println("400"); break;
    case VEML7700_IT_800MS: Serial.println("800"); break;
  }

  veml.setLowThreshold(10000);
  veml.setHighThreshold(20000);
  veml.interruptEnable(true);

  
}



void loop() {
  SensorData current_data;

  sensors_event_t humidity, temp;
  aht.getEvent(&humidity,
               &temp); // populate temp and humidity objects with fresh data


  current_data.sensor_id = node_mac_address;
  current_data.ambient_temperature = temp.temperature;
  current_data.ambient_humidity = humidity.relative_humidity;
  current_data.lux = veml.readLux();

  Serial.print("Temperature (C): ");
  Serial.println(current_data.ambient_temperature);
  Serial.print("Humidity: ");
  Serial.println(current_data.ambient_humidity);
  Serial.print("Lightn(lux): ");
  Serial.println(current_data.lux);


  sendPostRequest(current_data);

  delay(interval);

}
