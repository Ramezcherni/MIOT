# ThingsBoard Second Dashboard (Optional)

This folder adds an optional **ThingsBoard** bridge to SmartSense AI. The local
system keeps its architecture: Publisher and Subscriber exchange data only through
the local Mosquitto broker. `forwarder.py` is one more PC-side MQTT client that
reads local topics and republishes mapped data to **two separate ThingsBoard
devices** (one for the Publisher node, one for the Subscriber node) using the
ThingsBoard MQTT API.

A single-device mode is still supported for compatibility.

No real ThingsBoard token is stored in the repository.

---

## 1. What gets forwarded

Local topics subscribed by `forwarder.py` (prefix `smartsense/<DEVICE_ID>/`, default
`device01`):

| Local topic | ThingsBoard device | ThingsBoard destination | Mapped content |
| --- | --- | --- | --- |
| `telemetry` | **Publisher** | `v1/devices/me/telemetry` | sensors, motion, pot brightness, threshold, current alert, AI activity/anomaly |
| `alert` | **Publisher** | `v1/devices/me/telemetry` | last alert code/message/active/source/temperature/threshold |
| `ai` | **Publisher** | `v1/devices/me/telemetry` | full AI results: temperature prediction, motion anomaly, recommendation count/text, model & collection info |
| `status` | **Subscriber** | `v1/devices/me/telemetry` | mode, subscriber online, light, light brightness, servo, door, buzzer, LED, uptime |

Each device receives its own attributes on connect to `v1/devices/me/attributes`:

```json
{
  "device": "device01",
  "role": "publisher",
  "system": "SmartSense AI",
  "topic_local": "smartsense/device01/#",
  "ai_version": 3,
  "ai_temp_horizon_s": 60
}
```

The Subscriber device sends the same attributes with `"role": "subscriber"`. In
single-device compatibility mode the role is `"unique"` and all four local topics
go to that one device.

While ThingsBoard is unreachable, the forwarder remembers the last mapped message
per local topic (telemetry, status, alert, ai) for each device and republishes it
after reconnection.

---

## 2. Setup

### 2.1 Create the two ThingsBoard devices and tokens

1. Log in to your ThingsBoard instance (ThingsBoard Cloud EU/US or a local server).
2. Go to **Entities → Devices → Add new device** and create **two devices**, for
   example `SmartSense Publisher` and `SmartSense Subscriber`.
3. Open each device and click **Copy access token**.
4. In this project, paste the tokens into:

   ```text
   thingsboard/thingsboard-token-publisher.txt
   thingsboard/thingsboard-token-subscriber.txt
   ```

   You can copy `thingsboard-token.example.txt` as a template. You can also paste a
   full `curl` command or ThingsBoard URL: the forwarder extracts the token
   automatically.
   Or define environment variables instead:

   ```bat
   set THINGSBOARD_TOKEN_PUBLISHER=YOUR_PUBLISHER_TOKEN
   set THINGSBOARD_TOKEN_SUBSCRIBER=YOUR_SUBSCRIBER_TOKEN
   ```

   Legacy single-device mode: put one token in `thingsboard-token.txt` or set
   `THINGSBOARD_TOKEN`; all topics then go to that single device.

Token files (`thingsboard/thingsboard-token*.txt`, except the example) are ignored by
`.gitignore`. Never commit a real token. If the device names are reversed, simply
swap the contents of the two token files.

### 2.2 Choose the ThingsBoard endpoint

| Scenario | Variables |
| --- | --- |
| ThingsBoard Cloud EU (default) | default `THINGSBOARD_HOST=mqtt.eu.thingsboard.cloud`, `THINGSBOARD_PORT=1883` |
| ThingsBoard Cloud US/international | `THINGSBOARD_HOST=mqtt.thingsboard.cloud`, `THINGSBOARD_PORT=1883` |
| ThingsBoard Cloud (TLS) | `THINGSBOARD_TLS=1` (port defaults to 8883) |
| Local ThingsBoard | `THINGSBOARD_HOST=localhost` (or server IP), `THINGSBOARD_PORT=1883` (adjust if different), TLS off unless configured |

If you copy a URL from the ThingsBoard device page (for example
`http://eu.thingsboard.cloud/api/v1/<token>/telemetry`), the forwarder also accepts
`THINGSBOARD_HOST=eu.thingsboard.cloud` or the full URL and normalizes it to
`mqtt.eu.thingsboard.cloud`.

Full variable table:

| Variable | Default | Purpose |
| --- | --- | --- |
| `THINGSBOARD_HOST` | `mqtt.eu.thingsboard.cloud` | ThingsBoard MQTT host (EU default; use `mqtt.thingsboard.cloud` for US) |
| `THINGSBOARD_PORT` | `1883` (`8883` if `THINGSBOARD_TLS=1`) | ThingsBoard MQTT port |
| `THINGSBOARD_TLS` | `0` | Set `1` for TLS (`tls_set()` with system CAs) |
| `THINGSBOARD_TOKEN_PUBLISHER` | — | Publisher device access token (overrides publisher token file) |
| `THINGSBOARD_TOKEN_SUBSCRIBER` | — | Subscriber device access token (overrides subscriber token file) |
| `THINGSBOARD_TOKEN_FILE_PUBLISHER` | `thingsboard/thingsboard-token-publisher.txt` | Publisher token file path |
| `THINGSBOARD_TOKEN_FILE_SUBSCRIBER` | `thingsboard/thingsboard-token-subscriber.txt` | Subscriber token file path |
| `THINGSBOARD_TOKEN` | — | Legacy single-device token (all topics to one device) |
| `THINGSBOARD_TOKEN_FILE` | `thingsboard/thingsboard-token.txt` | Legacy single-device token file |
| `THINGSBOARD_VERBOSE` | `0` | Log every forwarded payload when `1` |
| `MQTT_HOST` / `MQTT_PORT` | `127.0.0.1` / `1883` | Local Mosquitto broker |
| `DEVICE_ID` | `device01` | Local topic device segment |

### 2.3 Start the forwarder

Start Mosquitto, server and AI service first (`run.cmd`, or manually). Then:

```bash
python thingsboard\forwarder.py
```

`run.cmd` starts it automatically if both Publisher and Subscriber tokens are
configured (two token files or both env variables), or if a legacy single token is
configured; otherwise it prints `[Info] ThingsBoard non configure`.

Expected console output:

```text
[TB] passerelle SmartSense AI -> ThingsBoard
     local    : 127.0.0.1:1883 (smartsense/device01/...)
     cible    : mqtt.eu.thingsboard.cloud:1883 (TLS=non)
     publisher : telemetry, alert, ai -> v1/devices/me/telemetry + attributes
     subscriber: status -> v1/devices/me/telemetry + attributes
[MQTT] connecte a 127.0.0.1:1883, ecoute smartsense/device01/telemetry, ...
[TB] connecte a ThingsBoard mqtt.eu.thingsboard.cloud:1883 (publisher, device01)
[TB] connecte a ThingsBoard mqtt.eu.thingsboard.cloud:1883 (subscriber, device01)
```

---

## 3. ThingsBoard telemetry keys

Use these keys in ThingsBoard widgets (device **Latest telemetry** should show them
as soon as local devices/server/AI publish). Keys below are split by ThingsBoard
device: **Publisher** receives sensors + alerts + AI; **Subscriber** receives
status/actuator keys.

### Sensors (from `telemetry`, Publisher device)

| Key | Type | Meaning |
| --- | --- | --- |
| `temperature` | number (°C) | BME280 temperature |
| `humidity` | number (%) | BME280 humidity |
| `pressure` | number (hPa) | BME280 pressure |
| `motion` | 0/1 | PIR motion |
| `motion_count` | integer | Publisher motion counter |
| `pot` | integer (0–4095) | Raw potentiometer ADC |
| `pot_brightness` | number (0–100) | Potentiometer brightness setting |
| `threshold` | number (°C) | Current temperature threshold |
| `alert` | string | Current telemetry alert code (empty if none) |
| `ai_activity` | string | Activity returned by Publisher/CV/AI |
| `ai_anomaly` | 0/1 | Anomaly flag included in telemetry |

### Actuators and Subscriber state (from `status`, Subscriber device)

| Key | Type | Meaning |
| --- | --- | --- |
| `mode` | string | `auto` or `manual` |
| `subscriber_online` | 0/1 | `status == online` (offline comes from LWT) |
| `light` | 0/1 | Green lamp state |
| `light_brightness` | number (0–100) | Actual lamp PWM brightness |
| `servo` | integer (0–180°) | Door servo angle |
| `door_open` | 0/1 | Door open |
| `buzzer` | 0/1 | Buzzer active |
| `led` | string | `green` or `red` |
| `subscriber_uptime_s` | integer | Subscriber uptime in seconds |

### AI temperature prediction (from `ai`, Publisher device)

| Key | Type | Meaning |
| --- | --- | --- |
| `ai_temp_exceeds` | 0/1 | Prediction: threshold will be exceeded within horizon |
| `ai_temp_probability` | 0..1 | Model/fallback probability |
| `ai_temp_predicted` | °C | Predicted temperature at horizon end |
| `ai_temp_current` | °C | Current temperature |
| `ai_temp_threshold` | °C | Threshold used by prediction |
| `ai_temp_horizon_s` | seconds | Prediction horizon (60 by default) |
| `ai_temp_trend_per_min` | °C/min | Recent trend |
| `ai_temp_mode` | string | `modele` or `heuristique` |
| `ai_temp_source` | string | Training data source or fallback rule |
| `ai_model_loaded` | 0/1 | v3 model loaded |
| `ai_model_mode` | string | `modele` or `collecte` |
| `ai_collected_rows` | integer | Collected history rows |
| `ai_activity` / `ai_anomaly` / `ai_env_anomaly` | string/0-1 | Legacy activity + global/environment anomaly |

### AI motion anomaly (from `ai`, Publisher device)

| Key | Type | Meaning |
| --- | --- | --- |
| `ai_motion_anomaly` | 0/1 | Unusual motion detected |
| `ai_motion_score` | 0..1 | Anomaly score |
| `ai_motion_reason` | string | `normal`, `horaire_inhabituel`, `rafale_inhabituelle`, or combination `+` |
| `ai_motion_events_per_min` | integer | PIR events in recent window |
| `ai_motion_burst_limit` | integer | Learned/fallback burst limit |
| `ai_motion_events_total` | integer | Collected motion events count |

### AI recommendations (from `ai`, Publisher device)

| Key | Type | Meaning |
| --- | --- | --- |
| `ai_recommendation_count` | integer | Number of recommendations (max 4 sent) |
| `ai_recommendation_1` … `ai_recommendation_4` | string | Formatted `[P<priority>] Title: message` |
| `ai_recommendation_1_priority` … `_4_priority` | integer | 1 critical, 2 warning, 3 info |

### Alerts (from `alert`, Publisher device)

| Key | Type | Meaning |
| --- | --- | --- |
| `last_alert` | string | `high_temperature`, `ai_anomaly`, or empty (cleared) |
| `alert_active` | 0/1 | Alert active |
| `last_alert_message` | string | Human message |
| `last_alert_source` | string | `device` or `ai` |
| `last_alert_temperature` | °C | Temperature included in alert |
| `last_alert_threshold` | °C | Threshold included in alert |

---

## 4. Suggested ThingsBoard dashboard widgets

Create dashboards in ThingsBoard bound to the matching device entity:
- **Publisher dashboard** (`SmartSense Publisher`): sensors, AI prediction, motion
  anomaly, recommendations and alerts.
- **Subscriber dashboard** (`SmartSense Subscriber`): mode, lamp, door, buzzer, LED,
  online state and uptime.

Suggested widgets:

1. **Temperature / humidity / pressure time series** — Publisher device, time series
   chart with keys `temperature`, `humidity`, `pressure`.
2. **Lamp and door state** — Subscriber device, state/boolean widgets or cards with
   `light`, `light_brightness`, `door_open`, `servo`, `mode`, `subscriber_online`.
3. **Motion indicator** — Publisher device, boolean/status widget for `motion`, plus
   chart for `motion_count`.
4. **AI temperature prediction card** — Publisher device, value/gauge cards:
   - boolean/status for `ai_temp_exceeds` (label "Dépassement prévu");
   - percentage/vertical gauge for `ai_temp_probability`;
   - value cards for `ai_temp_predicted` and `ai_temp_current` vs `ai_temp_threshold`;
   - text/status for `ai_temp_mode` (`modele` or `heuristique`).
5. **AI motion anomaly card** — Publisher device, status for `ai_motion_anomaly` (0/1), text for
   `ai_motion_reason`, charts for `ai_motion_events_per_min` and
   `ai_motion_burst_limit`.
6. **AI recommendations** — Publisher device, HTML/value card showing
   `ai_recommendation_count` and `ai_recommendation_1`..`_4` (or a table widget with
   those keys).
7. **Alerts** — Publisher device, status card for `alert_active` and `last_alert`,
   text for `last_alert_message`, chart for `last_alert_temperature`.

Widgets can use the default time window ("Last 1 minute") for live classroom demo;
telemetry updates every 2 s from the Publisher, AI results follow changes/periodic
updates, status follows changes (and periodically every 5 s).

---

## 5. Testing the forwarder locally (without ThingsBoard)

Because ThingsBoard's MQTT API is just MQTT topics, you can test the bridge against
local Mosquitto: start Mosquitto, run forwarder with
`THINGSBOARD_HOST=127.0.0.1`, `THINGSBOARD_PORT=1883`, `THINGSBOARD_TOKEN=test`
(legacy single device) or `THINGSBOARD_TOKEN_PUBLISHER` / `THINGSBOARD_TOKEN_SUBSCRIBER`
(two devices),
`THINGSBOARD_VERBOSE=1`, and subscribe to `v1/devices/me/#` in another client:

```bash
tools\mosquitto\mosquitto_sub.exe -h localhost -t "v1/devices/me/#" -v
```

Publish telemetry/status/ai/alert locally or start the Wokwi simulations and you
should see the mapped JSON telemetry and attributes in the subscriber window.

---

## 6. Errors and troubleshooting

| Symptom | Cause / fix |
| --- | --- |
| `[TB] Aucun jeton ThingsBoard trouve.` | Missing token files. Put the Publisher token in `thingsboard/thingsboard-token-publisher.txt` and Subscriber token in `thingsboard/thingsboard-token-subscriber.txt` (or set both env variables). Legacy single token in `thingsboard-token.txt` also works. |
| `[TB] Configuration incomplete : jeton manquant ...` | Only one of the two devices is configured. Add the missing Publisher or Subscriber token (or remove the dual file/env and use legacy single mode). |
| `[TB] connexion ThingsBoard refusee` / bad username or password | Invalid/expired token, wrong host/port, TLS mismatch, or device token reset. Re-copy access token from the device; check `THINGSBOARD_HOST`, `THINGSBOARD_PORT`, `THINGSBOARD_TLS`. |
| `[TB] connexion ThingsBoard impossible (...)` | Network/DNS/firewall problem or local ThingsBoard server not running. Check host/port, internet, port 1883/8883; forwarder retries automatically in background. |
| Local broker error `[MQTT] broker local injoignable` | Mosquitto not running or `MQTT_HOST`/`MQTT_PORT` wrong; start broker; forwarder retries. |
| Forwarder connected but ThingsBoard shows no data | Check `[MQTT] connecte ... ecoute ...` (subscribed local topics), verify local traffic with `mosquitto_sub -t "smartsense/device01/#" -v`, enable `THINGSBOARD_VERBOSE=1` to see `[TB] ->` payloads, and open the device **Latest telemetry** tab. |
| Data works locally but not on ThingsBoard Cloud | Port 1883 may be blocked; try `THINGSBOARD_TLS=1` (port 8883) or another network; confirm region host (`mqtt.eu.thingsboard.cloud` for EU, `mqtt.thingsboard.cloud` for US). |
| Token file accidentally committed | `.gitignore` excludes `thingsboard/thingsboard-token*.txt` except the example, but if a real token was exposed, reset it in ThingsBoard immediately. |
| ThingsBoard forwarder not started by `run.cmd` | Expected if tokens are not configured; `run.cmd` prints `[Info] ThingsBoard non configure`. Add both token files or env variables and relaunch. |
