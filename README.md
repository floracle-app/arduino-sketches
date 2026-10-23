# Arduino Sketches (Floracle)

ESP32 sketches that read soil and ambient sensors and POST readings to the Floracle backend, a BLE Wi-Fi setup sketch with a test phone app, plus Python helper scripts and SQL for the database. The backend API is not in this repo.

## Layout

| Folder | Purpose |
|---|---|
| `environment-data/` | Analog capacitive soil moisture sensor sketch |
| `moisture-temp/` | Soil node: Adafruit seesaw I2C moisture + DS18B20 temperature (standard ESP32 DevKit pins) |
| `moisture-temp-seesaw/` | Soil node variant: seesaw sensor only, no DS18B20 |
| `zone-data/` | Ambient node: AHT10/AHT20 temperature and humidity + VEML7700 light (lux) |
| `bluetooth/` | Arduino Nano ESP32 sketch that receives Wi-Fi credentials over BLE |
| `bluetooth-app/` | Expo (React Native) test app that sends Wi-Fi credentials to the `bluetooth/` sketch |
| `sensor-setup/`, `farmindale-login-test/` | WPA2-Enterprise (school Wi-Fi) connection tests |
| `scripts/` | Seeds plant data from Open Plantbook into the backend |
| `simulators/` | Fake sensor nodes for testing the backend without hardware |
| `sql/` | Postgres schema and zip-code seed data |

## Wi-Fi secrets for sketches

Sketches that connect to Wi-Fi include a gitignored `arduino_secrets.h`. Copy `environment-data/arduino_secrets.h.example` into the sketch folder and fill in your values (`port`, `ssid`, `password`, `url`). WPA2-Enterprise sketches also need `username`.

## Sensor payloads

Soil nodes (`moisture-temp`, `moisture-temp-seesaw`):

```json
{"sensorId": "AA:BB:CC:DD:EE:FF", "soilTemperature": 21.4, "rawMoisture": 612, "moisturePercent": 41}
```

Ambient node (`zone-data`):

```json
{"sensorId": "AA:BB:CC:DD:EE:FF", "ambientTemperature": 24.8, "ambientHumidity": 51.2, "lux": 8300.5}
```

`sensorId` is the board's MAC address. Each sketch builds its JSON in `serializeSensorData`.

## Bluetooth Wi-Fi setup

`bluetooth/bluetooth.ino` (board `arduino:esp32:nano_nora`) advertises as `NanoESP32`. A phone writes the SSID, password and an optional username (WPA2-Enterprise) over BLE, then sends a connect command. The board joins Wi-Fi and reports progress through a notifying status characteristic.

| Characteristic | UUID | Direction | Value |
|---|---|---|---|
| SSID | `6f1a0002-5d0c-4c1e-9a52-3c6f1b7a0001` | app to board | Network name |
| PASS | `6f1a0003-...` | app to board | Password |
| USER | `6f1a0006-...` | app to board | Username, enterprise only |
| COMMAND | `6f1a0004-...` | app to board | `1` connect, `2` disconnect |
| STATUS | `6f1a0005-...` | board to app | `idle`, `connecting`, `connected <ip>`, or a failure message |

Keep the UUIDs in `bluetooth.ino` and `bluetooth-app/src/ble.ts` in sync.

Not done yet: the board does not send readings after joining Wi-Fi, and it does not expose its MAC address over BLE. The WPA2-Enterprise path is untested on a real school network.

### Test app

`bluetooth-app/` uses `react-native-ble-plx`, which needs a dev build (Expo Go will not work) and a real phone, since emulators have no Bluetooth.

```
cd bluetooth-app
npm install
npm run android
```

## Simulator scripts

`simulators/vessel_sim.py` mimics a soil node and `simulators/zone_sim.py` mimics an ambient node. Each sends one POST using `requests`, so you can test the backend without hardware.

Both scripts hardcode a placeholder `url` inside `post()`. Replace it with your endpoint before running (the soil and ambient nodes post to different routes; check the backend). Each script picks a random `sensorId` from a short list of fake MAC addresses.

```
pip install requests
python simulators/vessel_sim.py
python simulators/zone_sim.py
```

A successful (HTTP 200) response is printed; otherwise the status code is printed. Both scripts call `post()` once, so wrap the call in a loop to send repeated readings.

If you change a payload in a sketch's `serializeSensorData`, update the matching simulator.

## Plant seeding script

`scripts/main.py` fetches a plant from the Open Plantbook API and POSTs `{plantId, commonName, soilHumidityMax, soilHumidityMin}` to `<api>/plant/add`. It reads the Plantbook token as `SECRET` from a `.env` file and needs `requests` and `python-dotenv`. Run it from the `scripts/` directory.
