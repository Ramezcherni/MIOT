#!/usr/bin/env python3
"""
Serveur SmartSense AI : Mosquitto local + tableau de bord web.

Flux MQTT (broker Mosquitto local, port 1883) :
    Publisher  --smartsense/device01/telemetry--> serveur + Subscriber
    Publisher  --smartsense/device01/alert----->  serveur
    Subscriber --smartsense/device01/status---->  serveur (retained)
    serveur    --smartsense/device01/command--->  Subscriber
    serveur    --smartsense/device01/ai-------->  Publisher

Lancement :
    pip install -r requirements.txt
    python server.py
    -> http://localhost:5000

Variables d'environnement (facultatives) :
    MQTT_HOST (127.0.0.1), MQTT_PORT (1883), HTTP_PORT (5000),
    DEVICE_ID (device01), FIREBASE_CLE, FIREBASE_URL, FIREBASE_PATH.
"""

import json
import math
import os
import queue
import random
import threading
import time
from collections import deque
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime

import paho.mqtt.client as mqtt
from flask import Flask, jsonify, render_template, request

try:
    import firebase_admin
    from firebase_admin import credentials
    from firebase_admin import db as fb_db
except ImportError:  # le serveur fonctionne encore en memoire
    firebase_admin = None
    credentials = None
    fb_db = None

try:
    from sklearn.linear_model import LinearRegression
    import numpy as np
    SKLEARN_OK = True
except ImportError:
    LinearRegression = None
    np = None
    SKLEARN_OK = False

BASE_DIR = os.path.dirname(os.path.abspath(__file__))

# Mosquitto tourne sur le PC (voir mosquitto/mosquitto.conf).
MQTT_HOST = os.environ.get("MQTT_HOST", "192.168.1.109")
MQTT_PORT = int(os.environ.get("MQTT_PORT", "1883"))
HTTP_PORT = int(os.environ.get("HTTP_PORT", "5000"))
DEVICE_ID = os.environ.get("DEVICE_ID", "device01")
def _lire_fichier_texte(nom):
    chemin = os.path.join(BASE_DIR, nom)
    if os.path.isfile(chemin):
        try:
            with open(chemin, encoding="utf-8") as f:
                return f.read().strip()
        except OSError:
            return None
    return None

THINGSBOARD_HOST = os.environ.get("THINGSBOARD_HOST") or _lire_fichier_texte("thingsboard-host.txt") or "http://demo.thingsboard.io"
THINGSBOARD_TOKEN = os.environ.get("THINGSBOARD_TOKEN") or _lire_fichier_texte("thingsboard-token.txt") or ""
AI_INTERVAL = int(os.environ.get("AI_INTERVAL", "10"))

BASE_TOPIC = f"smartsense/{DEVICE_ID}"
TOPIC_TELEMETRY = f"{BASE_TOPIC}/telemetry"
TOPIC_ALERT = f"{BASE_TOPIC}/alert"
TOPIC_STATUS = f"{BASE_TOPIC}/status"
TOPIC_COMMAND = f"{BASE_TOPIC}/command"
TOPIC_AI = f"{BASE_TOPIC}/ai"

# Types d'evenements enregistres dans Firebase.
TYPES_PERSISTES = {"alert", "cmd", "ai", "systeme"}

AI_ACTIVITES = [
    "inconnue",
    "likely_occupied",
    "likely_empty",
    "moving",
    "sleeping",
]

app = Flask(__name__)
app.json.ensure_ascii = False
app.json.sort_keys = False

verrou = threading.Lock()

etat = {
    "telemetry": None,
    "status": None,
    "alert": None,
    "ai": {
        "activity": "inconnue",
        "anomaly": False,
        "env_anomaly": False,
        "temperature_prediction": {},
        "motion_anomaly": {},
        "recommendations": [],
        "usage_stats": {},
        "collecte": {},
        "model": {},
        "source": "aucune",
        "updated_at": None,
    },
    "derniere_commande": None,
}

# Echantillons de telemetrie pour le graphique (environ 6 minutes a 2 s).
historique_capteurs = deque(maxlen=180)
evenements = deque(maxlen=120)
alertes = deque(maxlen=30)
compteurs = {"telemetry": 0, "alert": 0, "status": 0, "ai": 0, "cmd": 0, "web": 0}
derniere_vue = {"publisher": 0.0, "subscriber": 0.0}
dernier_status_texte = ""

stockage = {
    "mode": "memoire",
    "chemin": "",
    "base": "",
    "synchronises": 0,
    "erreur": None,
}
cloud = None
file_cloud = queue.Queue()
thingsboard_queue = queue.Queue()
thingsboard_status = {"active": bool(THINGSBOARD_TOKEN), "envoyes": 0, "erreur": None, "host": THINGSBOARD_HOST}


def heure():
    return datetime.now().strftime("%H:%M:%S")


# --------------------------------------------------------------- Firebase


def trouver_cle():
    """Cle de service : FIREBASE_CLE, firebase-cle.json, puis *firebase-adminsdk*.json."""
    if os.environ.get("FIREBASE_CLE"):
        return os.path.abspath(os.environ["FIREBASE_CLE"])
    defaut = os.path.join(BASE_DIR, "firebase-cle.json")
    if os.path.isfile(defaut):
        return defaut
    for f in sorted(os.listdir(BASE_DIR)):
        if f.lower().endswith(".json") and "firebase-adminsdk" in f.lower():
            return os.path.join(BASE_DIR, f)
    return None


def trouver_url(cle):
    """URL de la Realtime Database : FIREBASE_URL, firebase-url.txt, puis deduite."""
    if os.environ.get("FIREBASE_URL"):
        return os.environ["FIREBASE_URL"].strip()
    p = os.path.join(BASE_DIR, "firebase-url.txt")
    if os.path.isfile(p):
        with open(p, encoding="utf-8") as f:
            return f.read().strip()
    return f"https://{cle['project_id']}-default-rtdb.europe-west1.firebasedatabase.app"


def trouver_chemin():
    brut = os.environ.get("FIREBASE_PATH")
    if not brut:
        p = os.path.join(BASE_DIR, "firebase-path.txt")
        if os.path.isfile(p):
            with open(p, encoding="utf-8") as f:
                brut = f.read().strip()
    return "/".join([x for x in (brut or "smartsense/evenements").split("/") if x])


def initialiser_firebase():
    global cloud

    stockage["chemin"] = trouver_chemin()
    if firebase_admin is None:
        stockage["erreur"] = "paquet firebase-admin absent (pip install firebase-admin)"
        return None

    cle_path = trouver_cle()
    if not cle_path:
        stockage["erreur"] = "aucune cle de service trouvee"
        return None

    try:
        with open(cle_path, encoding="utf-8") as f:
            cle = json.load(f)
        url = trouver_url(cle)
        if not firebase_admin._apps:
            firebase_admin.initialize_app(
                credentials.Certificate(cle_path), {"databaseURL": url}
            )
        ref = fb_db.reference(stockage["chemin"])
        ref.order_by_key().limit_to_last(1).get()  # verifie l'acces
        cloud = ref
        stockage.update(mode="firebase", base=url, erreur=None)
        print(f"[Firebase] connecte : {url} (chemin {stockage['chemin']})")
        return ref
    except Exception as erreur:  # cle invalide, base absente, reseau coupe...
        stockage["erreur"] = str(erreur)[:200]
        print(f"[Firebase] indisponible : {stockage['erreur']}")
        return None


def boucle_cloud():
    """Ecrit les evenements dans Firebase hors du chemin MQTT/HTTP."""
    while True:
        element = file_cloud.get()
        if cloud is None:
            continue
        try:
            cloud.push(element)
            with verrou:
                stockage["synchronises"] += 1
                stockage["erreur"] = None
                stockage["mode"] = "firebase"
        except Exception as erreur:
            with verrou:
                stockage["erreur"] = str(erreur)[:200]


def boucle_thingsboard():
    """Envoie les donnees a ThingsBoard hors du chemin MQTT/HTTP."""
    import requests

    while True:
        element = thingsboard_queue.get()
        if not THINGSBOARD_TOKEN:
            continue
        try:
            url = f"{THINGSBOARD_HOST.rstrip('/')}/api/v1/{THINGSBOARD_TOKEN}/telemetry"
            reponse = requests.post(url, json=element.get("payload", {}), timeout=8)
            if reponse.status_code >= 400:
                raise RuntimeError(f"HTTP {reponse.status_code}")
            with verrou:
                thingsboard_status["envoyes"] += 1
                thingsboard_status["erreur"] = None
        except Exception as erreur:
            with verrou:
                thingsboard_status["erreur"] = str(erreur)[:200]


def enqueue_thingsboard(kind, payload):
    """Met en file un envoi vers ThingsBoard (sans bloquer)."""
    if not THINGSBOARD_TOKEN:
        return
    thingsboard_queue.put({"kind": kind, "payload": payload or {}})


def _cdf_normale(x):
    return 0.5 * (1.0 + math.erf(x / math.sqrt(2.0)))


def generer_ia():
    """Analyse l'historique et publie un resultat IA detaille sur TOPIC_AI."""
    with verrou:
        echantillons = list(historique_capteurs)
        telemetrie = etat["telemetry"] or {}
        ia_actuelle = dict(etat["ai"] or {})

    if len(echantillons) < 5:
        collecte = {"lignes": len(echantillons)}
        resultat = {
            "activity": ia_actuelle.get("activity", "inconnue"),
            "anomaly": bool(ia_actuelle.get("anomaly", False)),
            "env_anomaly": False,
            "temperature_prediction": {},
            "motion_anomaly": {},
            "recommendations": [],
            "usage_stats": {},
            "collecte": collecte,
            "model": {"charge": False, "temperature_source": "collecte"},
            "source": "serveur",
            "updated_at": heure(),
        }
        return resultat

    temperatures = [e.get("temperature", 0.0) for e in echantillons]
    seuils = [e.get("threshold") for e in echantillons if e.get("threshold") is not None]
    seuil = float(seuils[-1]) if seuils else float(telemetrie.get("threshold") or 24.0)
    if seuil <= 0:
        seuil = float(telemetrie.get("threshold") or 24.0)

    n = len(temperatures)
    xs = list(range(n))
    try:
        if SKLEARN_OK:
            modele = LinearRegression()
            modele.fit([[x] for x in xs], temperatures)
            pente = float(modele.coef_[0])
            intercept = float(modele.intercept_)
        else:
            # Regression lineaire manuelle (moindres carres).
            mx = sum(xs) / n
            my = sum(temperatures) / n
            num = sum((x - mx) * (y - my) for x, y in zip(xs, temperatures))
            den = sum((x - mx) ** 2 for x in xs) or 1.0
            pente = num / den
            intercept = my - pente * mx
        residuals = [temperatures[i] - (intercept + pente * i) for i in range(n)]
        std = (sum(r * r for r in residuals) / max(1, n - 2)) ** 0.5
        std = max(std, 0.3)
        horizon = 15  # echantillons de 2 s = 30 s
        x_futur = n - 1 + horizon
        predite = intercept + pente * x_futur
        tendance_par_min = pente * 30.0  # 30 echantillons par minute
        # Probabilite de depasser le seuil (loi normale sur la prediction).
        z = (seuil - predite) / std
        proba = 1.0 - _cdf_normale(z)
        proba = max(0.0, min(1.0, proba))
        depassement = bool(predite > seuil)
        courante = float(temperatures[-1])
        anomalie_env = bool(courante > seuil + 1.0 or abs(temperatures[-1] - temperatures[-2]) > 2.0)
        anomalie = bool(ia_actuelle.get("anomaly", False) or anomalie_env)

        recommendations = []
        if depassement:
            recommendations.append({
                "priorite": 1,
                "titre": "Risque de depassement du seuil",
                "message": f"Temperature prevue {predite:.1f} C > seuil {seuil:.1f} C dans ~30 s.",
                "commande": {"action": "clim", "value": True},
            })
        if courante > seuil:
            recommendations.append({
                "priorite": 2,
                "titre": "Ouvrir la climatisation",
                "message": "La temperature actuelle depasse le seuil configure.",
                "commande": {"action": "clim", "value": True},
            })
        if seuil < 22.0:
            recommendations.append({
                "priorite": 2,
                "titre": "Seuil bas (< 22 C)",
                "message": "La consigne est inferieure a la norme de 22 C.",
                "commande": {"action": "set_threshold", "value": 22.0},
            })
        if not recommendations:
            recommendations.append({
                "priorite": 3,
                "titre": "Conditions normales",
                "message": "Aucune action requise, surveillance continue.",
                "commande": None,
            })

        resultat = {
            "activity": ia_actuelle.get("activity", "inconnue"),
            "anomaly": anomalie,
            "env_anomaly": anomalie_env,
            "temperature_prediction": {
                "predicted_temperature": round(predite, 2),
                "threshold": round(seuil, 2),
                "exceeds_threshold": depassement,
                "probability": round(proba, 4),
                "horizon_s": 30,
                "mode": "modele" if SKLEARN_OK else "regle",
                "source": "historique",
                "trend_per_min": round(tendance_par_min, 2),
                "current_temperature": round(courante, 2),
            },
            "motion_anomaly": {},
            "recommendations": recommendations,
            "usage_stats": {},
            "collecte": {"lignes": n},
            "model": {"charge": True, "temperature_source": "LinearRegression" if SKLEARN_OK else "moindres_carres"},
            "source": "serveur",
            "updated_at": heure(),
        }
        return resultat
    except Exception:
        return None


def boucle_ai():
    """Genere et publie un resultat IA periodiquement."""
    while True:
        try:
            resultat = generer_ia()
            if resultat is not None:
                # Publier sur MQTT (topic ai) via le client deja connecte.
                if client.is_connected():
                    client.publish(TOPIC_AI, json.dumps(resultat, ensure_ascii=False))
                with verrou:
                    etat["ai"] = fusionner_ai(etat["ai"], resultat)
                    compteurs["ai"] += 1
                journaliser("ai", "IA serveur : prediction publiee", resultat)
                enqueue_thingsboard("ai", resultat)
        except Exception as erreur:
            print(f"[AI] erreur : {erreur}")
        time.sleep(AI_INTERVAL)


def persister(kind, message, donnees):
    with verrou:
        synchronise = cloud is not None
    if not synchronise:
        return
    file_cloud.put(
        {
            "type": kind,
            "message": message,
            "donnees": donnees if donnees is not None else {},
            "date_evt": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
        }
    )


def journaliser(kind, message, donnees=None):
    evenement = {
        "heure": heure(),
        "t": time.time(),
        "type": kind,
        "message": message,
        "donnees": donnees,
    }
    with verrou:
        evenements.append(evenement)
    if kind in TYPES_PERSISTES:
        persister(kind, message, donnees)


def lire_historique(limite=30):
    """Derniers evenements Firebase ; [] si indisponible."""
    if cloud is None:
        return []

    def lecture():
        return cloud.order_by_key().limit_to_last(limite).get()

    try:
        with ThreadPoolExecutor(max_workers=1) as pool:
            snapshot = pool.submit(lecture).result(timeout=8)
    except Exception as erreur:
        with verrou:
            stockage["erreur"] = str(erreur)[:200]
        return []

    lignes = []
    for cle, valeur in (snapshot or {}).items():
        if not isinstance(valeur, dict):
            continue
        kind = valeur.get("type", "evenement")
        donnees = valeur.get("donnees", {})
        date_evt = valeur.get("date_evt", "")
        lignes.append(
            {
                "heure": date_evt[11:] or "",
                "t": 0,
                "type": kind,
                "message": valeur.get("message")
                or f"{kind} : {json.dumps(donnees, ensure_ascii=False)}",
                "donnees": donnees,
                "cle": cle,
            }
        )
    return list(reversed(lignes))


# -------------------------------------------------------------- MQTT


def publier(topic, charge):
    """Publie un dict JSON ; renvoie (ok, erreur)."""
    if not client.is_connected():
        return False, "serveur MQTT hors ligne (Mosquitto lance ?)"
    info = client.publish(topic, json.dumps(charge, ensure_ascii=False))
    if info.rc != mqtt.MQTT_ERR_SUCCESS:
        return False, "publication refusee par le broker"
    return True, None


def envoyer_commande(action, angle=None, valeur=None, mode=None, origine="dashboard"):
    """Valide puis publie un ordre sur smartsense/device01/command."""
    if action in ("light", "lampe", "led", "leds"):
        if valeur is None:
            valeur = True
        ordre = {"action": "light", "value": bool(valeur)}
    elif action in ("brightness", "luminosite", "bright"):
        try:
            niveau = round(float(valeur))
        except (TypeError, ValueError):
            return False, "luminosite invalide"
        ordre = {"action": "brightness", "value": max(0, min(100, niveau))}
    elif action in ("brightness_pot", "light_pot"):
        ordre = {"action": "brightness_pot"}
    elif action in ("servo", "door", "porte"):
        try:
            angle = round(float(angle))
        except (TypeError, ValueError):
            return False, "angle invalide"
        ordre = {"action": "servo", "angle": max(0, min(180, angle))}
    elif action in ("set_threshold", "threshold", "seuil"):
        try:
            seuil = round(float(valeur) * 2) / 2
        except (TypeError, ValueError):
            return False, "seuil invalide"
        ordre = {"action": "set_threshold", "value": max(15.0, min(40.0, seuil))}
    elif action in ("clim", "climatiseur", "climate"):
        ouvert = True
        if valeur is not None:
            if isinstance(valeur, bool):
                ouvert = valeur
            else:
                try:
                    ouvert = bool(int(valeur))
                except (TypeError, ValueError):
                    s = str(valeur).lower()
                    ouvert = s in ("1", "true", "on", "oui", "open", "ouvrir")
        ordre = {"action": "clim", "value": ouvert, "angle": 90 if ouvert else 0}
    elif action in ("silence", "mute"):
        ordre = {"action": "silence"}
    elif action in ("display", "page", "affichage"):
        try:
            page = int(valeur if valeur is not None else angle if angle is not None else 0)
        except (TypeError, ValueError):
            page = 0
        ordre = {"action": "display", "page": max(0, min(3, page))}
    elif action == "buzzer":
        ordre = {"action": "buzzer"}
    elif action == "mode":
        mode = str(mode or "").lower()
        if mode not in ("auto", "manual"):
            return False, "mode invalide (auto ou manual)"
        ordre = {"action": "mode", "mode": mode}
    else:
        return False, "action inconnue"

    ok, erreur = publier(TOPIC_COMMAND, ordre)
    if not ok:
        return False, erreur

    with verrou:
        compteurs["cmd"] += 1
        etat["derniere_commande"] = {
            "heure": heure(),
            "t": time.time(),
            "origine": origine,
            "charge": ordre,
        }
    journaliser(
        "cmd",
        f"{origine} -> subscriber : {json.dumps(ordre, ensure_ascii=False)}",
        ordre,
    )
    return True, None


def publier_ai(activity, anomaly, origine="dashboard"):
    """Publie un resultat IA simule sur smartsense/device01/ai."""
    activity = str(activity or "inconnue").strip()[:40] or "inconnue"
    ordre = {"activity": activity, "anomaly": bool(anomaly)}
    ok, erreur = publier(TOPIC_AI, ordre)
    if not ok:
        return False, erreur
    journaliser(
        "ai",
        f"{origine} -> publisher : activite={activity}, anomalie={'oui' if ordre['anomaly'] else 'non'}",
        ordre,
    )
    return True, None


def on_connect(client, userdata, flags, raison, properties=None):
    if raison.is_failure:
        journaliser("systeme", f"Connexion MQTT refusee : {raison}")
        return
    client.subscribe(
        [
            (TOPIC_TELEMETRY, 0),
            (TOPIC_ALERT, 0),
            (TOPIC_STATUS, 0),
            (TOPIC_AI, 0),
            (TOPIC_COMMAND, 0),
        ]
    )
    journaliser(
        "systeme",
        f"Connecte a Mosquitto {MQTT_HOST}:{MQTT_PORT}, topics smartsense/{DEVICE_ID}/*",
    )
    print(f"[MQTT] connecte a {MQTT_HOST}:{MQTT_PORT}")


def on_disconnect(client, userdata, flags, raison, properties=None):
    journaliser("systeme", f"Deconnecte du broker ({raison})")
    print("[MQTT] deconnecte, reconnexion automatique")


def nombre(valeur, defaut=None):
    try:
        return float(valeur)
    except (TypeError, ValueError):
        return defaut


def fusionner_ai(existant, data):
    """Met a jour l'etat IA detaille sans effacer les champs absents.

    Le topic ai peut venir du service IA complet (prediction,
    recommandations) ou d'un petit message simule depuis le dashboard.
    """
    ia = dict(existant or {})
    if "activity" in data:
        ia["activity"] = str(data.get("activity") or "inconnue")
    if "anomaly" in data:
        ia["anomaly"] = bool(data.get("anomaly", False))
    if "env_anomaly" in data:
        ia["env_anomaly"] = bool(data.get("env_anomaly", False))
    for cle in ("temperature_prediction", "motion_anomaly", "usage_stats", "collecte", "model"):
        if cle in data and isinstance(data.get(cle), dict):
            ia[cle] = data[cle]
    if "recommendations" in data and isinstance(data.get("recommendations"), list):
        ia["recommendations"] = data["recommendations"]
    if "source" in data:
        ia["source"] = str(data.get("source") or "ai")
    if "updated_at" in data:
        ia["updated_at"] = data.get("updated_at")
    ia.setdefault("activity", "inconnue")
    ia.setdefault("anomaly", False)
    ia.setdefault("env_anomaly", False)
    ia.setdefault("temperature_prediction", {})
    ia.setdefault("motion_anomaly", {})
    ia.setdefault("recommendations", [])
    ia.setdefault("usage_stats", {})
    ia.setdefault("collecte", {})
    ia.setdefault("model", {})
    ia.setdefault("source", "ai")
    ia.setdefault("updated_at", None)
    return ia


def on_message(client, userdata, msg):
    try:
        data = json.loads(msg.payload.decode("utf-8", "replace"))
    except json.JSONDecodeError:
        journaliser("systeme", f"Message JSON invalide sur {msg.topic}")
        return
    if not isinstance(data, dict):
        return

    maintenant = time.time()

    if msg.topic == TOPIC_TELEMETRY:
        code_alerte = data.get("alert")
        with verrou:
            etat["telemetry"] = data
            compteurs["telemetry"] += 1
            derniere_vue["publisher"] = maintenant
            # La telemetrie fait foi pour l'alerte active, meme si le serveur
            # a demarre apres le message d'alerte.
            existant = etat["alert"] or {}
            if code_alerte in (None, ""):
                if existant.get("alert") not in (None, "cleared"):
                    etat["alert"] = {
                        "device": DEVICE_ID,
                        "alert": "cleared",
                        "message": "Retour a la normale",
                    }
            elif code_alerte == "cleared":
                if existant.get("alert") != "cleared":
                    etat["alert"] = {
                        "device": DEVICE_ID,
                        "alert": "cleared",
                        "message": "Retour a la normale",
                    }
            elif existant.get("alert") != code_alerte:
                etat["alert"] = {
                    "device": DEVICE_ID,
                    "alert": code_alerte,
                    "message": "Temperature au-dessus du seuil"
                    if code_alerte == "high_temperature"
                    else "Anomalie detectee par l'IA",
                    "temperature": data.get("temperature"),
                    "threshold": data.get("threshold"),
                    "source": "ai" if code_alerte == "ai_anomaly" else "device",
                }
            if "ai_activity" in data or "ai_anomaly" in data:
                ia = dict(etat["ai"])
                if "ai_activity" in data:
                    ia["activity"] = str(data.get("ai_activity") or "inconnue")
                if "ai_anomaly" in data:
                    ia["anomaly"] = bool(data.get("ai_anomaly", False))
                etat["ai"] = ia
            historique_capteurs.append(
                {
                    "t": maintenant,
                    "heure": heure(),
                    "temperature": nombre(data.get("temperature"), 0.0),
                    "humidity": nombre(data.get("humidity"), 0.0),
                    "pressure": nombre(data.get("pressure"), 0.0),
                    "threshold": nombre(data.get("threshold"), 0.0),
                    "brightness": nombre(data.get("brightness"), 0.0),
                    "activity": str(data.get("ai_activity") or "inconnue"),
                    "anomaly": bool(data.get("ai_anomaly", False)),
                }
            )
        enqueue_thingsboard("telemetry", data)
        return

    if msg.topic == TOPIC_ALERT:
        type_alerte = str(data.get("alert") or "")
        message = str(data.get("message") or type_alerte or "Alerte")
        with verrou:
            etat["alert"] = data
            compteurs["alert"] += 1
            derniere_vue["publisher"] = maintenant
            if type_alerte and type_alerte != "cleared":
                alertes.appendleft(
                    {
                        "heure": heure(),
                        "t": maintenant,
                        "type": type_alerte,
                        "message": message,
                        "temperature": nombre(data.get("temperature")),
                        "threshold": nombre(data.get("threshold")),
                        "source": data.get("source", "device"),
                    }
                )
        journaliser("alert", f"Alerte {type_alerte or '?'} : {message}", data)
        enqueue_thingsboard("alert", data)
        return

    if msg.topic == TOPIC_STATUS:
        global dernier_status_texte
        texte = json.dumps(data, sort_keys=True, ensure_ascii=False)
        change = texte != dernier_status_texte
        with verrou:
            etat["status"] = data
            compteurs["status"] += 1
            derniere_vue["subscriber"] = maintenant
            dernier_status_texte = texte
        if change:
            journaliser(
                "systeme",
                "Subscriber : mode={} lampe={} ({}%) servo={} buzzer={} alerte={}".format(
                    data.get("mode", "?"),
                    "ON" if data.get("light") else "OFF",
                    data.get("brightness", "?"),
                    data.get("servo", "?"),
                    "ON" if data.get("buzzer") else "OFF",
                    data.get("alert") or "aucune",
                ),
                                data,
            )
        enqueue_thingsboard("status", data)
        return


    if msg.topic == TOPIC_AI:
        with verrou:
            etat["ai"] = fusionner_ai(etat["ai"], data)
            compteurs["ai"] += 1
            ia = dict(etat["ai"])
        pred = ia.get("temperature_prediction") or {}
        journaliser(
            "ai",
            "IA : activite={} anomalie={} | depassement={} ({:.0f}%) | "
            "{} recommandation(s)".format(
                ia.get("activity", "inconnue"),
                "oui" if ia.get("anomaly") else "non",
                "oui" if pred.get("exceeds_threshold") else "non",
                100.0 * nombre(pred.get("probability"), 0.0),
                len(ia.get("recommendations") or []),
            ),
            data,
        )
        enqueue_thingsboard("ai", data)
        return

    if msg.topic == TOPIC_COMMAND:
        with verrou:
            compteurs["cmd"] += 1
            etat["derniere_commande"] = {
                "heure": heure(),
                "t": maintenant,
                "origine": data.get("origine", "mqtt"),
                "charge": data,
            }
        journaliser(
            "cmd",
            f"commande MQTT : {json.dumps(data, ensure_ascii=False)}",
            data,
        )
        return


client = mqtt.Client(
    mqtt.CallbackAPIVersion.VERSION2,
    client_id=f"smartsense-serveur-{random.getrandbits(24):06x}",
)
client.on_connect = on_connect
client.on_disconnect = on_disconnect
client.on_message = on_message
client.reconnect_delay_set(1, 5)


# ---------------------------------------------------------------- API / pages


@app.route("/")
def accueil():
    return render_template("index.html")


@app.get("/api/etat")
def api_etat():
    maintenant = time.time()
    with verrou:
        vue = dict(derniere_vue)
        stats = dict(compteurs)
        telemetrie = etat["telemetry"]
        statut = etat["status"]
        alerte = etat["alert"]
        ia = dict(etat["ai"])
        commande = etat["derniere_commande"]
        store = dict(stockage)
        echantillons = list(historique_capteurs)
        evts = list(evenements)
        liste_alertes = list(alertes)
        tb = dict(thingsboard_status)

    return jsonify(
        {
            "device": DEVICE_ID,
            "mqtt": {
                "connecte": client.is_connected(),
                "broker": f"{MQTT_HOST}:{MQTT_PORT}",
                "topics": {
                    "telemetry": TOPIC_TELEMETRY,
                    "alert": TOPIC_ALERT,
                    "status": TOPIC_STATUS,
                    "command": TOPIC_COMMAND,
                    "ai": TOPIC_AI,
                },
            },
            "stockage": store,
            "thingsboard": tb,
            "sensors": telemetrie,
            "status": statut,
            "alert": alerte,
            "ai": ia,
            "ai_activites": AI_ACTIVITES,
            "derniere_commande": commande,
            "appareils": {
                "publisher": {
                    "derniere_vue": vue["publisher"] or None,
                    "il_y_a": round(maintenant - vue["publisher"])
                    if vue["publisher"]
                    else None,
                    "actif": bool(vue["publisher"]) and maintenant - vue["publisher"] < 8,
                },
                "subscriber": {
                    "derniere_vue": vue["subscriber"] or None,
                    "il_y_a": round(maintenant - vue["subscriber"])
                    if vue["subscriber"]
                    else None,
                    "actif": bool(vue["subscriber"])
                    and maintenant - vue["subscriber"] < 30,
                },
            },
            "compteurs": stats,
            "graphique": echantillons,
            "alertes": liste_alertes,
            "evenements": list(reversed(evts)),
        }
    )


@app.get("/api/historique")
def api_historique():
    with verrou:
        memoire = list(reversed(evenements))
        store = dict(stockage)
    return jsonify(
        {"stockage": store, "evenements": memoire, "firebase": lire_historique(30)}
    )


@app.post("/api/commande")
def api_commande():
    corps = request.get_json(silent=True) or {}
    action = str(corps.get("action") or "").strip().lower()
    if not action:
        return jsonify({"ok": False, "erreur": "action manquante"}), 400

    valeur = corps.get("valeur")
    if valeur is None:
        valeur = corps.get("value")
    angle = corps.get("angle")
    if angle is None:
        angle = valeur

    ok, erreur = envoyer_commande(
        action,
        angle=angle,
        valeur=valeur,
        mode=corps.get("mode"),
        origine="dashboard",
    )
    with verrou:
        compteurs["web"] += 1
    if not ok:
        return jsonify({"ok": False, "erreur": erreur}), 400
    return jsonify({"ok": True})


@app.post("/api/ai")
def api_ai():
    corps = request.get_json(silent=True) or {}
    ok, erreur = publier_ai(
        corps.get("activity", "inconnue"),
        corps.get("anomaly", False),
        origine="dashboard",
    )
    if not ok:
        return jsonify({"ok": False, "erreur": erreur}), 400
    return jsonify({"ok": True})


def demarrer_mqtt():
    try:
        client.connect(MQTT_HOST, MQTT_PORT, keepalive=30)
    except OSError as erreur:
        journaliser("systeme", f"Broker injoignable ({erreur}), nouvelle tentative...")
        print(f"[MQTT] connexion impossible : {erreur}")
    client.loop_start()


if __name__ == "__main__":
    initialiser_firebase()
    threading.Thread(target=boucle_cloud, daemon=True).start()
    threading.Thread(target=boucle_thingsboard, daemon=True).start()
    threading.Thread(target=boucle_ai, daemon=True).start()
    demarrer_mqtt()
    print(f"Tableau de bord : http://localhost:{HTTP_PORT}")
    app.run(host="0.0.0.0", port=HTTP_PORT, threaded=True)
