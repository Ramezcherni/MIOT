@echo off
cd /d %~dp0
start "MQTT Broker" cmd /k python mosquitto\broker_local.py
timeout /t 2 /nobreak >nul
python server.py
taskkill /FI "WINDOWTITLE eq MQTT Broker*" /F >nul 2>&1