#!/usr/bin/env python3
"""Recommandations d'automatisation intelligentes.

Analyse l'historique d'usage (luminosite, porte, temperature, mode) collecte
par le service IA et propose des reglages plus adaptes.
"""

try:
    from . import features
except ImportError:  # execution directe depuis AI/
    import features

MODE_AUTO = "auto"


def _pct(a, b):
    return round(100.0 * a / b, 1) if b else 0.0


def analyser_usage(rows):
    """Calcule les statistiques d'usage a partir des lignes d'historique."""
    lignes = [features.normaliser_ligne(r) for r in rows]
    n = len(lignes)
    stats = {
        "mesures": n,
        "mode_auto_pct": 0.0,
        "lampe_sans_mouvement_pct": 0.0,
        "luminosite_moyenne": 0.0,
        "porte_sans_mouvement_pct": 0.0,
        "temp_min": 0.0,
        "temp_moyenne": 0.0,
        "temp_max": 0.0,
        "seuil_median": 0.0,
        "depassements_pct": 0.0,
    }
    if not n:
        return stats

    lignes.sort(key=lambda r: r["epoch"])
    mode_rows = [r for r in lignes if r["mode"] in ("auto", "manual")]
    n_auto = sum(1 for r in mode_rows if r["mode"] == MODE_AUTO)

    light_on = [r for r in lignes if r["light"]]
    light_idle = sum(1 for r in light_on if not r["motion"])
    lum_moy = (
        sum(r["brightness"] for r in light_on) / len(light_on) if light_on else 0.0
    )

    door_open = [r for r in lignes if r["door_open"]]
    door_idle = sum(1 for r in door_open if not r["motion"])

    temp_min = min(r["temperature"] for r in lignes)
    temp_max = max(r["temperature"] for r in lignes)
    temp_moy = sum(r["temperature"] for r in lignes) / n
    seuils = sorted(r["threshold"] for r in lignes)
    seuil_median = seuils[len(seuils) // 2]
    depassements = sum(
        1
        for r in lignes
        if r["temperature"] > r["threshold"] or r["alert"] == "high_temperature"
    )

    stats.update(
        {
            "mode_auto_pct": _pct(n_auto, len(mode_rows)),
            "lampe_sans_mouvement_pct": _pct(light_idle, len(light_on)),
            "luminosite_moyenne": round(lum_moy, 1),
            "porte_sans_mouvement_pct": _pct(door_idle, len(door_open)),
            "temp_min": round(temp_min, 2),
            "temp_moyenne": round(temp_moy, 2),
            "temp_max": round(temp_max, 2),
            "seuil_median": round(seuil_median, 1),
            "depassements_pct": _pct(depassements, n),
        }
    )
    # Compteurs internes pour les recommandations (non envoyes tels quels).
    stats["_n_auto"] = n_auto
    stats["_n_mode"] = len(mode_rows)
    stats["_n_light_on"] = len(light_on)
    stats["_n_door_open"] = len(door_open)
    stats["_n_depassements"] = depassements
    stats["_n_lignes"] = n
    return stats


def generer_recommandations(rows):
    """Retourne (recommandations, statistiques) au format JSON-compatible."""
    stats = analyser_usage(rows)
    n = stats["_n_lignes"]
    recs = []

    if n < 20:
        recs.append(
            {
                "priorite": 3,
                "titre": "Collecte en cours",
                "message": (
                    "Collecte en cours ({} mesures). Les recommandations "
                    "s'affineront apres quelques minutes d'automatisation normale."
                ).format(n),
                "commande": None,
            }
        )
    else:
        # 1) Mode manuel majoritaire.
        if stats["_n_mode"] >= 10 and stats["mode_auto_pct"] < 50.0:
            recs.append(
                {
                    "priorite": 2,
                    "titre": "Mode manuel",
                    "message": (
                        "Le mode manuel est actif {:.0f} % du temps : le mode auto "
                        "laisse le PIR et la temperature piloter les actionneurs."
                    ).format(100.0 - stats["mode_auto_pct"]),
                    "commande": {"action": "mode", "mode": "auto"},
                }
            )

        # 2) Eclairage.
        if (
            stats["_n_light_on"] >= 8
            and stats["lampe_sans_mouvement_pct"] >= 35.0
        ):
            recs.append(
                {
                    "priorite": 1,
                    "titre": "Eclairage inutile",
                    "message": (
                        "Lampe allumee sans mouvement {:.0f} % du temps : reduisez "
                        "le delai d'extinction ou repassez en mode auto."
                    ).format(stats["lampe_sans_mouvement_pct"]),
                    "commande": {"action": "mode", "mode": "auto"},
                }
            )
        elif (
            stats["_n_light_on"] >= 8
            and stats["luminosite_moyenne"] > 78.0
        ):
            sugg = int(max(30, min(80, round(stats["luminosite_moyenne"] * 0.8 / 5) * 5)))
            recs.append(
                {
                    "priorite": 2,
                    "titre": "Luminosite elevee",
                    "message": (
                        "Luminosite moyenne allumee elevee ({:.0f} %) : essayez "
                        "{} % pour reduire la consommation."
                    ).format(stats["luminosite_moyenne"], sugg),
                    "commande": {"action": "brightness", "valeur": sugg},
                }
            )

        # 3) Porte.
        if (
            stats["_n_door_open"] >= 8
            and stats["porte_sans_mouvement_pct"] >= 30.0
        ):
            recs.append(
                {
                    "priorite": 2,
                    "titre": "Porte ouverte sans mouvement",
                    "message": (
                        "Porte ouverte sans mouvement {:.0f} % du temps : verifiez "
                        "le mode manuel ou le delai de fermeture automatique."
                    ).format(stats["porte_sans_mouvement_pct"]),
                    "commande": {"action": "mode", "mode": "auto"}
                    if stats["mode_auto_pct"] < 80.0
                    else None,
                }
            )

        # 4) Temperature.
        if stats["_n_depassements"] / max(1, n) >= 0.12:
            sugg = max(15.0, round((stats["seuil_median"] - 1.0) * 2) / 2)
            recs.append(
                {
                    "priorite": 1,
                    "titre": "Depassements frequents",
                    "message": (
                        "Temperature au-dessus du seuil {:.0f} % du temps "
                        "(max {:.1f} C) : abaisser le seuil a {:.1f} C pour "
                        "declencher l'alerte plus tot."
                    ).format(
                        stats["depassements_pct"], stats["temp_max"], sugg
                    ),
                    "commande": {"action": "set_threshold", "valeur": sugg},
                }
            )
        elif (
            stats["temp_max"] < stats["seuil_median"] - 4.0
            and stats["_n_depassements"] == 0
        ):
            sugg = min(40.0, round((stats["seuil_median"] + 2.0) * 2) / 2)
            recs.append(
                {
                    "priorite": 3,
                    "titre": "Seuil eleve possible",
                    "message": (
                        "Temperature toujours sous le seuil (max {:.1f} C pour un "
                        "seuil de {:.1f} C) : un seuil a {:.1f} C laisse plus de "
                        "marge avant l'alerte."
                    ).format(stats["temp_max"], stats["seuil_median"], sugg),
                    "commande": {"action": "set_threshold", "valeur": sugg},
                }
            )

        if not recs:
            recs.append(
                {
                    "priorite": 3,
                    "titre": "Reglages coherents",
                    "message": (
                        "Les reglages actuels sont coherents avec l'usage observe "
                        "(eclairage, porte, temperature)."
                    ),
                    "commande": None,
                }
            )

    recs.sort(key=lambda r: r["priorite"])
    # Retire les cles internes des statistiques envoyees.
    stats_publiques = {k: v for k, v in stats.items() if not k.startswith("_")}
    return recs[:4], stats_publiques
