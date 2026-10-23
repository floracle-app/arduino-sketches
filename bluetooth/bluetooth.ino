// Wi-Fi setup over Bluetooth (BLE).
//
// How it works:
//   1. The board advertises itself over BLE.
//   2. The phone app connects and writes the Wi-Fi name, password and (optionally)
//      a username into "characteristics", which act like named mailboxes.
//   3. The app writes a "connect" command into the command mailbox.
//   4. The board joins Wi-Fi and reports progress through the status mailbox,
//      which notifies the app each time it changes.
//
// Mailboxes (keep UUIDs in sync with bluetooth-app/src/ble.ts):
//   SSID     ...0002  app -> board  Wi-Fi network name
//   PASS     ...0003  app -> board  Wi-Fi password
//   USER     ...0006  app -> board  username, only for school/work (enterprise) Wi-Fi
//   COMMAND  ...0004  app -> board  1 = connect, 2 = disconnect
//   STATUS   ...0005  board -> app  "idle", "connecting", "connected <ip>" or "failed"
//
// If USER is empty the board uses normal home Wi-Fi (WPA2-Personal).
// If USER is set it uses WPA2-Enterprise (PEAP + MsCHAPv2).

#include <ArduinoBLE.h>
#include <WiFi.h>
#include "esp_wpa2.h"  // enterprise Wi-Fi functions

const char* DEVICE_NAME = "NanoESP32";
const unsigned long WIFI_TIMEOUT_MS = 20000;  // give up after 20 seconds

// Values the app can write to COMMAND.
const uint8_t CMD_CONNECT = 1;
const uint8_t CMD_DISCONNECT = 2;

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

// Latest values received from the app.
String ssid;
String password;
String username;

// True while we are waiting for Wi-Fi to connect.
bool connecting = false;
unsigned long connectStartedAt = 0;
// Why the Wi-Fi stack last gave up on a connection attempt (0 = no reason yet).
// Set by onWifiDisconnected(), which runs whenever Wi-Fi reports a disconnect.
volatile uint8_t lastDisconnectReason = 0;

void onWifiDisconnected(arduino_event_id_t event, arduino_event_info_t info) {
  lastDisconnectReason = info.wifi_sta_disconnected.reason;
  Serial.println("Wi-Fi disconnect reason: " + String(lastDisconnectReason));
}

// Turns a disconnect reason into a short message for the app (under 40 characters).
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
  lastDisconnectReason = 0;
  connectStartedAt = millis();
  setStatus("connecting");
}

// Called every loop. Reports success, or failure after the timeout.
void checkWifi() {
  if (!connecting) return;

  if (WiFi.status() == WL_CONNECTED) {
    connecting = false;
    setStatus("connected " + WiFi.localIP().toString());
  } else if (millis() - connectStartedAt > WIFI_TIMEOUT_MS) {
    connecting = false;
    WiFi.disconnect();
    setStatus(failureMessage());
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
  BLE.addService(wifiService);

  // Advertising the service lets the app find this board by scanning for it.
  BLE.setLocalName(DEVICE_NAME);
  BLE.setAdvertisedService(wifiService);
  BLE.setEventHandler(BLEDisconnected, onBleDisconnected);

  statusChar.writeValue("idle");
  BLE.advertise();
  Serial.println("Advertising as " + String(DEVICE_NAME));
}

void loop() {
  BLE.poll();  // lets the BLE library handle messages from the phone

  // written() is true once each time the app writes a new value.
  if (ssidChar.written()) ssid = ssidChar.value();
  if (passChar.written()) password = passChar.value();
  if (userChar.written()) username = userChar.value();

  if (commandChar.written()) {
    uint8_t command = commandChar.value();
    if (command == CMD_CONNECT) {
      startWifi();
    } else if (command == CMD_DISCONNECT) {
      connecting = false;
      WiFi.disconnect();
      setStatus("idle");
    }
  }

  checkWifi();
  delay(10);
}
