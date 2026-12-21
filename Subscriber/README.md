# Subscriber — ESP32 Actuator and Display Node (SmartSense AI)

This PlatformIO project is the **Subscriber** board simulated in Wokwi. It listens to
MQTT telemetry/commands, drives the room actuators and LCD, and publishes its full
retained status with a last-will offline message. It never talks directly to the
Publisher — everything goes through the local Mosquitto broker.

Full project documentation: [`../README.md`](../README.md). Scenarios:
[`../SCENARIOS.md`](../SCENARIOS.md).

## Hardware and pins

| Component | Pin | Notes |
| --- | --- | --- |
| LCD1602 I2C | I2C SDA 21, SCL 22 | Address `0x27` |
| Servo (door) | D14 | Automatic 0°/90°, manual command 0–180° |
| Green LED (smart lamp) | D25 | PWM brightness 0–100 % |
| Red LED (alert) | D26 | ON during temperature or AI alert |
| Buzzer | D13 | 400 ms ON / 400 ms OFF during alert; 300 ms manual beep |

Wokwi circuit: `diagram.json`.

## Behaviour

- Subscribes: `smartsense/device01/telemetry`, `smartsense/device01/command`.
- Publishes: `smartsense/device01/status` (retained, client ID
  `smartsense-subscriber`) with mode and all actuator states; LWT sends retained
  `{"device":"device01","node":"subscriber","status":"offline"}`.
- MQTT buffer 4096 bytes, broker `host.wokwi.internal:1883` (change `MQTT_HOST` and
  Wi-Fi credentials for real boards).

### LCD pages (rotate every 3 s)

1. Lighting + motion: `Light:ON/OFF xx%`, `Motion:YES/NO`
2. Automatic door: `Door: OPEN/CLOSED`, `Angle: 90 deg`
3. Temperature: `Temp: xx.xC`, `Alert: ON/OFF`
4. Combined: `Status: OK` or `ALERT:HIGH TEMP` / `ALERT:AI ANOM`, `M:Y L:Y D:Y A:Y`

If no telemetry for 15 s: LCD shows `NO DATA` / `Wait Publisher`.

### Auto mode (default)

- PIR motion turns green lamp ON at current brightness and opens door servo to 90°;
  after 5 s without motion (`DELAI_LUMIERE_MS` / `DELAI_PORTE_MS`) lamp OFF and door
  back to 0°.
- Red LED and intermittent buzzer whenever an alert is active.
- Manual commands still work; manual light/servo command clears the auto flag for
  that device.
- If telemetry is lost for 15 s (`TELEMETRIE_PERDUE_MS`), closes the door and turns
  the lamp off for safety.

### Manual mode

- Local PIR automation is disabled; only MQTT/dashboard commands apply.
- Alert (red LED + buzzer) still works in manual mode.

### Supported commands on `command`

`light` (`value`), `brightness` (`value` 0–100), `brightness_pot`, `servo` (`angle`
0–180), `buzzer`, `mode` (`auto`/`manual`). Temperature threshold `set_threshold` is
handled by the Publisher, not here.

## Build and simulate

```bash
cd Subscriber
pio run
```

Expected: `[SUCCESS]`. Output: `.pio/build/esp32dev/firmware.bin` and `firmware.elf`
(referenced by `wokwi.toml`). In VS Code: `F1` → **Wokwi: Start Simulator**. Serial
monitor (115200) shows `MQTT connecte`, `Abonne a telemetry et command`, and the LCD
shows `SmartSense AI` once ready.

## Common errors

| Problem | Fix |
| --- | --- |
| LCD blank | I2C address must be `0x27`; check SDA D21/SCL D22 and `diagram.json`. |
| LCD shows `NO DATA` / `T:0.0C` | No telemetry for 15 s: start Publisher, check Mosquitto and `smartsense/device01/telemetry`. |
| Servo/light does not react to motion | Mode must be `auto`; potentiometer > 0 %; PIR wired D32 on Publisher; check retained `status`. |
| LED/buzzer stays on | An active alert exists (`ai_anomaly` or `high_temperature`); clear temperature/AI anomaly or check `alert` telemetry. |
| MQTT `rc=-2` | Mosquitto not running or Wokwi gateway issue; see main README troubleshooting. |
