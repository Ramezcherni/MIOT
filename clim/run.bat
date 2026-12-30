@echo off
cd /d %~dp0
start "Broker" cmd /k python mosquitto\broker_local.py
timeout /t 2 /nobreak >nul
python server.py
