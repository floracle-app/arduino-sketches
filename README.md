# Arduino Sketches (Floracle)

ESP32 sketches that read soil and ambient sensors and POST readings to the Floracle backend, a BLE Wi-Fi setup sketch with a test phone app, plus Python helper scripts and SQL for the database. The backend API is not in this repo.

## Layout

Final sketches are `vessel-sensor-pairing/` (soil node) and `zone-sensor-pairing/` (ambient node with the oracle face display). The other sketches are earlier standalone versions or hardware tests.

| Folder | Purpose |
|---|---|
| `vessel-sensor-pairing/` | **Final** soil node with BLE Wi-Fi setup built in (advertises as `Floracle-Vessel-XXXX`). Settings persist in flash |
| `zone-sensor-pairing/` | **Final** ambient node with BLE Wi-Fi setup and the oracle face display (advertises as `Floracle-Zone-XXXX`). Settings persist in flash |
| `moisture-temp/` | Soil node: Adafruit seesaw I2C moisture + DS18B20 temperature (standard ESP32 DevKit pins) |
| `moisture-temp-seesaw/` | Soil node variant: seesaw sensor only, no DS18B20 |
| `zone-data/` | Ambient node: AHT10/AHT20 temperature and humidity + VEML7700 light (lux) |
| `bluetooth/` | Arduino Nano ESP32 sketch that receives Wi-Fi credentials over BLE |
| `bluetooth-app/` | Expo (React Native) test app that sends Wi-Fi credentials to the `bluetooth/` sketch |
| `scripts/` | Seeds plant data from Open Plantbook into the backend |
| `simulators/` | Fake sensor nodes for testing the backend without hardware |
| `sql/` | Postgres schema and zip-code seed data |
| `docs/` | Arduino Nano ESP32 full pinout |
| `archive/` | Early prototypes and hardware tests, kept for reference: `environment-data/` (analog soil moisture), `sensor-setup/` and `farmingdale-login-test/` (WPA2-Enterprise school Wi-Fi tests), `onewire-pin-scan/` (finds which Nano ESP32 pin a DS18B20 is on) |

## Wi-Fi secrets for sketches

Sketches that connect to Wi-Fi include a gitignored `arduino_secrets.h`. Copy `arduino_secrets.h.example` from the repo root into the sketch folder and fill in your values (`port`, `ssid`, `password`, `url`). WPA2-Enterprise sketches also need `username`.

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

The WPA2-Enterprise path is untested on a real school network.

### Pairing sketches (`vessel-sensor-pairing/`, `zone-sensor-pairing/`)

These use the same service and characteristics as above, plus three more. They also read their sensors and POST readings once Wi-Fi and the backend URL are set.

| Characteristic | UUID | Direction | Value |
|---|---|---|---|
| COMMAND | `6f1a0004-...` | app to board | `1` connect, `2` disconnect, `3` forget saved Wi-Fi and URL |
| DEVICE_ID | `6f1a0007-...` | board to app | MAC address, the same value sent as `sensorId` |
| DEVICE_TYPE | `6f1a0008-...` | board to app | `vessel` or `zone` |
| API_URL | `6f1a0009-...` | both | Backend base URL, e.g. `http://192.168.1.20:8080`. Must start with `http://` or `https://`; a trailing slash is removed. Read it back to confirm what the board accepted |
| INTERVAL | `6f1a000a-...` | both | Seconds between readings as text, `5` to `3600` (default `5`). Out-of-range or non-numeric values are ignored. Read it back to confirm. Saved to flash, and erased by command `3` |

- The wait between readings is checked every second, so a new INTERVAL takes effect within about a second. The actual period is the interval plus the time a reading takes (about a second for the vessel sketch).
- The board POSTs to the base URL plus `/api/vessels/update` (vessel) or `/api/zones/update` (zone).
- Wi-Fi settings are saved only after a successful connection. The URL is saved when written. The board rejoins Wi-Fi on boot and, if that fails, retries every 30 seconds.
- Scan by service UUID and tell the types apart by the advertised name prefix (`Floracle-Vessel-` or `Floracle-Zone-`).
- These sketches need no `arduino_secrets.h`. They are written for the Nano ESP32 (`arduino:esp32:nano_nora`) like `bluetooth/`. The vessel sketch's pins are defined at the top of the file (`SOIL_PIN` for the analog moisture sensor, `ONEWIRE_PIN` = `D4` for the DS18B20); the zone sketch reads an AHT10/AHT20 and a VEML7700 over I2C.
- `esp_read_mac` gives the sensor ID without starting Wi-Fi.
- The zone sketch also drives the oracle face on an ST7789 display (CS D10, RST D9, DC D8, SCK D13, SI D11). It takes its zone ID from the reply to each reading, and about once a minute calls `GET /api/vessels/zone/{zoneId}` and `GET /api/vessels/{id}/status` for each vessel. Two or more plants with `ATTENTION_NEEDED` show "Urgent", one shows "Needs care", only light or humidity off (or unknown) shows "Doing okay", and all ideal shows "Thriving". Rules and a Serial test mode are described at the top of the sketch. Its `oracle_art.h` holds the face art generated from `The_Oracle.png`.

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

`scripts/main.py` fetches a plant from the Open Plantbook API and POSTs `{plantId, commonName, soilHumidityMax, soilHumidityMin}` to `<api>/plant/add`. It reads the Plantbook token as `SECRET` from a `.env` file and needs `requests` and `python-dotenv`. It also writes the full Plantbook record to `output.csv`. Run it from the `scripts/` directory:

```
python main.py "chlorophytum comosum"                                # fetch and print only
python main.py "chlorophytum comosum" --post --api http://localhost:8080
```
