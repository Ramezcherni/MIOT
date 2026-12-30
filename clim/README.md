# SmartSense AI — ESP32 nodes

Two nodes: `emetteur` (sensors) and `recepteur` (actuators + LCD).

## Arduino IDE setup
1. Install the ESP32 board package (Tools > Board > Boards Manager > "esp32").
2. Open `emetteur/emetteur.ino` or `recepteur/recepteur.ino` (File > Open).
3. Install libraries (Sketch > Include Library > Manage Libraries):
   - emetteur: PubSubClient, ArduinoJson, Adafruit BME280 Library, Adafruit Unified Sensor
   - recepteur: PubSubClient, ArduinoJson, LiquidCrystal I2C
4. Select board "ESP32 Dev Module".
5. Edit `src/main.cpp` in each folder: set `WIFI_SSID`, `WIFI_PASS`, `MQTT_HOST` (your PC IP running Mosquitto).
6. Upload.

## Mosquitto
Run `mosquitto/mosquitto.conf` on the PC. Point `MQTT_HOST` to that PC's IP.
