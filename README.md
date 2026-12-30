---
title: SmartSense AI — IoT + AI Room Monitoring and Automation
version: 1.0
author: mohamederg25
email: mohamed.erguez@esprit.tn
repository: https://github.com/Ramezcherni/MIOT
branch: final-version
date: 2026-12-24
license: Not specified
stack: ESP32, PlatformIO, Wokwi, Mosquitto, Flask, Python, scikit-learn, MQTT
---

# SmartSense AI

Fullstack IoT project: room monitoring, automation and AI-assisted supervision.
Local system with ESP32 firmware, MQTT broker, Flask backend, web dashboard and AI service.
Two ESP32 boards (simulated in Wokwi) talk only through a local Mosquitto MQTT
broker on the PC.

- Publisher: BME280 (temp/humidity/pressure), potentiometer, IR remote.
- Subscriber: LCD1602, green PWM lamp LED, red alert LED, servo door, buzzer.

Around the MQTT backbone: Flask server + web dashboard, AI service (collect →
train → model), optional ThingsBoard bridge, optional Firebase event log.

All AI code and artifacts live in `AI/`.

## Status

Implemented: 5 IoT scenarios, MQTT-only comms, Flask server, web dashboard,
AI pipeline (collect → train → model), ThingsBoard forwarder.
ThingsBoard needs your own device access token (none included).

## Architecture

```
Publisher (ESP32) ──MQTT──► Mosquitto (PC:1883) ──► Subscriber (ESP32)
                                 │
                                 ├──► Flask server + dashboard (:5000)
                                 ├──► AI service (AI/service.py)
                                 ├──► ThingsBoard bridge (optional)
                                 └──► Firebase (optional)
```

Publisher and Subscriber never talk directly or over HTTP. All inter-board traffic
goes through Mosquitto. Server, AI service and ThingsBoard bridge are separate
MQTT clients on the PC.

MQTT clients:

| Client | Client ID | Subscribes | Publishes |
|---|---|---|---|
| Publisher | `smartsense-publisher` | `command`, `ai` | `telemetry`, `alert` |
| Subscriber | `smartsense-subscriber` | `telemetry`, `command` | `status` (retained + LWT offline) |
| Flask server | `smartsense-serveur-*` | `telemetry`, `alert`, `status`, `ai` | `command`, `ai` |
| AI service | `smartsense-ia-*` | `telemetry`, `status` | `ai` |
| ThingsBoard bridge | `smartsense-tb-*` | `telemetry`, `status`, `alert`, `ai` | ThingsBoard `v1/devices/me/telemetry` |

## Hardware pins

See `PINS.txt` for full wiring.

Publisher: BME280 SDA D21 / SCL D22; potentiometer D34; IR receiver D27.
Subscriber: servo D14; buzzer D13; green LED (PWM) D25; red LED D26; LCD SDA D21 / SCL D22.

## Repository layout

| Path | Role |
|---|---|
| `Publisher/` | Publisher firmware, Wokwi diagram, BME280 custom chip |
| `Subscriber/` | Subscriber firmware, Wokwi diagram |
| `server.py` | Flask server: MQTT, API, Firebase log, dashboard backend |
| `templates/index.html` | Web dashboard |
| `AI/` | All AI code, data, model, report |
| `thingsboard/` | Optional ThingsBoard MQTT bridge + docs |
| `mosquitto/` | Broker config |
| `run.cmd` | Windows launcher |
| `PINS.txt` | GPIO wiring for real hardware |

## Prerequisites

- Windows 10/11 (launcher is `run.cmd`; Python works on Linux/macOS with path changes).
- Python 3.10+ and pip.
- VS Code with PlatformIO IDE and Wokwi for VS Code, or PlatformIO CLI.
- Mosquitto binaries in `tools/mosquitto/` (`mosquitto.exe`, `mosquitto_sub.exe`, `mosquitto_pub.exe`).
- Optional: Firebase service key, ThingsBoard account + token.

Install Python deps:

```bash
python -m pip install -r requirements.txt
```

## Run

### Quick (Windows)

Double-click `run.cmd`. It starts Mosquitto, server, AI service, optional ThingsBoard,
and opens the dashboard. Then start both Wokwi simulations.

### Manual

```bash
# Terminal 1
tools\mosquitto\mosquitto.exe -c mosquitto\mosquitto.conf

# Terminal 2
python server.py

# Terminal 3
python AI\service.py

# Terminal 4 (optional)
python thingsboard\forwarder.py
```

Dashboard: http://localhost:5000

### Build firmware

```bash
cd Publisher && pio run
cd ..\Subscriber && pio run
```

Start both Wokwi sims. Publisher logs `MQTT connecte`. Subscriber LCD shows `SmartSense AI`.

For real ESP32 boards: set `MQTT_HOST` to the PC IP and Wi-Fi credentials in both
`src/main.cpp`.

### Arduino IDE (real ESP32 hardware, `clim/`)

The `clim/emetteur` and `clim/recepteur` folders open directly in the Arduino IDE.

1. Install the ESP32 board package (Tools > Board > Boards Manager > "esp32").
2. Open `clim/emetteur/emetteur.ino` or `clim/recepteur/recepteur.ino`.
3. Install libraries:
   - emetteur: PubSubClient, ArduinoJson, Adafruit BME280 Library, Adafruit Unified Sensor
   - recepteur: PubSubClient, ArduinoJson, LiquidCrystal I2C
4. Select board "ESP32 Dev Module".
5. Edit `src/main.cpp`: set `WIFI_SSID`, `WIFI_PASS`, `MQTT_HOST`.
6. Upload both boards.

Current hardware config: SSID `adel`, password `98765431`, MQTT host `172.14.5.4`.

### Train the AI

After a few minutes of data collection:

```bash
python AI\train.py
```

The AI service hot-reloads the new model automatically. See section on AI workflow.

## Scenarios

| # | Scenario | Behaviour |
|---|---|---|
| 1 | Smart lighting | Pot sets brightness 0–100%; dashboard can override or return to pot |
| 2 | Remote lighting | The remote or dashboard turns the lamp ON/OFF |
| 3 | Vent / servo | Key 1 starts the clim and sets the servo to 30°; the potentiometer then moves the servo |
| 4 | Temperature control | BME280 + threshold → red LED + intermittent buzzer + alert |
| 5 | Combined control | Dashboard + MQTT commands, full status, charts, event log |
| 6 | AI temperature prediction | Predicts threshold exceedance within 60 s |
| 7 | AI temperature trend | Uses temperature history and threshold context |
| 8 | AI recommendations | Usage analysis + suggested settings; Apply button in dashboard |
| 9 | ThingsBoard second dashboard | Forwards local data + AI results to ThingsBoard |

Full details: `SCENARIOS.md`.

## AI workflow: collect first, train later

The AI service runs continuously and collects data into `AI/donnees_historiques.csv`.
With no model, it uses fallback rules. After `python AI\train.py`, a model bundle
`AI/modele_ia.joblib` is created and the service reloads it automatically.

Capabilities:

1. Temperature prediction — exceeds threshold within 60 s (fallback linear trend,
   then RandomForest).
2. Temperature supervision — trend and threshold context from collected history.
3. Automation recommendations — usage patterns, suggested commands.

Training thresholds: temperature needs ≥120 usable rows with ≥5 positive and ≥5
negative examples. Otherwise synthetic warm-up data is mixed in and the report says so.

Model version: 3. Reset data by renaming (not deleting) the CSV/model files and
restarting the service.

## Topics and payloads

Prefix: `smartsense/device01/`.

| Topic | Direction | Payload summary |
|---|---|---|
| `telemetry` | Publisher → all | device, node, uptime, temperature, humidity, pressure, pot, brightness, threshold, alert, ai_activity, ai_anomaly |
| `status` | Subscriber → server/AI/TB (retained + LWT) | device, node, status, mode, servo, door, light, brightness, pot_brightness, buzzer, alert, threshold, led, uptime |
| `alert` | Publisher → server/TB | device, alert, message, temperature, threshold, source |
| `command` | server/MQTT → Subscriber (and Publisher) | action payloads (see Commands) |
| `ai` | AI service → Publisher/server/TB | activity, anomaly, env_anomaly, temperature_prediction, recommendations, usage_stats, collecte, model, source, updated_at |

## Commands

Payloads on `smartsense/device01/command`:

| Action | Example | Notes |
|---|---|---|
| Light ON/OFF | `{"action":"light","value":true}` | manual override |
| Brightness 0–100% | `{"action":"brightness","value":75}` | PWM green LED |
| Brightness from pot | `{"action":"brightness_pot"}` | return control to pot |
| Door/servo angle | `{"action":"servo","angle":90}` | clamped 0–180 |
| Buzzer beep | `{"action":"buzzer"}` | 300 ms |
| Mode | `{"action":"mode","mode":"auto"}` | auto or manual |
| Threshold | `{"action":"set_threshold","value":28.5}` | 15–40 °C, 0.5 steps |

## Configuration

Server (`server.py`): `MQTT_HOST` (127.0.0.1), `MQTT_PORT` (1883), `HTTP_PORT`
(5000), `DEVICE_ID` (device01), `FIREBASE_CLE`, `FIREBASE_URL`, `FIREBASE_PATH`.

AI (`AI/config.py`): `SMARTSENSE_AI_DATA_DIR`, `MQTT_HOST`, `MQTT_PORT`, `DEVICE_ID`,
`AI_HORIZON_TEMPERATURE_S` (60), `AI_RECOMMANDATIONS_PERIODE_S` (5),
`AI_PUBLISH_PERIODE_S` (5). Constants: `FENETRE_MEMOIRE=1200`, `AI_VERSION=3`.

ThingsBoard (`thingsboard/forwarder.py`): `THINGSBOARD_HOST` (mqtt.eu.thingsboard.cloud),
`THINGSBOARD_PORT`, `THINGSBOARD_TLS`, `THINGSBOARD_TOKEN_PUBLISHER`,
`THINGSBOARD_TOKEN_SUBSCRIBER`, `THINGSBOARD_TOKEN` (legacy).

Firmware: `MQTT_HOST = "host.wokwi.internal"`, pins as in `PINS.txt`.

## Firebase

Server auto-detects service key: `FIREBASE_CLE` env, `firebase-cle.json`, or any
`*firebase-adminsdk*.json`. DB URL from `FIREBASE_URL` or `firebase-url.txt` or
built from project_id. Event path default `smartsense/evenements`. Recorded types:
alert, cmd, ai, systeme. Without Firebase, server runs in memory mode.

Never commit service keys. `.gitignore` excludes them.

## Troubleshooting (short)

- `Python introuvable` from run.cmd: install Python 3.10+, add to PATH.
- Mosquitto missing: install via winget or copy binaries to `tools/mosquitto/`.
- Port 1883 busy: broker already running; run.cmd reuses it.
- `BME280: NON`: check SDA D21/SCL D22; compile WASM if missing.
- LCD blank: address must be 0x27.
- LCD `NO DATA`: no telemetry for 15 s; start Publisher.
- AI panel stuck: start `python AI\service.py`.
- Model not loading: run `python AI\train.py`; check version 3.

Full troubleshooting tables: previous README history / `SCENARIOS.md`.

## Documentation

- `SCENARIOS.md` — scenarios, workflows, acceptance checks.
- `AI/README.md` — AI data, features, models, training, errors.
- `thingsboard/README.md` — ThingsBoard setup, keys, widgets.
- `Publisher/README.md`, `Subscriber/README.md` — board notes.
- `DESIGN.md` — dashboard visual design.
- `PINS.txt` — GPIO wiring for real hardware.

## Author

mohamederg25 (mohamed.erguez@esprit.tn)
Repository: https://github.com/Ramezcherni/MIOT (branch final-version)
