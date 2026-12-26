#!/usr/bin/env python3
"""Extraction des variables, predictions et detection d'anomalies.

Utilise par service.py (temps reel) et train.py (entrainement). Aucune
dependance a sklearn/pandas ici : le service peut demarrer sans modele.
"""

import math
import time

try:
    from . import config
except ImportError:  # execution directe depuis AI/
    import config

FEATURES_TEMPERATURE = [
    "temperature",
    "humidity",
    "pressure",
    "threshold",
    "margin",
    "delta_1",
    "delta_5",
    "delta_15",
    "trend_per_min",
    "mean_15",
    "std_15",
    "hour",
    "motion",
    "brightness",
]

FEATURES_ACTIVITE = ["temperature", "humidity", "pressure", "motion", "hour"]
FEATURES_ANOMALIE_ENV = ["temperature", "humidity", "pressure"]

HORAIRES_NUIT = {23, 0, 1, 2, 3, 4, 5, 6}
EVENEMENTS_VALIDES = set(FEATURES_TEMPERATURE)


# ---------------------------------------------------------------- Outils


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
        return valeur.strip().lower() in ("1", "true", "on", "oui", "yes")
    return bool(valeur)


def heure_locale(epoch):
    try:
        tm = time.localtime(float(epoch))
        return int(tm.tm_hour), int(tm.tm_wday)
    except (TypeError, ValueError, OSError):
        tm = time.localtime()
        return int(tm.tm_hour), int(tm.tm_wday)


def normaliser_ligne(row):
    """Retourne une ligne numerique/boolenne coherente pour les features."""
    epoch = nombre(row.get("epoch"), time.time())
    hour = row.get("hour")
    weekday = row.get("weekday")
    if hour is None or hour == "":
        hour, weekday_defaut = heure_locale(epoch)
        if weekday is None or weekday == "":
            weekday = weekday_defaut
    r = dict(row)
    r["epoch"] = epoch
    r["temperature"] = nombre(row.get("temperature"))
    r["humidity"] = nombre(row.get("humidity"))
    r["pressure"] = nombre(row.get("pressure"))
    r["threshold"] = nombre(row.get("threshold"), 30.0)
    if r["threshold"] <= 0:
        r["threshold"] = 30.0
    r["motion"] = booleen(row.get("motion"))
    r["motion_count"] = nombre(row.get("motion_count"))
    r["pot"] = nombre(row.get("pot"))
    r["brightness_pot"] = nombre(row.get("brightness_pot", row.get("brightness")))
    r["brightness"] = nombre(row.get("brightness", row.get("brightness_pot")))
    r["hour"] = int(nombre(hour, heure_locale(epoch)[0])) % 24
    r["weekday"] = int(nombre(weekday, heure_locale(epoch)[1])) % 7
    r["mode"] = str(row.get("mode") or "")
    r["light"] = booleen(row.get("light"))
    r["servo"] = nombre(row.get("servo"))
    r["door_open"] = booleen(row.get("door_open", r["servo"] > 0))
    r["buzzer"] = booleen(row.get("buzzer"))
    r["alert"] = str(row.get("alert") or "")
    return r


# ---------------------------------------------------------------- Temperature


def _segmenter(rows, gap_s=30.0):
    """Coupe l'historique en segments continus (telemetry toutes les 2 s)."""
    segments = []
    courant = []
    precedent = None
    for row in rows:
        r = normaliser_ligne(row)
        if precedent is not None:
            dt = r["epoch"] - precedent
            if dt > gap_s or dt < 0:
                if courant:
                    segments.append(courant)
                courant = []
        courant.append(r)
        precedent = r["epoch"]
    if courant:
        segments.append(courant)
    return segments


def extraire_features_temperature(segment, index, fenetre=config.FENETRE_FEATURES):
    """Variables d'une ligne a partir des lignes precedentes (segment continu)."""
    row = segment[index]
    debut = max(0, index - fenetre + 1)
    fenetre_rows = segment[debut : index + 1]
    t = float(row["temperature"])
    seuil = float(row["threshold"])
    temps = [float(x["temperature"]) for x in fenetre_rows]

    def delta(n):
        if index - n >= 0:
            return t - float(segment[index - n]["temperature"])
        if len(temps) > 1:
            return t - temps[0]
        return 0.0

    def tendance():
        if index < 1:
            return 0.0
        k = min(10, index)
        precedent = segment[index - k]
        dt_min = (row["epoch"] - precedent["epoch"]) / 60.0
        if dt_min <= 0.01:
            dt_min = max(k, 1) * 2.0 / 60.0
        return (t - float(precedent["temperature"])) / dt_min

    moyenne = sum(temps) / len(temps) if temps else t
    if len(temps) > 1:
        variance = sum((x - moyenne) ** 2 for x in temps) / len(temps)
        ecart = math.sqrt(max(0.0, variance))
    else:
        ecart = 0.0

    luminosite = float(row.get("brightness_pot", row.get("brightness", 0.0)))
    motion = 1.0 if row.get("motion") else 0.0

    valeurs = {
        "temperature": t,
        "humidity": float(row["humidity"]),
        "pressure": float(row["pressure"]),
        "threshold": seuil,
        "margin": seuil - t,
        "delta_1": delta(1),
        "delta_5": delta(5),
        "delta_15": delta(15),
        "trend_per_min": tendance(),
        "mean_15": moyenne,
        "std_15": ecart,
        "hour": float(row["hour"]),
        "motion": motion,
        "brightness": luminosite,
    }
    return [float(valeurs[col]) for col in FEATURES_TEMPERATURE]


def construire_dataset_temperature(rows, horizon_s=config.HORIZON_TEMPERATURE_S):
    """Construit X, y : y=1 si la temperature depasse le seuil dans l'horizon."""
    X, y = [], []
    for segment in _segmenter(rows):
        n = len(segment)
        if n < 3:
            continue
        for i in range(n - 1):
            epoch_i = segment[i]["epoch"]
            futur = [
                segment[j]
                for j in range(i + 1, n)
                if 0 < segment[j]["epoch"] - epoch_i <= horizon_s
            ]
            if not futur:
                continue
            depasse = any(
                f["temperature"] > (f["threshold"] if f["threshold"] > 0 else segment[i]["threshold"])
                for f in futur
            )
            X.append(extraire_features_temperature(segment, i))
            y.append(1 if depasse else 0)
    return X, y


def generer_historique_temperature_synthetique(
    n_segments=26, longueur=110, pas_s=2, seed=42, horizon_s=config.HORIZON_TEMPERATURE_S
):
    """Donnees synthetiques de secours pour amorcer le modele avant collecte reelle."""
    import random

    rng = random.Random(seed)
    rows = []
    base_epoch = time.time() - 86400 * 7
    for s in range(n_segments):
        seuil = rng.uniform(24.0, 31.0)
        depart_epoch = base_epoch + s * 3600
        depart_heure = rng.randrange(24)
        type_segment = rng.random()
        base_temp = seuil - rng.uniform(1.0, 3.5)
        if type_segment < 0.45:
            # Montee progressive qui depasse le seuil.
            fin_temp = seuil + rng.uniform(0.8, 3.0)
            croise = True
        elif type_segment < 0.80:
            # Reste sous le seuil.
            fin_temp = base_temp + rng.uniform(-0.4, 0.6)
            croise = False
        else:
            # Oscille autour du seuil.
            fin_temp = seuil + rng.uniform(-0.8, 1.2)
            croise = fin_temp > seuil
        humidite = rng.uniform(40.0, 62.0)
        pression = rng.uniform(1005.0, 1020.0)
        bruit = 0.0
        for i in range(longueur):
            u = i / max(1, longueur - 1)
            cible = base_temp + (fin_temp - base_temp) * u
            bruit = 0.85 * bruit + rng.uniform(-0.12, 0.12)
            temp = cible + rng.uniform(-0.25, 0.25) + bruit
            if not croise:
                temp = min(temp, seuil - 0.25)
            humidite = max(30.0, min(75.0, humidite + rng.uniform(-0.4, 0.4)))
            pression = max(990.0, min(1035.0, pression + rng.uniform(-0.3, 0.3)))
            epoch = depart_epoch + i * pas_s
            heure = (depart_heure + (i * pas_s) // 3600) % 24
            weekday = int((epoch // 86400 + 3) % 7)
            motion = rng.random() < (0.05 if heure in HORAIRES_NUIT else 0.25)
            brightness = rng.uniform(20.0, 100.0)
            rows.append(
                {
                    "timestamp": time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(epoch)),
                    "epoch": epoch,
                    "temperature": round(temp, 2),
                    "humidity": round(humidite, 2),
                    "pressure": round(pression, 2),
                    "motion": int(motion),
                    "motion_count": 0,
                    "pot": int(brightness * 40.95),
                    "brightness_pot": round(brightness, 1),
                    "threshold": round(seuil, 1),
                    "alert": "high_temperature" if temp > seuil else "",
                    "hour": heure,
                    "weekday": weekday,
                    "mode": "auto",
                    "light": int(motion),
                    "brightness": round(brightness if motion else 0.0, 1),
                    "servo": 90 if motion else 0,
                    "door_open": int(motion),
                    "buzzer": int(temp > seuil),
                }
            )
    return rows


def _tendance_courante(rows):
    if not rows:
        return 0.0, 0.0, 30.0
    segment = _segmenter(rows[-60:], gap_s=30.0)
    if not segment:
        return 0.0, 0.0, 30.0
    dernier = segment[-1]
    row = dernier[-1]
    features = extraire_features_temperature(dernier, len(dernier) - 1)
    tendance = features[FEATURES_TEMPERATURE.index("trend_per_min")]
    return tendance, float(row["temperature"]), float(row["threshold"])


def _prediction_dict(rows, horizon_s, mode, source, probabilite, depasse):
    tendance, temp, seuil = _tendance_courante(rows)
    prevu = temp + tendance * (horizon_s / 60.0)
    return {
        "exceeds_threshold": bool(depasse),
        "probability": round(max(0.0, min(1.0, float(probabilite))), 3),
        "horizon_s": int(horizon_s),
        "current_temperature": round(temp, 2),
        "predicted_temperature": round(prevu, 2),
        "threshold": round(seuil, 1),
        "trend_per_min": round(tendance, 3),
        "mode": mode,
        "source": source,
    }


def predire_temperature_heuristique(rows, horizon_s=config.HORIZON_TEMPERATURE_S):
    """Regle de secours tant qu'aucun modele n'est entraine."""
    tendance, temp, seuil = _tendance_courante(rows)
    if not rows:
        return _prediction_dict(rows, horizon_s, "heuristique", "aucune donnee", 0.0, False)
    prevu = temp + tendance * (horizon_s / 60.0)
    if temp > seuil:
        return _prediction_dict(rows, horizon_s, "heuristique", "regle lineaire", 0.97, True)
    echelle = max(0.25, 0.35 + abs(tendance) * 0.25)
    z = (prevu - seuil) / echelle
    proba = 1.0 / (1.0 + math.exp(-max(-20.0, min(20.0, z))))
    return _prediction_dict(
        rows, horizon_s, "heuristique", "regle lineaire", proba, proba >= 0.5
    )


def predire_temperature(rows, bundle=None, horizon_s=None):
    """Utilise le modele RandomForest si disponible, sinon la regle lineaire."""
    horizon_s = int(horizon_s or (bundle or {}).get("temperature_horizon_s", config.HORIZON_TEMPERATURE_S))
    if not rows:
        return predire_temperature_heuristique(rows, horizon_s)

    modele = (bundle or {}).get("temperature_model")
    if modele is None:
        return predire_temperature_heuristique(rows, horizon_s)

    try:
        segment = _segmenter(rows[-120:], gap_s=30.0)
        if not segment:
            return predire_temperature_heuristique(rows, horizon_s)
        dernier = segment[-1]
        x = extraire_features_temperature(dernier, len(dernier) - 1)
        probas = modele.predict_proba([x])[0]
        classes = list(getattr(modele, "classes_", [0, 1]))
        proba = float(probas[classes.index(1)]) if 1 in classes else 0.0
        tendance, temp, seuil = _tendance_courante(rows)
        if temp > seuil:
            depasse = True
            proba = max(proba, 0.95)
        else:
            depasse = proba >= 0.5
        source = (bundle or {}).get("temperature_source", "historique collecte")
        return _prediction_dict(rows, horizon_s, "modele", source, proba, depasse)
    except Exception:
        return predire_temperature_heuristique(rows, horizon_s)


# ---------------------------------------------------------------- Mouvement


def generer_evenements_mouvement_synthetiques(seed=42, jours=28):
    """Profil horaire de secours : mouvements le jour (7-22 h), aucun la nuit."""
    import random

    rng = random.Random(seed)
    evenements = []
    # Minuit local d'aujourd'hui - jours, pour que les heures generees soient
    # bien les heures locales (7-22 h).
    maintenant = time.localtime()
    minuit = time.mktime(
        (
            maintenant.tm_year,
            maintenant.tm_mon,
            maintenant.tm_mday,
            0,
            0,
            0,
            0,
            0,
            -1,
        )
    )
    base = minuit - jours * 86400
    for jour in range(jours):
        for heure in range(7, 23):
            nb = 0
            # Environ 0,55 evenement par heure active en moyenne, jamais la nuit.
            if rng.random() < 0.58:
                nb = 1
            if rng.random() < 0.08:
                nb += 1
            for _ in range(nb):
                epoch = (
                    base
                    + jour * 86400
                    + heure * 3600
                    + rng.randrange(3600)
                )
                h, wd = heure_locale(epoch)
                evenements.append(
                    {
                        "timestamp": time.strftime(
                            "%Y-%m-%d %H:%M:%S", time.localtime(epoch)
                        ),
                        "epoch": epoch,
                        "hour": h,
                        "weekday": wd,
                        "duration_s": round(min(15.0, max(1.0, rng.lognormvariate(1.2, 0.45))), 2),
                        "temperature": round(rng.uniform(20.0, 26.0), 2),
                        "threshold": 30.0,
                    }
                )
    evenements.sort(key=lambda e: e["epoch"])
    return evenements


def construire_baseline_mouvement(
    evenements, window_s=config.MOTION_BURST_WINDOW_S, source="historique collecte"
):
    """Apprend le profil horaire et le seuil de rafale a partir des evenements collectes."""
    from collections import Counter

    counts = [0] * 24
    durees = []
    par_minute = Counter()
    for ev in evenements:
        epoch = nombre(ev.get("epoch"))
        heure = ev.get("hour")
        if heure is None or heure == "":
            heure = heure_locale(epoch)[0]
        heure = int(nombre(heure, 0)) % 24
        counts[heure] += 1
        durees.append(nombre(ev.get("duration_s"), 0.0))
        par_minute[int(epoch // 60)] += 1

    total = sum(counts)
    # Lissage de Laplace pour eviter les probabilites nulles.
    probs = [(counts[h] + 0.5) / (total + 12.0) for h in range(24)]
    if par_minute:
        valeurs = list(par_minute.values())
        moyenne = sum(valeurs) / len(valeurs)
        variance = sum((v - moyenne) ** 2 for v in valeurs) / len(valeurs)
        ecart = math.sqrt(variance)
        max_observe = max(valeurs)
    else:
        moyenne = ecart = 0.0
        max_observe = 1
    burst_limit = max(3, int(math.ceil(max(moyenne + 3.0 * ecart, max_observe))) + 1)
    durees_triees = sorted(durees)
    if durees_triees:
        idx = min(len(durees_triees) - 1, int(round(0.95 * (len(durees_triees) - 1))))
        duree_p95 = durees_triees[idx]
    else:
        duree_p95 = 0.0

    return {
        "hour_counts": counts,
        "hour_probs": [round(p, 5) for p in probs],
        "active_hours": [h for h in range(24) if counts[h] > 0],
        "total_events": int(total),
        "burst_window_s": int(window_s),
        "burst_limit": int(burst_limit),
        "events_per_min_mean": round(moyenne, 3),
        "events_per_min_std": round(ecart, 3),
        "max_events_per_min": int(max_observe),
        "duration_p95_s": round(duree_p95, 2),
        "source": source,
    }


def detecter_anomalie_mouvement(epoch, recent_epochs, baseline=None, window_s=None):
    """Compare un evenement au profil horaire et au rythme historique."""
    epoch = float(epoch)
    if window_s is None:
        window_s = int((baseline or {}).get("burst_window_s", config.MOTION_BURST_WINDOW_S))
    recent = [float(t) for t in recent_epochs if epoch - float(t) <= window_s and float(t) <= epoch + 1.0]
    events_last_minute = len(recent)
    heure, weekday = heure_locale(epoch)

    if baseline and int(baseline.get("total_events", 0)) >= 20:
        counts = list(baseline.get("hour_counts") or [0] * 24)
        total = max(1, int(baseline.get("total_events", 1)))
        count_heure = int(counts[heure]) if heure < len(counts) else 0
        part = count_heure / total
        part_moyenne = 1.0 / 24.0
        horaire_inhabituel = count_heure == 0 or (total >= 40 and part < part_moyenne * 0.2)
        burst_limit = max(3, int(baseline.get("burst_limit", 3)))
        rafale = events_last_minute > burst_limit
        mode = "modele"
        source = baseline.get("source", "historique collecte")
    else:
        count_heure = 0
        total = 0
        burst_limit = 3
        horaire_inhabituel = heure in HORAIRES_NUIT
        rafale = events_last_minute > burst_limit
        mode = "heuristique"
        source = "profil jour/nuit par defaut"

    raisons = []
    if horaire_inhabituel:
        raisons.append("horaire_inhabituel")
    if rafale:
        raisons.append("rafale_inhabituelle")
    detecte = bool(raisons)

    score_horaire = 0.0
    if horaire_inhabituel:
        score_horaire = 0.85 if (baseline and count_heure == 0) else 0.65
    score_rafale = min(1.0, events_last_minute / float(burst_limit + 1)) if rafale else 0.05
    score = 0.05 if not detecte else max(score_horaire, score_rafale)

    return {
        "detected": detecte,
        "score": round(score, 3),
        "reason": "+".join(raisons) if raisons else "normal",
        "hour": heure,
        "weekday": weekday,
        "events_last_minute": events_last_minute,
        "burst_limit": burst_limit,
        "hour_events_history": count_heure,
        "total_events_history": total,
        "mode": mode,
        "source": source,
    }


# ---------------------------------------------------------------- Activite / environnement


def generer_donnees_activite(n=2500, seed=42):
    """Ancien jeu synthetique conserve pour le classifieur d'activite."""
    import random

    rng = random.Random(seed)
    lignes = []
    for _ in range(n):
        r = rng.random()
        if r < 0.28:
            heure = rng.randrange(8, 19)
            temp = rng.gauss(21.5, 1.6)
            hum = rng.gauss(48.0, 5.0)
            pres = rng.gauss(1012.5, 4.0)
            motion = 0
            activite = "likely_empty"
        elif r < 0.50:
            heure = rng.randrange(0, 24)
            temp = rng.gauss(23.8, 2.2)
            hum = rng.gauss(50.0, 6.0)
            pres = rng.gauss(1012.0, 4.0)
            motion = 1 if rng.random() < 0.92 else 0
            activite = "moving"
        elif r < 0.70:
            heure = rng.choice([23, 0, 1, 2, 3, 4, 5, 6])
            temp = rng.gauss(19.6, 1.1)
            hum = rng.gauss(55.0, 4.0)
            pres = rng.gauss(1013.0, 3.5)
            motion = 1 if rng.random() < 0.04 else 0
            activite = "sleeping"
        else:
            heure = rng.choice([7, 8, 9, 12, 17, 18, 19, 20, 21, 22])
            temp = rng.gauss(24.6, 1.4)
            hum = rng.gauss(47.0, 4.5)
            pres = rng.gauss(1012.0, 4.0)
            motion = 1 if rng.random() < 0.22 else 0
            activite = "likely_occupied"
        temp = rng.gauss(temp, 0.35)
        hum = max(5.0, min(98.0, rng.gauss(hum, 1.5)))
        pres = max(960.0, min(1060.0, rng.gauss(pres, 1.5)))
        lignes.append(
            {
                "temperature": round(temp, 2),
                "humidity": round(hum, 2),
                "pressure": round(pres, 2),
                "motion": int(motion),
                "hour": int(heure),
                "activity": activite,
            }
        )
    return lignes
