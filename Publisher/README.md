# Publisher — ESP32 Sensor Node (SmartSense AI)

This PlatformIO project is the **Publisher** board simulated in Wokwi. It reads the
room sensors and publishes telemetry and alerts to the local Mosquitto broker over
MQTT. It does not control actuators and does not communicate directly with the
Subscriber board — all board-to-board communication goes through MQTT.

Full project documentation: [`../README.md`](../README.md). Scenarios:
[`../SCENARIOS.md`](../SCENARIOS.md).

## Hardware and pins

| Component | Pin | Notes |
| --- | --- | --- |
| BME280 | I2C SDA 21, SCL 22 | Wokwi custom chip at `0x77`; tries `0x76` as fallback for real modules |
| PIR motion sensor | D32 | HIGH = motion (also auto-lamp) |
| Potentiometer | D34 | Temperature threshold 15–40 C (analog 0–4095 mapped to 15–40) |
| IR receiver | D33 | Telecommande (codes ON/OFF, servo, buzzer) |

Wokwi circuit: `diagram.json`. Custom BME280 chip files: `bme280.chip.c`,
`bme280.chip.json`, `bme280.chip.wasm`, `wokwi-api.h`. If WASM is missing, run from
this folder:

```bash
wokwi-cli chip compile bme280.chip.c
```

## Behaviour

- Reads BME280 every second; reads PIR and potentiometer regularly.
- Publishes `smartsense/device01/telemetry` every 2 s and immediately on motion or
  brightness change.
- Temperature threshold: default **30.0 °C**, adjustable **15–40 °C** in 0.5 °C steps
  via MQTT `{"action":"set_threshold","value":28.5}` on
  `smartsense/device01/command`.
- Publishes `smartsense/device01/alert` only on change:
  - `high_temperature` when temperature > threshold (`source: "device"`),
  - `ai_anomaly` when the AI reports an anomaly (`source: "ai"`),
  - `cleared` when back to normal.
- Subscribes to `smartsense/device01/ai`: reads `activity` and `anomaly`, includes
  them in telemetry as `ai_activity` and `ai_anomaly`, and converts `anomaly` into
  the `ai_anomaly` alert.
- MQTT client ID `smartsense-publisher`; MQTT buffer **4096 bytes** so the extended
  AI payload (prediction, motion anomaly, recommendations) fits.
- Broker address `host.wokwi.internal:1883` (Wokwi gateway reaches the PC).
  For real hardware, change `MQTT_HOST` to the PC LAN IP and set Wi-Fi credentials.

## Build and simulate

```bash
cd Publisher
pio run
```

Expected: `[SUCCESS]`. Output: `.pio/build/esp32dev/firmware.bin` and `firmware.elf`
(referenced by `wokwi.toml`).

In VS Code with PlatformIO and Wokwi extensions: open this folder, then `F1` →
**Wokwi: Start Simulator**. Serial monitor (115200 baud) shows Wi-Fi, MQTT
connection, `Abonne a ai`, and published values. Click the BME280 chip to move
temperature/humidity/pressure sliders; click the PIR + **Simulate Motion**; turn the
potentiometer to change brightness.

## MQTT summary

Subscribes: `smartsense/device01/command` (`set_threshold`),
`smartsense/device01/ai`.

Publishes:

- `smartsense/device01/telemetry` — `device`, `node`, `uptime`, `temperature`,
  `humidity`, `pressure`, `motion`, `motion_count`, `pot`, `brightness`, `threshold`,
  `alert`, `ai_activity`, `ai_anomaly`.
- `smartsense/device01/alert` — `device`, `alert`, `message`, `temperature`,
  `threshold`, `source`.

## Common errors

| Problem | Fix |
| --- | --- |
| `BME280: NON` | Check `bme280.chip.*` files and SDA D21/SCL D22 wiring; compile WASM if missing. |
| MQTT `rc=-2` | Mosquitto not running on PC port 1883 or Wokwi gateway unavailable. |
| `host.wokwi.internal` does not resolve | Start Mosquitto; enable `[net] gateway = "ws://localhost:9011"` in `wokwi.toml` and run `wokwigw`, or use real hardware with PC IP. |
| Threshold command ignored | Publish JSON on `smartsense/device01/command` with action `set_threshold` and `value` 15–40; ensure server/broker connected. |
| Build fails | Run `pio run` and let PlatformIO install libraries from `platformio.ini`; check internet. |
