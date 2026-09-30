#include <Arduino.h>
#include "arduino_secrets.h"
#include "esp_wpa2.h" 
#include <WiFi.h>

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
  esp_wpa2_config_t config = WPA2_CONFIG_INIT_DEFAULT();
  esp_wifi_sta_wpa2_ent_enable(&config);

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

void loop() {
  // Your project code here
}
