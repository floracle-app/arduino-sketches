#include <WiFi.h>
#include <HTTPClient.h>


const int port = <PORT>; 

const char* ssid     = "<ssid>";
const char* password = "<password";
const char* url = "http://<base url>/zone/update";

int sensor_val;
//These are unique for each sensor - would like to add a calibrate button yo calculate these values
const int DRY_VAL = 2615;
const int WET_VAL = 910;

const int SAMPLES = 64;

#define SENSOR_IN A0

void setup() {
  // Open Serial Monitor
  Serial.begin(115200);

  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
  }
}

//get average to smooth out data 
int readSmooth(int pin){
  long sum = 0;
  for(int i = 0; i < SAMPLES; i++){
    sum += analogRead(pin);
    delayMicroseconds(150);
  }
  return sum / SAMPLES;
}

//Send data to endpoint
void sendPostRequest(String payload) {
  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;
    http.begin(url); 
    http.addHeader("Content-Type", "application/json");
    int httpResponseCode = http.POST(payload);
    http.end();
  }
}

void loop() {
  // read sensor
  sensor_val = readSmooth(SENSOR_IN);
  // print to serial monitor
  Serial.println(sensor_val);
  //convert to percentage
  int moisturePercent = map(sensor_val, DRY_VAL, WET_VAL, 0, 100);
  moisturePercent = constrain(moisturePercent, 0, 100);
  //generate Json Payload
  char buffer[128];
  snprintf(buffer, sizeof(buffer), "{\"zoneId\":1,\"sensorId\":1,\"rawValue\":%d, \"convertedValue\":%d}",sensor_val, moisturePercent);
  //Send data
  sendPostRequest(buffer);
  delay(500);
}

