#!/usr/bin/env python3
"""Configuration partagee du module IA SmartSense AI.

Tout ce qui concerne l'IA est dans le dossier AI/ :
  - service.py            service MQTT (collecte, predictions, anomalies, recommandations)
  - train.py              entrainement des modeles a partir de l'historique collecte
  - features.py           extraction des variables et logique de prediction
  - recommandations.py    analyse d'usage et recommandations d'automatisation
  - donnees_historiques.csv / evenements_mouvement.csv  donnees collectees
  - modele_ia.joblib      modele entraine (cree par train.py)
  - rapport_entrainement.txt
"""

import os

BASE_DIR = os.path.dirname(os.path.abspath(__file__))

# Permet de rediriger les donnees/modeles (tests, autre machine) sans toucher au dossier AI/.
DATA_DIR = os.environ.get("SMARTSENSE_AI_DATA_DIR", BASE_DIR)

HISTORY_PATH = os.path.join(DATA_DIR, "donnees_historiques.csv")
MOTION_EVENTS_PATH = os.path.join(DATA_DIR, "evenements_mouvement.csv")
MODEL_PATH = os.path.join(DATA_DIR, "modele_ia.joblib")
REPORT_PATH = os.path.join(DATA_DIR, "rapport_entrainement.txt")
ACTIVITY_DATA_PATH = os.path.join(BASE_DIR, "donnees_capteurs.csv")

# ---------------------------------------------------------------- MQTT
MQTT_HOST = os.environ.get("MQTT_HOST", "127.0.0.1")
MQTT_PORT = int(os.environ.get("MQTT_PORT", "1883"))
DEVICE_ID = os.environ.get("DEVICE_ID", "device01")
TOPIC_TELEMETRY = f"smartsense/{DEVICE_ID}/telemetry"
TOPIC_STATUS = f"smartsense/{DEVICE_ID}/status"
TOPIC_COMMAND = f"smartsense/{DEVICE_ID}/command"
TOPIC_ALERT = f"smartsense/{DEVICE_ID}/alert"
TOPIC_AI = f"smartsense/{DEVICE_ID}/ai"

# ---------------------------------------------------------------- Collecte
HORIZON_TEMPERATURE_S = int(os.environ.get("AI_HORIZON_TEMPERATURE_S", "60"))
MOTION_BURST_WINDOW_S = int(os.environ.get("AI_MOTION_BURST_WINDOW_S", "60"))
MOTION_ANOMALY_HOLD_S = int(os.environ.get("AI_MOTION_ANOMALY_HOLD_S", "15"))
RECOMMANDATIONS_PERIODE_S = int(os.environ.get("AI_RECOMMANDATIONS_PERIODE_S", "5"))
PUBLISH_PERIODE_S = int(os.environ.get("AI_PUBLISH_PERIODE_S", "5"))

# Taille memoire du service (nombre de lignes gardees pour les features/recommandations).
FENETRE_MEMOIRE = 1200
FENETRE_FEATURES = 15

# Minimum de lignes reelles pour entrainer sur les donnees collectees uniquement.
MIN_LIGNES_TEMPERATURE = 120
MIN_EVENEMENTS_MOUVEMENT = 20

AI_VERSION = 3

# Colonnes du fichier de collecte (une ligne par telemetry, + etat du Subscriber).
COLONNES_HISTORIQUE = [
    "timestamp",
    "epoch",
    "temperature",
    "humidity",
    "pressure",
    "motion",
    "motion_count",
    "pot",
    "brightness_pot",
    "threshold",
    "alert",
    "hour",
    "weekday",
    "mode",
    "light",
    "brightness",
    "servo",
    "door_open",
    "buzzer",
]

COLONNES_MOUVEMENT = [
    "timestamp",
    "epoch",
    "hour",
    "weekday",
    "duration_s",
    "temperature",
    "threshold",
]
