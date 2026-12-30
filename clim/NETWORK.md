# Change the PC IP address

When you change network (new Wi-Fi or router), the PC gets a new IP. Update it in these 3 files:

1. `server.py` — line `MQTT_HOST = os.environ.get("MQTT_HOST", "192.168.1.109")`
2. `emetteur/src/main.cpp` — line `const char* MQTT_HOST = "192.168.1.109";`
3. `recepteur/src/main.cpp` — line `const char* MQTT_HOST = "192.168.1.109";`

Steps:

1. Find the new PC IP.
   - Windows: run `ipconfig` and look for "IPv4 Address" on your Wi-Fi/Ethernet adapter.
   - Linux/macOS: run `ip a` or `ifconfig`.
2. Replace `192.168.1.109` with the new IP in the 3 files above.
3. For the ESP32 boards, rebuild and upload the firmware (PlatformIO or Arduino IDE).
4. Restart the server and the MQTT broker (`run.bat` or `run.sh`).

The broker listens on `0.0.0.0:1883`, so it does not need an IP change.

Optional: you can also set the environment variable `MQTT_HOST` instead of editing `server.py`.