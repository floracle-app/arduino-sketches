// Vessel and zone sensor for the Elegoo ESP-WROOM-32 (ESP32 Dev Module).
//
// Wiring (both sensors share one I2C bus, each has its own address):
//   Adafruit seesaw soil moisture sensor (0x36)  VIN -> 3V3, GND -> GND, SDA -> GPIO21, SCL -> GPIO22
//   Adafruit AHT20 temperature/humidity (0x38)   VIN -> 3V3, GND -> GND, SDA -> GPIO21, SCL -> GPIO22
//
// Wi-Fi settings and the backend URL are kept in flash (Preferences, namespace "floracle").
// On first boot, or if the saved Wi-Fi fails, the sketch asks for them in the serial monitor
// (115200 baud, line ending "Newline"). Press any key during the 3 second startup wait to
// change them later.

#include "Adafruit_seesaw.h"
#include <Adafruit_AHTX0.h>
#include <Arduino.h>
#include <Arduino_JSON.h>
#include "esp_eap_client.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <Wire.h>

// I2C pins, labelled D21 (SDA) and D22 (SCL) on the board. These are the ESP32 defaults.
const int SDA_PIN = 21;
const int SCL_PIN = 22;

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
};

const char* VESSEL_PATH = "/api/vessels/update";  // appended to the backend URL
const char* ZONE_PATH = "/api/zones/update";
const unsigned long WIFI_TIMEOUT_MS = 20000;

Preferences prefs;
String ssid;
String password;
String username;  // empty for home Wi-Fi, set for school/work (enterprise) Wi-Fi
String apiBaseUrl;

const int DRY_VAL = 350;
const int WET_VAL = 990;
int interval = 60000;

Adafruit_seesaw ss;
Adafruit_AHTX0 aht;
String node_mac_address;

String serializeVesselSensorData(const VesselSensorData& data) {
  JSONVar doc;

  doc["sensorId"] = data.sensor_id;
  doc["soilTemperature"] = data.soil_temperature;
  doc["rawMoisture"] = data.ss_capread;
  doc["moisturePercent"] = data.moisture_percent;

  return JSON.stringify(doc);
}

String serializeZoneSensorData(const ZoneSensorData& data) {
  JSONVar doc;

  doc["sensorId"] = data.sensor_id;
  doc["ambientTemperature"] = data.ambient_temperature;
  doc["ambientHumidity"] = data.ambient_humidity;

  return JSON.stringify(doc);
}

// Posts a JSON payload to the given URL and prints the response code.
void postJson(const String& target, const String& payload) {
  // https:// URLs need a TLS client. A plain client sent to port 443 gets "connection refused".
  // setInsecure() encrypts the connection but does not check the server's certificate.
  WiFiClient plainClient;
  WiFiClientSecure secureClient;
  secureClient.setInsecure();
  WiFiClient& client = target.startsWith("https://") ? (WiFiClient&)secureClient : plainClient;
  HTTPClient http;
  http.setTimeout(5000);
  Serial.println("POST " + target);
  if (http.begin(client, target)) {
    http.addHeader("Content-Type", "application/json");
    int httpResponseCode = http.POST(payload);
    Serial.println("ResponseCode");
    Serial.println(httpResponseCode);
    if (httpResponseCode < 0){
      Serial.println(HTTPClient::errorToString(httpResponseCode));
    }
    http.end();
  }
}

// Waits for a line typed in the serial monitor and returns it trimmed.
String readLine(const String& prompt) {
  Serial.print(prompt);
  while (Serial.available()) Serial.read();  // drop leftovers such as a stray newline
  String line;
  while (true) {
    while (!Serial.available()) delay(10);
    char c = Serial.read();
    if (c == '\n') break;
    if (c != '\r') line += c;
  }
  line.trim();
  Serial.println();
  return line;
}

// Trims spaces and a trailing slash. Returns "" if the value is not an http(s) URL.
String normalizeApiUrl(String value) {
  value.trim();
  while (value.endsWith("/")) value.remove(value.length() - 1);
  if (!value.startsWith("http://") && !value.startsWith("https://")) return "";
  return value;
}

// Asks for the Wi-Fi and backend settings and saves them. Empty answers keep the saved value.
void promptForSettings() {
  Serial.println("--- Enter settings (leave blank to keep the saved value) ---");
  String value = readLine("Wi-Fi name: ");
  if (value.length() > 0) ssid = value;
  value = readLine("Username (only for school/work Wi-Fi, type - for none): ");
  if (value == "-") username = "";
  else if (value.length() > 0) username = value;
  value = readLine("Wi-Fi password: ");
  if (value.length() > 0) password = value;
  while (true) {
    value = readLine("Backend URL, e.g. http://192.168.1.20:8080: ");
    if (value.length() == 0 && apiBaseUrl.length() > 0) break;
    value = normalizeApiUrl(value);
    if (value.length() > 0) {
      apiBaseUrl = value;
      break;
    }
    Serial.println("The URL must start with http:// or https://");
  }
  prefs.putString("ssid", ssid);
  prefs.putString("pass", password);
  prefs.putString("user", username);
  prefs.putString("api", apiBaseUrl);
  Serial.println("Saved.");
}

// Joins Wi-Fi and waits up to WIFI_TIMEOUT_MS. Returns true when connected.
bool connectWifi() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_STA);
  esp_wifi_sta_enterprise_disable();

  if (username.length() > 0) {
    // Enterprise Wi-Fi: set the credentials first, then begin() needs only the name.
    esp_eap_client_set_identity((uint8_t*)username.c_str(), username.length());
    esp_eap_client_set_username((uint8_t*)username.c_str(), username.length());
    esp_eap_client_set_password((uint8_t*)password.c_str(), password.length());
    esp_wifi_sta_enterprise_enable();
    WiFi.begin(ssid.c_str());
  } else {
    WiFi.begin(ssid.c_str(), password.c_str());
  }

  Serial.println("Joining \"" + ssid + "\" (" + (username.length() > 0 ? "enterprise" : "personal") + ")");
  unsigned long startedAt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startedAt < WIFI_TIMEOUT_MS) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  return WiFi.status() == WL_CONNECTED;
}

void setup() {
  Serial.begin(115200);
  // Wait up to 3 seconds for the serial monitor, but still run without USB.
  unsigned long start = millis();
  while (!Serial && millis() - start < 3000);

  prefs.begin("floracle", false);
  ssid = prefs.getString("ssid", "");
  password = prefs.getString("pass", "");
  username = prefs.getString("user", "");
  apiBaseUrl = normalizeApiUrl(prefs.getString("api", ""));

  Wire.begin(SDA_PIN, SCL_PIN);

  if (!ss.begin(0x36)) {
    Serial.println("ERROR! seesaw not found");
    while(1) delay(1);
  } else {
    Serial.print("seesaw started! version: ");
    Serial.println(ss.getVersion(), HEX);
  }

  if (!aht.begin()) {
    Serial.println("Could not find AHT20? Check wiring");
    while (1) delay(10);
  }
  Serial.println("AHT20 found");

  // Press any key within 3 seconds to change the saved settings.
  bool changeSettings = ssid.length() == 0 || apiBaseUrl.length() == 0;
  if (!changeSettings) {
    Serial.println("Press any key within 3 seconds to change Wi-Fi settings...");
    unsigned long waitStart = millis();
    while (millis() - waitStart < 3000 && !Serial.available()) delay(10);
    changeSettings = Serial.available() > 0;
  }

  while (true) {
    if (changeSettings) promptForSettings();
    if (connectWifi()) break;
    Serial.println("Could not join Wi-Fi. Check the name and password.");
    changeSettings = true;
  }

  Serial.println("Wi-Fi connected successfully!");
  node_mac_address = WiFi.macAddress();
}

void loop() {
  VesselSensorData vessel_data;
  vessel_data.sensor_id = node_mac_address;
  vessel_data.ss_capread = ss.touchRead(0);
  vessel_data.soil_temperature = ss.getTemp();
  vessel_data.moisture_percent = map(vessel_data.ss_capread, DRY_VAL, WET_VAL, 0, 100);
  vessel_data.moisture_percent = constrain(vessel_data.moisture_percent, 0, 100);

  Serial.print("Soil temperature: ");
  Serial.print(vessel_data.soil_temperature);
  Serial.print(" °C  |  Moisture: ");
  Serial.println(vessel_data.ss_capread);
  postJson(apiBaseUrl + VESSEL_PATH, serializeVesselSensorData(vessel_data));

  sensors_event_t humidity, temp;
  aht.getEvent(&humidity, &temp);

  ZoneSensorData zone_data;
  zone_data.sensor_id = node_mac_address;
  zone_data.ambient_temperature = temp.temperature;
  zone_data.ambient_humidity = humidity.relative_humidity;

  Serial.print("Ambient temperature (C): ");
  Serial.println(zone_data.ambient_temperature);
  Serial.print("Humidity: ");
  Serial.println(zone_data.ambient_humidity);
  postJson(apiBaseUrl + ZONE_PATH, serializeZoneSensorData(zone_data));

  delay(interval);
}
