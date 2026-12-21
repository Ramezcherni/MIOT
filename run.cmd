@echo off
setlocal
chcp 65001 >nul
title SmartSense AI - demarrage
cd /d "%~dp0"

echo.
echo ============================================
echo   SmartSense AI - demarrage complet
echo ============================================
echo.

REM --- 1. Python et dependances ---
where python >nul 2>nul
if errorlevel 1 (
    echo [ERREUR] Python introuvable.
    echo Installe Python 3.10 ou plus recent depuis https://www.python.org/downloads/
    echo et coche "Add python.exe to PATH" pendant l'installation.
    pause
    exit /b 1
)

python -c "import flask, paho.mqtt.client, sklearn, pandas, joblib" >nul 2>nul
if errorlevel 1 (
    echo Installation des dependances ^(flask, paho-mqtt, firebase-admin, scikit-learn, pandas^)...
    python -m pip install --quiet -r requirements.txt
    if errorlevel 1 (
        echo [ERREUR] Installation impossible. Lance manuellement :
        echo     python -m pip install -r requirements.txt
        pause
        exit /b 1
    )
)

REM --- 2. Mosquitto local (port 1883) ---
netstat -ano | findstr ":1883" | findstr "LISTENING" >nul
if not errorlevel 1 (
    echo [OK] Un broker MQTT ecoute deja sur le port 1883.
    goto :serveur
)

if not exist "tools\mosquitto\mosquitto.exe" (
    echo [ERREUR] tools\mosquitto\mosquitto.exe introuvable.
    echo Installe Mosquitto avec : winget install EclipseFoundation.Mosquitto
    echo ou extrais l'installateur dans tools\mosquitto\ ^(voir README, section 5^).
    pause
    exit /b 1
)

echo [1/4] Demarrage de Mosquitto sur le port 1883...
start "SmartSense - Mosquitto" cmd /k tools\mosquitto\mosquitto.exe -c mosquitto\mosquitto.conf
ping -n 3 127.0.0.1 >nul

netstat -ano | findstr ":1883" | findstr "LISTENING" >nul
if errorlevel 1 (
    echo [Attention] Mosquitto ne repond pas encore sur le port 1883.
    echo Regarde la fenetre "SmartSense - Mosquitto" pour voir l'erreur.
) else (
    echo [OK] Mosquitto ecoute sur 127.0.0.1:1883.
)

:serveur
REM --- 3. Verification de la puce BME280 ---
if not exist "Publisher\bme280.chip.wasm" (
    echo [Attention] Publisher\bme280.chip.wasm est introuvable.
    echo Dans Publisher, lance : wokwi-cli chip compile bme280.chip.c
)

REM --- 4. Modele IA (collecte puis entrainement manuel) ---
if not exist "AI\modele_ia.joblib" (
    echo [2/4] IA en mode collecte : les donnees s'accumulent dans AI\donnees_historiques.csv.
    echo        Apres quelques minutes, lancez dans un autre terminal : python AI\train.py
)

REM --- 5. Serveur + tableau de bord + service IA ---
echo [3/4] Demarrage du serveur, du tableau de bord et du service IA...
start "SmartSense - Serveur" cmd /k python server.py
start "SmartSense - IA" cmd /k python AI\service.py

REM --- 6. Passerelle ThingsBoard (optionnelle, si les jetons sont configures) ---
if defined THINGSBOARD_TOKEN_PUBLISHER if defined THINGSBOARD_TOKEN_SUBSCRIBER goto :thingsboard
if exist "thingsboard\thingsboard-token-publisher.txt" if exist "thingsboard\thingsboard-token-subscriber.txt" goto :thingsboard
if defined THINGSBOARD_TOKEN goto :thingsboard
if exist "thingsboard\thingsboard-token.txt" goto :thingsboard
echo [Info] ThingsBoard non configure : voir thingsboard\README.md
goto :thingsboard_fin
:thingsboard
echo [Info] Demarrage de la passerelle ThingsBoard...
start "SmartSense - ThingsBoard" cmd /k python thingsboard\forwarder.py
:thingsboard_fin

ping -n 4 127.0.0.1 >nul

echo [4/4] Ouverture du navigateur...
start "" "http://localhost:5000"

echo.
echo   Tableau de bord : http://localhost:5000
echo   Broker MQTT     : 127.0.0.1:1883 ^(Mosquitto local^)
echo   Topics          : smartsense/device01/...
echo.
echo   Fenetres ouvertes :
echo     - SmartSense - Mosquitto  : laisse-la ouverte
echo     - SmartSense - Serveur    : laisse-la ouverte
echo     - SmartSense - IA         : laisse-la ouverte
echo     - SmartSense - ThingsBoard : optionnelle ^(si jeton configure^)
echo.
echo   Pour la simulation : ouvre Publisher et Subscriber dans VS Code
echo   et lance "Wokwi: Start Simulator" sur chaque dossier.
echo.
echo   Tout s'arrete en fermant les fenetres ci-dessus.
echo.
pause
endlocal
