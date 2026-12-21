#!/usr/bin/env python3
"""Entrainement des modeles IA SmartSense AI a partir de l'historique collecte.

Pipeline :
  1. Temperature : classe si la temperature depassera le seuil dans l'horizon
     (60 s par defaut) a partir des lectures BME280 (temperature, humidite,
     pression, tendance, seuil, heure...).
  2. Mouvement : construit un profil horaire des evenements PIR et un seuil de
     rafale a partir de l'historique.
  3. Recommandations : pas de modele lourd, les statistiques d'usage sont
     calculees en temps reel par le service (recommandations.py).
  4. Activite / anomalie environnementale : classifieur et IsolationForest
     conserves pour l'ancien panneau IA.

Les donnees reelles viennent de AI/donnees_historiques.csv et
AI/evenements_mouvement.csv (collectees par AI/service.py). Si elles sont
insuffisantes, des donnees synthetiques d'amorcage sont utilisees et le
rapport l'indique clairement.

Utilisation :
    python AI/train.py
    python AI/train.py --historique mon.csv --modele mon_modele.joblib
"""

import argparse
import csv
import json
import os
import time

import joblib
import numpy as np
import pandas as pd
from sklearn.ensemble import IsolationForest, RandomForestClassifier
from sklearn.metrics import (
    accuracy_score,
    classification_report,
    confusion_matrix,
    f1_score,
    precision_score,
    recall_score,
)
from sklearn.model_selection import train_test_split
from sklearn.preprocessing import LabelEncoder, StandardScaler

try:
    from . import config, features
except ImportError:  # execution directe depuis AI/
    import config
    import features


def lire_csv(chemin):
    if not chemin or not os.path.isfile(chemin):
        return []
    with open(chemin, "r", encoding="utf-8", newline="") as f:
        lecteur = csv.DictReader(f)
        return [dict(ligne) for ligne in lecteur]


def ecrire_csv(chemin, colonnes, lignes):
    dossier = os.path.dirname(os.path.abspath(chemin))
    if dossier:
        os.makedirs(dossier, exist_ok=True)
    with open(chemin, "w", encoding="utf-8", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=colonnes, extrasaction="ignore")
        writer.writeheader()
        for ligne in lignes:
            writer.writerow(ligne)


# ---------------------------------------------------------------- Temperature


def entrainer_temperature(rows, horizon_s, seed=42):
    X_reel, y_reel = ([], [])
    if rows:
        X_reel, y_reel = features.construire_dataset_temperature(rows, horizon_s)
    n_reel = len(X_reel)
    pos_reel = int(sum(y_reel))
    neg_reel = n_reel - pos_reel

    source = "historique collecte"
    if (
        n_reel >= config.MIN_LIGNES_TEMPERATURE
        and pos_reel >= 5
        and neg_reel >= 5
    ):
        X, y = X_reel, y_reel
    else:
        synthetiques = features.generer_historique_temperature_synthetique(
            seed=seed, horizon_s=horizon_s
        )
        X_syn, y_syn = features.construire_dataset_temperature(synthetiques, horizon_s)
        X = X_syn + X_reel
        y = y_syn + y_reel
        if rows:
            source = "synthetique (amorcage) + historique collecte"
        else:
            source = "synthetique (amorcage)"

    if len(X) < 20:
        raise SystemExit("Pas assez de donnees pour entrainer le modele de temperature.")
    X = np.asarray(X, dtype=float)
    y = np.asarray(y, dtype=int)
    if len(set(y.tolist())) < 2:
        raise SystemExit("Le jeu d'entrainement temperature ne contient qu'une classe.")

    stratify = y if min(np.bincount(y)) >= 2 else None
    X_train, X_test, y_train, y_test = train_test_split(
        X, y, test_size=0.2, random_state=seed, stratify=stratify
    )
    modele = RandomForestClassifier(
        n_estimators=220,
        max_depth=12,
        min_samples_leaf=3,
        class_weight="balanced",
        random_state=seed,
        n_jobs=-1,
    )
    modele.fit(X_train, y_train)
    pred = modele.predict(X_test)

    metrics = {
        "accuracy": round(float(accuracy_score(y_test, pred)), 4),
        "precision": round(float(precision_score(y_test, pred, zero_division=0)), 4),
        "recall": round(float(recall_score(y_test, pred, zero_division=0)), 4),
        "f1": round(float(f1_score(y_test, pred, zero_division=0)), 4),
        "lignes_entrainement": int(len(X)),
        "lignes_reelles": int(n_reel),
        "positifs_reels": int(pos_reel),
        "positifs_synthetiques": int(sum(y) - pos_reel),
        "classes": [int(c) for c in getattr(modele, "classes_", [])],
    }
    rapport = classification_report(
        y_test,
        pred,
        target_names=["sous_seuil", "depassement"],
        zero_division=0,
    )
    matrice = confusion_matrix(y_test, pred)
    return modele, metrics, rapport, matrice, source


# ---------------------------------------------------------------- Mouvement


def entrainer_mouvement(evenements, seed=42):
    n_reel = len(evenements)
    if n_reel >= config.MIN_EVENEMENTS_MOUVEMENT:
        evenements_utilises = evenements
        source = "historique collecte"
    else:
        synthetiques = features.generer_evenements_mouvement_synthetiques(seed=seed)
        evenements_utilises = synthetiques + evenements
        source = (
            "synthetique (amorcage) + historique collecte"
            if n_reel
            else "synthetique (amorcage)"
        )
    baseline = features.construire_baseline_mouvement(
        evenements_utilises, source=source
    )
    baseline["evenements_reels"] = int(n_reel)
    baseline["evenements_utilises"] = int(len(evenements_utilises))
    return baseline


# ---------------------------------------------------------------- Activite / env


def entrainer_activite(chemin_activite, seed=42):
    lignes = lire_csv(chemin_activite)
    if not lignes:
        lignes = features.generer_donnees_activite(n=2500, seed=seed)
        ecrire_csv(
            chemin_activite,
            ["temperature", "humidity", "pressure", "motion", "hour", "activity"],
            lignes,
        )
    df = pd.DataFrame(lignes)
    colonnes = features.FEATURES_ACTIVITE + ["activity"]
    for col in colonnes:
        if col not in df.columns:
            raise SystemExit(f"Colonne manquante dans {chemin_activite} : {col}")
    df = df.dropna(subset=["activity"]).copy()
    for col in features.FEATURES_ACTIVITE:
        df[col] = pd.to_numeric(df[col], errors="coerce")
    for col in ["temperature", "humidity", "pressure", "hour"]:
        df[col] = df[col].fillna(df[col].median())
    df["motion"] = df["motion"].fillna(0).astype(int).clip(0, 1)
    df["hour"] = df["hour"].astype(int) % 24
    df = df.drop_duplicates().reset_index(drop=True)

    X = df[features.FEATURES_ACTIVITE].to_numpy(dtype=float)
    encodeur = LabelEncoder()
    y = encodeur.fit_transform(df["activity"].astype(str))
    stratify = y if min(np.bincount(y)) >= 2 else None
    X_train, X_test, y_train, y_test = train_test_split(
        X, y, test_size=0.2, random_state=seed, stratify=stratify
    )
    classifieur = RandomForestClassifier(
        n_estimators=220,
        max_depth=12,
        min_samples_leaf=3,
        class_weight="balanced",
        random_state=seed,
        n_jobs=-1,
    )
    classifieur.fit(X_train, y_train)
    pred = classifieur.predict(X_test)
    noms_classes = [str(c) for c in encodeur.classes_]
    precision = accuracy_score(y_test, pred)
    rapport = classification_report(
        y_test, pred, target_names=noms_classes, zero_division=0
    )
    matrice = confusion_matrix(y_test, pred)

    # IsolationForest entraine sur les mesures environnementales normales.
    masque = np.ones(len(df), dtype=bool)
    plages = {
        "temperature": (16.0, 30.0),
        "humidity": (30.0, 70.0),
        "pressure": (990.0, 1030.0),
    }
    for col, (bas, haut) in plages.items():
        masque &= df[col].between(bas, haut).to_numpy()
    donnees_normales = df.loc[masque, features.FEATURES_ANOMALIE_ENV].to_numpy(dtype=float)
    if len(donnees_normales) < 50:
        donnees_normales = df[features.FEATURES_ANOMALIE_ENV].to_numpy(dtype=float)
    scaler = StandardScaler()
    donnees_scalees = scaler.fit_transform(donnees_normales)
    isolation = IsolationForest(
        n_estimators=220, contamination=0.03, random_state=seed, n_jobs=-1
    )
    isolation.fit(donnees_scalees)

    return {
        "activity_classifier": classifieur,
        "activity_encoder": encodeur,
        "activity_features": list(features.FEATURES_ACTIVITE),
        "activity_classes": noms_classes,
        "activity_metrics": {"accuracy": round(float(precision), 4)},
        "env_anomaly_model": isolation,
        "env_anomaly_scaler": scaler,
        "env_anomaly_features": list(features.FEATURES_ANOMALIE_ENV),
    }, precision, rapport, matrice, noms_classes, len(df)


# ---------------------------------------------------------------- Main


def main():
    parser = argparse.ArgumentParser(description="Entrainement des modeles IA SmartSense")
    parser.add_argument("--historique", default=config.HISTORY_PATH)
    parser.add_argument("--mouvement", default=config.MOTION_EVENTS_PATH)
    parser.add_argument("--activite", default=config.ACTIVITY_DATA_PATH)
    parser.add_argument("--modele", default=config.MODEL_PATH)
    parser.add_argument("--rapport", default=config.REPORT_PATH)
    parser.add_argument("--horizon", type=int, default=config.HORIZON_TEMPERATURE_S)
    parser.add_argument("--seed", type=int, default=42)
    args = parser.parse_args()

    rows = lire_csv(args.historique)
    evenements = lire_csv(args.mouvement)
    print(f"Historique collecte : {len(rows)} mesures ({args.historique})")
    print(f"Evenements mouvement : {len(evenements)} ({args.mouvement})")

    modele_temp, metrics_temp, rapport_temp, matrice_temp, source_temp = (
        entrainer_temperature(rows, args.horizon, args.seed)
    )
    baseline_mouvement = entrainer_mouvement(evenements, args.seed)
    bundle_activite, precision_act, rapport_act, matrice_act, classes_act, n_act = (
        entrainer_activite(args.activite, args.seed)
    )

    bundle = {
        "version": config.AI_VERSION,
        "created_at": time.strftime("%Y-%m-%d %H:%M:%S"),
        "temperature_model": modele_temp,
        "temperature_features": list(features.FEATURES_TEMPERATURE),
        "temperature_horizon_s": int(args.horizon),
        "temperature_metrics": metrics_temp,
        "temperature_source": source_temp,
        "temperature_lignes_reelles": int(metrics_temp["lignes_reelles"]),
        "motion_baseline": baseline_mouvement,
        "motion_source": baseline_mouvement.get("source"),
        "metrics": {
            "temperature": metrics_temp,
            "activity": {"accuracy": round(float(precision_act), 4)},
            "motion": {
                "total_events": baseline_mouvement["total_events"],
                "burst_limit": baseline_mouvement["burst_limit"],
                "evenements_reels": baseline_mouvement["evenements_reels"],
            },
        },
    }
    bundle.update(bundle_activite)

    dossier = os.path.dirname(os.path.abspath(args.modele))
    if dossier:
        os.makedirs(dossier, exist_ok=True)
    joblib.dump(bundle, args.modele)
    print(f"Modele sauvegarde : {args.modele}")

    lignes_rapport = []
    lignes_rapport.append("SmartSense AI - rapport d'entrainement")
    lignes_rapport.append("======================================\n")
    lignes_rapport.append(f"Date : {bundle['created_at']}")
    lignes_rapport.append(f"Mesures historiques reelles : {len(rows)}")
    lignes_rapport.append(f"Evenements mouvement reels : {len(evenements)}\n")
    lignes_rapport.append("--- 1. Prediction de depassement de temperature ---")
    lignes_rapport.append(f"Source : {source_temp}")
    lignes_rapport.append(f"Horizon : {args.horizon} s")
    lignes_rapport.append(
        "Lignes d'entrainement : {lignes_entrainement} "
        "(reelles: {lignes_reelles}, positifs reels: {positifs_reels}, "
        "positifs synthetiques: {positifs_synthetiques})".format(**metrics_temp)
    )
    lignes_rapport.append(
        "Accuracy : {accuracy:.2%} | Precision : {precision:.2%} | "
        "Recall : {recall:.2%} | F1 : {f1:.2%}".format(**metrics_temp)
    )
    lignes_rapport.append(rapport_temp)
    lignes_rapport.append("Matrice de confusion (sous_seuil / depassement) :")
    lignes_rapport.append(pd.DataFrame(
        matrice_temp, index=["sous_seuil", "depassement"],
        columns=["sous_seuil", "depassement"],
    ).to_string())
    lignes_rapport.append("\n--- 2. Detection d'anomalies de mouvement ---")
    lignes_rapport.append(f"Source : {baseline_mouvement['source']}")
    lignes_rapport.append(
        "Evenements utilises : {} (reels: {}) | Seuil rafale: {} evenements / {} s".format(
            baseline_mouvement["evenements_utilises"],
            baseline_mouvement["evenements_reels"],
            baseline_mouvement["burst_limit"],
            baseline_mouvement["burst_window_s"],
        )
    )
    lignes_rapport.append("Heures actives apprises : " + ", ".join(
        str(h) for h in baseline_mouvement["active_hours"]
    ))
    lignes_rapport.append("Heures par defaut sans mouvement : " + ", ".join(
        str(h) for h in range(24) if baseline_mouvement["hour_counts"][h] == 0
    ))
    lignes_rapport.append("\n--- 3. Recommandations d'automatisation ---")
    lignes_rapport.append(
        "Statistiques d'usage calculees en temps reel dans AI/service.py "
        "et AI/recommandations.py (aucun modele lourd necessaire)."
    )
    lignes_rapport.append("\n--- 4. Activite et anomalie environnementale ---")
    lignes_rapport.append(f"Lignes activite : {n_act}")
    lignes_rapport.append(f"Precision globale : {precision_act:.2%}")
    lignes_rapport.append(rapport_act)
    lignes_rapport.append("Matrice de confusion :")
    lignes_rapport.append(pd.DataFrame(
        matrice_act, index=classes_act, columns=classes_act
    ).to_string())
    lignes_rapport.append("\nMetriques JSON :")
    lignes_rapport.append(json.dumps(bundle["metrics"], ensure_ascii=False, indent=2))

    dossier_rapport = os.path.dirname(os.path.abspath(args.rapport))
    if dossier_rapport:
        os.makedirs(dossier_rapport, exist_ok=True)
    with open(args.rapport, "w", encoding="utf-8") as f:
        f.write("\n".join(lignes_rapport) + "\n")
    print(f"Rapport ecrit : {args.rapport}")

    print("\n--- Resultats ---")
    print(f"Temperature : {source_temp} | accuracy={metrics_temp['accuracy']:.2%} "
          f"precision={metrics_temp['precision']:.2%} recall={metrics_temp['recall']:.2%}")
    print(f"Mouvement   : {baseline_mouvement['source']} | "
          f"seuil rafale={baseline_mouvement['burst_limit']}/{baseline_mouvement['burst_window_s']}s "
          f"| heures actives={baseline_mouvement['active_hours']}")
    print(f"Activite    : accuracy={precision_act:.2%}")


if __name__ == "__main__":
    main()
