# Usage Scenarios and Workflows — SmartSense AI (MQTT version)

This document explains what the project does, how each scenario works end-to-end,
which MQTT topics are used, and how to verify each scenario in Wokwi/dashboard.

Hardware used (project brief):
2 × ESP32, 1 × LCD1602 I2C, 1 × potentiometer, 1 × BME280, 1 × SG90 servo,
2 × LEDs (green + red), 1 × PIR sensor, 1 × active buzzer. All board-to-board
communication passes through the local Mosquitto broker on the PC (`127.0.0.1:1883`).
The Publisher and Subscriber have no direct link and never call each other over HTTP.

Full run/setup instructions, configuration, API and troubleshooting are in
**`README.md`**. AI details are in **`AI/README.md`** and ThingsBoard details are
in **`thingsboard/README.md`**.

---

## 1. Roles of the two ESP32 boards

| Board | Role | Components | Main work |
| --- | --- | --- | --- |
| **Publisher** (ESP32 #1) | Sensor node | BME280, PIR, potentiometer | Reads temperature/humidity/pressure, motion and light brightness knob; publishes `telemetry` every 2 s and immediately on motion/brightness change; publishes `alert` on state change; receives `set_threshold` commands and `ai` results. |
| **Subscriber** (ESP32 #2) | Actuator + display node | LCD1602, green LED (PWM lamp), red LED (alarm), servo (door), buzzer | Shows 4 LCD pages; drives lamp, door, buzzer; applies PIR automation in auto mode; publishes full retained `status` with LWT offline. |

PC-side services (all MQTT clients on the same local broker):

| Service | Role |
| --- | --- |
| `server.py` + `templates/index.html` | Flask API/dashboard on port 5000; stores state and events; displays AI prediction, motion anomaly and recommendations; sends dashboard commands; optional Firebase event log. |
| `AI/service.py` | Collects real telemetry/status into CSV, computes fallback AI results, publishes full AI payload on `ai`, hot-reloads trained model. |
| `AI/train.py` | Trains model v3 from collected history and writes report. |
| `thingsboard/forwarder.py` | Optional bridge forwarding local telemetry/status/alert/AI data to ThingsBoard. |

---

## 2. MQTT topics (prefix `smartsense/device01/`)

| Topic | Publisher | Subscribers | Payload summary |
| --- | --- | --- | --- |
| `telemetry` | Publisher | Subscriber, server, AI service, ThingsBoard bridge | `temperature`, `humidity`, `pressure`, `motion`, `motion_count`, `pot`, `brightness` (pot 0–100 %), `threshold`, `alert`, `ai_activity`, `ai_anomaly` |
| `alert` | Publisher | server, ThingsBoard bridge | `high_temperature`, `ai_anomaly` or `cleared`, with `message`, `temperature`, `threshold`, `source` |
| `command` | Dashboard/server or MQTT client | Subscriber and Publisher | `light`, `brightness`, `brightness_pot`, `servo`, `buzzer`, `mode`, `set_threshold` |
| `status` | Subscriber (retained + LWT offline) | server, AI service, ThingsBoard bridge | `mode`, `servo`, `door`, `light`, `brightness`, `pot_brightness`, `buzzer`, `motion`, `alert`, `threshold`, `led`, `uptime` |
| `ai` | AI service and server/dashboard simulation | Publisher, server, ThingsBoard bridge | `activity`, `anomaly`, `env_anomaly`, `temperature_prediction`, `motion_anomaly`, `recommendations`, `usage_stats`, `collecte`, `model`, `source`, `updated_at` |

Check all topics live from the project root:

```bash
tools\mosquitto\mosquitto_sub.exe -h localhost -t "smartsense/device01/#" -v
```

---

## 3. Commands on `command`

| Action | Example payload | Receiver |
| --- | --- | --- |
| Light ON/OFF | `{"action":"light","value":true}` | Subscriber |
| Brightness 0–100 % | `{"action":"brightness","value":75}` | Subscriber |
| Give brightness back to the pot | `{"action":"brightness_pot"}` | Subscriber |
| Door/servo angle 0–180° | `{"action":"servo","angle":90}` | Subscriber |
| Buzzer beep | `{"action":"buzzer"}` | Subscriber |
| Auto / manual mode | `{"action":"mode","mode":"auto"}` or `"manual"` | Subscriber |
| Temperature threshold 15–40 °C | `{"action":"set_threshold","value":28.5}` | Publisher |

The server also accepts aliases and `value`/`valeur` interchangeably
(`POST /api/commande`). Commands work in both auto and manual mode. Mode only
enables/disables local automation.

---

## 4. LCD pages (rotate every 3 s)

1. **Lighting + motion:** `Light:ON  80%` / `Motion:YES`
2. **Automatic door:** `Door: OPEN` / `Angle: 90 deg`
3. **Temperature control:** `Temp: 28.5C` / `Alert: ON` (or `Alert: OFF`)
4. **Combined status:** `Status: OK` (or `ALERT:HIGH TEMP` / `ALERT:AI ANOM`) /
   `M:Y L:Y D:Y A:Y`

If no telemetry arrives for 15 s, the LCD shows `NO DATA` / `Wait Publisher`.
An active alert also turns the red LED ON and plays the buzzer intermittently
(400 ms ON / 400 ms OFF), in auto and manual mode.

---

## 5. IoT automation scenarios (1–5)

### Scenario 1 — Smart lighting (potentiometer + dashboard)

**Main functionality:** the potentiometer on the Publisher sets the lamp brightness
from 0 to 100 %. The dashboard/server can also switch the green lamp LED ON/OFF and
set brightness manually or return control to the potentiometer.
**LCD:** page 1 shows `Light:ON/OFF` and the brightness percentage; page 1 also
shows motion.

**Workflow:**

1. The Publisher reads the potentiometer (D34) and publishes `brightness` (0–100 %)
   in `telemetry`.
2. The Subscriber receives `brightness` and drives the green LED (D25) with PWM.
   Its state is `light` + `brightness`.
3. Turning the physical potentiometer updates brightness within about 1 s. If a
   dashboard brightness value was active, moving the pot takes control back.
4. From the dashboard: **Allumer / Éteindre** sends `light`; the brightness slider
   sends `brightness`; **Pot** sends `brightness_pot`.
5. The Subscriber publishes `status` after every change. LCD page 1 and the dashboard
   show state + brightness.

**Topics:** `telemetry` (brightness), `command` (light/brightness), `status`.
**Acceptance:** turn the pot → LCD shows `Light:... xx%` and green LED changes
brightness; click Allumer/Éteindre on the dashboard → state changes on LCD and
dashboard.

---

### Scenario 2 — Motion lighting (PIR controls LED)

**Main functionality:** PIR motion switches the lamp ON at the potentiometer
brightness; the lamp switches OFF 5 s after motion ends.
**LCD:** page 1 shows `Motion:YES/NO` and `Light:ON/OFF xx%`; page 4 shows
`M:Y/N L:Y/N`.

**Workflow:**

1. The Publisher reads the PIR (D32) and publishes `motion` in `telemetry`
   immediately on change.
2. In **auto** mode, the Subscriber sees motion start and turns the green lamp ON
   using the current brightness (`lightAuto`).
3. When motion ends, the Subscriber waits 5 s (`DELAI_LUMIERE_MS`), then turns the
   lamp OFF unless a manual command changed it.
4. Motion events are visible on the dashboard KPI/chart and collected by the AI
   service for anomaly detection.
5. `status` is published with `light`, `brightness` and `motion`.

**Topics:** `telemetry` (motion/brightness), `status`.
**Acceptance:** click the PIR in Wokwi and press **Simulate Motion** → green LED
lights up, LCD shows `Motion:YES` / `Light:ON`; after 5 s without motion LED goes
OFF and LCD shows `Motion:NO` / `Light:OFF`.

---

### Scenario 3 — Automatic door (PIR controls servo)

**Main functionality:** PIR motion opens the door (servo to 90°). The door closes
automatically 5 s after motion ends.
**LCD:** page 2 shows `Door: OPEN/CLOSED` and servo angle; page 4 shows `D:Y/N`.

**Workflow:**

1. In **auto** mode, motion start from `telemetry` moves the servo (D14) to 90° and
   sets `porteAutoOuverte`.
2. When motion ends, the Subscriber waits 5 s (`DELAI_PORTE_MS`) then returns the
   servo to 0°.
3. Manual mode / dashboard commands: `{"action":"servo","angle":90}` (or
   **Ouvrir / Fermer** buttons) move the door directly.
4. The Subscriber publishes `status` with `servo` and `door` (`OPEN`/`CLOSED`).
5. If telemetry is lost for 15 s, auto mode closes the door for safety.

**Topics:** `telemetry`, `command`, `status`.
**Acceptance:** simulate motion → servo moves to 90° and LCD shows `Door: OPEN`;
after 5 s it returns to 0° and LCD shows `Door: CLOSED`.

---

### Scenario 4 — Temperature control (BME280 + buzzer/red LED alert)

**Main functionality:** the BME280 on the Publisher measures temperature and
compares it with the threshold (default 30 °C, adjustable 15–40 °C via
`set_threshold` from the dashboard/MQTT). Above the threshold the Subscriber turns
the red LED ON and sounds the buzzer; the LCD shows temperature and alert.
**LCD:** page 3 shows `Temp: xx.xC` and `Alert: ON/OFF`; page 4 shows the alert.

**Workflow:**

1. The Publisher reads BME280 every second. `threshold` default is 30.0 °C.
2. Dashboard **Seuil température** input sends `set_threshold` (15–40 °C, 0.5 °C
   steps); the Publisher updates threshold immediately and re-evaluates the alert.
3. If `temperature > threshold`, the Publisher publishes `alert` =
   `high_temperature` (only on change) and includes `alert` in `telemetry`.
4. The Subscriber turns red LED ON and emits intermittent buzzer pattern
   (400 ms ON / 400 ms OFF) while alert active.
5. When temperature returns to ≤ threshold, Publisher publishes `alert` =
   `cleared`; Subscriber turns red LED/buzzer OFF and LCD shows `OK`.
6. Dashboard and MQTT clients see temperature, threshold and alert in
   `/api/etat` and `status`.
7. AI service collects these readings and predicts future threshold exceedance
   (scenario 6). The prediction is informational; the actual alert trigger stays
   the hardware threshold rule.

**Topics:** `telemetry`, `alert`, `command` (`set_threshold`), `status`, `ai`.
**Acceptance:** in Wokwi click BME280 chip and raise temperature above threshold →
red LED ON, buzzer beeps, LCD page 3 shows `Alert: ON`; lower temperature →
everything returns to normal. Change threshold from dashboard to test
`set_threshold` (e.g. 25 °C).

---

### Scenario 5 — Combined control (dashboard + MQTT)

**Main functionality:** the web dashboard (Flask server on PC) subscribes/publishes
all MQTT topics and monitors everything; LCD shows the combined status.
**LCD:** page 4 shows `Status: OK` or active alert plus `M / L / D / A` summary
(motion, light, door, alert).

**Workflow:**

1. Start Mosquitto + `python server.py` + `python AI\service.py` + the two Wokwi
   simulations (or use `run.cmd`).
2. Dashboard shows live temperature/humidity/pressure, motion, light brightness/state,
   device online status, alerts, charts, AI panel and event log.
3. Dashboard controls send MQTT `command` messages for mode, light ON/OFF, brightness,
   brightness source (pot), door/servo angle, buzzer and threshold.
4. Subscriber `status` (retained) and Publisher `telemetry` are consumed by
   `/api/etat`; dashboard updates every 1.5 s.
5. MQTT clients can publish the same commands without the dashboard.
6. The LCD rotates through the 4 pages above and shows `NO DATA` if telemetry stops
   for 15 s.
7. Optionally, the ThingsBoard bridge forwards the same live data to ThingsBoard
   (scenario 9).

**Topics:** all topics in `smartsense/device01/#`.
**Acceptance:** open `http://localhost:5000`, see live values and controls; toggle
light/door/threshold and observe LCD + status update; simulate motion and
temperature alert and observe dashboard alert/KPI/log.

---

## 6. AI scenarios (6–8)

### AI workflow: collect first, then train

Normal automation must run first so the AI service can collect real data. On first
start, `AI/service.py` works in **collect mode**:

- It creates and appends `AI/donnees_historiques.csv` (one row per telemetry) and
  `AI/evenements_mouvement.csv` (one row per PIR event).
- It publishes **fallback** AI results on `smartsense/device01/ai` using a linear
  temperature trend, a default night/day motion rule and live recommendation
  statistics.
- After enough data is collected, run from project root:

```bash
python AI\train.py
```

- `train.py` writes `AI/modele_ia.joblib` (version 3) and
  `AI/rapport_entrainement.txt`. If real data is insufficient it mixes synthetic
  warm-up data and says so in the report.
- The running AI service detects the new model file (within a few seconds when
  telemetry arrives), reloads it, logs `[IA] modele charge`, and switches results
  from `heuristique` to `modele` without restarting.
- The dashboard panel header shows `Mode collecte (règles de secours)` before
  training and `Modèle IA actif · <source>` after.

Recommended collection: let the normal scenarios run (temperature crossings, PIR
events across different hours) for at least several minutes. Real-only training
requires 120+ usable temperature rows with at least 5 positive and 5 negative
examples, and 20+ PIR events for the motion baseline.

---

### Scenario 6 — AI temperature prediction

**Main functionality:** predict whether the temperature will exceed the current
threshold within the next **60 s** (`AI_HORIZON_TEMPERATURE_S`), from historical
BME280 readings and context.
**Where to see it:** dashboard AI card **1. Prédiction température (dépassement du
seuil)**; `ai` topic field `temperature_prediction`; ThingsBoard keys
`ai_temp_exceeds`, `ai_temp_probability`, `ai_temp_predicted`, `ai_temp_current`,
`ai_temp_threshold`, `ai_temp_horizon_s`, `ai_temp_trend_per_min`, `ai_temp_mode`,
`ai_temp_source`.

**Workflow:**

1. The AI service receives Publisher telemetry and stores each row with temperature,
   humidity, pressure, threshold, motion, brightness, hour, weekday and latest
   Subscriber status (mode, light, door...).
2. In fallback mode (no v3 model), it estimates trend per minute from the last
   window and computes a probability of exceeding the threshold within the horizon.
3. In model mode, a RandomForest classifier trained by `AI/train.py` uses 14
   features: current temperature, humidity, pressure, threshold, margin
   (`threshold - temperature`), deltas at 1/5/15 rows, trend per minute, rolling
   mean/std over 15 rows, hour, motion and brightness.
4. The dashboard shows `Dépassement prévu` or `Pas de dépassement` with probability,
   predicted temperature vs threshold, horizon and mode (`modèle IA` or `règle de
   secours`).
5. The prediction is informational: it does **not** trigger actuators directly;
   hardware temperature alert (`high_temperature`) remains the alert rule.
6. To create useful training examples, let temperature rise through the threshold at
   different times (raise BME280 slider in Wokwi or adjust threshold via dashboard),
   and also keep normal below-threshold periods.

**Topics:** `telemetry`, `status`, `ai`, `command` (`set_threshold`).
**Acceptance:** dashboard AI card updates (e.g. shows `Dépassement prévu` with a
probability and predicted temperature when temperature approaches/rises above
threshold); AI service logs `depassement=oui/non (...)`. After training with enough
data, card mentions `modèle IA` and prediction mode is `modele`.

---

### Scenario 7 — AI motion anomaly detection

**Main functionality:** detect unusual PIR motion patterns compared with learned
history and time of day (abnormal hour or abnormal burst).
**Where to see it:** dashboard AI card **2. Anomalie de mouvement (PIR / heure)**;
`ai` topic field `motion_anomaly`; global `anomaly` → Publisher `ai_anomaly` alert →
Subscriber red LED + buzzer + LCD page 3 `ALERT:AI ANOM`; ThingsBoard keys
`ai_motion_anomaly`, `ai_motion_score`, `ai_motion_reason`,
`ai_motion_events_per_min`, `ai_motion_burst_limit`, `ai_motion_events_total`.

**Workflow:**

1. The AI service records each PIR ON→OFF event (timestamp, hour, weekday, duration,
   temperature, threshold) in `AI/evenements_mouvement.csv` and keeps recent events
   in memory.
2. Before training: fallback heuristic considers motion unusual if current hour is
   in `23–06` or if more than 3 events occur within 60 s.
3. After training: `train.py` builds a 24-hour baseline (events per hour, active
   hours, events-per-minute statistics, 95th percentile duration, burst limit) from
   the collected events (or synthetic warm-up if < 20 events).
4. On a PIR rising edge, the service checks current hour against the baseline and
   recent event count against the burst limit; if abnormal, it sets
   `motion_anomaly.detected = true` and `anomaly = true` for 15 s
   (`AI_MOTION_ANOMALY_HOLD_S`).
5. The Publisher receives the full AI payload, reads `activity`/`anomaly`, includes
   `ai_anomaly` in telemetry, and publishes an `ai_anomaly` alert on change.
6. Dashboard card shows hour, events/min, burst limit, historical events at that
   hour, reason (`horaire_inhabituel`, `rafale_inhabituelle`, or `normal`), last
   detection time and whether model or fallback is used.
7. For a better hourly baseline, collect PIR events across multiple hours/days; a
   short collection window covers only the hours seen during that window.

**Topics:** `telemetry`, `ai`, `alert`, `status`.
**Acceptance:** in fallback mode, simulate motion at night (or 4+ quick PIR
activations within 60 s) → dashboard shows `Mouvement inhabituel`, Publisher alert
becomes `ai_anomaly`, red LED ON and buzzer beeps, LCD shows AI alert. After
training, normal daytime motion should be `Mouvement normal`, while unusual hour or
burst still alarms.

**Note:** the AI is not a person detector; PIR reports motion, not occupancy or
identity. Legitimate motion at an hour with no training history may be flagged until
more data is collected.

---

### Scenario 8 — Intelligent automation recommendations

**Main functionality:** analyse usage of lamp, door, threshold and mode to
recommend better automation settings.
**Where to see it:** dashboard AI card **3. Recommandations d'automatisation** with
priority-coloured items and **Appliquer** button; `ai` topic `recommendations` and
`usage_stats`; ThingsBoard keys `ai_recommendation_count`,
`ai_recommendation_1..4`, priority keys.

**Workflow:**

1. Every few seconds (`AI_RECOMMANDATIONS_PERIODE_S=5`), the AI service analyses the
   recent history window loaded from CSV/memory (`AI/recommandations.py`).
2. Rules include:
   - fewer than 20 rows → `Collecte en cours` info;
   - manual mode used most of the time → suggest switching to `auto`;
   - lamp ON without motion ≥ 35 % of ON time → suggest shorter delay / auto mode;
   - average ON brightness > 78 % → suggest a lower brightness step;
   - door open without motion ≥ 30 % of open time → check manual mode/auto close;
   - frequent threshold exceedance ≥ 12 % of readings → suggest lowering threshold;
   - temperature always far below threshold → suggest a higher threshold.
3. Recommendations carry `priorite` (1 = important, 2 = warning, 3 = info),
   `titre`, `message` and optional `commande` (`brightness`, `mode`,
   `set_threshold`).
4. If a recommendation has a `commande`, the dashboard shows **Appliquer**. Clicking
   sends it to `POST /api/commande`, which publishes it on `command` to the
   Subscriber/Publisher. AI never applies a command by itself.
5. Usage statistics (`usage_stats`) include measurements, auto mode %, lamp without
   motion %, average brightness, door without motion %, temperature min/avg/max,
   median threshold and exceedance %.

**Topics:** `telemetry`, `status`, `ai`, `command` (when user clicks Apply).
**Acceptance:** after some usage rows, the dashboard list shows relevant suggestions
(e.g. leave lamp ON manually without motion → lighting suggestion) and **Appliquer**
changes the corresponding setting; before 20 rows, it shows `Collecte en cours`.

---

## 7. Extra scenario (9) — ThingsBoard second dashboard

**Main functionality:** forward the local MQTT telemetry/status/alerts/AI results to
two ThingsBoard devices (Publisher and Subscriber) so dashboards can display live
values, actuator state and AI prediction.
**Where to see it:** ThingsBoard devices **Latest telemetry** / widgets; forwarder
console logs.

**Workflow:**

1. Create two ThingsBoard devices (`SmartSense Publisher` and `SmartSense Subscriber`)
   and copy their access tokens to `thingsboard/thingsboard-token-publisher.txt` and
   `thingsboard/thingsboard-token-subscriber.txt` (or set
   `THINGSBOARD_TOKEN_PUBLISHER` / `THINGSBOARD_TOKEN_SUBSCRIBER`).
2. Start `python thingsboard\forwarder.py` (or `run.cmd` starts it automatically when
   tokens are configured). Configure `THINGSBOARD_HOST`/`THINGSBOARD_PORT` for another
   cloud region (EU `mqtt.eu.thingsboard.cloud` is the default; US is
   `mqtt.thingsboard.cloud`) or local ThingsBoard (`THINGSBOARD_TLS=1` for TLS).
3. The forwarder subscribes locally to `telemetry`, `status`, `alert`, `ai`; it maps
   `telemetry`, `alert` and `ai` to the Publisher device, and `status` to the
   Subscriber device; on connect it publishes attributes including `role` to
   `v1/devices/me/attributes`.
4. In ThingsBoard, create widgets using the keys listed in `thingsboard/README.md`
   (Publisher: temperature/humidity/pressure, `ai_temp_exceeds` /
   `ai_temp_probability`, `ai_motion_anomaly`, `ai_recommendation_1`; Subscriber:
   light/door/servo/mode/buzzer/online status).
5. If ThingsBoard is temporarily unavailable, the forwarder keeps the latest mapped
   message per topic and device and republishes it after reconnection.

**Topics:** local `smartsense/device01/#` → ThingsBoard `v1/devices/me/telemetry` and
`v1/devices/me/attributes`.
**Acceptance:** forwarder logs both local broker connection and ThingsBoard
connection; ThingsBoard device Latest telemetry shows temperature/motion/status keys
and AI keys (`ai_temp_exceeds`, `ai_temp_probability`, `ai_temp_predicted`,
`ai_motion_anomaly`, `ai_recommendation_count`, ...).

---

## 8. Summary table

| # | Scenario | Main functionality | Output |
| --- | --- | --- | --- |
| 1 | Smart lighting | Potentiometer + dashboard → green LED PWM (D25) | LCD page 1: brightness + state |
| 2 | Motion lighting | PIR → LED ON/OFF (5 s hold) | LCD page 1: motion + light state |
| 3 | Automatic door | PIR → servo 90° / 0° (5 s hold) | LCD page 2: door state + angle |
| 4 | Temperature control | BME280 + threshold → red LED + buzzer alert | LCD page 3: temperature + alert; buzzer intermittent |
| 5 | Combined control | Dashboard + MQTT + status feedback | LCD page 4: status; dashboard monitors everything |
| 6 | AI temperature prediction | Predict threshold exceedance within 60 s | Dashboard AI card 1, `temperature_prediction`, ThingsBoard AI keys |
| 7 | AI motion anomaly | Unusual PIR hour/burst from history | Dashboard AI card 2, `motion_anomaly`, `ai_anomaly` alert (red LED/buzzer/LCD) |
| 8 | AI automation recommendations | Usage analysis + optional one-click apply | Dashboard AI card 3, `recommendations`, `command` when applied |
| 9 | ThingsBoard dashboard | Forward local MQTT + AI to ThingsBoard | ThingsBoard device telemetry/widgets |

---

## 9. Quick acceptance run

1. Double-click `run.cmd` (or start Mosquitto, `python server.py`,
   `python AI\service.py` manually).
2. Start both Wokwi simulations (`Publisher` and `Subscriber`).
3. Open <http://localhost:5000> and check:
   - MQTT connected, Publisher/Subscriber active;
   - live sensors and controls work (scenarios 1–5);
   - AI panel shows prediction, motion status and recommendations (`Collecte en
     cours` at first, then real recommendations).
4. Wait a few minutes while normal automation runs; verify CSV files grow in `AI/`.
5. Run `python AI\train.py`; wait for AI service log `[IA] modele charge`; refresh/
   watch dashboard: panel header switches to `Modèle IA actif`.
6. Simulate an unusual PIR pattern (night hour or 4+ quick motions) → AI alert
   appears on dashboard, Publisher alert `ai_anomaly`, red LED/buzzer/LCD.
7. (Optional) Configure ThingsBoard token, start forwarder, verify keys in ThingsBoard.

For all common failures (broker, Wokwi, LCD, MQTT, AI, ThingsBoard, Firebase), see
the **Troubleshooting** section of `README.md` and `AI/README.md` /
`thingsboard/README.md`.
