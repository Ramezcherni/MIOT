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

## Set up on another PC or another Wi-Fi
1. Find the new PC IP address (run `ipconfig` on Windows or `ip a` on Linux). Write it down.
2. Edit `emetteur/src/main.cpp` and `recepteur/src/main.cpp`:
   - Set `WIFI_SSID` and `WIFI_PASS` to the new Wi-Fi name and password.
   - Set `MQTT_HOST` to the new PC IP address.
3. If the PC IP changed, also update `server.py` if it uses a fixed broker address (see `NETWORK.md`).
4. ThingsBoard: the host and token are stored in `thingsboard-host.txt` and `thingsboard-token.txt`. Edit these two files if you use another ThingsBoard account or device. You can also set `THINGSBOARD_HOST` and `THINGSBOARD_TOKEN` as environment variables.
5. Firebase: put your Firebase service account JSON file in the project root, or set `FIREBASE_CREDENTIALS` to its path.
6. Install Python packages: `pip install -r requirements.txt`.
7. Start the broker and server: run `run.bat` (Windows) or `run.sh` (Linux/macOS).
8. Open the dashboard at `http://localhost:5000`.
9. Flash both ESP32 boards with the updated firmware.
10. Check the serial output for `MQTT connecte` and `ThingsBoard connecte`. Then check that telemetry appears in ThingsBoard.
