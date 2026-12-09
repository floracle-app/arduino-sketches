// Vessel (soil) sensor: Wi-Fi setup over Bluetooth (BLE) plus soil readings.
//
// How it works:
//   1. The board advertises itself over BLE as "Floracle-Vessel-XXXX" (XXXX = last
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
// Mailboxes (keep UUIDs in sync with the app's src/ble.ts):
//   SSID       ...0002  app -> board  Wi-Fi network name
//   PASS       ...0003  app -> board  Wi-Fi password
//   COMMAND    ...0004  app -> board  1 = connect, 2 = disconnect, 3 = forget everything,
//                                     4 = scan for Wi-Fi networks
//   STATUS     ...0005  board -> app  "idle", "connecting", "connected <ip>" or "failed: ..."
//   USER       ...0006  app -> board  username, only for school/work (enterprise) Wi-Fi
//   DEVICE_ID  ...0007  board -> app  MAC address, same value sent as "sensorId" in readings
//   DEVICE_TYPE...0008  board -> app  always "vessel" for this sketch
//   API_URL    ...0009  both ways     backend base URL, e.g. http://192.168.1.20:8080
//   INTERVAL   ...000a  both ways     seconds between readings, 5 to 3600 (default 5)
//   READINGS   ...000d  both ways     "1" sends readings, "0" pauses them (default "1")
//   NETWORKS   ...000e  board -> app  Wi-Fi scan results. The first line is "idle", "scanning",
//                                     "done" or "failed". After "done", one line per network:
//                                     "<rssi>,<security>,<name>", where security is o (open),
//                                     p (password) or e (enterprise). Strongest first, one line
//                                     per name, up to 512 bytes
//   CALIBRATION...000b  both ways     "dry,wet" raw soil readings, e.g. "2650,925". The app
//                                     measures them; the board saves them and uses them to turn
//                                     the raw reading into moisturePercent
//   RAW_SOIL   ...000c  board -> app  live raw soil reading, refreshed about twice a second
//                                     while a phone is connected (for the calibration screen)
//
// If USER is empty the board uses normal home Wi-Fi (WPA2-Personal).
// If USER is set it uses WPA2-Enterprise (PEAP + MsCHAPv2).

#include <ArduinoBLE.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_mac.h>     // esp_read_mac (split out of esp_system.h in ESP-IDF 5)
#include "esp_wpa2.h"    // enterprise Wi-Fi functions
#include <HTTPClient.h>

// Pins. Wire the sensors to these.
//
// Prefer board labels (A0, D4) over bare numbers. A label means the same physical pin in
// either Tools > Pin Numbering mode, but a bare number can mean a different pin in each.
//
//   SOIL_PIN     soil moisture sensor, analog output (pin labelled A0).
//   ONEWIRE_PIN  DS18B20 soil temperature sensor, data wire (pin labelled D4). It also needs
//                a 4.7 kOhm resistor between the data wire and 3V3.
const int SOIL_PIN = A0;
// Generic ESP32 boards (e.g. ELEGOO) have no D4 label, so use GPIO 4 there.
// D4 is a constant, not a macro, so test for the board instead of using #ifdef D4.
#ifdef ARDUINO_NANO_ESP32
const int ONEWIRE_PIN = D4;
#else
const int ONEWIRE_PIN = 4;
#endif

const char* DEVICE_TYPE = "vessel";
const char* READINGS_PATH = "/api/vessels/update";  // appended to the backend URL
const unsigned long WIFI_TIMEOUT_MS = 20000;        // give up after 20 seconds
const unsigned long RETRY_AFTER_MS = 30000;         // pause before retrying saved Wi-Fi

// How often a reading is sent, in seconds. The app can change it over BLE.
const uint32_t DEFAULT_INTERVAL_S = 5;
const uint32_t MIN_INTERVAL_S = 5;
const uint32_t MAX_INTERVAL_S = 3600;

// Soil moisture calibration: raw readings for completely dry and completely wet. Defaults
// are used until the app sends its own. A calibration is rejected unless dry is above wet
// by at least MIN_CALIBRATION_SPAN, which also keeps the percentage maths from dividing by zero.
const int DEFAULT_DRY_VAL = 2650;
const int DEFAULT_WET_VAL = 925;
const int MAX_RAW_VAL = 4095;  // 12-bit analog reading
const int MIN_CALIBRATION_SPAN = 200;
const unsigned long RAW_UPDATE_MS = 500;  // how often the live raw reading is refreshed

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
// "dry,wet" as text. Readable so the app can confirm what the board kept.
BLEStringCharacteristic calibrationChar("6f1a000b-5d0c-4c1e-9a52-3c6f1b7a0001", BLERead | BLEWrite, 11);
// Latest raw soil reading, as text.
BLEStringCharacteristic rawSoilChar("6f1a000c-5d0c-4c1e-9a52-3c6f1b7a0001", BLERead | BLENotify, 5);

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

// Soil calibration. Read by the sensor task and written from loop().
volatile int dryVal = DEFAULT_DRY_VAL;
volatile int wetVal = DEFAULT_WET_VAL;
unsigned long lastRawUpdate = 0;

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
  float soil_temperature;
  uint16_t ss_capread;
  int moisture_percent;
};

TaskHandle_t SensorReadTaskHandle = NULL;

OneWire oneWire(ONEWIRE_PIN);
DallasTemperature sensors(&oneWire);
String node_mac_address;

const int SAMPLES = 100;

int readSmooth( int pin){
  long sum = 0;
  for(int i = 0; i < SAMPLES; i++){
    sum += analogRead(pin);
    delayMicroseconds(150);
  }
  return sum / SAMPLES;
}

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

// The calibration as "dry,wet", the format of the CALIBRATION mailbox.
String calibrationText() {
  return String(dryVal) + "," + String(wetVal);
}

String serializeSensorData(const SensorData& data) {
  JsonDocument doc;

  doc["sensorId"] = data.sensor_id;
  doc["soilTemperature"] = data.soil_temperature;
  doc["rawMoisture"] = data.ss_capread;
  doc["moisturePercent"] = data.moisture_percent;
  String requestBody;
  serializeJson(doc, requestBody);
  return requestBody;
}

void sendPostRequest(const String& target, const SensorData& data) {
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(5000);
  if (http.begin(client, target)) {
    http.addHeader("Content-Type", "application/json");
    String payload = serializeSensorData(data);
    Serial.printf("POST %s (board IP %s)\n", target.c_str(), WiFi.localIP().toString().c_str());
    int httpResponseCode = http.POST(payload);
    Serial.println("ResponseCode");
    Serial.println(httpResponseCode);
    if (httpResponseCode < 0){
      Serial.println(HTTPClient::errorToString(httpResponseCode));
    }
    http.end();
  }
}


void SesnorReadTask(void* parameter){
  for(;;){
    String baseUrl = getApiUrl();
    if (!readingsEnabled) {
      Serial.println("Task paused from the app");
    } else if (WiFi.status() != WL_CONNECTED) {
      Serial.println("Task waiting for Wi-Fi connection...");
    } else if (baseUrl.length() == 0) {
      Serial.println("Task waiting for backend URL...");
    } else {
      SensorData current_data;
      current_data.sensor_id = node_mac_address;
      current_data.ss_capread = readSmooth(SOIL_PIN);
      // DallasTemperature only looks up sensors counted by begin(), so a count of 0
      // (e.g. a missed search at boot) would report "not found" until reboot. Recount.
      if (sensors.getDeviceCount() == 0) {
        sensors.begin();
        Serial.printf("DS18B20 recount: %u found\n", sensors.getDeviceCount());
      }
      sensors.requestTemperatures();
      current_data.soil_temperature = sensors.getTempCByIndex(0);
      current_data.moisture_percent = map(current_data.ss_capread, dryVal, wetVal, 0, 100);
      current_data.moisture_percent = constrain(current_data.moisture_percent, 0, 100);
      Serial.printf("Soil: raw %u, %d%%, temperature %.1f C%s\n", current_data.ss_capread,
                    current_data.moisture_percent, current_data.soil_temperature,
                    current_data.soil_temperature == DEVICE_DISCONNECTED_C ? " (DS18B20 not found)" : "");
      sendPostRequest(baseUrl + READINGS_PATH, current_data);
      Serial.printf("Task1 Stack Free: %u bytes\n", uxTaskGetStackHighWaterMark(NULL));
    }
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
  dryVal = DEFAULT_DRY_VAL;
  wetVal = DEFAULT_WET_VAL;
  calibrationChar.writeValue(calibrationText());
  connecting = false;
  usingSavedWifi = false;
  retryAt = 0;
  cancelNetworkScan();
  WiFi.disconnect(true);
  setStatus("idle");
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

  apiUrlMutex = xSemaphoreCreateMutex();
  node_mac_address = readMacAddress();
  // "AA:BB:CC:DD:EE:FF" -> "EEFF"
  deviceName = "Floracle-Vessel-" + node_mac_address.substring(12, 14) + node_mac_address.substring(15, 17);

  prefs.begin("floracle", false);
  ssid = prefs.getString("ssid", "");
  password = prefs.getString("pass", "");
  username = prefs.getString("user", "");
  setApiUrl(normalizeApiUrl(prefs.getString("api", "")));
  sendIntervalS = constrain(prefs.getUInt("interval", DEFAULT_INTERVAL_S), MIN_INTERVAL_S, MAX_INTERVAL_S);
  readingsEnabled = prefs.getBool("enabled", true);
  int savedDry = prefs.getInt("dry", DEFAULT_DRY_VAL);
  int savedWet = prefs.getInt("wet", DEFAULT_WET_VAL);
  if (savedDry - savedWet >= MIN_CALIBRATION_SPAN && savedDry <= MAX_RAW_VAL && savedWet >= 0) {
    dryVal = savedDry;
    wetVal = savedWet;
  }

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
  wifiService.addCharacteristic(calibrationChar);
  wifiService.addCharacteristic(rawSoilChar);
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
  calibrationChar.writeValue(calibrationText());
  rawSoilChar.writeValue("0");
  networksChar.writeValue("idle");
  statusChar.writeValue("idle");
  BLE.advertise();
  Serial.println("Advertising as " + deviceName + ", sensorId " + node_mac_address);

  sensors.begin();
  Serial.printf("DS18B20 on GPIO %d: %u found at boot\n", ONEWIRE_PIN, sensors.getDeviceCount());

  xTaskCreatePinnedToCore(
    SesnorReadTask,
    "SesnorReadTask",
    20480,
    NULL,
    1,
    &SensorReadTaskHandle ,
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

  if (calibrationChar.written()) {
    String text = calibrationChar.value();
    int comma = text.indexOf(',');
    if (comma > 0) {
      int dry = text.substring(0, comma).toInt();  // 0 when the text is not a number
      int wet = text.substring(comma + 1).toInt();
      if (dry <= MAX_RAW_VAL && wet >= 0 && dry - wet >= MIN_CALIBRATION_SPAN) {
        dryVal = dry;
        wetVal = wet;
        prefs.putInt("dry", dry);
        prefs.putInt("wet", wet);
      } else {
        Serial.println("Ignored calibration: dry must be above wet by at least " + String(MIN_CALIBRATION_SPAN));
      }
    }
    // Echo what the board is actually using so the app can confirm it.
    calibrationChar.writeValue(calibrationText());
  }

  // Live raw reading for the calibration screen. Only sampled while a phone is connected,
  // because each sample takes the board's analog pin for a few milliseconds.
  if (BLE.connected() && millis() - lastRawUpdate >= RAW_UPDATE_MS) {
    lastRawUpdate = millis();
    rawSoilChar.writeValue(String(readSmooth(SOIL_PIN)));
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
  delay(10);
}
