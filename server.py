#!/usr/bin/env python3
"""
Serveur du projet IoT (publisher / broker / subscriber) + tableau de bord.

Flux :
    Publisher  --iot/ir/code-->          HiveMQ
    Publisher  --iot/capteurs/ldr-->     HiveMQ
    HiveMQ     --iot/actionneurs/cmd-->  Subscriber
    Subscriber --iot/actionneurs/etat--> HiveMQ

Ce serveur est abonne aux topics du publisher et du subscriber, traduit les
codes IR en ordres (exemple : le servo), publie ces ordres vers le subscriber,
enregistre les evenements dans Firebase Realtime Database et sert un tableau
de bord web.

Lancement :
    pip install -r requirements.txt
    python server.py
    -> http://localhost:5000

Variables d'environnement (facultatives) :
    MQTT_HOST (broker.hivemq.com), MQTT_PORT (1883), HTTP_PORT (5000),
    SEUIL_SOMBRE (2500), FIREBASE_CLE, FIREBASE_URL, FIREBASE_PATH.
"""

import json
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

BASE_DIR = os.path.dirname(os.path.abspath(__file__))

MQTT_HOST = os.environ.get("MQTT_HOST", "broker.hivemq.com")
MQTT_PORT = int(os.environ.get("MQTT_PORT", "1883"))
HTTP_PORT = int(os.environ.get("HTTP_PORT", "5000"))
SEUIL_SOMBRE = int(os.environ.get("SEUIL_SOMBRE", "2500"))

TOPIC_IR = "iot/ir/code"
TOPIC_LDR = "iot/capteurs/ldr"
TOPIC_ETAT = "iot/actionneurs/etat"
TOPIC_CMD = "iot/actionneurs/cmd"

# Table des telecommandes : un code IR par action du subscriber.
# Le publisher n'a pas de table a lui : il relaie le code brut de la
# telecommande, la traduction se fait ici (comme dans cerveau.js).
# Chaque action du tableau de bord a donc aussi son code physique.
TABLE_IR = {
    "FF16E9": {"action": "lampe", "valeur": True, "label": "Lampe ON"}, # button 0
    "FF0CF3": {"action": "lampe", "valeur": False, "label": "Lampe OFF"}, # button 1
    "FF5EA1": {"action": "relais", "valeur": True, "label": "Relais ON"},#button 3
    "FF18E7": {"action": "relais", "valeur": False, "label": "Relais OFF"}, # button 2
    "FF1CE3": {"action": "servo", "angle": 90, "label": "Servo 90"},#button 5
    "FF08F7": {"action": "servo", "angle": 0, "label": "Servo 0"}, #button 4
    # Code libre releve sur la telecommande du projet ; s'il ne correspond
    # pas a ta touche, remplace-le par le code affiche dans la console du
    # publisher quand tu appuies sur la touche voulue.
    "FF5AA5": {"action": "servo", "angle": 180, "label": "Servo 180"}, #6
    "FF42BD": {"action": "buzzer", "label": "Buzzer"}, #7
}

# Types d'evenements enregistres dans Firebase (pas le LDR : trop frequent).
TYPES_PERSISTES = {"ir", "cmd", "etat", "auto"}

# Chaque action doit avoir au moins un code IR : sinon le dashboard serait
# le seul moyen de la declencher, ce qui n'est pas le but.
ACTIONS_CONNUES = {"lampe", "relais", "servo", "buzzer"}
ACTIONS_COUVERTES = {cmd["action"] for cmd in TABLE_IR.values()}
if ACTIONS_CONNUES - ACTIONS_COUVERTES:
    print("[Attention] actions sans code IR :", ACTIONS_CONNUES - ACTIONS_COUVERTES)

app = Flask(__name__)
app.json.ensure_ascii = False
app.json.sort_keys = False

verrou = threading.Lock()

etat = {
    "lampe": False,
    "relais": False,
    "servo": 0,
    "ldr": None,
    "dernier_code": None,
}

evenements = deque(maxlen=100)
compteurs = {"ir": 0, "ldr": 0, "etat": 0, "cmd": 0, "web": 0}
derniere_vue = {"publisher": 0.0, "subscriber": 0.0}
derniere_commande = None
derniere_auto = 0.0

stockage = {
    "mode": "memoire",
    "chemin": "",
    "base": "",
    "synchronises": 0,
    "erreur": None,
}
cloud = None
file_cloud = queue.Queue()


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
    return "/".join([x for x in (brut or "projet11/evenements").split("/") if x])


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
        return False, "serveur MQTT hors ligne"
    info = client.publish(topic, json.dumps(charge, ensure_ascii=False))
    if info.rc != mqtt.MQTT_ERR_SUCCESS:
        return False, "publication refusee par le broker"
    return True, None


def envoyer_commande(action, angle=None, valeur=None, origine="dashboard"):
    """Valide puis publie un ordre sur iot/actionneurs/cmd."""
    global derniere_commande

    if action in ("lampe", "relais"):
        if valeur is None:
            valeur = True
        ordre = {"action": action, "valeur": bool(valeur)}
    elif action == "servo":
        try:
            angle = round(float(angle))
        except (TypeError, ValueError):
            return False, "angle invalide"
        ordre = {"action": "servo", "angle": max(0, min(180, angle))}
    elif action == "buzzer":
        ordre = {"action": "buzzer"}
    else:
        return False, "action inconnue"

    ok, erreur = publier(TOPIC_CMD, ordre)
    if not ok:
        return False, erreur

    # L'etat des actionneurs n'est jamais modifie ici : seul le subscriber
    # fait foi via iot/actionneurs/etat.
    with verrou:
        compteurs["cmd"] += 1
        derniere_commande = {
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


def traiter_ir(code):
    """Traduit un code IR du publisher en ordre pour le subscriber."""
    code = str(code or "").strip().upper()
    with verrou:
        etat["dernier_code"] = code
        compteurs["ir"] += 1
        derniere_vue["publisher"] = time.time()

    cmd = TABLE_IR.get(code)
    if cmd:
        envoyer_commande(
            cmd["action"],
            angle=cmd.get("angle"),
            valeur=cmd.get("valeur"),
            origine="publisher",
        )
        journaliser("ir", f"IR {code} -> {cmd['label']}", {"code": code, "action": cmd["action"]})
    else:
        journaliser("ir", f"IR {code} -> aucun ordre connu", {"code": code})


def on_connect(client, userdata, flags, raison, properties=None):
    if raison.is_failure:
        journaliser("systeme", f"Connexion MQTT refusee : {raison}")
        return
    client.subscribe([(TOPIC_IR, 0), (TOPIC_LDR, 0), (TOPIC_ETAT, 0)])
    journaliser("systeme", f"Connecte a {MQTT_HOST}:{MQTT_PORT}, topics souscrits")
    print(f"[MQTT] connecte a {MQTT_HOST}:{MQTT_PORT}")


def on_disconnect(client, userdata, flags, raison, properties=None):
    journaliser("systeme", f"Deconnecte du broker ({raison})")
    print("[MQTT] deconnecte, reconnexion automatique")


def on_message(client, userdata, msg):
    try:
        data = json.loads(msg.payload.decode("utf-8", "replace"))
    except json.JSONDecodeError:
        journaliser("systeme", f"Message JSON invalide sur {msg.topic}")
        return

    if msg.topic == TOPIC_IR:
        traiter_ir(data.get("code"))
        return

    if msg.topic == TOPIC_LDR:
        try:
            ldr = int(data.get("ldr"))
        except (TypeError, ValueError):
            return
        with verrou:
            etat["ldr"] = ldr
            compteurs["ldr"] += 1
            derniere_vue["publisher"] = time.time()
        journaliser("ldr", f"Luminosite LDR : {ldr}", {"ldr": ldr})
        global derniere_auto
        if ldr > SEUIL_SOMBRE and not etat["lampe"] and time.time() - derniere_auto > 30:
            derniere_auto = time.time()
            envoyer_commande("lampe", valeur=True, origine="auto")
            journaliser(
                "auto",
                f"Seuil sombre ({SEUIL_SOMBRE}) franchi : lampe allumee",
                {"ldr": ldr},
            )
        return

    if msg.topic == TOPIC_ETAT:
        with verrou:
            if "lampe" in data:
                etat["lampe"] = bool(data["lampe"])
            if "relais" in data:
                etat["relais"] = bool(data["relais"])
            if "servo" in data:
                try:
                    etat["servo"] = int(data["servo"])
                except (TypeError, ValueError):
                    pass
            compteurs["etat"] += 1
            derniere_vue["subscriber"] = time.time()
        journaliser("etat", f"Subscriber : {json.dumps(data, ensure_ascii=False)}", data)


client = mqtt.Client(
    mqtt.CallbackAPIVersion.VERSION2,
    client_id=f"serveur-iot-{random.getrandbits(24):06x}",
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
        actuelle = dict(etat)
        evenements_copies = list(evenements)
        commande = derniere_commande
        store = dict(stockage)

    return jsonify(
        {
            "mqtt": {
                "connecte": client.is_connected(),
                "broker": f"{MQTT_HOST}:{MQTT_PORT}",
                "topics": {
                    "ir": TOPIC_IR,
                    "ldr": TOPIC_LDR,
                    "etat": TOPIC_ETAT,
                    "cmd": TOPIC_CMD,
                },
            },
            "stockage": store,
            "etat": actuelle,
            "seuil": SEUIL_SOMBRE,
            "derniere_commande": commande,
            "appareils": {
                "publisher": {
                    "derniere_vue": vue["publisher"] or None,
                    "il_y_a": round(maintenant - vue["publisher"]) if vue["publisher"] else None,
                    "actif": bool(vue["publisher"]) and maintenant - vue["publisher"] < 15,
                },
                "subscriber": {
                    "derniere_vue": vue["subscriber"] or None,
                    "il_y_a": round(maintenant - vue["subscriber"]) if vue["subscriber"] else None,
                    "actif": bool(vue["subscriber"]) and maintenant - vue["subscriber"] < 300,
                },
            },
            "compteurs": stats,
            "ir": TABLE_IR,
            "evenements": list(reversed(evenements_copies)),
        }
    )


@app.get("/api/historique")
def api_historique():
    return jsonify({"stockage": dict(stockage), "evenements": lire_historique(30)})


@app.post("/api/commande")
def api_commande():
    corps = request.get_json(silent=True) or {}
    action = corps.get("action")
    if not action:
        return jsonify({"ok": False, "erreur": "action manquante"}), 400

    ok, erreur = envoyer_commande(
        action,
        angle=corps.get("angle"),
        valeur=corps.get("valeur"),
        origine="dashboard",
    )
    with verrou:
        compteurs["web"] += 1
    if not ok:
        return jsonify({"ok": False, "erreur": erreur}), 400
    return jsonify({"ok": True})


@app.post("/api/ir")
def api_ir():
    """Simule la telecommande du publisher : publie sur iot/ir/code."""
    corps = request.get_json(silent=True) or {}
    code = str(corps.get("code") or "").strip().upper()
    if not code:
        return jsonify({"ok": False, "erreur": "code manquant"}), 400
    ok, erreur = publier(TOPIC_IR, {"code": code})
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
    demarrer_mqtt()
    print(f"Tableau de bord : http://localhost:{HTTP_PORT}")
    app.run(host="0.0.0.0", port=HTTP_PORT, threaded=True)
