#!/usr/bin/env python3
"""Service IA SmartSense AI.

Fonctionne en deux temps :
  1. COLLECTE : tant qu'aucun modele n'est entraine, le service ecoute MQTT,
     collecte la telemetrie + l'etat du Subscriber dans AI/donnees_historiques.csv
     et les evenements PIR dans AI/evenements_mouvement.csv. Les reponses IA
     utilisent des regles de secours (tendance lineaire, profil jour/nuit) et
     les recommandations d'usage sont deja calculees.
  2. MODELE : apres `python AI/train.py`, le modele AI/modele_ia.joblib est
     charge (et recharge automatiquement s'il est retraine), puis le service
     publie sur smartsense/device01/ai :
       - activity / anomaly (compatibilite Publisher)
       - temperature_prediction (depassement du seuil dans l'horizon)
       - motion_anomaly (horaire inhabituel / rafale PIR)
       - recommendations (reglages d'automatisation)
       - collecte / model (transparence)

Lancement :
    python AI/service.py
    python AI/train.py        (quand assez de donnees ont ete collectees)
"""

import csv
import json
import os
import time
from collections import deque

import joblib
import numpy as np
import paho.mqtt.client as mqtt

try:
    from . import config, features, recommandations
except ImportError:  # execution directe depuis AI/
    import config
    import features
    import recommandations

# ---------------------------------------------------------------- Etat memoire

modele = None
modele_mtime = 0.0
modele_erreur = None
dernier_test_modele = 0.0

historique = deque(maxlen=config.FENETRE_MEMOIRE)
total_lignes = 0
evenements_total = 0
recent_events = deque(maxlen=200)
dernier_status = {}

dernier_mouvement = None
debut_mouvement = None
dernier_motion_anomaly = None
dernier_motion_detecte_epoch = None
motion_anomaly_active_until = 0.0

dernieres_recommandations = []
dernieres_stats = {}
derniere_recommandation_epoch = 0.0

dernier_message_publie = None
derniere_signature_complete = None
derniere_signature_importante = None
derniere_publication_epoch = 0.0

client = None


# ---------------------------------------------------------------- Fichiers


def _migrer_entete_si_besoin(chemin, colonnes):
    """Reecrit un CSV existant si son entete ne correspond plus au schema courant."""
    try:
        with open(chemin, "r", encoding="utf-8", newline="") as f:
            entete = next(csv.reader(f), [])
    except (OSError, csv.Error):
        return
    if entete == colonnes:
        return
    try:
        with open(chemin, "r", encoding="utf-8", newline="") as f:
            lignes = [dict(ligne) for ligne in csv.DictReader(f)]
        with open(chemin, "w", encoding="utf-8", newline="") as f:
            writer = csv.DictWriter(f, fieldnames=colonnes, extrasaction="ignore")
            writer.writeheader()
            for ligne in lignes:
                writer.writerow({cle: ligne.get(cle, "") for cle in colonnes})
        print(f"[IA] historique migre vers le schema courant : {chemin}")
    except (OSError, csv.Error) as erreur:
        print(f"[IA] migration historique impossible : {erreur}")


def initialiser_fichiers():
    os.makedirs(config.DATA_DIR, exist_ok=True)
    for chemin, colonnes in (
        (config.HISTORY_PATH, config.COLONNES_HISTORIQUE),
        (config.MOTION_EVENTS_PATH, config.COLONNES_MOUVEMENT),
    ):
        if not os.path.isfile(chemin) or os.path.getsize(chemin) == 0:
            with open(chemin, "w", encoding="utf-8", newline="") as f:
                csv.DictWriter(f, fieldnames=colonnes).writeheader()
        else:
            _migrer_entete_si_besoin(chemin, colonnes)


def ajouter_ligne(chemin, colonnes, ligne):
    with open(chemin, "a", encoding="utf-8", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=colonnes, extrasaction="ignore")
        writer.writerow(ligne)
        f.flush()


def charger_historique():
    global total_lignes
    if not os.path.isfile(config.HISTORY_PATH):
        return
    try:
        with open(config.HISTORY_PATH, "r", encoding="utf-8", newline="") as f:
            lecteur = csv.DictReader(f)
            for ligne in lecteur:
                total_lignes += 1
                historique.append(features.normaliser_ligne(ligne))
    except (OSError, csv.Error) as erreur:
        print(f"[IA] historique illisible : {erreur}")


def charger_evenements():
    global evenements_total
    if not os.path.isfile(config.MOTION_EVENTS_PATH):
        return
    try:
        with open(config.MOTION_EVENTS_PATH, "r", encoding="utf-8", newline="") as f:
            lecteur = csv.DictReader(f)
            for ligne in lecteur:
                evenements_total += 1
                epoch = features.nombre(ligne.get("epoch"), 0.0)
                if epoch > 0:
                    recent_events.append(epoch)
    except (OSError, csv.Error) as erreur:
        print(f"[IA] evenements mouvement illisibles : {erreur}")


# ---------------------------------------------------------------- Modele


def charger_modele(force=False):
    """Charge (ou recharge) le modele courant si le fichier a change."""
    global modele, modele_mtime, modele_erreur, dernier_test_modele
    maintenant = time.time()
    if not force and maintenant - dernier_test_modele < 3.0:
        return
    dernier_test_modele = maintenant

    chemin = config.MODEL_PATH
    if not os.path.isfile(chemin):
        modele = None
        modele_erreur = "aucun modele entraine (mode collecte)"
        return
    try:
        mtime = os.path.getmtime(chemin)
    except OSError:
        return
    if mtime == modele_mtime:
        return
    try:
        bundle = joblib.load(chemin)
        if not isinstance(bundle, dict) or bundle.get("version") != config.AI_VERSION:
            modele = None
            modele_mtime = mtime
            modele_erreur = (
                "modele incompatible (version {} requise) : relancer python AI/train.py".format(
                    config.AI_VERSION
                )
            )
            print(f"[IA] {modele_erreur}")
            return
        modele = bundle
        modele_mtime = mtime
        modele_erreur = None
        print(
            "[IA] modele charge : temperature={} | mouvement={} | activite={}".format(
                bundle.get("temperature_source", "?"),
                bundle.get("motion_source", "?"),
                "oui" if bundle.get("activity_classifier") is not None else "non",
            )
        )
    except Exception as erreur:
        # Fichier peut etre en cours d'ecriture par train.py : on reessaiera.
        modele_erreur = f"chargement impossible : {erreur}"
        print(f"[IA] {modele_erreur}")


def info_modele():
    if modele is None:
        return {
            "charge": False,
            "version": config.AI_VERSION,
            "mode": "collecte",
            "detail": modele_erreur or "collecte en cours",
        }
    metriques = modele.get("temperature_metrics") or {}
    return {
        "charge": True,
        "version": modele.get("version", config.AI_VERSION),
        "mode": "modele",
        "cree": modele.get("created_at"),
        "temperature_source": modele.get("temperature_source"),
        "motion_source": modele.get("motion_source"),
        "temperature_lignes_reelles": modele.get("temperature_lignes_reelles", 0),
        "temperature_metrics": {
            cle: metriques.get(cle)
            for cle in ("accuracy", "precision", "recall", "f1")
            if cle in metriques
        },
    }


def predire_activite_et_environnement(data, hour):
    if not modele:
        return ("moving" if features.booleen(data.get("motion")) else "inconnue"), False
    activite = "inconnue"
    try:
        colonnes = modele.get("activity_features", features.FEATURES_ACTIVITE)
        valeurs = {
            "temperature": features.nombre(data.get("temperature")),
            "humidity": features.nombre(data.get("humidity")),
            "pressure": features.nombre(data.get("pressure")),
            "motion": 1.0 if features.booleen(data.get("motion")) else 0.0,
            "hour": float(hour),
        }
        x = np.array([[float(valeurs.get(c, 0.0)) for c in colonnes]], dtype=float)
        idx = modele["activity_classifier"].predict(x)[0]
        activite = str(modele["activity_encoder"].inverse_transform([idx])[0])
    except Exception:
        activite = "inconnue"

    anomalie_env = False
    try:
        colonnes = modele.get("env_anomaly_features", features.FEATURES_ANOMALIE_ENV)
        valeurs = {
            "temperature": features.nombre(data.get("temperature")),
            "humidity": features.nombre(data.get("humidity")),
            "pressure": features.nombre(data.get("pressure")),
        }
        x = np.array([[float(valeurs.get(c, 0.0)) for c in colonnes]], dtype=float)
        x = modele["env_anomaly_scaler"].transform(x)
        anomalie_env = bool(modele["env_anomaly_model"].predict(x)[0] == -1)
    except Exception:
        anomalie_env = False
    return activite, anomalie_env


# ---------------------------------------------------------------- Mouvement


def etat_mouvement(maintenant):
    """Etat d'anomalie de mouvement a publier (actif pendant la temporisation)."""
    baseline = (modele or {}).get("motion_baseline")
    window_s = config.MOTION_BURST_WINDOW_S
    if baseline:
        window_s = int(baseline.get("burst_window_s", window_s))
    recent_count = sum(1 for t in recent_events if maintenant - t <= window_s)
    heure, weekday = features.heure_locale(maintenant)

    if baseline and int(baseline.get("total_events", 0)) >= 20:
        counts = list(baseline.get("hour_counts") or [0] * 24)
        count_heure = int(counts[heure]) if heure < len(counts) else 0
        total = int(baseline.get("total_events", 0))
        burst_limit = max(3, int(baseline.get("burst_limit", 3)))
        mode = "modele"
        source = baseline.get("source", "historique collecte")
    else:
        count_heure = 0
        total = 0
        burst_limit = 3
        mode = "heuristique"
        source = "profil jour/nuit par defaut"

    actif = (
        dernier_motion_anomaly is not None
        and maintenant <= motion_anomaly_active_until
    )
    if actif:
        resultat = dict(dernier_motion_anomaly)
        resultat["detected"] = True
        resultat["events_last_minute"] = recent_count
        resultat["hour"] = heure
        resultat["weekday"] = weekday
        resultat["mode"] = mode
        resultat["source"] = source
        resultat["last_detected_at"] = (
            time.strftime("%H:%M:%S", time.localtime(dernier_motion_detecte_epoch))
            if dernier_motion_detecte_epoch
            else None
        )
        return resultat

    return {
        "detected": False,
        "score": 0.05,
        "reason": "normal",
        "hour": heure,
        "weekday": weekday,
        "events_last_minute": recent_count,
        "burst_limit": burst_limit,
        "hour_events_history": count_heure,
        "total_events_history": total,
        "mode": mode,
        "source": source,
        "last_detected_at": (
            time.strftime("%H:%M:%S", time.localtime(dernier_motion_detecte_epoch))
            if dernier_motion_detecte_epoch
            else None
        ),
    }


# ---------------------------------------------------------------- Publication


def signature_importante(payload):
    return json.dumps(
        {
            "activity": payload.get("activity"),
            "anomaly": payload.get("anomaly"),
            "env_anomaly": payload.get("env_anomaly"),
            "exceeds": payload.get("temperature_prediction", {}).get("exceeds_threshold"),
            "pred_mode": payload.get("temperature_prediction", {}).get("mode"),
            "motion_detected": payload.get("motion_anomaly", {}).get("detected"),
            "motion_reason": payload.get("motion_anomaly", {}).get("reason"),
            "recommendations": payload.get("recommendations"),
            "model_loaded": payload.get("model", {}).get("charge"),
        },
        sort_keys=True,
        ensure_ascii=False,
    )


def signature_complete(payload):
    copie = dict(payload)
    copie.pop("updated_at", None)
    return json.dumps(copie, sort_keys=True, ensure_ascii=False)


def peut_publier(client_mqtt, payload, maintenant):
    global derniere_signature_complete, derniere_signature_importante
    global derniere_publication_epoch, dernier_message_publie

    if client_mqtt is None or not client_mqtt.is_connected():
        return False

    sig_imp = signature_importante(payload)
    sig_complete = signature_complete(payload)
    changement_important = sig_imp != derniere_signature_importante
    periode_ecoulee = maintenant - derniere_publication_epoch >= config.PUBLISH_PERIODE_S
    changement_complet = sig_complete != derniere_signature_complete

    if not (changement_important or (periode_ecoulee and changement_complet)):
        return False

    info = client_mqtt.publish(
        config.TOPIC_AI, json.dumps(payload, ensure_ascii=False)
    )
    if info.rc != mqtt.MQTT_ERR_SUCCESS:
        return False

    derniere_signature_complete = sig_complete
    derniere_signature_importante = sig_imp
    derniere_publication_epoch = maintenant
    dernier_message_publie = payload

    pred = payload.get("temperature_prediction", {})
    mouv = payload.get("motion_anomaly", {})
    print(
        "[IA] {} | activite={} anomalie={} | depassement={} ({:.0%}) | "
        "mouvement_anormal={} | {} recommandation(s) | collecte={} lignes".format(
            payload["updated_at"],
            payload.get("activity"),
            "oui" if payload.get("anomaly") else "non",
            "oui" if pred.get("exceeds_threshold") else "non",
            float(pred.get("probability", 0.0)),
            "oui" if mouv.get("detected") else "non",
            len(payload.get("recommendations") or []),
            payload.get("collecte", {}).get("lignes", 0),
        )
    )
    return True


# ---------------------------------------------------------------- Traitement MQTT


def construire_ligne(data, maintenant):
    heure, weekday = features.heure_locale(maintenant)
    status = dernier_status or {}
    servo = features.nombre(status.get("servo"), 0.0)
    porte_ouverte = features.booleen(
        status.get("door_open", status.get("door") == "OPEN" or servo > 0)
    )
    return {
        "timestamp": time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(maintenant)),
        "epoch": round(maintenant, 3),
        "temperature": round(features.nombre(data.get("temperature")), 2),
        "humidity": round(features.nombre(data.get("humidity")), 2),
        "pressure": round(features.nombre(data.get("pressure")), 2),
        "motion": 1 if features.booleen(data.get("motion")) else 0,
        "motion_count": int(features.nombre(data.get("motion_count"))),
        "pot": int(features.nombre(data.get("pot"))),
        "brightness_pot": int(round(features.nombre(data.get("brightness")))),
        "threshold": round(features.nombre(data.get("threshold"), 30.0), 2),
        "alert": str(data.get("alert") or ""),
        "hour": heure,
        "weekday": weekday,
        "mode": str(status.get("mode") or ""),
        "light": 1 if features.booleen(status.get("light")) else 0,
        "brightness": int(round(features.nombre(status.get("brightness")))),
        "servo": int(round(servo)),
        "door_open": 1 if porte_ouverte else 0,
        "buzzer": 1 if features.booleen(status.get("buzzer")) else 0,
    }


def traiter_telemetry(data, client_mqtt):
    global total_lignes, evenements_total, dernier_mouvement, debut_mouvement
    global dernier_motion_anomaly, dernier_motion_detecte_epoch
    global motion_anomaly_active_until, dernieres_recommandations, dernieres_stats
    global derniere_recommandation_epoch

    maintenant = time.time()
    charger_modele()

    mouvement = features.booleen(data.get("motion"))
    if mouvement and dernier_mouvement is not True:
        recent_events.append(maintenant)
        baseline = (modele or {}).get("motion_baseline")
        fenetre = int((baseline or {}).get("burst_window_s", config.MOTION_BURST_WINDOW_S))
        resultat = features.detecter_anomalie_mouvement(
            maintenant, list(recent_events), baseline, window_s=fenetre
        )
        debut_mouvement = maintenant
        if resultat.get("detected"):
            dernier_motion_anomaly = resultat
            dernier_motion_detecte_epoch = maintenant
            motion_anomaly_active_until = maintenant + config.MOTION_ANOMALY_HOLD_S
            print(
                "[IA] MOUVEMENT INHABITUEL : {} (heure {}, {} evenements/min)".format(
                    resultat.get("reason"),
                    resultat.get("hour"),
                    resultat.get("events_last_minute"),
                )
            )
    elif not mouvement and dernier_mouvement is True:
        if debut_mouvement is not None:
            duree = max(0.0, maintenant - debut_mouvement)
            heure, weekday = features.heure_locale(debut_mouvement)
            ajouter_ligne(
                config.MOTION_EVENTS_PATH,
                config.COLONNES_MOUVEMENT,
                {
                    "timestamp": time.strftime(
                        "%Y-%m-%d %H:%M:%S", time.localtime(debut_mouvement)
                    ),
                    "epoch": round(debut_mouvement, 3),
                    "hour": heure,
                    "weekday": weekday,
                    "duration_s": round(duree, 2),
                    "temperature": round(features.nombre(data.get("temperature")), 2),
                    "threshold": round(
                        features.nombre(data.get("threshold"), 30.0), 2
                    ),
                },
            )
            evenements_total += 1
        debut_mouvement = None
    dernier_mouvement = mouvement

    ligne = construire_ligne(data, maintenant)
    ajouter_ligne(config.HISTORY_PATH, config.COLONNES_HISTORIQUE, ligne)
    total_lignes += 1
    historique.append(features.normaliser_ligne(ligne))

    rows = list(historique)
    prediction = features.predire_temperature(
        rows, modele, horizon_s=config.HORIZON_TEMPERATURE_S
    )

    if (
        not dernieres_recommandations
        or maintenant - derniere_recommandation_epoch >= config.RECOMMANDATIONS_PERIODE_S
    ):
        dernieres_recommandations, dernieres_stats = (
            recommandations.generer_recommandations(rows)
        )
        derniere_recommandation_epoch = maintenant

    heure = ligne["hour"]
    activite, anomalie_env = predire_activite_et_environnement(data, heure)
    etat_mouv = etat_mouvement(maintenant)
    anomalie_globale = bool(anomalie_env or etat_mouv.get("detected"))

    payload = {
        "source": "ai-service",
        "activity": activite,
        "anomaly": anomalie_globale,
        "env_anomaly": bool(anomalie_env),
        "temperature_prediction": prediction,
        "motion_anomaly": etat_mouv,
        "recommendations": dernieres_recommandations,
        "usage_stats": dernieres_stats,
        "collecte": {
            "lignes": total_lignes,
            "evenements_mouvement": evenements_total,
            "fenetre": len(historique),
            "horizon_temperature_s": config.HORIZON_TEMPERATURE_S,
        },
        "model": info_modele(),
        "updated_at": time.strftime("%H:%M:%S"),
    }
    peut_publier(client_mqtt, payload, maintenant)


def on_connect(client_mqtt, userdata, flags, raison, properties=None):
    if raison.is_failure:
        print("[MQTT] connexion refusee :", raison)
        return
    client_mqtt.subscribe(
        [(config.TOPIC_TELEMETRY, 0), (config.TOPIC_STATUS, 0)]
    )
    print(
        "[MQTT] connecte a {}:{}, abonne a {} et {}".format(
            config.MQTT_HOST,
            config.MQTT_PORT,
            config.TOPIC_TELEMETRY,
            config.TOPIC_STATUS,
        )
    )


def on_disconnect(client_mqtt, userdata, flags, raison, properties=None):
    print("[MQTT] deconnecte :", raison)


def on_message(client_mqtt, userdata, msg):
    global dernier_status
    try:
        data = json.loads(msg.payload.decode("utf-8", "replace"))
    except json.JSONDecodeError:
        return
    if not isinstance(data, dict):
        return

    if msg.topic == config.TOPIC_STATUS:
        dernier_status = data
        return
    if msg.topic == config.TOPIC_TELEMETRY:
        try:
            traiter_telemetry(data, client_mqtt)
        except Exception as erreur:
            import traceback

            print(f"[IA] erreur traitement telemetrie : {erreur}")
            traceback.print_exc()


def main():
    global client
    initialiser_fichiers()
    charger_historique()
    charger_evenements()
    charger_modele(force=True)
    print(f"[IA] historique : {total_lignes} mesure(s), {evenements_total} evenement(s) PIR")
    if modele is None:
        print(
            "[IA] mode collecte actif : les donnees s'accumulent dans AI/. "
            "Lancez python AI/train.py quand assez de donnees sont collectees."
        )
    print(
        "[IA] seuils : horizon temperature {} s, rafale mouvement {} s".format(
            config.HORIZON_TEMPERATURE_S, config.MOTION_BURST_WINDOW_S
        )
    )

    client = mqtt.Client(
        mqtt.CallbackAPIVersion.VERSION2,
        client_id=f"smartsense-ia-{int(time.time()) % 100000}",
    )
    client.on_connect = on_connect
    client.on_disconnect = on_disconnect
    client.on_message = on_message
    client.reconnect_delay_set(1, 5)

    try:
        client.connect(config.MQTT_HOST, config.MQTT_PORT, keepalive=30)
    except OSError as erreur:
        print(f"[MQTT] connexion impossible : {erreur} (Mosquitto lance ?)")
    try:
        client.loop_forever(retry_first_connection=True)
    except KeyboardInterrupt:
        print("\n[IA] arret du service")
        client.disconnect()


if __name__ == "__main__":
    main()
