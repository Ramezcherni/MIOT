@echo off
chcp 65001 >nul
title Projet IoT - serveur
cd /d "%~dp0"

where python >nul 2>nul
if errorlevel 1 (
    echo [ERREUR] Python introuvable.
    echo Installe Python 3.10 ou plus recent depuis https://www.python.org/downloads/
    echo et coche "Add python.exe to PATH" pendant l'installation.
    pause
    exit /b 1
)

python -c "import flask, paho.mqtt.client, firebase_admin" >nul 2>nul
if errorlevel 1 (
    echo Installation des dependances ^(flask, paho-mqtt, firebase-admin^)...
    python -m pip install --quiet -r requirements.txt
    if errorlevel 1 (
        echo [ERREUR] Installation impossible. Lance manuellement :
        echo     python -m pip install -r requirements.txt
        pause
        exit /b 1
    )
)

echo.
echo   Tableau de bord : http://localhost:5000
echo   Broker MQTT     : broker.hivemq.com:1883
echo   Arret           : Ctrl+C
echo.

python server.py
echo.
echo Le serveur s'est arrete.
pause
