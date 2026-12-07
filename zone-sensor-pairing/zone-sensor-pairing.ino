// Zone (ambient) sensor: Wi-Fi setup over Bluetooth (BLE) plus temperature,
// humidity and light readings.
//
// How it works:
//   1. The board advertises itself over BLE as "Floracle-Zone-XXXX" (XXXX = last
//      4 hex digits of its MAC address).
//   2. The phone app connects, reads the board's ID, and writes the Wi-Fi name,
//      password, (optionally) a username, and the backend URL into "characteristics",
//      which act like named mailboxes.
//   3. The app writes a "connect" command into the command mailbox.
//   4. The board joins Wi-Fi and reports progress through the status mailbox,
//      which notifies the app each time it changes.
//   5. Wi-Fi settings and the backend URL are saved to flash, so the board
//      reconnects after a reboot without the app.
//
// Mailboxes (keep UUIDs in sync with the app's src/ble.ts and vessel-sensor-pairing.ino):
//   SSID       ...0002  app -> board  Wi-Fi network name
//   PASS       ...0003  app -> board  Wi-Fi password
//   COMMAND    ...0004  app -> board  1 = connect, 2 = disconnect, 3 = forget everything,
//                                     4 = scan for Wi-Fi networks
//   STATUS     ...0005  board -> app  "idle", "connecting", "connected <ip>" or "failed: ..."
//   USER       ...0006  app -> board  username, only for school/work (enterprise) Wi-Fi
//   DEVICE_ID  ...0007  board -> app  MAC address, same value sent as "sensorId" in readings
//   DEVICE_TYPE...0008  board -> app  always "zone" for this sketch
//   API_URL    ...0009  both ways     backend base URL, e.g. http://192.168.1.20:8080
//   INTERVAL   ...000a  both ways     seconds between readings, 5 to 3600 (default 5)
//   READINGS   ...000d  both ways     "1" sends readings, "0" pauses them (default "1")
//   NETWORKS   ...000e  board -> app  Wi-Fi scan results. The first line is "idle", "scanning",
//                                     "done" or "failed". After "done", one line per network:
//                                     "<rssi>,<security>,<name>", where security is o (open),
//                                     p (password) or e (enterprise). Strongest first, one line
//                                     per name, up to 512 bytes
//
// If USER is empty the board uses normal home Wi-Fi (WPA2-Personal).
// If USER is set it uses WPA2-Enterprise (PEAP + MsCHAPv2).
//
// Oracle face (oracle_face.cpp, ST7789 display on D8-D13) shows how the plants in
// this zone are doing. The zone ID comes back in the reply to each reading. About
// once a minute the board lists the zone's vessels and reads each one's care status
// from the backend, then picks a mood:
//   Urgent      2 or more plants need attention (soil moisture or temperature out of range)
//   Needs care  1 plant needs attention
//   Doing okay  only light or humidity out of range, a status is unknown, or no plants yet
//   Thriving    every metric of every plant is ideal
// While the backend cannot be reached the face keeps its last mood.
// Serial (115200): send 1-4 to force a mood for testing, z to follow the zone again.

#include <ArduinoBLE.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_system.h>  // esp_read_mac
#include "esp_wpa2.h"    // enterprise Wi-Fi functions
#include <HTTPClient.h>
#include <Adafruit_AHTX0.h>
#include "Adafruit_VEML7700.h"
#include "oracle_face.h"

const char* DEVICE_TYPE = "zone";
const char* READINGS_PATH = "/api/zones/update";  // appended to the backend URL
const unsigned long WIFI_TIMEOUT_MS = 20000;      // give up after 20 seconds
const unsigned long RETRY_AFTER_MS = 30000;       // pause before retrying saved Wi-Fi
// How often to ask the backend how the zone's plants are doing. Checked after each
// reading, so with a longer INTERVAL the check runs once per reading instead.
const unsigned long HEALTH_CHECK_MS = 60000;

// How often a reading is sent, in seconds. The app can change it over BLE.
const uint32_t DEFAULT_INTERVAL_S = 5;
const uint32_t MIN_INTERVAL_S = 5;
const uint32_t MAX_INTERVAL_S = 3600;

// Values the app can write to COMMAND.
const uint8_t CMD_CONNECT = 1;
const uint8_t CMD_DISCONNECT = 2;
const uint8_t CMD_FORGET = 3;
const uint8_t CMD_SCAN = 4;

// Wi-Fi scan limits. The list must fit in one BLE characteristic (512 bytes at most).
const size_t NETWORKS_MAX_BYTES = 512;
const int SCAN_MAX_RESULTS = 64;               // results beyond this are ignored
const unsigned long SCAN_TIMEOUT_MS = 15000;   // give up on a scan after 15 seconds

// The service is the group that holds all the mailboxes. The last number in each
// UUID is what tells them apart. The number at the end of each line is the
// longest value (in bytes) the mailbox can hold.
BLEService wifiService("6f1a0001-5d0c-4c1e-9a52-3c6f1b7a0001");
BLEStringCharacteristic ssidChar("6f1a0002-5d0c-4c1e-9a52-3c6f1b7a0001", BLEWrite, 32);
BLEStringCharacteristic passChar("6f1a0003-5d0c-4c1e-9a52-3c6f1b7a0001", BLEWrite, 64);
BLEStringCharacteristic userChar("6f1a0006-5d0c-4c1e-9a52-3c6f1b7a0001", BLEWrite, 64);
BLEByteCharacteristic commandChar("6f1a0004-5d0c-4c1e-9a52-3c6f1b7a0001", BLEWrite);
// BLENotify means the app is told immediately whenever this value changes.
BLEStringCharacteristic statusChar("6f1a0005-5d0c-4c1e-9a52-3c6f1b7a0001", BLERead | BLENotify, 40);
BLEStringCharacteristic deviceIdChar("6f1a0007-5d0c-4c1e-9a52-3c6f1b7a0001", BLERead, 17);
BLEStringCharacteristic deviceTypeChar("6f1a0008-5d0c-4c1e-9a52-3c6f1b7a0001", BLERead, 8);
// Readable so the app can confirm the URL the board accepted.
BLEStringCharacteristic apiUrlChar("6f1a0009-5d0c-4c1e-9a52-3c6f1b7a0001", BLERead | BLEWrite, 96);
// Seconds between readings, as text. Readable so the app can show the current value.
BLEStringCharacteristic intervalChar("6f1a000a-5d0c-4c1e-9a52-3c6f1b7a0001", BLERead | BLEWrite, 5);
// "1" or "0" as text. Readable so the app can show whether readings are being sent.
BLEStringCharacteristic readingsChar("6f1a000d-5d0c-4c1e-9a52-3c6f1b7a0001", BLERead | BLEWrite, 1);
// Wi-Fi scan results, as text. The app reads it after sending CMD_SCAN.
BLEStringCharacteristic networksChar("6f1a000e-5d0c-4c1e-9a52-3c6f1b7a0001", BLERead, NETWORKS_MAX_BYTES);

// Settings kept in flash (namespace "floracle").
Preferences prefs;

// Latest values received from the app.
String ssid;
String password;
String username;

// Backend base URL. Read by the sensor task and written from loop(), so access goes
// through getApiUrl()/setApiUrl().
String apiBaseUrl;
SemaphoreHandle_t apiUrlMutex;

// Seconds between readings. Read by the sensor task and written from loop().
volatile uint32_t sendIntervalS = DEFAULT_INTERVAL_S;

// False while the app has paused readings. Read by the sensor task and written from loop().
volatile bool readingsEnabled = true;

// Advertised name. Kept global because the BLE library stores the pointer.
String deviceName;

// True while we are waiting for Wi-Fi to connect.
bool connecting = false;
// True while a Wi-Fi scan runs in the background.
bool scanning = false;
unsigned long scanStartedAt = 0;
unsigned long connectStartedAt = 0;
// True when the current attempt uses settings loaded from flash, not typed in the app.
bool usingSavedWifi = false;
// When to retry saved Wi-Fi after a failed attempt (0 = no retry scheduled).
unsigned long retryAt = 0;
// Why the Wi-Fi stack last gave up on a connection attempt (0 = no reason yet).
// Set by onWifiDisconnected(), which runs whenever Wi-Fi reports a disconnect.
volatile uint8_t lastDisconnectReason = 0;

//--------------------------------
//    sensor data collection
//--------------------------------

struct SensorData{
  String sensor_id;
  float ambient_temperature;
  float ambient_humidity;
  float lux;
};

TaskHandle_t SensorReadTaskHandle = NULL;

Adafruit_AHTX0 aht;
Adafruit_VEML7700 veml = Adafruit_VEML7700();
// False if a sensor was not found at boot. The board still pairs over BLE.
bool sensorsReady = false;
String node_mac_address;

// Zone this sensor is paired to, from the backend's reply to a reading. Sensor task only.
String zoneId;
unsigned long lastHealthCheck = 0;
bool healthChecked = false;
// Mood picked from the zone's plant statuses, or -1 before the first successful check.
// Written by the sensor task, read by loop().
volatile int8_t zoneMood = -1;
// Mood forced over Serial for testing, or -1 to follow the zone.
int8_t forcedMood = -1;

String getApiUrl() {
  xSemaphoreTake(apiUrlMutex, portMAX_DELAY);
  String copy = apiBaseUrl;
  xSemaphoreGive(apiUrlMutex);
  return copy;
}

void setApiUrl(const String& value) {
  xSemaphoreTake(apiUrlMutex, portMAX_DELAY);
  apiBaseUrl = value;
  xSemaphoreGive(apiUrlMutex);
}

// Trims spaces and a trailing slash. Returns "" if the value is not an http(s) URL.
String normalizeApiUrl(String value) {
  value.trim();
  while (value.endsWith("/")) value.remove(value.length() - 1);
  if (!value.startsWith("http://") && !value.startsWith("https://")) return "";
  return value;
}

String serializeSensorData(const SensorData& data) {
  JsonDocument doc;

  doc["sensorId"] = data.sensor_id;
  doc["ambientTemperature"] = data.ambient_temperature;
  doc["ambientHumidity"] = data.ambient_humidity;
  doc["lux"] = data.lux;
  String requestBody;
  serializeJson(doc, requestBody);
  return requestBody;
}

// Posts a reading. Returns the HTTP status (negative on a network error) and puts the
// response body in reply.
int sendPostRequest(const String& target, const SensorData& data, String& reply) {
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(5000);
  int httpResponseCode = HTTPC_ERROR_CONNECTION_REFUSED;
  if (http.begin(client, target)) {
    http.addHeader("Content-Type", "application/json");
    String payload = serializeSensorData(data);
    httpResponseCode = http.POST(payload);
    Serial.println("ResponseCode");
    Serial.println(httpResponseCode);
    if (httpResponseCode < 0){
      Serial.println(HTTPClient::errorToString(httpResponseCode));
    } else {
      reply = http.getString();
    }
    http.end();
  }
  return httpResponseCode;
}

// Remembers the zone ID from the backend's reply to a reading, e.g. {"zoneId":"...", ...}.
void updateZoneId(int httpCode, const String& reply) {
  if (httpCode == HTTP_CODE_OK) {
    JsonDocument filter;
    filter["zoneId"] = true;
    JsonDocument doc;
    if (deserializeJson(doc, reply, DeserializationOption::Filter(filter))) return;
    String id = doc["zoneId"] | "";
    if (id.length() > 0 && id != zoneId) {
      zoneId = id;
      healthChecked = false;  // new zone, check it right away
      Serial.println("Zone ID: " + zoneId);
    }
  } else if (httpCode >= 400 && zoneId.length() > 0) {
    // The backend rejected the reading, e.g. the sensor is no longer paired to a zone
    zoneId = "";
    Serial.println("Zone ID cleared");
  }
}

// GETs a URL. Returns true on HTTP 200 and puts the body in reply.
bool httpGet(const String& target, String& reply) {
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(5000);
  if (!http.begin(client, target)) return false;
  int code = http.GET();
  bool ok = code == HTTP_CODE_OK;
  if (ok) {
    reply = http.getString();
  } else {
    Serial.println("GET " + target + " failed: " + (code < 0 ? HTTPClient::errorToString(code) : String(code)));
  }
  http.end();
  return ok;
}

bool isOutOfRange(const char* status) {
  return strcmp(status, "TOO_LOW") == 0 || strcmp(status, "TOO_HIGH") == 0;
}

// Reads the care status of every vessel in the zone and picks a mood (rules at the top
// of this file). Returns false if any request failed.
bool fetchZoneMood(const String& baseUrl, Mood& result) {
  String body;
  if (!httpGet(baseUrl + "/api/vessels/zone/" + zoneId, body)) return false;

  JsonDocument listFilter;
  listFilter[0]["id"] = true;
  JsonDocument vessels;
  if (deserializeJson(vessels, body, DeserializationOption::Filter(listFilter))) return false;
  JsonArray list = vessels.as<JsonArray>();

  JsonDocument statusFilter;
  statusFilter["overallStatus"] = true;
  const char* metrics[] = { "moisture", "temperature", "light", "humidity" };
  for (const char* m : metrics) statusFilter[m]["status"] = true;

  int needAttention = 0;
  bool minorIssue = list.size() == 0;  // no plants yet: "Doing okay", not "Thriving"
  for (JsonVariant v : list) {
    const char* id = v["id"] | "";
    if (id[0] == '\0') continue;
    if (!httpGet(baseUrl + "/api/vessels/" + id + "/status", body)) return false;

    JsonDocument status;
    if (deserializeJson(status, body, DeserializationOption::Filter(statusFilter))) return false;
    if (strcmp(status["overallStatus"] | "UNKNOWN", "ATTENTION_NEEDED") == 0) {
      needAttention++;
      continue;
    }
    for (const char* m : metrics) {
      const char* s = status[m]["status"] | "UNKNOWN";
      if (strcmp(s, "IDEAL") != 0) minorIssue = true;  // out of range or UNKNOWN
    }
  }

  if (needAttention >= 2) result = MOOD_URGENT;
  else if (needAttention == 1) result = MOOD_UNEASY;
  else if (minorIssue) result = MOOD_CALM;
  else result = MOOD_THRIVING;

  Serial.println("Zone health: " + String(list.size()) + " plants, " + String(needAttention) +
                 " need attention -> " + moodLabel(result));
  return true;
}

void checkZoneHealth(const String& baseUrl) {
  if (zoneId.length() == 0 || baseUrl.length() == 0 || WiFi.status() != WL_CONNECTED) return;
  if (healthChecked && millis() - lastHealthCheck < HEALTH_CHECK_MS) return;
  healthChecked = true;
  lastHealthCheck = millis();

  Mood m;
  if (fetchZoneMood(baseUrl, m)) zoneMood = m;
}

void SensorReadTask(void* parameter){
  for(;;){
    String baseUrl = getApiUrl();
    if (!readingsEnabled) {
      Serial.println("Task paused from the app");
    } else if (!sensorsReady) {
      Serial.println("Task skipped: sensor not found");
    } else if (WiFi.status() != WL_CONNECTED) {
      Serial.println("Task waiting for Wi-Fi connection...");
    } else if (baseUrl.length() == 0) {
      Serial.println("Task waiting for backend URL...");
    } else {
      sensors_event_t humidity, temp;
      aht.getEvent(&humidity, &temp);  // fills temp and humidity with fresh data

      SensorData current_data;
      current_data.sensor_id = node_mac_address;
      current_data.ambient_temperature = temp.temperature;
      current_data.ambient_humidity = humidity.relative_humidity;
      current_data.lux = veml.readLux();
      String reply;
      int code = sendPostRequest(baseUrl + READINGS_PATH, current_data, reply);
      updateZoneId(code, reply);
    }
    checkZoneHealth(baseUrl);
    // Wait out the interval one second at a time, so a new interval applies quickly.
    for (uint32_t waited = 0; waited < sendIntervalS; waited++) {
      vTaskDelay(1000 / portTICK_PERIOD_MS);
    }
  }
}

// Reads the Wi-Fi station MAC straight from the chip, so it is correct before Wi-Fi
// starts. Same "AA:BB:CC:DD:EE:FF" format as WiFi.macAddress().
String readMacAddress() {
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  char buf[18];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return String(buf);
}

void onWifiDisconnected(arduino_event_id_t event, arduino_event_info_t info) {
  lastDisconnectReason = info.wifi_sta_disconnected.reason;
  Serial.println("Wi-Fi disconnect reason: " + String(lastDisconnectReason));
}

// Turns a disconnect reason into a short message for the app (under 40 characters).
// Starts a Wi-Fi scan in the background. checkNetworkScan() reports the result.
void startNetworkScan() {
  if (scanning) return;
  // The radio cannot scan while it is joining a network.
  if (connecting) {
    networksChar.writeValue("failed");
    return;
  }
  if (WiFi.getMode() == WIFI_OFF) WiFi.mode(WIFI_STA);
  WiFi.scanDelete();
  if (WiFi.scanNetworks(true) == WIFI_SCAN_FAILED) {
    networksChar.writeValue("failed");
    return;
  }
  scanning = true;
  scanStartedAt = millis();
  networksChar.writeValue("scanning");
  Serial.println("Scanning for Wi-Fi networks");
}

// Stops reporting a scan, e.g. because Wi-Fi is about to be restarted.
void cancelNetworkScan() {
  if (!scanning) return;
  scanning = false;
  WiFi.scanDelete();
  networksChar.writeValue("idle");
}

char securityCode(wifi_auth_mode_t mode) {
  if (mode == WIFI_AUTH_OPEN) return 'o';
  if (mode == WIFI_AUTH_WPA2_ENTERPRISE) return 'e';
  return 'p';
}

// Builds the NETWORKS text from the finished scan: strongest first, one line per name.
String formatNetworks(int count) {
  int n = min(count, SCAN_MAX_RESULTS);
  int order[SCAN_MAX_RESULTS];
  for (int i = 0; i < n; i++) order[i] = i;
  // Insertion sort by signal strength, strongest first.
  for (int i = 1; i < n; i++) {
    int idx = order[i];
    int j = i - 1;
    while (j >= 0 && WiFi.RSSI(order[j]) < WiFi.RSSI(idx)) {
      order[j + 1] = order[j];
      j--;
    }
    order[j + 1] = idx;
  }

  String list = "done\n";
  for (int i = 0; i < n; i++) {
    int idx = order[i];
    String name = WiFi.SSID(idx);
    // Hidden networks have no name; a newline would break the line format.
    if (name.length() == 0 || name.indexOf('\n') >= 0) continue;

    // Several access points can share a name; the strongest came first.
    bool seen = false;
    for (int k = 0; k < i; k++) {
      if (WiFi.SSID(order[k]) == name) {
        seen = true;
        break;
      }
    }
    if (seen) continue;

    String line = String(WiFi.RSSI(idx)) + "," + securityCode(WiFi.encryptionType(idx)) + "," + name + "\n";
    if (list.length() + line.length() > NETWORKS_MAX_BYTES) break;
    list += line;
  }
  return list;
}

// Called every loop. Publishes the scan results once the scan finishes.
void checkNetworkScan() {
  if (!scanning) return;
  int16_t count = WiFi.scanComplete();
  if (count == WIFI_SCAN_RUNNING) {
    if (millis() - scanStartedAt > SCAN_TIMEOUT_MS) {
      cancelNetworkScan();
      networksChar.writeValue("failed");
    }
    return;
  }
  scanning = false;
  if (count < 0) {
    networksChar.writeValue("failed");
    return;
  }
  networksChar.writeValue(formatNetworks(count));
  WiFi.scanDelete();
  Serial.println("Wi-Fi scan found " + String(count) + " networks");
}

String failureMessage() {
  switch (lastDisconnectReason) {
    case WIFI_REASON_NO_AP_FOUND:
      return "failed: network not found";
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
      return "failed: wrong password?";
    case 0:
      return "failed: no response";
    default:
      return "failed: reason " + String(lastDisconnectReason);
  }
}

// Prints the status to the serial monitor and sends it to the app.
void setStatus(const String& status) {
  Serial.println("Status: " + status);
  statusChar.writeValue(status);
}

// Starts joining Wi-Fi. Does not wait: checkWifi() watches for the result.
void startWifi() {
  if (ssid.length() == 0) {
    setStatus("failed");
    return;
  }

  // Start clean so settings from a previous attempt do not linger.
  cancelNetworkScan();
  WiFi.disconnect(true);
  WiFi.mode(WIFI_STA);
  esp_wifi_sta_wpa2_ent_disable();

  if (username.length() > 0) {
    // Enterprise Wi-Fi: the credentials are set first, then begin() needs only the name.
    esp_wifi_sta_wpa2_ent_set_identity((uint8_t*)username.c_str(), username.length());
    esp_wifi_sta_wpa2_ent_set_username((uint8_t*)username.c_str(), username.length());
    esp_wifi_sta_wpa2_ent_set_password((uint8_t*)password.c_str(), password.length());
    esp_wifi_sta_wpa2_ent_enable();
    WiFi.begin(ssid.c_str());
  } else {
    // Home Wi-Fi: name and password are enough.
    WiFi.begin(ssid.c_str(), password.c_str());
  }

  Serial.println("Joining \"" + ssid + "\" (" + (username.length() > 0 ? "enterprise" : "personal") +
                 "), password length " + String(password.length()));

  connecting = true;
  retryAt = 0;
  lastDisconnectReason = 0;
  connectStartedAt = millis();
  setStatus("connecting");
}

// Saves the Wi-Fi settings that just worked.
void saveWifi() {
  prefs.putString("ssid", ssid);
  prefs.putString("pass", password);
  prefs.putString("user", username);
}

// Called every loop. Reports success, or failure after the timeout.
void checkWifi() {
  if (connecting) {
    if (WiFi.status() == WL_CONNECTED) {
      connecting = false;
      if (!usingSavedWifi) saveWifi();  // settings from flash are already saved
      usingSavedWifi = true;
      setStatus("connected " + WiFi.localIP().toString());
    } else if (millis() - connectStartedAt > WIFI_TIMEOUT_MS) {
      connecting = false;
      WiFi.disconnect();
      setStatus(failureMessage());
      // Settings from flash may fail only because the router is still starting up.
      if (usingSavedWifi) retryAt = millis() + RETRY_AFTER_MS;
    }
  } else if (retryAt != 0 && millis() >= retryAt && !scanning) {
    startWifi();
  }
}

// Wipes everything saved in flash and goes back to the unpaired state.
void forgetAll() {
  prefs.clear();
  ssid = "";
  password = "";
  username = "";
  setApiUrl("");
  apiUrlChar.writeValue("");
  sendIntervalS = DEFAULT_INTERVAL_S;
  intervalChar.writeValue(String(sendIntervalS));
  readingsEnabled = true;
  readingsChar.writeValue("1");
  connecting = false;
  usingSavedWifi = false;
  retryAt = 0;
  cancelNetworkScan();
  WiFi.disconnect(true);
  setStatus("idle");
}

// Testing aid: 1-4 forces a mood, z goes back to following the zone.
void handleSerialMood() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c >= '1' && c < '1' + MOOD_COUNT) {
      forcedMood = c - '1';
      Serial.println("Mood forced to " + String(moodLabel((Mood)forcedMood)));
    } else if (c == 'z') {
      forcedMood = -1;
      Serial.println("Mood follows the zone");
    }
  }
}

// When the phone disconnects, start advertising again so it can reconnect.
void onBleDisconnected(BLEDevice central) {
  Serial.println("Phone disconnected: " + central.address());
  BLE.advertise();
}

void setup() {
  Serial.begin(115200);
  // Wait up to 3 seconds for the serial monitor, but still run without USB.
  unsigned long start = millis();
  while (!Serial && millis() - start < 3000);

  // "Doing okay" until the first zone health check
  faceBegin(MOOD_CALM);

  apiUrlMutex = xSemaphoreCreateMutex();
  node_mac_address = readMacAddress();
  // "AA:BB:CC:DD:EE:FF" -> "EEFF"
  deviceName = "Floracle-Zone-" + node_mac_address.substring(12, 14) + node_mac_address.substring(15, 17);

  prefs.begin("floracle", false);
  ssid = prefs.getString("ssid", "");
  password = prefs.getString("pass", "");
  username = prefs.getString("user", "");
  setApiUrl(normalizeApiUrl(prefs.getString("api", "")));
  sendIntervalS = constrain(prefs.getUInt("interval", DEFAULT_INTERVAL_S), MIN_INTERVAL_S, MAX_INTERVAL_S);
  readingsEnabled = prefs.getBool("enabled", true);

  WiFi.onEvent(onWifiDisconnected, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);

  if (!BLE.begin()) {
    Serial.println("Starting Bluetooth failed!");
    while (1);  // stop here
  }

  // Put all the mailboxes into the service, then publish the service.
  wifiService.addCharacteristic(ssidChar);
  wifiService.addCharacteristic(passChar);
  wifiService.addCharacteristic(userChar);
  wifiService.addCharacteristic(commandChar);
  wifiService.addCharacteristic(statusChar);
  wifiService.addCharacteristic(deviceIdChar);
  wifiService.addCharacteristic(deviceTypeChar);
  wifiService.addCharacteristic(apiUrlChar);
  wifiService.addCharacteristic(intervalChar);
  wifiService.addCharacteristic(readingsChar);
  wifiService.addCharacteristic(networksChar);
  BLE.addService(wifiService);

  // Advertising the service lets the app find this board by scanning for it.
  BLE.setLocalName(deviceName.c_str());
  BLE.setAdvertisedService(wifiService);
  BLE.setEventHandler(BLEDisconnected, onBleDisconnected);

  deviceIdChar.writeValue(node_mac_address);
  deviceTypeChar.writeValue(DEVICE_TYPE);
  apiUrlChar.writeValue(getApiUrl());
  intervalChar.writeValue(String(sendIntervalS));
  readingsChar.writeValue(readingsEnabled ? "1" : "0");
  networksChar.writeValue("idle");
  statusChar.writeValue("idle");
  BLE.advertise();
  Serial.println("Advertising as " + deviceName + ", sensorId " + node_mac_address);

  // Do not stop here if a sensor is missing: the board must stay pairable.
  bool ahtOk = aht.begin();
  bool vemlOk = veml.begin();
  if (!ahtOk) Serial.println("Could not find AHT sensor. Check wiring");
  if (!vemlOk) Serial.println("Could not find VEML7700 light sensor. Check wiring");
  sensorsReady = ahtOk && vemlOk;

  xTaskCreatePinnedToCore(
    SensorReadTask,
    "SensorReadTask",
    20480,
    NULL,
    1,
    &SensorReadTaskHandle,
    1
  );

  // Rejoin the saved network without waiting for the app.
  if (ssid.length() > 0) {
    usingSavedWifi = true;
    startWifi();
  }
}

void loop() {
  BLE.poll();  // lets the BLE library handle messages from the phone

  // written() is true once each time the app writes a new value.
  if (ssidChar.written()) ssid = ssidChar.value();
  if (passChar.written()) password = passChar.value();
  if (userChar.written()) username = userChar.value();

  if (apiUrlChar.written()) {
    String value = normalizeApiUrl(apiUrlChar.value());
    if (value.length() > 0) {
      setApiUrl(value);
      prefs.putString("api", value);
    } else {
      Serial.println("Ignored backend URL: must start with http:// or https://");
    }
    // Echo what the board is actually using so the app can confirm it.
    apiUrlChar.writeValue(getApiUrl());
  }

  if (intervalChar.written()) {
    long value = intervalChar.value().toInt();  // 0 when the text is not a number
    if (value >= (long)MIN_INTERVAL_S && value <= (long)MAX_INTERVAL_S) {
      sendIntervalS = value;
      prefs.putUInt("interval", sendIntervalS);
    } else {
      Serial.println("Ignored send interval: must be " + String(MIN_INTERVAL_S) + " to " + String(MAX_INTERVAL_S) + " seconds");
    }
    // Echo what the board is actually using so the app can confirm it.
    intervalChar.writeValue(String(sendIntervalS));
  }

  if (readingsChar.written()) {
    String value = readingsChar.value();
    if (value == "1" || value == "0") {
      readingsEnabled = (value == "1");
      prefs.putBool("enabled", readingsEnabled);
    } else {
      Serial.println("Ignored readings setting: must be 1 or 0");
    }
    // Echo what the board is actually doing so the app can confirm it.
    readingsChar.writeValue(readingsEnabled ? "1" : "0");
  }

  if (commandChar.written()) {
    uint8_t command = commandChar.value();
    if (command == CMD_CONNECT) {
      usingSavedWifi = false;  // typed in the app, so do not retry it automatically
      startWifi();
    } else if (command == CMD_DISCONNECT) {
      connecting = false;
      retryAt = 0;
      WiFi.disconnect();
      setStatus("idle");
    } else if (command == CMD_FORGET) {
      forgetAll();
    } else if (command == CMD_SCAN) {
      startNetworkScan();
    }
  }

  checkWifi();
  checkNetworkScan();

  handleSerialMood();
  if (forcedMood >= 0) faceSetMood((Mood)forcedMood);
  else if (zoneMood >= 0) faceSetMood((Mood)zoneMood);
  faceUpdate();
  delay(5);
}
