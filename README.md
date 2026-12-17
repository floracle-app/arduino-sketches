<h1 align="center">Floracle</h1>
<p align="center"><b>Read your plant's mind.</b><br>An IoT-powered app that monitors plant health and predicts what your plants need.</p>

<p align="center">
<a href="https://github.com/floracle-app/floracle-">Mobile app repo</a> ·
<a href="https://github.com/floracle-app/floracle-api">API repo</a> ·
</p>

> CSC 490 Senior Project · Team: Darianne Ramos, Kathleen (Katie) Wims, Sahil Kamal, Muhammad Munim



# Floracle: Arduino Sensor Nodes

Firmware and tools for the hardware side of **Floracle**, a plant care system. Small ESP32 boards sit with the plants, measure soil and room conditions, and send readings over Wi-Fi to the Floracle backend. A phone app sets each board up over Bluetooth, so no Wi-Fi password is ever written into the code.

There are two kinds of sensor node:

| Node | Sketch | Placement | Measures |
|---|---|---|---|
| **Vessel** | [`vessel-sensor-pairing/`](vessel-sensor-pairing/vessel-sensor-pairing.ino) | One per plant pot | Soil moisture and soil temperature |
| **Zone** | [`zone-sensor-pairing/`](zone-sensor-pairing/zone-sensor-pairing.ino) | One per room or shelf | Air temperature, humidity and light. Shows an animated "oracle" face for how the zone's plants are doing |

These two sketches are the final project. Everything else in the repo supports them (test tools, simulators, database schema) or is an earlier prototype kept in [`archive/`](archive/).

## Contents

- [System overview](#system-overview)
- [Hardware](#hardware)
- [Wiring diagrams](#wiring-diagrams)
- [How a node works](#how-a-node-works)
- [Bluetooth setup protocol](#bluetooth-setup-protocol)
- [Data sent to the backend](#data-sent-to-the-backend)
- [Building and uploading](#building-and-uploading)
- [Testing without hardware](#testing-without-hardware)
- [Repository layout](#repository-layout)

## System overview

```mermaid
flowchart LR
    app["Phone app"]
    vessel["Vessel node<br/>soil moisture + temperature"]
    zone["Zone node<br/>temperature, humidity, light<br/>+ oracle face display"]
    api["Floracle backend API<br/>(not in this repo)"]
    db[("Supabase Postgres<br/>schema in sql/")]
    sims["simulators/"]
    seed["scripts/main.py<br/>Open Plantbook data"]

    app -- "Bluetooth: Wi-Fi login,<br/>backend URL, settings" --> vessel
    app -- "Bluetooth: Wi-Fi login,<br/>backend URL, settings" --> zone
    vessel -- "POST /api/vessels/update" --> api
    zone -- "POST /api/zones/update" --> api
    api -- "plant care status<br/>for the oracle face" --> zone
    api --> db
    sims -. "fake readings" .-> api
    seed -. "plant care ranges" .-> api
```

1. A new board advertises itself over Bluetooth Low Energy (BLE) as `Floracle-Vessel-XXXX` or `Floracle-Zone-XXXX`.
2. The phone app connects and sends the Wi-Fi name and password, the backend URL and the reading interval. The board saves them to flash, so it reconnects on its own after a power cut.
3. The board then takes a reading every few seconds (5 by default) and POSTs it as JSON. It identifies itself by its MAC address, so the backend knows which pot or room each reading belongs to.
4. About once a minute the zone node asks the backend how each plant in its zone is doing, and changes the oracle face's mood to match.

## Hardware

Both nodes use an **Arduino Nano ESP32** (board `arduino:esp32:nano_nora`), which has Wi-Fi and Bluetooth built in. Everything runs from the board's 3.3 V supply over USB-C.

| Node | Part | Connection | Purpose |
|---|---|---|---|
| Vessel | Capacitive soil moisture sensor | Analog, A0 | Soil moisture, turned into a percentage using a dry/wet calibration |
| Vessel | DS18B20 waterproof temperature probe | 1-Wire, D4 | Soil temperature |
| Vessel | 4.7 kΩ resistor | D4 to 3V3 | Pull-up that the 1-Wire bus needs |
| Zone | AHT20 (or AHT10) | I2C, A4/A5 | Air temperature and humidity |
| Zone | VEML7700 | I2C, A4/A5 | Light level in lux |
| Zone | Adafruit 1.69" 280×240 ST7789 display | SPI, D8 to D13 | Oracle face |

## Wiring diagrams

### Vessel node

![Vessel node wiring: soil moisture sensor on A0, DS18B20 on D4 with a 4.7 kΩ pull-up to 3V3](docs/diagrams/vessel-wiring.svg)

The moisture sensor and the temperature probe share the board's 3V3 and GND. The DS18B20's data line needs a 4.7 kΩ resistor to 3V3, because the 1-Wire bus is only ever pulled low by the devices on it.

### Zone node

![Zone node wiring: AHT20 and VEML7700 on I2C (A4, A5), ST7789 display on SPI (D8 to D13)](docs/diagrams/zone-wiring.svg)

The two I2C sensors share the same two wires (SDA and SCL). The board tells them apart by their fixed I2C addresses. The display uses SPI: CS on D10, RST on D9, DC on D8, SCK on D13 and SI on D11. These pins are set at the top of [`oracle_face.cpp`](zone-sensor-pairing/oracle_face.cpp).

A full Nano ESP32 pinout is in [`docs/nanoesp32-full-pinout.pdf`](docs/nanoesp32-full-pinout.pdf).

## How a node works

Each sketch has a detailed comment at the top explaining it. In short:

- **Sensor reading** runs in its own FreeRTOS task, so a slow sensor never blocks Bluetooth or Wi-Fi. Soil readings are averaged over several samples to smooth out noise.
- **Soil calibration (vessel):** a capacitive sensor gives a raw number that is higher when dry. The app measures it in dry and wet soil and sends both values (defaults `2650` dry and `925` wet). The board turns each reading into `moisturePercent` with those values. While the phone is connected the board streams the live raw reading, so the user can watch it during calibration.
- **Settings in flash:** Wi-Fi details, backend URL, interval, calibration and the pause setting survive a reboot (ESP32 `Preferences`). Wi-Fi details are only saved after a successful connection. If Wi-Fi drops, the board retries every 30 seconds.
- **School and work Wi-Fi:** if the app sends a username, the board connects with WPA2-Enterprise (PEAP + MsCHAPv2) instead of a normal password network.
- **Oracle face (zone):** the backend's reply to each reading includes the zone ID. About once a minute the board fetches the zone's vessels (`GET /api/vessels/zone/{zoneId}`) and each one's care status (`GET /api/vessels/{id}/status`), then picks a mood:

  | Mood | When |
  |---|---|
  | Thriving | Every metric of every plant is ideal |
  | Doing okay | Only light or humidity is off, a status is unknown, or there are no plants yet |
  | Needs care | One plant needs attention (soil moisture or temperature out of range) |
  | Urgent | Two or more plants need attention |

  If the backend can't be reached the face keeps its last mood. For testing, send `1` to `4` over Serial (115200 baud) to force a mood, and `z` to go back to the real one.

## Bluetooth setup protocol

Both nodes advertise one BLE service, `6f1a0001-5d0c-4c1e-9a52-3c6f1b7a0001`. Each setting is a characteristic whose UUID differs only in the first block (`6f1a00XX-...`). Apps scan by service UUID and tell the node types apart by the name prefix.

| Characteristic | UUID | Direction | Value |
|---|---|---|---|
| SSID | `6f1a0002` | app to board | Wi-Fi network name |
| PASS | `6f1a0003` | app to board | Wi-Fi password |
| COMMAND | `6f1a0004` | app to board | `1` connect, `2` disconnect, `3` forget all settings, `4` scan for Wi-Fi networks |
| STATUS | `6f1a0005` | board to app (notify) | `idle`, `connecting`, `connected <ip>` or `failed: <reason>` |
| USER | `6f1a0006` | app to board | Username, only for WPA2-Enterprise |
| DEVICE_ID | `6f1a0007` | board to app | MAC address, the same value sent as `sensorId` |
| DEVICE_TYPE | `6f1a0008` | board to app | `vessel` or `zone` |
| API_URL | `6f1a0009` | both | Backend base URL, e.g. `http://192.168.1.20:8080`. Must start with `http://` or `https://` |
| INTERVAL | `6f1a000a` | both | Seconds between readings, `5` to `3600` (default `5`) |
| CALIBRATION | `6f1a000b` | both | Vessel only. `dry,wet` raw readings, e.g. `2650,925`. Dry must be at least 200 above wet |
| RAW_SOIL | `6f1a000c` | board to app | Vessel only. Live raw soil reading, about twice a second |
| READINGS | `6f1a000d` | both | `1` sends readings, `0` pauses them (default `1`) |
| NETWORKS | `6f1a000e` | board to app | Wi-Fi scan results: a state line (`scanning`, `done` or `failed`), then one `<rssi>,<security>,<name>` line per network, strongest first |

Settings the board can read back (API_URL, INTERVAL, CALIBRATION, READINGS) show what it actually accepted. Invalid values are ignored.

## Data sent to the backend

Each reading is one JSON POST to the backend URL plus the node's path. `sensorId` is the board's MAC address.

Vessel, `POST /api/vessels/update`:

```json
{"sensorId": "AA:BB:CC:DD:EE:FF", "soilTemperature": 21.4, "rawMoisture": 1610, "moisturePercent": 60}
```

Zone, `POST /api/zones/update`:

```json
{"sensorId": "AA:BB:CC:DD:EE:FF", "ambientTemperature": 24.8, "ambientHumidity": 51.2, "lux": 8300.5}
```

## Building and uploading

1. In the Arduino IDE, install the **Arduino ESP32 Boards** package and select **Arduino Nano ESP32**.
2. Install these libraries from the Library Manager: ArduinoBLE, ArduinoJson, OneWire, DallasTemperature (vessel), Adafruit AHTX0, Adafruit VEML7700, Adafruit ST7735 and ST7789, Adafruit GFX (zone).
3. Open `vessel-sensor-pairing.ino` or `zone-sensor-pairing.ino` and upload. No secrets file is needed, since everything is set from the app.
4. Open the Serial Monitor at 115200 baud to watch the board connect and send readings.

## Testing without hardware

The `simulators/` scripts act like sensor nodes, so the backend can be tested without a board:

| Script | What it does |
|---|---|
| `vessel_sim.py`, `zone_sim.py` | Send one fake vessel or zone reading. Set the `url` inside `post()` first. Needs `requests` |
| `sensor_load_tester.py` | Sends 20 readings (half vessel, half zone), 4 at a time, and reports success rate, throughput and latency. Standard library only |

```
python simulators/sensor_load_tester.py http://localhost:8080
```

`scripts/main.py` fills the backend with plant care ranges. It fetches a plant from the Open Plantbook API and POSTs `{plantId, commonName, soilHumidityMax, soilHumidityMin}` to `<api>/plant/add`. It reads the Plantbook token as `SECRET` from a `.env` file, needs `requests` and `python-dotenv`, and saves the full record to `output.csv`. Run it from `scripts/`:

```
python main.py "chlorophytum comosum"                                    # fetch and print only
python main.py "chlorophytum comosum" --post --api http://localhost:8080
```

## Repository layout

| Folder | Purpose |
|---|---|
| `vessel-sensor-pairing/` | **Final** vessel (soil) node sketch |
| `zone-sensor-pairing/` | **Final** zone (ambient) node sketch, with the oracle face (`oracle_face.cpp`, art in `oracle_art.h`) |
| `bluetooth/`, `bluetooth-app/` | First BLE Wi-Fi setup sketch and the Expo (React Native) test app used to develop the setup protocol. The app needs a dev build on a real phone, since emulators have no Bluetooth |
| `moisture-temp/`, `moisture-temp-seesaw/`, `zone-data/` | Earlier standalone sensor sketches with Wi-Fi details set in `arduino_secrets.h` (see [`arduino_secrets.h.example`](arduino_secrets.h.example)) instead of over Bluetooth |
| `simulators/` | Fake sensor nodes and a load tester for the backend |
| `scripts/` | Plant data seeding script |
| `sql/` | Database schema and zip-code seed data |
| `docs/` | Wiring diagrams and the Nano ESP32 pinout |
| `archive/` | Prototypes and hardware tests: `environment-data/` (first analog moisture sketch), `sensor-setup/` and `farmingdale-login-test/` (school Wi-Fi tests), `onewire-pin-scan/` (finds which pin a DS18B20 is on) |
