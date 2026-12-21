#!/usr/bin/env python3
"""Passerelle SmartSense AI -> ThingsBoard (deuxieme tableau de bord).

Le systeme local reste inchange : les deux ESP32, le serveur Flask et le
service IA continuent de communiquer uniquement via Mosquitto local
(smartsense/device01/...). Ce script ecoute ces topics et republie les donnees
vers l'API MQTT de ThingsBoard :

    local MQTT (Mosquitto)                     ThingsBoard
    smartsense/device01/telemetry   --map-->   device PUBLISHER  (v1/devices/me/...)
    smartsense/device01/alert       --map-->   device PUBLISHER
    smartsense/device01/ai          --map-->   device PUBLISHER
    smartsense/device01/status      --map-->   device SUBSCRIBER (v1/devices/me/...)

Deux appareils ThingsBoard separes (recommande) ou un seul appareil (compatibilite) :
    thingsboard-token-publisher.txt   jeton de l'appareil Publisher
    thingsboard-token-subscriber.txt  jeton de l'appareil Subscriber
    thingsboard-token.txt             ancien mode : un seul appareil pour tout

Configuration (variables d'environnement ou fichiers token) :
    THINGSBOARD_HOST        mqtt.eu.thingsboard.cloud (defaut, cloud UE)
                            mqtt.thingsboard.cloud pour le cloud US/international
                            ou localhost pour un serveur local
    THINGSBOARD_PORT        1883 (ou 8883 si THINGSBOARD_TLS=1)
    THINGSBOARD_TLS         0/1 (defaut 0)
    THINGSBOARD_TOKEN_PUBLISHER   jeton appareil Publisher (prioritaire)
    THINGSBOARD_TOKEN_SUBSCRIBER  jeton appareil Subscriber (prioritaire)
    THINGSBOARD_TOKEN       jeton unique (ancien mode, compatibilite)
    MQTT_HOST / MQTT_PORT   broker local (defaut 127.0.0.1:1883)
    DEVICE_ID               device01

Lancement :
    python thingsboard/forwarder.py

Voir thingsboard/README.md pour la creation de l'appareil et du tableau de bord.
"""

import json
import os
import sys
import threading
import time

import paho.mqtt.client as mqtt

BASE_DIR = os.path.dirname(os.path.abspath(__file__))

MQTT_HOST = os.environ.get("MQTT_HOST", "127.0.0.1")
MQTT_PORT = int(os.environ.get("MQTT_PORT", "1883"))
DEVICE_ID = os.environ.get("DEVICE_ID", "device01")
BASE_TOPIC = f"smartsense/{DEVICE_ID}"

TOPIC_TELEMETRY = f"{BASE_TOPIC}/telemetry"
TOPIC_STATUS = f"{BASE_TOPIC}/status"
TOPIC_ALERT = f"{BASE_TOPIC}/alert"
TOPIC_AI = f"{BASE_TOPIC}/ai"

TOPICS_LOCAUX = {
    TOPIC_TELEMETRY: "telemetry",
    TOPIC_STATUS: "status",
    TOPIC_ALERT: "alert",
    TOPIC_AI: "ai",
}

ROLE_PUBLISHER = "publisher"
ROLE_SUBSCRIBER = "subscriber"
ROLE_UNIQUE = "unique"

CATEGORIES_PUBLISHER = ("telemetry", "alert", "ai")
CATEGORIES_SUBSCRIBER = ("status",)
CATEGORIES_UNIQUE = ("telemetry", "status", "alert", "ai")

THINGSBOARD_HOST_DEFAUT = "mqtt.eu.thingsboard.cloud"


def _normaliser_hote_tb(valeur):
    """Accepte mqtt.eu..., eu.thingsboard.cloud ou une URL HTTP ThingsBoard."""
    brut = (valeur or "").strip()
    if not brut:
        return THINGSBOARD_HOST_DEFAUT
    if "://" in brut:
        from urllib.parse import urlparse

        brut = urlparse(brut).hostname or ""
    else:
        brut = brut.split("/", 1)[0]
    brut = brut.strip().lower()
    if not brut:
        return THINGSBOARD_HOST_DEFAUT
    if brut == "thingsboard.cloud":
        return "mqtt.thingsboard.cloud"
    if brut == "eu.thingsboard.cloud":
        return "mqtt.eu.thingsboard.cloud"
    return brut


THINGSBOARD_HOST = _normaliser_hote_tb(os.environ.get("THINGSBOARD_HOST"))


def _bool_env(nom, defaut=False):
    brut = os.environ.get(nom)
    if brut is None:
        return defaut
    return brut.strip().lower() in ("1", "true", "yes", "on", "oui")


THINGSBOARD_TLS = _bool_env("THINGSBOARD_TLS", False)
THINGSBOARD_PORT = int(
    os.environ.get("THINGSBOARD_PORT", "8883" if THINGSBOARD_TLS else "1883")
)
THINGSBOARD_TOKEN_FILE = os.environ.get(
    "THINGSBOARD_TOKEN_FILE", os.path.join(BASE_DIR, "thingsboard-token.txt")
)
THINGSBOARD_TOKEN_FILE_PUBLISHER = os.environ.get(
    "THINGSBOARD_TOKEN_FILE_PUBLISHER",
    os.path.join(BASE_DIR, "thingsboard-token-publisher.txt"),
)
THINGSBOARD_TOKEN_FILE_SUBSCRIBER = os.environ.get(
    "THINGSBOARD_TOKEN_FILE_SUBSCRIBER",
    os.path.join(BASE_DIR, "thingsboard-token-subscriber.txt"),
)
THINGSBOARD_VERBOSE = _bool_env("THINGSBOARD_VERBOSE", False)

TOPIC_TB_TELEMETRY = "v1/devices/me/telemetry"
TOPIC_TB_ATTRIBUTES = "v1/devices/me/attributes"


# ---------------------------------------------------------------- Mise en forme


def nombre(valeur, defaut=0.0):
    try:
        if valeur is None or valeur == "":
            return float(defaut)
        return float(valeur)
    except (TypeError, ValueError):
        return float(defaut)


def booleen(valeur):
    if isinstance(valeur, bool):
        return valeur
    if isinstance(valeur, (int, float)):
        return valeur != 0
    if isinstance(valeur, str):
        return valeur.strip().lower() in ("1", "true", "on", "oui", "yes", "open")
    return bool(valeur)


def entier(valeur, defaut=0):
    return int(round(nombre(valeur, defaut)))


def _alerte_code(valeur):
    if valeur in (None, "", "cleared"):
        return ""
    return str(valeur)


def mapper_telemetry(data):
    """Telemetrie Publisher -> cles ThingsBoard."""
    return {
        "temperature": round(nombre(data.get("temperature")), 2),
        "humidity": round(nombre(data.get("humidity")), 2),
        "pressure": round(nombre(data.get("pressure")), 2),
        "motion": 1 if booleen(data.get("motion")) else 0,
        "motion_count": entier(data.get("motion_count")),
        "pot": entier(data.get("pot")),
        "pot_brightness": round(nombre(data.get("brightness")), 1),
        "threshold": round(nombre(data.get("threshold"), 30.0), 2),
        "alert": _alerte_code(data.get("alert")),
        "ai_activity": str(data.get("ai_activity") or "inconnue"),
        "ai_anomaly": 1 if booleen(data.get("ai_anomaly")) else 0,
    }


def mapper_status(data):
    """Etat Subscriber -> cles ThingsBoard."""
    servo = entier(data.get("servo"))
    porte_ouverte = booleen(
        data.get("door_open", str(data.get("door") or "").upper() == "OPEN" or servo > 0)
    )
    return {
        "mode": str(data.get("mode") or ""),
        "subscriber_online": 1 if str(data.get("status") or "") == "online" else 0,
        "light": 1 if booleen(data.get("light")) else 0,
        "light_brightness": entier(data.get("brightness")),
        "servo": servo,
        "door_open": 1 if porte_ouverte else 0,
        "buzzer": 1 if booleen(data.get("buzzer")) else 0,
        "led": str(data.get("led") or ""),
        "threshold": round(nombre(data.get("threshold"), 30.0), 2),
        "subscriber_uptime_s": entier(data.get("uptime")),
    }


def mapper_ai(data):
    """Resultats IA complets -> cles ThingsBoard (prediction, mouvement, recommandations)."""
    pred = data.get("temperature_prediction") or {}
    mouv = data.get("motion_anomaly") or {}
    recs = data.get("recommendations") or []
    collecte = data.get("collecte") or {}
    modele = data.get("model") or {}

    charge = {
        "ai_activity": str(data.get("activity") or "inconnue"),
        "ai_anomaly": 1 if booleen(data.get("anomaly")) else 0,
        "ai_env_anomaly": 1 if booleen(data.get("env_anomaly")) else 0,
        "ai_temp_exceeds": 1 if booleen(pred.get("exceeds_threshold")) else 0,
        "ai_temp_probability": round(nombre(pred.get("probability")), 3),
        "ai_temp_predicted": round(nombre(pred.get("predicted_temperature")), 2),
        "ai_temp_current": round(nombre(pred.get("current_temperature")), 2),
        "ai_temp_threshold": round(nombre(pred.get("threshold"), 30.0), 2),
        "ai_temp_horizon_s": entier(pred.get("horizon_s"), 60),
        "ai_temp_trend_per_min": round(nombre(pred.get("trend_per_min")), 3),
        "ai_temp_mode": str(pred.get("mode") or ""),
        "ai_temp_source": str(pred.get("source") or ""),
        "ai_motion_anomaly": 1 if booleen(mouv.get("detected")) else 0,
        "ai_motion_score": round(nombre(mouv.get("score")), 3),
        "ai_motion_reason": str(mouv.get("reason") or ""),
        "ai_motion_events_per_min": entier(mouv.get("events_last_minute")),
        "ai_motion_burst_limit": entier(mouv.get("burst_limit"), 3),
        "ai_recommendation_count": len(recs),
        "ai_model_loaded": 1 if booleen(modele.get("charge")) else 0,
        "ai_model_mode": str(modele.get("mode") or ""),
        "ai_collected_rows": entier(collecte.get("lignes")),
        "ai_motion_events_total": entier(collecte.get("evenements_mouvement")),
    }
    for index, rec in enumerate(recs[:4], start=1):
        if not isinstance(rec, dict):
            continue
        priorite = rec.get("priorite", 3)
        titre = str(rec.get("titre") or "").strip()
        message = str(rec.get("message") or "").strip()
        charge[f"ai_recommendation_{index}"] = (
            f"[P{priorite}] {titre}: {message}".strip()
        )
        charge[f"ai_recommendation_{index}_priority"] = entier(priorite, 3)
    return charge


def mapper_alert(data):
    """Alertes Publisher -> cles ThingsBoard."""
    code = _alerte_code(data.get("alert"))
    charge = {
        "last_alert": code,
        "alert_active": 1 if code else 0,
        "last_alert_message": str(data.get("message") or ""),
        "last_alert_source": str(data.get("source") or ""),
    }
    if data.get("temperature") not in (None, ""):
        charge["last_alert_temperature"] = round(nombre(data.get("temperature")), 2)
    if data.get("threshold") not in (None, ""):
        charge["last_alert_threshold"] = round(
            nombre(data.get("threshold"), 30.0), 2
        )
    return charge


MAPPERS = {
    "telemetry": mapper_telemetry,
    "status": mapper_status,
    "ai": mapper_ai,
    "alert": mapper_alert,
}


# ---------------------------------------------------------------- Passerelle


def _extraire_token(valeur):
    """Extrait un jeton meme si l'utilisateur a colle une commande curl ou une URL."""
    texte = (valeur or "").strip()
    if not texte:
        return ""
    if "api/v1/" in texte:
        reste = texte.split("api/v1/", 1)[1]
        jeton = reste.split("/", 1)[0].split("?", 1)[0].strip().strip("\"'")
        if jeton:
            return jeton
    lignes = [
        ligne.strip()
        for ligne in texte.splitlines()
        if ligne.strip() and not ligne.strip().startswith("#")
    ]
    if not lignes:
        return ""
    mots = lignes[0].split()
    return mots[0].strip("\"'") if mots else ""


def _lire_fichier_token(chemin):
    if not os.path.isfile(chemin):
        return ""
    try:
        with open(chemin, "r", encoding="utf-8") as f:
            return _extraire_token(f.read())
    except OSError as erreur:
        print(f"[TB] token illisible ({chemin}) : {erreur}")
        return ""


def configurer_destinations():
    """Retourne [(role, token, categories)] ou None si configuration incomplete."""
    # 1) Variables d'environnement dediees aux deux appareils.
    tok_pub = _extraire_token(os.environ.get("THINGSBOARD_TOKEN_PUBLISHER"))
    tok_sub = _extraire_token(os.environ.get("THINGSBOARD_TOKEN_SUBSCRIBER"))
    if tok_pub or tok_sub:
        if not tok_pub or not tok_sub:
            print(
                "[TB] Configuration incomplete : definir "
                "THINGSBOARD_TOKEN_PUBLISHER ET THINGSBOARD_TOKEN_SUBSCRIBER."
            )
            return None
        return [
            (ROLE_PUBLISHER, tok_pub, CATEGORIES_PUBLISHER),
            (ROLE_SUBSCRIBER, tok_sub, CATEGORIES_SUBSCRIBER),
        ]

    # 2) Ancien mode mono-appareil par variable d'environnement.
    tok_unique = _extraire_token(os.environ.get("THINGSBOARD_TOKEN"))
    if tok_unique:
        return [(ROLE_UNIQUE, tok_unique, CATEGORIES_UNIQUE)]

    # 3) Fichiers des deux appareils separes (recommande).
    tok_pub = _lire_fichier_token(THINGSBOARD_TOKEN_FILE_PUBLISHER)
    tok_sub = _lire_fichier_token(THINGSBOARD_TOKEN_FILE_SUBSCRIBER)
    if tok_pub or tok_sub:
        if not tok_pub or not tok_sub:
            manquant = (
                THINGSBOARD_TOKEN_FILE_PUBLISHER
                if not tok_pub
                else THINGSBOARD_TOKEN_FILE_SUBSCRIBER
            )
            print(
                f"[TB] Configuration incomplete : jeton manquant dans {manquant}. "
                "Il faut un jeton Publisher ET un jeton Subscriber."
            )
            return None
        return [
            (ROLE_PUBLISHER, tok_pub, CATEGORIES_PUBLISHER),
            (ROLE_SUBSCRIBER, tok_sub, CATEGORIES_SUBSCRIBER),
        ]

    # 4) Compatibilite : ancien fichier unique.
    tok_unique = _lire_fichier_token(THINGSBOARD_TOKEN_FILE)
    if tok_unique:
        return [(ROLE_UNIQUE, tok_unique, CATEGORIES_UNIQUE)]
    return []


class ClientThingsBoard:
    """Connexion MQTT vers un appareil ThingsBoard (Publisher, Subscriber ou unique)."""

    def __init__(self, role, token, categories):
        self.role = role
        self.categories = set(categories)
        self.en_attente = {}
        self.verrou = threading.Lock()
        self.nb_envoyes = 0

        suffixe = "" if role == ROLE_UNIQUE else f"-{role}"
        self.client = mqtt.Client(
            mqtt.CallbackAPIVersion.VERSION2,
            client_id=(
                f"smartsense-tb{suffixe}-{DEVICE_ID}-{int(time.time()) % 100000}"
            ),
        )
        self.client.username_pw_set(token)
        if THINGSBOARD_TLS:
            self.client.tls_set()
        self.client.on_connect = self.on_connect
        self.client.on_disconnect = self.on_disconnect
        self.client.reconnect_delay_set(2, 10)

    def publier(self, charge, categorie):
        if not self.client.is_connected():
            return False
        info = self.client.publish(
            TOPIC_TB_TELEMETRY, json.dumps(charge, ensure_ascii=False)
        )
        if info.rc == mqtt.MQTT_ERR_SUCCESS:
            self.nb_envoyes += 1
            if THINGSBOARD_VERBOSE:
                print(
                    f"[TB:{self.role}] -> "
                    f"{json.dumps(charge, ensure_ascii=False)[:180]}"
                )
            return True
        print(f"[TB:{self.role}] publication refusee (rc={info.rc})")
        return False

    def on_connect(self, client, userdata, flags, raison, properties=None):
        if raison.is_failure:
            print(f"[TB:{self.role}] connexion ThingsBoard refusee : {raison}")
            return
        print(
            f"[TB] connecte a ThingsBoard {THINGSBOARD_HOST}:{THINGSBOARD_PORT}"
            f" ({self.role}, {DEVICE_ID})"
        )
        attributs = {
            "device": DEVICE_ID,
            "role": self.role,
            "system": "SmartSense AI",
            "topic_local": f"{BASE_TOPIC}/#",
            "ai_version": 3,
            "ai_temp_horizon_s": int(
                os.environ.get("AI_HORIZON_TEMPERATURE_S", "60")
            ),
        }
        client.publish(
            TOPIC_TB_ATTRIBUTES, json.dumps(attributs, ensure_ascii=False)
        )

        # Republie le dernier etat connu de chaque topic apres une reconnexion.
        with self.verrou:
            a_envoyer = list(self.en_attente.items())
            self.en_attente.clear()
        for categorie, charge in a_envoyer:
            if not self.publier(charge, categorie):
                with self.verrou:
                    self.en_attente[categorie] = charge

    def on_disconnect(self, client, userdata, flags, raison, properties=None):
        print(
            f"[TB:{self.role}] deconnecte de ThingsBoard ({raison}), "
            "reconnexion automatique"
        )

    def demarrer(self):
        try:
            self.client.connect(THINGSBOARD_HOST, THINGSBOARD_PORT, keepalive=60)
        except OSError as erreur:
            print(
                f"[TB:{self.role}] connexion ThingsBoard impossible "
                f"({THINGSBOARD_HOST}:{THINGSBOARD_PORT}) : {erreur} "
                "- nouvelle tentative en arriere-plan"
            )
            self.client.connect_async(
                THINGSBOARD_HOST, THINGSBOARD_PORT, keepalive=60
            )
        self.client.loop_start()

    def arreter(self):
        try:
            self.client.loop_stop()
            self.client.disconnect()
        except Exception:
            pass


class Passerelle:
    def __init__(self, destinations):
        self.destinations = [
            ClientThingsBoard(role, token, categories)
            for role, token, categories in destinations
        ]

        self.local = mqtt.Client(
            mqtt.CallbackAPIVersion.VERSION2,
            client_id=f"smartsense-tb-local-{int(time.time()) % 100000}",
        )
        self.local.on_connect = self.on_local_connect
        self.local.on_disconnect = self.on_local_disconnect
        self.local.on_message = self.on_local_message
        self.local.reconnect_delay_set(1, 5)

    # ------------------------------------------------------------ Broker local

    def on_local_connect(self, client, userdata, flags, raison, properties=None):
        if raison.is_failure:
            print(f"[MQTT] connexion locale refusee : {raison}")
            return
        topics = [(topic, 0) for topic in TOPICS_LOCAUX]
        client.subscribe(topics)
        print(
            f"[MQTT] connecte a {MQTT_HOST}:{MQTT_PORT}, ecoute "
            f"{', '.join(TOPICS_LOCAUX)}"
        )

    def on_local_disconnect(self, client, userdata, flags, raison, properties=None):
        print(f"[MQTT] deconnecte du broker local ({raison}), reconnexion automatique")

    def on_local_message(self, client, userdata, msg):
        categorie = TOPICS_LOCAUX.get(msg.topic)
        if not categorie:
            return
        try:
            data = json.loads(msg.payload.decode("utf-8", "replace"))
        except json.JSONDecodeError:
            print(f"[TB] JSON invalide ignore sur {msg.topic}")
            return
        if not isinstance(data, dict):
            return
        try:
            charge = MAPPERS[categorie](data)
        except Exception as erreur:
            print(f"[TB] erreur conversion {categorie} : {erreur}")
            return
        for destination in self.destinations:
            if categorie not in destination.categories:
                continue
            if not destination.publier(charge, categorie):
                # ThingsBoard indisponible : on garde le dernier etat par topic.
                with destination.verrou:
                    destination.en_attente[categorie] = charge

    def demarrer(self):
        local_ok = True
        try:
            self.local.connect(MQTT_HOST, MQTT_PORT, keepalive=30)
        except OSError as erreur:
            local_ok = False
            print(
                f"[MQTT] broker local injoignable ({MQTT_HOST}:{MQTT_PORT}) : {erreur} "
                "- nouvelle tentative en arriere-plan"
            )
            self.local.connect_async(MQTT_HOST, MQTT_PORT, keepalive=30)
        self.local.loop_start()

        for destination in self.destinations:
            destination.demarrer()
        return local_ok

    def arreter(self):
        try:
            self.local.loop_stop()
            self.local.disconnect()
        except Exception:
            pass
        for destination in self.destinations:
            destination.arreter()


def main():
    destinations = configurer_destinations()
    if destinations is None:
        return 1
    if not destinations:
        print("[TB] Aucun jeton ThingsBoard trouve.")
        print(
            "     Cree deux appareils dans ThingsBoard (Publisher et Subscriber) "
            "puis colle leurs jetons dans :"
        )
        print(f"       {THINGSBOARD_TOKEN_FILE_PUBLISHER}")
        print(f"       {THINGSBOARD_TOKEN_FILE_SUBSCRIBER}")
        print(
            "     (ou definis THINGSBOARD_TOKEN_PUBLISHER et "
            "THINGSBOARD_TOKEN_SUBSCRIBER)."
        )
        return 1

    print("[TB] passerelle SmartSense AI -> ThingsBoard")
    print(f"     local    : {MQTT_HOST}:{MQTT_PORT} ({BASE_TOPIC}/...)")
    print(
        f"     cible    : {THINGSBOARD_HOST}:{THINGSBOARD_PORT}"
        f" (TLS={'oui' if THINGSBOARD_TLS else 'non'})"
    )
    for role, _token, categories in destinations:
        print(
            f"     {role:10s}: {', '.join(categories)} -> "
            "v1/devices/me/telemetry + attributes"
        )

    passerelle = Passerelle(destinations)
    passerelle.demarrer()
    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        print("\n[TB] arret de la passerelle")
    finally:
        passerelle.arreter()
    return 0


if __name__ == "__main__":
    sys.exit(main())
