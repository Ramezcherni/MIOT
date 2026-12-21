# SmartSense AI — IoT + AI Room Monitoring and Automation

SmartSense AI is a local IoT system for room monitoring, automation and AI-assisted
supervision. Two ESP32 boards simulated in Wokwi communicate **only through a local
Mosquitto MQTT broker** on the PC:

- **Publisher** reads the room: BME280 (temperature, humidity, pressure), PIR motion
  sensor and a potentiometer (lamp brightness).
- **Subscriber** acts and displays: LCD1602, green PWM lamp LED, red alert LED, servo
  door and buzzer.

Around this local MQTT backbone, the project adds:

- **Flask server + web dashboard** (`server.py`, `templates/index.html`) with live
  monitoring, controls, charts, alerts and an **AI panel** showing temperature
  prediction, motion anomaly status and automation recommendations.
- **AI service** (`AI/service.py`) that collects real data first, then publishes
  temperature prediction, motion anomaly detection and intelligent automation
  recommendations on `smartsense/device01/ai`.
- **AI training script** (`AI/train.py`) that trains models on the collected history
  and produces `AI/modele_ia.joblib` and `AI/rapport_entrainement.txt`.
- **Optional ThingsBoard bridge** (`thingsboard/forwarder.py`) that republishes the
  local MQTT data and AI results to a ThingsBoard device for a second dashboard.
- **Optional Firebase event log** for alerts, commands, AI events and system events.
  The server still works in memory-only mode without Firebase.

All AI-related code and artifacts live in the **`AI/`** folder.

> **Status:** the 5 IoT scenarios, MQTT-only communication, Flask server, web
> dashboard, AI pipeline (collect → train → model) and ThingsBoard forwarder are
> implemented. A personal ThingsBoard access token is required to push to your
> ThingsBoard instance; no real token is included in the repository.

---

## Table of contents

1. [Architecture](#1-architecture)
2. [Project status](#2-project-status)
3. [Hardware and Wokwi circuits](#3-hardware-and-wokwi-circuits)
4. [Repository structure](#4-repository-structure)
5. [Prerequisites](#5-prerequisites)
6. [How to run](#6-how-to-run)
7. [Scenarios and workflow](#7-scenarios-and-workflow)
8. [AI workflow: collect first, train later](#8-ai-workflow-collect-first-train-later)
9. [Web dashboard and AI prediction](#9-web-dashboard-and-ai-prediction)
10. [ThingsBoard second dashboard](#10-thingsboard-second-dashboard)
11. [MQTT topics and payloads](#11-mqtt-topics-and-payloads)
12. [Commands](#12-commands)
13. [Device behaviour and safety rules](#13-device-behaviour-and-safety-rules)
14. [Configuration and environment variables](#14-configuration-and-environment-variables)
15. [Firebase storage](#15-firebase-storage)
16. [Verification checklist](#16-verification-checklist)
17. [Possible errors and troubleshooting](#17-possible-errors-and-troubleshooting)
18. [Contributors and credits](#18-contributors-and-credits)

Related documentation:

- **`SCENARIOS.md`** — detailed scenario-by-scenario workflow and acceptance checks.
- **`AI/README.md`** — AI data collection, features, models, training and AI errors.
- **`thingsboard/README.md`** — ThingsBoard setup, forwarding keys and widget guide.
- **`Publisher/README.md`**, **`Subscriber/README.md`** — board-specific notes.
- **`DESIGN.md`** — dashboard visual design rules.

---

## 1. Architecture

```
┌──────────────────────────────────────────────────────────────┐
│ Publisher (ESP32 / Wokwi)                                    │
│ BME280 (I2C 21/22) · PIR (D32) · potentiometer (D34)         │
│ Publishes: telemetry (2 s + on change), alert (on change)    │
│ Subscribes: command (set_threshold), ai (activity/anomaly)   │
└───────────────────────────┬──────────────────────────────────┘
                            │ MQTT only
                            ▼
┌──────────────────────────────────────────────────────────────┐
│ Mosquitto local broker — PC port 1883                        │
│ topics: smartsense/device01/telemetry | alert | status       │
│         smartsense/device01/command | ai                     │
└───────┬───────────────────┬───────────────────┬──────────────┘
        │                   │                   │
        ▼                   ▼                   ▼
┌───────────────┐  ┌────────────────┐  ┌───────────────────────┐
│ Subscriber    │  │ Flask server   │  │ AI service            │
│ ESP32 / Wokwi │  │ server.py      │  │ AI/service.py         │
│ LCD, servo,   │  │ + dashboard    │  │ collect CSV + predict │
│ LEDs, buzzer  │  │ web :5000      │  │ publish topic ai      │
└───────────────┘  └───────┬────────┘  └──────────┬────────────┘
                           │                      │
                           ▼                      ▼
                     Firebase (optional)    ThingsBoard (optional)
                                            thingsboard/forwarder.py
                                            MQTT v1/devices/me/telemetry
```

**Communication rule:** Publisher and Subscriber never call each other directly and
never use HTTP between boards. Everything between them goes through Mosquitto MQTT.
The server, AI service and ThingsBoard bridge are separate MQTT clients on the PC.

MQTT clients:

| Client | Default client ID | Subscribes | Publishes |
| --- | --- | --- | --- |
| Publisher | `smartsense-publisher` | `command`, `ai` | `telemetry`, `alert` |
| Subscriber | `smartsense-subscriber` | `telemetry`, `command` | `status` (retained + LWT offline) |
| Flask server | `smartsense-serveur-xxxxxx` | `telemetry`, `alert`, `status`, `ai` | `command`, `ai` (dashboard simulation) |
| AI service | `smartsense-ia-xxxxx` | `telemetry`, `status` | `ai` (full AI payload) |
| ThingsBoard bridge | `smartsense-tb-...` | `telemetry`, `status`, `alert`, `ai` | ThingsBoard `v1/devices/me/telemetry` + `attributes` |

---

## 2. Project status

| Part | Status | Files |
| --- | --- | --- |
| Local Mosquitto broker | Done | `mosquitto/mosquitto.conf`, `tools/mosquitto/` |
| Publisher firmware (BME280, PIR, pot, threshold, AI alerts) | Done, builds with PlatformIO | `Publisher/src/main.cpp` |
| Subscriber firmware (LCD, servo, green/red LEDs, buzzer) | Done, builds with PlatformIO | `Subscriber/src/main.cpp` |
| Wokwi diagrams + custom BME280 chip | Done | `Publisher/diagram.json`, `Subscriber/diagram.json`, `Publisher/bme280.chip.*` |
| Flask server on local Mosquitto + dashboard | Done | `server.py`, `templates/index.html` |
| Dashboard AI prediction / motion anomaly / recommendations panel | Done | `templates/index.html` |
| AI service — data collection + fallback rules + model mode | Done | `AI/service.py`, `AI/config.py`, `AI/features.py`, `AI/recommandations.py` |
| AI training (temperature model, motion baseline, legacy activity/env models) | Done | `AI/train.py` |
| AI reports and archived v1 artifacts | Done | `AI/rapport_entrainement.txt` (generated), `AI/archive/` |
| ThingsBoard forwarder + setup guide | Done (needs your ThingsBoard token) | `thingsboard/forwarder.py`, `thingsboard/README.md` |
| Firebase event history | Optional, done when a service key is present | `server.py` |
| `run.cmd` one-click launcher (Windows) | Done | `run.cmd` |

---

## 3. Hardware and Wokwi circuits

The project brief hardware: 2 × ESP32, 1 × LCD1602 I2C, 1 × potentiometer,
1 × BME280, 1 × SG90 servo, 2 × LEDs (green + red), 1 × PIR sensor,
1 × active buzzer.

### Publisher — sensor node

| Component | Pin | Notes |
| --- | --- | --- |
| BME280 | I2C SDA 21, SCL 22 | Wokwi custom chip address `0x77`; firmware also tries `0x76` for real modules |
| PIR motion sensor | D32 | HIGH = motion |
| Potentiometer | D34 | Sets lamp brightness 0–100 % (analog 0–4095 mapped to 0–100) |

Publisher behaviour in short: reads BME280 every second; publishes telemetry every
2 s and immediately on motion/brightness change; compares temperature with the
configurable threshold (default 30 °C, range 15–40 °C, 0.5 °C steps); publishes
`alert` on change (`high_temperature`, `ai_anomaly`, `cleared`). Its MQTT receive
buffer is **4096 bytes** so it can receive the full extended AI payload, even though
it only uses `activity` and `anomaly`.

### Subscriber — actuator and display node

| Component | Pin | Notes |
| --- | --- | --- |
| LCD1602 I2C | I2C SDA 21, SCL 22 | Address `0x27` |
| Servo (door) | D14 | 0° closed / 90° automatic open; 0–180° allowed by command |
| Green LED (smart lamp) | D25 | PWM brightness 0–100 % |
| Red LED (alert) | D26 | ON for temperature or AI alert |
| Buzzer | D13 | Intermittent 400 ms ON / 400 ms OFF during alert; 300 ms manual beep |

Subscriber behaviour in short: subscribes to `telemetry` and `command`; rotates 4
LCD pages every 3 s; in **auto** mode PIR motion turns the lamp ON at the current
brightness and opens the door, both returning to rest after **5 s** without motion;
red LED and buzzer react to an active alert in both auto and manual modes. If no
telemetry arrives for 15 s, auto mode turns off the lamp, closes the door and the
LCD shows `NO DATA`. Publishes retained `status` with a last-will `offline` message.

### BME280 in Wokwi

Wokwi has no built-in BME280. The project uses the custom chip from
<https://wokwi.com/projects/384551793916382209>. Files:
`Publisher/bme280.chip.json`, `Publisher/bme280.chip.c`, `Publisher/bme280.chip.wasm`,
`Publisher/wokwi-api.h`. In simulation, click the sensor to move temperature,
humidity and pressure sliders.

If the WASM file is missing, compile it from `Publisher/`:

```bash
wokwi-cli chip compile bme280.chip.c
```

---

## 4. Repository structure

| Path | Role |
| --- | --- |
| `Publisher/` | Publisher ESP32 firmware, Wokwi diagram and BME280 custom chip |
| `Publisher/src/main.cpp` | Publisher firmware (sensors, telemetry, threshold, alerts) |
| `Publisher/diagram.json` | Wokwi circuit for the sensor node |
| `Subscriber/` | Subscriber ESP32 firmware and Wokwi diagram |
| `Subscriber/src/main.cpp` | Subscriber firmware (auto/manual actuators, LCD, status) |
| `server.py` | Flask server: MQTT, API, Firebase event log, dashboard backend |
| `templates/index.html` | Web dashboard (monitoring, controls, charts, AI panel) |
| `AI/` | All AI code, data, model, report and archive |
| `AI/config.py` | Shared AI constants, paths, MQTT topics and env settings |
| `AI/features.py` | Feature extraction, predictions, motion anomaly logic |
| `AI/recommandations.py` | Automation usage analysis and recommendations |
| `AI/service.py` | Live MQTT AI service: collect, fallback rules, model hot-reload |
| `AI/train.py` | Train temperature model, motion baseline, legacy activity/env models |
| `AI/donnees_capteurs.csv` | Synthetic 2500-row activity dataset for the legacy activity classifier |
| `AI/donnees_historiques.csv` | Real telemetry/status history (created by `AI/service.py`) |
| `AI/evenements_mouvement.csv` | Real PIR motion events (created by `AI/service.py`) |
| `AI/modele_ia.joblib` | Trained model bundle v3 (created by `AI/train.py`) |
| `AI/rapport_entrainement.txt` | Training report (created by `AI/train.py`) |
| `AI/archive/` | Archived v1 model/report, kept for reference |
| `thingsboard/` | Optional ThingsBoard MQTT bridge + setup documentation |
| `mosquitto/mosquitto.conf` | Local MQTT broker configuration |
| `tools/mosquitto/` | Mosquitto binaries and clients (not in Git, local install) |
| `run.cmd` | Windows launcher: broker, server, AI, optional ThingsBoard, browser |
| `requirements.txt` | Python dependencies |
| `README.md` | This document |
| `SCENARIOS.md` | Detailed scenarios, workflows and acceptance checks |
| `DESIGN.md` | Dashboard visual design specification |
| `cerveau.js` | Old Node middleware from an earlier project version; not used |

---

## 5. Prerequisites

- **Windows 10/11** (the convenience launcher is `run.cmd`; Python commands also work
  on Linux/macOS with paths adjusted).
- **Python 3.10 or newer** (tested with Python 3.13) and `pip`.
- **VS Code** with the **PlatformIO IDE** and **Wokwi for VS Code** extensions, or
  PlatformIO CLI (`pio`) plus Wokwi simulation.
- **Mosquitto** binaries in `tools/mosquitto/`:
  - install with `winget install EclipseFoundation.Mosquitto` and copy
    `mosquitto.exe`, `mosquitto_sub.exe`, `mosquitto_pub.exe` into `tools/mosquitto/`,
    or
  - extract the Mosquitto installer with 7-Zip and copy the binaries there.
- **Optional Firebase** service account JSON and Realtime Database URL.
- **Optional ThingsBoard** account (cloud or local server) and a device access token.
- Windows firewall must allow Wokwi / Wokwigw to reach the PC on port 1883 if needed.

Python packages (`requirements.txt`):

```text
flask>=3.0
paho-mqtt>=2.0
firebase-admin>=6.0
scikit-learn>=1.3
pandas>=2.0
numpy>=1.24
joblib>=1.3
```

Install manually:

```bash
python -m pip install -r requirements.txt
```

---

## 6. How to run

### 6.1 Quick start on Windows

Double-click **`run.cmd`** in the project root. It:

1. Checks Python and required Python packages (installs `requirements.txt` if any
   are missing).
2. Starts local Mosquitto on port 1883 (or reuses a broker already listening there).
3. Warns if `Publisher/bme280.chip.wasm` is missing.
4. Explains that AI starts in **collect mode** if no model exists, and that you can
   train later with `python AI\train.py`.
5. Opens three console windows:
   - **SmartSense - Serveur** (`python server.py`) → <http://localhost:5000>
   - **SmartSense - IA** (`python AI\service.py`) → collects data and publishes AI
   - **SmartSense - Mosquitto** (unless a broker was already running)
6. Starts **SmartSense - ThingsBoard** (`python thingsboard\forwarder.py`) only if
   both Publisher/Subscriber tokens are configured (two token files or both env
   variables), or if a legacy single token is configured.
7. Opens the dashboard in the default browser.

Then start the two Wokwi simulations in VS Code (section 6.3). Closing the console
windows stops the broker, server, AI service and optional bridge.

### 6.2 Manual start

Open separate terminals from the project root.

**Terminal 1 — Mosquitto broker:**

```bash
tools\mosquitto\mosquitto.exe -c mosquitto\mosquitto.conf
```

Expected: `Opening ipv4 listen socket on 0.0.0.0:1883`.

Quick broker test:

```bash
tools\mosquitto\mosquitto_sub.exe -h localhost -t smartsense/test
tools\mosquitto\mosquitto_pub.exe -h localhost -t smartsense/test -m hello
```

**Terminal 2 — Flask server and dashboard:**

```bash
python server.py
```

Open <http://localhost:5000>. The dashboard updates every 1.5 s.

**Terminal 3 — AI service (collect + predictions):**

```bash
python AI\service.py
```

It creates `AI\donnees_historiques.csv` and `AI\evenements_mouvement.csv` if needed,
starts collecting immediately, publishes fallback AI results, and reloads the model
automatically when a new `AI\modele_ia.joblib` is trained.

**Terminal 4 — optional ThingsBoard bridge:**

```bash
python thingsboard\forwarder.py
```

Requires a token (see section 10 and `thingsboard/README.md`).

### 6.3 Build and run the Wokwi simulations

Build both firmwares (PlatformIO CLI from each folder, or VS Code **Build**):

```bash
cd Publisher
pio run

cd ..\Subscriber
pio run
```

Expected: `[SUCCESS]` for both; outputs in `.pio/build/esp32dev/firmware.bin` and
`firmware.elf`. `wokwi.toml` points to those files.

Run the two boards side by side:

1. Open the `Publisher/` folder in one VS Code window and `Subscriber/` in a second
   window (or open separate Wokwi simulator tabs as supported by your setup).
2. In each window press `F1` → **Wokwi: Start Simulator**.
3. Publisher serial monitor should show Wi-Fi, an IP, `Connexion MQTT
   host.wokwi.internal...`, `MQTT connecte`, `Abonne a ai`.
4. Subscriber serial monitor should show Wi-Fi, an IP, `MQTT connecte`, `Abonne a
   telemetry et command`, and the LCD shows `SmartSense AI`.

Client IDs are distinct (`smartsense-publisher`, `smartsense-subscriber`), so both
boards can stay connected. `host.wokwi.internal` reaches the PC through the Wokwi
gateway. If it does not resolve:

- Confirm Mosquitto is listening on port 1883.
- In both `wokwi.toml` files, uncomment the `[net] gateway = "ws://localhost:9011"`
  lines, download `wokwigw` from <https://github.com/wokwi/wokwigw/releases>, run it,
  and restart the simulations.
- On real ESP32 boards, change `MQTT_HOST` in both `src/main.cpp` files to the PC IP
  address and set your Wi-Fi SSID/password in the firmware.

Watch all device topics from the PC:

```bash
tools\mosquitto\mosquitto_sub.exe -h localhost -t "smartsense/device01/#" -v
```

You should see `telemetry` every 2 s, retained `status`, `ai` payloads, and `alert`
messages on change.

### 6.4 Train the AI after collecting data

Normal automation runs while the AI service collects data. After some minutes:

```bash
python AI\train.py
```

- With enough real data, models train on the collected history.
- With too little real data, training mixes synthetic warm-up data with real data and
  clearly says so in `AI\rapport_entrainement.txt`.
- The AI service detects the new model and switches from fallback rules to model mode
  automatically. No restart is needed.

See section 8 and `AI/README.md` for thresholds, features and report details.

### 6.5 Run only the legacy activity dataset check (optional)

`AI/donnees_capteurs.csv` contains 2500 synthetic rows used for the legacy
activity/environment models bundled with the new models. It is not the collection
file; real collection goes to `AI/donnees_historiques.csv`.

---

## 7. Scenarios and workflow

Full details, steps and acceptance checks are in **`SCENARIOS.md`**. Summary:

| # | Scenario | Main behaviour | Where to see it |
| --- | --- | --- | --- |
| 1 | Smart lighting | Potentiometer sets brightness 0–100 %; dashboard can turn lamp ON/OFF, set brightness or return control to pot | LCD page 1, green LED PWM, dashboard |
| 2 | Motion lighting | PIR turns lamp ON at pot brightness; OFF 5 s after motion ends | LCD page 1, dashboard |
| 3 | Automatic door | PIR opens servo to 90°; closes 5 s after motion ends | LCD page 2, servo, dashboard |
| 4 | Temperature control | BME280 + configurable threshold → red LED + intermittent buzzer, alert | LCD page 3, dashboard, `alert` topic |
| 5 | Combined control | Dashboard + MQTT commands, full status, charts, event log, LCD summary page | LCD page 4, dashboard |
| 6 | AI temperature prediction | Predicts whether temperature will exceed threshold within 60 s; initially fallback linear rule, then trained model | Dashboard AI panel, ThingsBoard keys, `ai` topic |
| 7 | AI motion anomaly | Flags unusual PIR time-of-day patterns or bursts; raises `ai_anomaly` alert | Dashboard AI panel, red LED/buzzer/LCD alert, `ai` topic |
| 8 | AI automation recommendations | Analyses lamp/door/threshold/mode usage and suggests settings; dashboard can apply a suggested command | Dashboard AI panel, ThingsBoard keys |
| 9 | ThingsBoard second dashboard | Forwards local telemetry, status, alerts and full AI results to ThingsBoard over MQTT | ThingsBoard device telemetry and widgets |

Typical end-to-end workflow:

```
1. run.cmd (Mosquitto + server + AI service [+ ThingsBoard if token])
2. Start Wokwi Publisher and Subscriber
3. Normal automation runs; AI service collects real history in AI/*.csv
4. After enough data: python AI\train.py
5. AI service hot-reloads model; dashboard/ThingsBoard show model predictions
```

The normal five automation scenarios do **not** require the AI model to exist. The
AI service always collects data and publishes fallback predictions; training upgrades
the predictions when data is sufficient.

---

## 8. AI workflow: collect first, train later

All AI files are in **`AI/`**. Detailed documentation is in **`AI/README.md`**.

### 8.1 Three AI capabilities

1. **Temperature prediction** (`temperature_prediction`)
   - Predicts whether temperature will exceed the current threshold within the
     horizon (default **60 s**).
   - Inputs include current temperature/humidity/pressure, threshold margin, recent
     deltas/rolling mean/std, trend per minute, hour, motion and brightness.
   - Before training: linear-trend heuristic (fallback) and probability estimate.
   - After training: RandomForest classifier (`temperature_model`) with metrics in
     `AI/rapport_entrainement.txt`.
   - Informational: it is displayed and forwarded, and does not by itself trigger
     the alert. The normal `high_temperature` rule remains the alert trigger.

2. **Motion anomaly detection** (`motion_anomaly`)
   - Learns the hourly PIR profile and burst rhythm from `AI/evenements_mouvement.csv`.
   - Before training: heuristic: night hours `23–06` or more than 3 PIR rising edges
     within 60 s are considered unusual.
   - After training: compares the current hour to learned history and checks bursts
     against the learned limit.
   - When detected, `motion_anomaly.detected = true`, global `anomaly = true`, and the
     Publisher turns it into an `ai_anomaly` alert (red LED, buzzer, LCD alert).
   - Detection state is held for 15 s by default (`AI_MOTION_ANOMALY_HOLD_S`).

3. **Intelligent automation recommendations** (`recommendations`)
   - Works from the collected telemetry + status window; no heavy model needed.
   - Detects patterns such as manual mode majority, lamp ON without motion, high
     brightness, door open without motion, frequent threshold exceedance, or
     threshold higher than necessary.
   - Each recommendation includes priority, title, message and an optional `commande`
     payload. In the dashboard, **Appliquer** posts that command to `/api/commande`.
   - Before 20 rows, it reports "Collecte en cours" and refines after usage data
     accumulates.

The service also keeps compatibility with the earlier **activity classifier**
(`activity`: `likely_occupied`, `likely_empty`, `moving`, `sleeping`, `inconnue`)
and **environment anomaly** (`env_anomaly`) using the synthetic dataset
`AI/donnees_capteurs.csv`. The old model bundle v1 was archived to
`AI/archive/modele_ia_v1_activite.joblib`; if an incompatible/old model is placed as
`AI/modele_ia.joblib`, the service detects it, stays in collect mode and prints a
retrain message.

### 8.2 Data collected by the AI service

- `AI/donnees_historiques.csv`: one row per telemetry message, enriched with the
  latest Subscriber status. Columns: timestamp, epoch, temperature, humidity,
  pressure, motion, motion_count, pot, brightness_pot, threshold, alert, hour,
  weekday, mode, light, brightness, servo, door_open, buzzer.
- `AI/evenements_mouvement.csv`: one row per PIR motion event (on/off edge):
  timestamp, epoch, hour, weekday, duration_s, temperature, threshold.
- Files are created automatically if missing. Existing data is appended; CSVs with
  an outdated header are migrated to the current schema.
- The service keeps the last 1200 rows in memory (`FENETRE_MEMOIRE`) for live
  features/recommendations while `total_lignes` counts all collected rows.

### 8.3 Training thresholds and fallback data

- Temperature model uses real collected data if there are at least **120** usable
  rows with at least **5** positive and **5** negative examples. Otherwise synthetic
  warm-up segments are combined with real rows, and the report says
  `synthetique (amorcage)`.
- Motion baseline uses real events if there are at least **20** PIR events. Otherwise
  synthetic day/night events are combined with real events, and the report says so.
- For best results, collect across different hours/days and include both normal
  temperature periods and threshold crossings (adjust the threshold from the
  dashboard or raise the BME280 temperature in Wokwi to create crossing examples).
- Training writes:
  - `AI/modele_ia.joblib` (bundle version `3`);
  - `AI/rapport_entrainement.txt` with accuracy/precision/recall/F1, confusion
    matrices, motion baseline info, active hours and the data source.

### 8.4 Model reload

`AI/service.py` checks `AI/modele_ia.joblib` every ~3 s when telemetry arrives.
When the file is created/replaced by `train.py`, it loads the new bundle (this can
take a few seconds) and switches predictions to `mode: "modele"`, printing
`[IA] modele charge : ...` in its console. The dashboard status changes from
`Mode collecte (règles de secours)` to `Modèle IA actif · <source>`.

### 8.5 Resetting AI data or retraining

If you want a fresh collection (optional; back up first if needed):

1. Stop the AI service window.
2. Rename (do not delete) `AI\donnees_historiques.csv`,
   `AI\evenements_mouvement.csv` and `AI\modele_ia.joblib` (for example with a
   timestamp suffix, or move them to `AI\archive\`).
3. Start `python AI\service.py` again; fresh CSV headers are created.
4. Collect new data, then run `python AI\train.py`.

On Windows, if `train.py` reports a permission/file error, stop the AI service while
training and restart it afterward; the service also reloads the model when restarted.

---

## 9. Web dashboard and AI prediction

`server.py` serves `templates/index.html` at <http://localhost:5000>. The dashboard
auto-refreshes from `/api/etat` every 1.5 s and shows:

- **KPI/header chips:** MQTT connection, Publisher activity, Subscriber activity,
  storage mode (Firebase or memory), counters.
- **Sensors:** temperature, humidity, pressure, motion, brightness/threshold and
  charts (selectable time window 30 s / 1 min / 3 min / 6 min).
- **Controls:** mode auto/manual, lamp ON/OFF, brightness slider, **Pot** source,
  door/servo angle, buzzer, temperature threshold (`set_threshold`).
- **AI panel** (always visible; populated from the `ai` topic through `/api/etat`):
  1. **Prédiction température (dépassement du seuil)** — shows
     `Dépassement prévu` or `Pas de dépassement`, probability %, predicted
     temperature vs threshold, horizon in seconds, and whether the result comes from
     the model or fallback rule.
  2. **Anomalie de mouvement (PIR / heure)** — shows normal/unusual movement,
     current hour, events per minute vs burst limit, historical events at that hour,
     reason (`horaire_inhabituel`, `rafale_inhabituelle`, or `normal`), last detection
     time and mode.
  3. **Recommandations d'automatisation** — priority-coloured list of suggestions with
     an **Appliquer** button when the recommendation carries a command.
  - Panel header shows `Modèle IA actif · <source>` or `Mode collecte (règles de
    secours)`; footer shows collected rows, PIR events and update time.
- **Alerts and event log:** alert list, event journal from memory/Firebase, and the
  existing AI activity simulator (`activity` / `anomaly` published via `/api/ai`).

Server API endpoints:

| Method & path | Purpose |
| --- | --- |
| `GET /` | Dashboard HTML |
| `GET /api/etat` | Full state: `mqtt`, `stockage`, `sensors`, `status`, `alert`, `ai` (with `temperature_prediction`, `motion_anomaly`, `recommendations`, `usage_stats`, `collecte`, `model`), `ai_activites`, `derniere_commande`, `appareils`, `compteurs`, `graphique`, `alertes`, `evenements` |
| `GET /api/historique` | In-memory events + last 30 Firebase events |
| `POST /api/commande` | Send a command to `smartsense/device01/command`; accepts `action`, `value`/`valeur`, `angle`, `mode` |
| `POST /api/ai` | Simulate an AI result: `{"activity":"likely_occupied","anomaly":true}` |

The server keeps AI fields when smaller AI messages arrive: `fusionner_ai` merges
updated fields into the existing state instead of erasing prediction, motion or
recommendations.

---

## 10. ThingsBoard second dashboard

An optional bridge (`thingsboard/forwarder.py`) forwards local MQTT data to
**two ThingsBoard devices**: one for the Publisher (sensors, alerts, AI) and one for
the Subscriber (lamp, door, mode, status). It keeps the local architecture untouched:
Publisher and Subscriber still talk only through local Mosquitto.

Quick setup:

1. In ThingsBoard, create **two devices** (for example `SmartSense Publisher` and
   `SmartSense Subscriber`) and copy each **access token**.
2. Save the Publisher token in `thingsboard\thingsboard-token-publisher.txt` and the
   Subscriber token in `thingsboard\thingsboard-token-subscriber.txt` (copy
   `thingsboard\thingsboard-token.example.txt` as a template), **or** set
   `THINGSBOARD_TOKEN_PUBLISHER` and `THINGSBOARD_TOKEN_SUBSCRIBER`. Token files are
   ignored by Git. You may paste the full `curl` command/URL: the forwarder extracts
   the token. Legacy single-device mode still accepts `thingsboard-token.txt` or
   `THINGSBOARD_TOKEN`.
3. For ThingsBoard Cloud EU, the default host `mqtt.eu.thingsboard.cloud` port `1883`
   is used. For the US/international cloud set `THINGSBOARD_HOST=mqtt.thingsboard.cloud`.
   For a local ThingsBoard, set `THINGSBOARD_HOST=localhost` (and port if
   different). Set `THINGSBOARD_TLS=1` to use TLS (default port 8883).
4. Start `python thingsboard\forwarder.py`, or let `run.cmd` start it automatically
   when tokens are configured.
5. The forwarder publishes:
   - device attributes (`role: publisher` or `subscriber`) on connect to
     `v1/devices/me/attributes`;
   - to the **Publisher device**: `telemetry`, `alert` and `ai` mappings;
   - to the **Subscriber device**: `status` mapping.

Main ThingsBoard telemetry keys:

- Sensors: `temperature`, `humidity`, `pressure`, `motion`, `motion_count`, `pot`,
  `pot_brightness`, `threshold`, `alert`.
- Actuators/status: `mode`, `subscriber_online`, `light`, `light_brightness`,
  `servo`, `door_open`, `buzzer`, `led`, `subscriber_uptime_s`.
- AI prediction: `ai_temp_exceeds`, `ai_temp_probability`, `ai_temp_predicted`,
  `ai_temp_current`, `ai_temp_threshold`, `ai_temp_horizon_s`,
  `ai_temp_trend_per_min`, `ai_temp_mode`, `ai_temp_source`, `ai_model_loaded`,
  `ai_model_mode`, `ai_collected_rows`.
- AI motion: `ai_motion_anomaly`, `ai_motion_score`, `ai_motion_reason`,
  `ai_motion_events_per_min`, `ai_motion_burst_limit`, `ai_motion_events_total`.
- AI recommendations: `ai_recommendation_count`, `ai_recommendation_1` … `_4`
  (formatted `[P<priority>] Title: message`), and `_priority` keys.
- Alerts: `last_alert`, `alert_active`, `last_alert_message`, `last_alert_source`,
  `last_alert_temperature`, `last_alert_threshold`.

Full setup, widget suggestions and troubleshooting are in **`thingsboard/README.md`**.

---

## 11. MQTT topics and payloads

Topic prefix: **`smartsense/device01/`** (configurable with `DEVICE_ID` for server,
AI service and ThingsBoard forwarder; firmware topics are hard-coded to `device01`).

| Topic | Publisher → Subscribers | Payload summary |
| --- | --- | --- |
| `telemetry` | Publisher → Subscriber, server, AI service, ThingsBoard bridge | `device`, `node`, `uptime`, `temperature`, `humidity`, `pressure`, `motion`, `motion_count`, `pot`, `brightness` (pot 0–100), `threshold`, `alert`, `ai_activity`, `ai_anomaly` |
| `status` | Subscriber → server, AI service, ThingsBoard bridge; retained + LWT | `device`, `node`, `status` (`online`/`offline`), `mode`, `servo`, `door`, `light`, `brightness`, `pot_brightness`, `buzzer`, `motion`, `alert`, `threshold`, `led`, `uptime` |
| `alert` | Publisher → server, ThingsBoard bridge | `device`, `alert` (`high_temperature`, `ai_anomaly`, `cleared`), `message`, `temperature`, `threshold`, `source` |
| `command` | Dashboard/server or MQTT client → Subscriber and Publisher | action payloads in section 12 |
| `ai` | AI service (and dashboard simulation) → Publisher, server, ThingsBoard bridge | `activity`, `anomaly`, `env_anomaly`, `temperature_prediction`, `motion_anomaly`, `recommendations`, `usage_stats`, `collecte`, `model`, `source`, `updated_at` |

### Example telemetry

```json
{
  "device": "device01",
  "node": "publisher",
  "uptime": 120,
  "temperature": 25.1,
  "humidity": 48.0,
  "pressure": 1013.2,
  "motion": true,
  "motion_count": 3,
  "pot": 2048,
  "brightness": 50,
  "threshold": 30.0,
  "alert": null,
  "ai_activity": "inconnue",
  "ai_anomaly": false
}
```

### Example status

```json
{
  "device": "device01",
  "node": "subscriber",
  "status": "online",
  "mode": "auto",
  "servo": 90,
  "door": "OPEN",
  "light": true,
  "brightness": 50,
  "pot_brightness": 50,
  "buzzer": false,
  "motion": true,
  "alert": null,
  "threshold": 30.0,
  "led": "green",
  "uptime": 120
}
```

The Subscriber's last-will message is retained:
`{"device":"device01","node":"subscriber","status":"offline"}`.

### Example AI payload (abridged)

```json
{
  "source": "ai-service",
  "activity": "moving",
  "anomaly": false,
  "env_anomaly": false,
  "temperature_prediction": {
    "exceeds_threshold": true,
    "probability": 0.87,
    "horizon_s": 60,
    "current_temperature": 29.4,
    "predicted_temperature": 30.6,
    "threshold": 30.0,
    "trend_per_min": 1.2,
    "mode": "modele",
    "source": "historique collecte"
  },
  "motion_anomaly": {
    "detected": false,
    "score": 0.05,
    "reason": "normal",
    "hour": 14,
    "weekday": 0,
    "events_last_minute": 0,
    "burst_limit": 4,
    "hour_events_history": 12,
    "total_events_history": 250,
    "mode": "modele",
    "source": "historique collecte",
    "last_detected_at": null
  },
  "recommendations": [
    {
      "priorite": 2,
      "titre": "Luminosite elevee",
      "message": "Luminosite moyenne allumee elevee (85 %) : essayez 70 % pour reduire la consommation.",
      "commande": {"action": "brightness", "valeur": 70}
    }
  ],
  "usage_stats": {"mesures": 320, "mode_auto_pct": 95.0},
  "collecte": {
    "lignes": 320,
    "evenements_mouvement": 24,
    "fenetre": 320,
    "horizon_temperature_s": 60
  },
  "model": {
    "charge": true,
    "version": 3,
    "mode": "modele",
    "cree": "2026-12-21 12:00:00",
    "temperature_source": "historique collecte",
    "motion_source": "historique collecte",
    "temperature_lignes_reelles": 300
  },
  "updated_at": "14:05:10"
}
```

Notes:

- `activity` / `anomaly` remain compatible with the Publisher (`ai_activity` /
  `ai_anomaly` in telemetry, `ai_anomaly` alert).
- The Publisher uses a 4096-byte MQTT buffer for `ai`, because the full payload can
  exceed the old 512-byte buffer.
- Temperature prediction is also visible on the dashboard and ThingsBoard, even
  though the Publisher does not act on it directly.

---

## 12. Commands

Payloads on `smartsense/device01/command` (methods in `server.py` accept
`value` or `valeur`; `POST /api/commande` also accepts `angle` and `mode`):

| Action | Example payload | Receiver | Notes |
| --- | --- | --- | --- |
| Light ON/OFF | `{"action":"light","value":true}` | Subscriber | Manual override of lamp |
| Brightness 0–100 % | `{"action":"brightness","value":75}` | Subscriber | PWM green LED |
| Brightness from pot | `{"action":"brightness_pot"}` | Subscriber | Return control to Publisher pot value |
| Door / servo angle | `{"action":"servo","angle":90}` | Subscriber | Clamped 0–180° |
| Buzzer beep | `{"action":"buzzer"}` | Subscriber | Short 300 ms beep |
| Mode | `{"action":"mode","mode":"auto"}` or `"manual"` | Subscriber | Auto runs local automation; commands always work |
| Temperature threshold | `{"action":"set_threshold","value":28.5}` | Publisher | Clamped 15–40 °C, rounded 0.5 °C |

Commands do not depend on the mode. Mode only enables/disables local automation
(PIR light + door). Red LED + buzzer alert always works.

Manual MQTT examples:

```bash
tools\mosquitto\mosquitto_pub.exe -h localhost -t smartsense/device01/command -m "{\"action\":\"light\",\"value\":true}"
tools\mosquitto\mosquitto_pub.exe -h localhost -t smartsense/device01/command -m "{\"action\":\"brightness\",\"value\":75}"
tools\mosquitto\mosquitto_pub.exe -h localhost -t smartsense/device01/command -m "{\"action\":\"brightness_pot\"}"
tools\mosquitto\mosquitto_pub.exe -h localhost -t smartsense/device01/command -m "{\"action\":\"servo\",\"angle\":90}"
tools\mosquitto\mosquitto_pub.exe -h localhost -t smartsense/device01/command -m "{\"action\":\"set_threshold\",\"value\":28.5}"
tools\mosquitto\mosquitto_pub.exe -h localhost -t smartsense/device01/command -m "{\"action\":\"buzzer\"}"
tools\mosquitto\mosquitto_pub.exe -h localhost -t smartsense/device01/command -m "{\"action\":\"mode\",\"mode\":\"manual\"}"
```

Simulate an AI result from MQTT:

```bash
tools\mosquitto\mosquitto_pub.exe -h localhost -t smartsense/device01/ai -m "{\"activity\":\"likely_occupied\",\"anomaly\":true}"
```

---

## 13. Device behaviour and safety rules

**Publisher**

- Telemetry every 2 s and immediately on motion or brightness change.
- BME280 read every 1 s; missing sensor (`BME280: NON`) does not crash firmware.
- Threshold default 30 °C; changeable 15–40 °C in 0.5 °C steps via `set_threshold`.
- Alert publication only on state change (`high_temperature`, `ai_anomaly`,
  `cleared`) avoiding spam.
- Receives `ai` and uses `activity`/`anomaly`; an AI anomaly sets `ai_anomaly`.

**Subscriber**

- 4 LCD pages rotate every 3 s:
  1. lighting + motion (`Light:ON/OFF xx%`, `Motion:YES/NO`)
  2. automatic door (`Door: OPEN/CLOSED`, `Angle: 90 deg`)
  3. temperature (`Temp: xx.xC`, `Alert: ON/OFF`)
  4. combined status (`Status: OK` or alert code, `M:Y/N L:Y/N D:Y/N A:Y/N`)
- Auto mode:
  - PIR motion turns green lamp ON at current brightness and opens servo door 90°;
    both return after 5 s without motion.
  - Red LED + intermittent buzzer whenever alert is active.
  - Manual dashboard/MQTT commands are still obeyed; manual light/servo action
    clears the auto flag for that device.
- Manual mode: no local PIR automation; commands only. Temperature/AI alert
  (red LED + buzzer) still applies.
- Safety: servo limited 0–180°; after 15 s without telemetry, auto mode closes door
  and turns off lamp, LCD shows `NO DATA`.
- AI never directly controls actuators; it only raises an anomaly alert,
  prediction and recommendations. Recommendations only act if a user clicks
  **Appliquer** in the dashboard or sends the command manually.

---

## 14. Configuration and environment variables

### `server.py`

| Variable | Default | Purpose |
| --- | --- | --- |
| `MQTT_HOST` | `127.0.0.1` | Local broker host |
| `MQTT_PORT` | `1883` | Local broker port |
| `HTTP_PORT` | `5000` | Flask port |
| `DEVICE_ID` | `device01` | MQTT topic device segment |
| `FIREBASE_CLE` | auto-detect | Path to Firebase service account JSON |
| `FIREBASE_URL` | auto | Firebase Realtime Database URL |
| `FIREBASE_PATH` | `smartsense/evenements` | Event log path in Firebase |

### `AI/service.py`, `AI/train.py`, `AI/config.py`

| Variable | Default | Purpose |
| --- | --- | --- |
| `SMARTSENSE_AI_DATA_DIR` | `AI/` | Redirect CSV/model/report directory (useful for tests) |
| `MQTT_HOST` | `127.0.0.1` | Local broker host |
| `MQTT_PORT` | `1883` | Local broker port |
| `DEVICE_ID` | `device01` | Topic device segment |
| `AI_HORIZON_TEMPERATURE_S` | `60` | Prediction horizon in seconds |
| `AI_MOTION_BURST_WINDOW_S` | `60` | Window for PIR burst detection |
| `AI_MOTION_ANOMALY_HOLD_S` | `15` | Hold duration of motion anomaly flag |
| `AI_RECOMMANDATIONS_PERIODE_S` | `5` | Recommendation recompute period |
| `AI_PUBLISH_PERIODE_S` | `5` | Minimum period for periodic AI publishing |

Other constants in `AI/config.py`: `FENETRE_MEMOIRE=1200`,
`FENETRE_FEATURES=15`, `MIN_LIGNES_TEMPERATURE=120`,
`MIN_EVENEMENTS_MOUVEMENT=20`, `AI_VERSION=3`.

### `thingsboard/forwarder.py`

| Variable | Default | Purpose |
| --- | --- | --- |
| `THINGSBOARD_HOST` | `mqtt.eu.thingsboard.cloud` | ThingsBoard MQTT host (EU cloud default; use `mqtt.thingsboard.cloud` for US, `localhost` for local server) |
| `THINGSBOARD_PORT` | `1883` (`8883` if TLS) | ThingsBoard MQTT port |
| `THINGSBOARD_TLS` | `0` | Set `1` to enable TLS |
| `THINGSBOARD_TOKEN_PUBLISHER` | — | Publisher device access token (overrides publisher token file) |
| `THINGSBOARD_TOKEN_SUBSCRIBER` | — | Subscriber device access token (overrides subscriber token file) |
| `THINGSBOARD_TOKEN_FILE_PUBLISHER` | `thingsboard/thingsboard-token-publisher.txt` | Publisher token file path |
| `THINGSBOARD_TOKEN_FILE_SUBSCRIBER` | `thingsboard/thingsboard-token-subscriber.txt` | Subscriber token file path |
| `THINGSBOARD_TOKEN` | — | Legacy single-device token (all topics to one device) |
| `THINGSBOARD_TOKEN_FILE` | `thingsboard/thingsboard-token.txt` | Legacy single-device token file path |
| `THINGSBOARD_VERBOSE` | `0` | Set `1` to log every forwarded payload |
| `MQTT_HOST` / `MQTT_PORT` | `127.0.0.1` / `1883` | Local broker |
| `DEVICE_ID` | `device01` | Local topic device segment |

### Firmware constants

- `Publisher/src/main.cpp`: `MQTT_HOST = "host.wokwi.internal"`, `MQTT_PORT = 1883`,
  `SEUIL_TEMP_DEFAUT = 30.0`, threshold range 15–40 °C, pin constants, MQTT buffer 4096.
- `Subscriber/src/main.cpp`: `MQTT_HOST = "host.wokwi.internal"`, `MQTT_PORT = 1883`,
  `DELAI_PORTE_MS = 5000`, `DELAI_LUMIERE_MS = 5000`, `TELEMETRIE_PERDUE_MS = 15000`,
  `STATUS_PERIODE_MS = 5000`, `LCD_PERIODE_MS = 3000`, MQTT buffer 512.
- For real ESP32 boards, set `MQTT_HOST` to the PC IP and configure Wi-Fi credentials.

---

## 15. Firebase storage

`server.py` automatically looks for the service key in this order:

1. `FIREBASE_CLE` environment variable (path to JSON),
2. `firebase-cle.json` in project root,
3. any `*firebase-adminsdk*.json` file in project root.

Database URL comes from `FIREBASE_URL`, then `firebase-url.txt`, otherwise it is
built from the key's `project_id`:
`https://<project_id>-default-rtdb.europe-west1.firebasedatabase.app`.

Event path: `FIREBASE_PATH` or `firebase-path.txt`, default `smartsense/evenements`.

Recorded event types: `alert`, `cmd`, `ai`, `systeme`. If Firebase is not configured,
missing the package or unreachable, the server logs the reason and continues with
in-memory storage; the dashboard chip shows `Mémoire · Firebase hors ligne`. The
server also keeps a local in-memory deque of events.

**Never commit a service key file.** `.gitignore` excludes
`*firebase-adminsdk*.json`, `firebase-cle.json`, `firebase-url.txt` and
`firebase-path.txt`.

---

## 16. Verification checklist

- [ ] `python -m py_compile server.py AI\config.py AI\features.py AI\recommandations.py AI\train.py AI\service.py thingsboard\forwarder.py` passes.
- [ ] `cd Publisher && pio run` succeeds; `cd ..\Subscriber && pio run` succeeds.
- [ ] Mosquitto listens on port 1883; `mosquitto_pub`/`mosquitto_sub` test works.
- [ ] Publisher and Subscriber simulations connect; telemetry every 2 s; retained
      status shows online.
- [ ] Dashboard opens at <http://localhost:5000>, shows live sensors and controls.
- [ ] AI panel shows prediction (probability, predicted temperature, threshold,
      horizon, mode), motion anomaly status and recommendations after AI service runs.
- [ ] AI service creates `AI\donnees_historiques.csv` and
      `AI\evenements_mouvement.csv` and collects rows.
- [ ] `python AI\train.py` creates a v3 model and report; AI service logs model load
      and dashboard mode switches to `Modèle IA actif`.
- [ ] Motion anomaly triggers `ai_anomaly` alert, red LED and buzzer (e.g. simulate
      night motion or a quick burst of 4+ PIR activations).
- [ ] ThingsBoard forwarder (with a token) publishes telemetry/attributes; device
      Latest telemetry shows sensor, status, AI prediction, motion and recommendation
      keys.

---

## 17. Possible errors and troubleshooting

### Python / startup

| Symptom | Cause / fix |
| --- | --- |
| `Python introuvable` from `run.cmd` | Install Python 3.10+ and tick **Add python.exe to PATH**; reopen terminal. |
| Dependency installation fails | Run `python -m pip install -r requirements.txt` manually; check internet/proxy; optionally create a venv (`python -m venv .venv` then activate). |
| `ModuleNotFoundError: flask / paho / sklearn / pandas / joblib / firebase_admin` | Install dependencies (`python -m pip install -r requirements.txt`). The server works without `firebase-admin` only if it is not imported? Install it to be safe. |
| Port 5000 already in use | Stop the other process or start server with `set HTTP_PORT=5001` (then open `http://localhost:5001`). |
| `python` vs `py` not found on Windows | Use `py -3` or ensure Python is in PATH; `run.cmd` requires `python`. |
| Accented text looks weird in cmd | `run.cmd` sets `chcp 65001`; use Windows Terminal/PowerShell with UTF-8. |

### Mosquitto / MQTT

| Symptom | Cause / fix |
| --- | --- |
| `tools\mosquitto\mosquitto.exe introuvable` | Install Mosquitto (`winget install EclipseFoundation.Mosquitto`) or extract binaries into `tools\mosquitto\`. See section 5. |
| `Address already in use` / port 1883 busy | Another broker is already running. `run.cmd` reuses it and prints `[OK] Un broker MQTT ecoute deja`. Check with `netstat -ano | findstr :1883`; close duplicate Mosquitto or stop the other process. |
| `MQTT rc=-2` in firmware serial | Broker unreachable. Start Mosquitto, check firewall, confirm port 1883 and `MQTT_HOST`. |
| `host.wokwi.internal` does not resolve | Wokwi gateway issue. Start Mosquitto; enable `[net] gateway = "ws://localhost:9011"` in both `wokwi.toml`, run `wokwigw`, restart simulations. |
| Real ESP32 cannot connect | Change `MQTT_HOST` to PC LAN IP in both firmwares, set Wi-Fi credentials, allow port 1883 in Windows firewall, ensure same network. |
| Wrong accent/encoding in config | Files are UTF-8; edit with an UTF-8 aware editor. |

### Firmware / Wokwi

| Symptom | Cause / fix |
| --- | --- |
| Build error missing libraries | PlatformIO downloads `PubSubClient`, `ArduinoJson`, `Adafruit BME280`, `ESP32Servo`, `LiquidCrystal_I2C` from `platformio.ini`; check internet and run `pio run` again. |
| `BME280: NON` | `Publisher/bme280.chip.*` missing or wrong I2C wiring. Check SDA D21 / SCL D22; if WASM missing run `wokwi-cli chip compile bme280.chip.c` in `Publisher/`. Firmware tries `0x77` then `0x76`. |
| LCD blank | Address must be `0x27`; check I2C SDA/SCL D21/D22 in `Subscriber/diagram.json` and `pins: "i2c"`. |
| LCD shows `NO DATA` / `Wait Publisher` | Subscriber receives no telemetry for 15 s. Start Publisher, check `smartsense/device01/telemetry` with `mosquitto_sub`. |
| LCD shows `T:0.0C` only | Same as no telemetry: Publisher not publishing or broker mismatch. |
| Servo does not move in auto mode | Mode must be `auto`; click PIR in Wokwi/Simulate Motion; check D14 wiring and `status` door/servo. |
| Light does not react to motion | Mode auto, potentiometer not at 0 %, PIR wired D32; check LCD page 1 and status `light`/`brightness`. |
| Door/light stays on too long | Expected delay is 5 s (`DELAI_PORTE_MS`/`DELAI_LUMIERE_MS`); manual command can override. |
| Temperature alert does not fire | Raise BME280 temperature above threshold or lower threshold from dashboard (`Seuil température`) / `set_threshold`; red LED/buzzer always works even in manual mode. |
| Buzzer never stops / no sound | Alert state clears when temperature returns ≤ threshold and AI anomaly clears; intermittent 400/400 ms pattern. Manual `buzzer` command plays 300 ms bip. |
| Wokwi reset/reconnect issues | Rebuild firmware, confirm `wokwi.toml` points to `.pio/build/esp32dev/firmware.bin`, restart simulator; check for duplicate MQTT clients. |

### Dashboard / server

| Symptom | Cause / fix |
| --- | --- |
| Page does not open | Server not running or wrong port; run `python server.py`, check console, open `http://localhost:5000`. |
| Dashboard shows disconnected / no live data | Mosquitto not running, wrong `MQTT_HOST`/`MQTT_PORT`, or Publisher/Subscriber simulations not started. Check `/api/etat` → `mqtt.connecte`. |
| Values update but no charts/alerts | Check browser console for JS errors; ensure `/api/etat` returns `sensors`, `graphique`, `alertes`; refresh page. |
| AI panel stuck on `En attente du service IA…` | AI service not running/subscribed. Start `python AI\service.py`, verify broker reachable, check `mosquitto_sub -t smartsense/device01/ai -v`, and ensure server is connected to broker. |
| AI panel says `Mode collecte (règles de secours)` | No v3 model yet or old model incompatible. This is normal at first; collect data then run `python AI\train.py`. |
| AI panel prediction seems wrong / extreme | In fallback mode it is a simple linear trend. Avoid unrealistic fast test telemetry; train with real 2 s data for model mode. |
| Buttons do nothing | Broker/server disconnected, or command rejected; check server log and `/api/commande` response (`ok`/`erreur`), and verify Subscriber/Publisher online. |
| `POST /api/commande` returns action inconnue | Use actions listed in section 12 (`light`, `brightness`, `brightness_pot`, `servo`, `buzzer`, `mode`, `set_threshold`). |
| Firebase chip shows offline | Expected if no key/package/network. Check `firebase-cle.json` or `FIREBASE_CLE`, URL and database rules; server continues in memory mode. |
| Dashboard JS syntax error after edits | Extract script and run `node --check` (same check used during development). |

### AI service / training

| Symptom | Cause / fix |
| --- | --- |
| `[IA] modele incompatible (version 3 requise)` | An old `modele_ia.joblib` (v1/v2) was placed in `AI/`. Run `python AI\train.py` to create v3; old v1 is archived in `AI/archive/`. |
| `python AI\train.py` fails with `ModuleNotFoundError` | Install `scikit-learn`, `pandas`, `numpy`, `joblib` (`pip install -r requirements.txt`). |
| Model never leaves fallback mode | `AI/modele_ia.joblib` missing or training failed. Check `AI/rapport_entrainement.txt` and service console for `[IA] modele charge`. |
| Report says `synthetique (amorcage)` | Real data insufficient (temperature < 120 usable rows / <5 positives or negatives, motion < 20 events). Collect longer with real telemetry and threshold crossings, then retrain. |
| Motion anomaly almost always on or never on | Baseline built from limited hours/data or synthetic warm-up. Collect events across more hours/days; tune `AI_MOTION_BURST_WINDOW_S`, `AI_MOTION_ANOMALY_HOLD_S`; check report active hours. |
| Recommendations stay `Collecte en cours` | Fewer than 20 rows in memory window; wait for telemetry to accumulate. |
| Training file permission error (Windows) | Stop the AI service while training (`Ctrl+C` window), run `python AI\train.py`, restart service; or ensure CSV/model not open elsewhere. |
| AI service cannot connect to MQTT | Start Mosquitto; check `MQTT_HOST`/`MQTT_PORT`; it retries automatically every 1–5 s. |
| AI service payload too large for Publisher | Buffer set to 4096 in `Publisher/src/main.cpp`; rebuild firmware after changes. Keep recommendation messages from growing excessively. |
| Collection files huge | CSV grows by one row every 2 s (~43k rows/day). Stop service and archive/trim old CSVs if needed; training reads the file each run. |

### ThingsBoard

| Symptom | Cause / fix |
| --- | --- |
| `Aucun jeton ThingsBoard trouve` | Put the Publisher token in `thingsboard\thingsboard-token-publisher.txt` and the Subscriber token in `thingsboard\thingsboard-token-subscriber.txt` (or set both env variables). Legacy `thingsboard-token.txt` / `THINGSBOARD_TOKEN` also works. |
| `Configuration incomplete : jeton manquant` | Only one of the two device tokens is configured; add the missing Publisher or Subscriber token. |
| `connexion ThingsBoard refusee` / bad username or password | Wrong token, wrong host/port/TLS, or token has been reset. Copy the device access token again; check `THINGSBOARD_HOST`, `THINGSBOARD_PORT`, `THINGSBOARD_TLS`. |
| Forwarder starts but no data in ThingsBoard | Ensure it is subscribed to local topics (`[MQTT] connecte ... ecoute ...`), broker has data, use `THINGSBOARD_VERBOSE=1` to see forwarded payloads, and check the ThingsBoard device **Latest telemetry**. |
| Works locally but not on ThingsBoard Cloud | Default host is EU `mqtt.eu.thingsboard.cloud:1883` (use `THINGSBOARD_HOST=mqtt.thingsboard.cloud` for US); check internet/firewall. If port 1883 blocked use `THINGSBOARD_TLS=1` (port 8883). Some networks block MQTT; try another network. |
| Local ThingsBoard not reachable | Set `THINGSBOARD_HOST=localhost` (or server IP), correct port (often 1883), TLS off unless configured; verify with `mosquitto_pub -h localhost -t v1/devices/me/telemetry ...`. |
| Token accidentally committed | `.gitignore` excludes token files, but if a real token was pushed, reset the device token in ThingsBoard immediately. |

### SCENARIOS / AI docs

- `SCENARIOS.md` explains each scenario step-by-step and how to demonstrate them.
- `AI/README.md` explains collection schema, features, models, thresholds and AI logs.
- `thingsboard/README.md` explains ThingsBoard device setup, key catalogue and widgets.

---

## 18. Contributors and credits

Replace the placeholders with your names.

| Name | Role | Main work |
| --- | --- | --- |
| _Student 1_ | Embedded systems | ESP32 firmware, sensors, actuators, Wokwi circuit |
| _Student 2_ | IoT / Backend | Mosquitto, Flask server, MQTT topics, Firebase, ThingsBoard bridge |
| _Student 3_ | AI / ML | Data collection, temperature prediction, motion anomaly, recommendations, evaluation |
| _Student 4_ | Frontend / Dashboards | Web dashboard with AI panel, charts, ThingsBoard widgets |
| _Student 5_ | Documentation / Testing | README, scenarios, tests, project report |

Thanks to the Wokwi BME280 custom chip author (Vicky Sigler) and the Wokwi team
for the simulator.
