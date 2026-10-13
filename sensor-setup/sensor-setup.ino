#include <Arduino.h>
#include "arduino_secrets.h"
#include "esp_wpa2.h" 
#include <WiFi.h>
#include <HTTPClient.h>


String node_mac_address;

void sendPostRequest(String payload) {
  if (WiFi.status() == WL_CONNECTED) {
    WiFiClient client;
    HTTPClient http;
    
    http.setTimeout(5000); // 5 sec timeout
    if (http.begin(client, url)) { // Pass client explicitly
      http.addHeader("Content-Type", "application/json");
      int httpResponseCode = http.POST(payload);
      Serial.print("Response Code: ");
      Serial.println(httpResponseCode);
      http.end();
    } else {
      Serial.println("HTTP Begin failed");
    }
  } else {
    Serial.println("No WiFi connection");
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  // 1. Disconnect and change Wi-Fi mode to Station
  WiFi.disconnect(true);
  WiFi.mode(WIFI_STA);

  // 2. Configure ESP32 for WPA2 Enterprise
  esp_wifi_sta_wpa2_ent_set_identity((uint8_t *)username, strlen(username));
  esp_wifi_sta_wpa2_ent_set_username((uint8_t *)username, strlen(username));
  esp_wifi_sta_wpa2_ent_set_password((uint8_t *)password, strlen(password));
  
  esp_wifi_sta_wpa2_ent_enable();

  // 3. Initiate connection
  WiFi.begin(ssid);

  Serial.print("Connecting to Wi-Fi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  node_mac_address = WiFi.macAddress();

  Serial.println("\nWi-Fi connected successfully!");
  Serial.print("MAC Address: ");
  Serial.println(node_mac_address);
}

void loop() {
  if (WiFi.status() == WL_CONNECTED) {
    char buffer[128];
    // Notice the escaped quotes \"%s\" to create valid JSON string formatting
    snprintf(buffer, sizeof(buffer), "{\"sensorId\":\"%s\"}", node_mac_address.c_str());
    
    Serial.print("Sending payload: ");
    Serial.println(buffer);
    
    sendPostRequest(buffer);
  }
  Serial.print("Free Heap: ");
  Serial.println(ESP.getFreeHeap());

  delay(5000); // 5-second interval between telemetry requests
}