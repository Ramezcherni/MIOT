# SmartSense AI — Module IA (`AI/`)

This folder contains everything related to artificial intelligence. The AI is a
separate MQTT client on the local Mosquitto broker; it **never talks directly to the
ESP32 boards or the Flask server**. It reads telemetry/status from MQTT, writes its
files in `AI/`, and publishes results on `smartsense/device01/ai`.

Main capabilities:

1. **Temperature prediction** — will temperature exceed the threshold within the
   next 60 s?
2. **Motion anomaly detection** — is the PIR pattern unusual for the learned hour
   and/or a burst?
3. **Intelligent automation recommendations** — usage analysis of lamp, door,
   threshold and mode with optional commands to apply from the dashboard.

Legacy compatibility is kept: the original activity classifier
(`activity` = `likely_occupied`, `likely_empty`, `moving`, `sleeping`, `inconnue`)
and environment anomaly (`env_anomaly`) are still published and trained.

---

## Files in this folder

| File | Role |
| --- | --- |
| `config.py` | Shared paths, MQTT topics, thresholds, env vars, AI version (`AI_VERSION = 3`) |
| `features.py` | Normalization, temperature features/label builder, fallback rules, motion baseline/detector, synthetic warm-up generators, legacy synthetic activity generator |
| `recommandations.py` | Usage statistics and recommendation rules |
| `service.py` | Live MQTT service: data collection, fallback predictions, model hot-reload, publishing on `ai` |
| `train.py` | Trains model v3 from collected CSV, writes report, keeps legacy activity/env models |
| `donnees_capteurs.csv` | Existing synthetic dataset (2500 rows) for the legacy activity/environment models; **not** the live collection file |
| `donnees_historiques.csv` | Created automatically by `service.py`: real telemetry + status history |
| `evenements_mouvement.csv` | Created automatically by `service.py`: real PIR motion events |
| `modele_ia.joblib` | Created by `train.py`: v3 model bundle |
| `rapport_entrainement.txt` | Created by `train.py`: metrics, sources, confusion matrices, baseline info |
| `archive/` | Archived old v1 model/report, preserved for reference |

The data/model/report paths can be redirected with `SMARTSENSE_AI_DATA_DIR`
(useful for tests or another data location).

---

## Workflow: collect first, train later

**Normal automation runs first.** The AI service starts in **collect mode** until a
v3 model exists. No model is required to run the project.

1. Start Mosquitto, `python server.py` and `python AI\service.py` (or `run.cmd`).
   Start both Wokwi simulations.
2. The AI service creates `donnees_historiques.csv` and
   `evenements_mouvement.csv` if missing and appends every telemetry row / PIR
   motion event. It publishes fallback AI results (`mode: "heuristique"`) on the
   `ai` topic so the dashboard and Publisher alerts already work.
3. Let the 5 IoT scenarios run for a while (temperature below/above threshold, PIR
   events at different hours, lamp/door usage).
4. When enough data is collected, run from the project root:

   ```bash
   python AI\train.py
   ```

   It writes `AI\modele_ia.joblib` and `AI\rapport_entrainement.txt`.
5. The running `service.py` checks the model file every ~3 s when telemetry arrives
   (loading a 14 MB bundle can take a few seconds). It reloads the new model
   automatically and switches to `mode: "modele"`. The dashboard header changes from
   `Mode collecte (règles de secours)` to `Modèle IA actif · <source>` and the
   console prints `[IA] modele charge : ...`.
6. No restart is required.

### Training data thresholds

- **Temperature model:** uses collected history if there are at least **120** usable
  rows with at least **5** positives and **5** negatives. Otherwise synthetic
  warm-up segments are combined with collected rows. The report explicitly states
  the source, e.g. `historique collecte`, `synthetique (amorcage) + historique
  collecte` or `synthetique (amorcage)`.
- **Motion baseline:** uses collected PIR events if there are at least **20**
  events. Otherwise synthetic day/night events are combined with collected events
  and the report says so.
- A "usable" temperature row is a row that has future telemetry within the horizon
  (default 60 s) in the same continuous segment (telemetry gap ≤ 30 s). The label
  `y = 1` if any future row in the horizon has `temperature > threshold`, else 0.
- For pure real-data training, collect across different hours/days and create both
  threshold crossings and normal periods. Use the dashboard threshold or BME280
  sliders to vary temperature relative to threshold.

### Reset / retrain

To start a fresh collection:

1. Stop the AI service window.
2. Rename or move (do not blindly delete) `donnees_historiques.csv`,
   `evenements_mouvement.csv`, `modele_ia.joblib` and `rapport_entrainement.txt`
   (for example into `AI/archive/` with a timestamp).
3. Start `python AI\service.py` again: fresh CSV headers are created.
4. Collect new data and run `python AI\train.py`.

On Windows, stop the AI service during training if you get a file permission error
from `joblib.dump` or CSV access; restart it afterward.

---

## Collected data format

### `donnees_historiques.csv`

One row per Publisher telemetry message, enriched with the last Publisher alert,
hour/weekday and latest Subscriber `status`:

```text
timestamp, epoch, temperature, humidity, pressure, motion, motion_count, pot,
brightness_pot, threshold, alert, hour, weekday, mode, light, brightness, servo,
door_open, buzzer
```

- `brightness_pot` = Publisher pot brightness 0–100 % from telemetry `brightness`.
- `brightness` = actual Subscriber lamp brightness from status.
- `door_open` = 1 if status `door` is OPEN or servo > 0.
- `mode` = `auto`/`manual` (from Subscriber status; may be empty before first status).
- Files are opened in append mode and flushed after each row.

### `evenements_mouvement.csv`

One row per PIR motion event, recorded when motion turns ON (first `telemetry` with
`motion=true` after false) and finalized when motion turns OFF:

```text
timestamp, epoch, hour, weekday, duration_s, temperature, threshold
```

- `duration_s` = time between motion ON and OFF as observed from telemetry.
- `epoch` = start of the motion event.

The service keeps the last `FENETRE_MEMOIRE = 1200` rows in memory for features and
recommendations; `collecte.lignes` counts all collected historical rows (including
rows loaded from CSV at startup). One row per 2 s telemetry is roughly 43 200 rows
per day, so archive old CSVs if the file becomes too large.

---

## Model bundle version 3

`train.py` writes a dict with `version: 3` (checked by `service.py`):

| Key | Content |
| --- | --- |
| `temperature_model` | `RandomForestClassifier` (220 trees, max_depth 12, min_samples_leaf 3, class_weight balanced) |
| `temperature_features` | List of the 14 feature names in order |
| `temperature_horizon_s` | Horizon used at training time (60 s by default) |
| `temperature_metrics` | accuracy, precision, recall, f1, lignes_entrainement, lignes_reelles, positifs_reels, positifs_synthetiques, classes |
| `temperature_source` | Real or mixed/synthetic source text |
| `temperature_lignes_reelles` | Count of real rows used |
| `motion_baseline` | Hourly counts/probs, active hours, total events, burst window/limit, events/min stats, duration p95, source, real/used event counts |
| `motion_source` | Real or mixed/synthetic source text |
| `activity_classifier` / `activity_encoder` / `activity_features` / `activity_classes` / `activity_metrics` | Legacy activity RandomForest + label encoder |
| `env_anomaly_model` / `env_anomaly_scaler` / `env_anomaly_features` | Legacy IsolationForest + StandardScaler |
| `metrics` | Combined metrics dict |
| `created_at` | Training timestamp |

Old v1/v2 bundles are incompatible (their feature schema differs from the current
14-feature schema). The service checks the version and prints

```text
[IA] modele incompatible (version 3 requise) : relancer python AI/train.py
```

while staying in collect mode. The old v1 artifacts are archived in
`AI/archive/modele_ia_v1_activite.joblib` and
`AI/archive/rapport_entrainement_v1.txt`.

### Temperature features (14)

`temperature`, `humidity`, `pressure`, `threshold`, `margin` (threshold − current
temperature), `delta_1`, `delta_5`, `delta_15` (temperature change over 1/5/15 rows),
`trend_per_min`, `mean_15`, `std_15`, `hour`, `motion`, `brightness`.

- Segments are cut when telemetry has a gap > 30 s.
- Trend per minute uses up to the last 10 rows in the current segment.
- Fallback heuristic (no model): linear projection
  `predicted = current + trend_per_min * (horizon_s / 60)` and logistic probability
  against threshold; if current temperature is already above threshold, probability
  is at least 0.95 and `exceeds_threshold = true`.
- Model prediction clamps `exceeds_threshold` to true when current temperature is
  already above threshold; otherwise uses `probability >= 0.5`.

### Motion baseline and detection

`construire_baseline_mouvement` learns:

- `hour_counts[0..23]`, `hour_probs` (Laplace smoothed), `active_hours` (hours with
  at least one event), `total_events`;
- events per minute statistics: mean, std, max observed;
- `burst_limit = max(3, ceil(max(mean + 3*std, max_observed)) + 1)` within
  `burst_window_s` (60 s default);
- `duration_p95_s`.

Detection on a PIR rising edge (`detecter_anomalie_mouvement`):

- With a baseline of at least 20 events: abnormal hour if `hour_counts[hour] == 0`,
  or if `total >= 40` and the hour's share < 20 % of the uniform share (1/24);
  abnormal burst if events in the last minute > `burst_limit`.
- Otherwise fallback heuristic: unusual if current hour is night (`23–06`) or events
  in the last minute > 3.
- Reasons: `horaire_inhabituel`, `rafale_inhabituelle`, or `normal`; score in
  [0..1]. The active detection is held for `AI_MOTION_ANOMALY_HOLD_S` (15 s) so the
  dashboard/alert sees it even after the instantaneous edge.
- Because the baseline is learned from collected data, an hour with no collected
  history is considered unusual. Collect across several hours/days for a meaningful
  daily profile.

### Legacy activity and environment models

`train.py` always retrains them from `AI/donnees_capteurs.csv` (synthetic 2500-row
dataset; regenerated if missing):

- Activity: RandomForest classifier on `temperature`, `humidity`, `pressure`,
  `motion`, `hour` → labels `likely_empty`, `moving`, `sleeping`,
  `likely_occupied`.
- Environment anomaly: IsolationForest on `temperature`, `humidity`, `pressure`
  trained on normal ranges (temp 16–30 °C, humidity 30–70 %, pressure 990–1030 hPa).

In `service.py`, `anomaly` (published to Publisher) is
`env_anomaly or motion_anomaly.detected`; `activity` is the legacy class or
`moving`/`inconnue` fallback when no model is loaded.

### Recommendations rules (`recommandations.py`)

Computed live every `AI_RECOMMANDATIONS_PERIODE_S` (5 s default) from the memory
window:

- < 20 rows → "Collecte en cours" info.
- Manual mode > 50 % of known mode rows → suggest mode auto.
- Lamp ON without motion ≥ 35 % of ON time → reduce off-delay/use auto.
- Else average ON brightness > 78 % → suggest ~80 % of average brightness rounded to
  5 (clamped 30–80).
- Door open without motion ≥ 30 % of open time → check manual/auto close.
- Readings above threshold ≥ 12 % → suggest lowering threshold (median − 1 °C rounded
  to 0.5, min 15).
- Never above threshold and max temp < median threshold − 4 °C → suggest raising
  threshold (median + 2 °C rounded to 0.5, max 40).
- Otherwise "Reglages coherents".
- Sorted by priority (1 critical, 2 warning, 3 info), truncated to 4, sent with
  `usage_stats`. A recommendation may contain `commande`:
  `{"action":"mode","mode":"auto"}`,
  `{"action":"brightness","valeur":N}` or
  `{"action":"set_threshold","valeur":X}`. The server `/api/commande` accepts
  `valeur` and the dashboard shows **Appliquer** only when `commande` is not null.

---

## Published AI payload (`smartsense/device01/ai`)

`service.py` publishes JSON on `ai` when an important field changes, or periodically
when the complete payload changes (default publish period 5 s):

```json
{
  "source": "ai-service",
  "activity": "moving",
  "anomaly": false,
  "env_anomaly": false,
  "temperature_prediction": {
    "exceeds_threshold": false,
    "probability": 0.12,
    "horizon_s": 60,
    "current_temperature": 24.5,
    "predicted_temperature": 24.8,
    "threshold": 30.0,
    "trend_per_min": 0.3,
    "mode": "heuristique",
    "source": "regle lineaire"
  },
  "motion_anomaly": {
    "detected": false,
    "score": 0.05,
    "reason": "normal",
    "hour": 13,
    "weekday": 0,
    "events_last_minute": 0,
    "burst_limit": 3,
    "hour_events_history": 0,
    "total_events_history": 0,
    "mode": "heuristique",
    "source": "profil jour/nuit par defaut",
    "last_detected_at": null
  },
  "recommendations": [
    {
      "priorite": 3,
      "titre": "Collecte en cours",
      "message": "Collecte en cours (14 mesures)...",
      "commande": null
    }
  ],
  "usage_stats": {
    "mesures": 14,
    "mode_auto_pct": 100.0,
    "lampe_sans_mouvement_pct": 0.0,
    "luminosite_moyenne": 0.0,
    "porte_sans_mouvement_pct": 0.0,
    "temp_min": 24.5,
    "temp_moyenne": 24.5,
    "temp_max": 24.5,
    "seuil_median": 30.0,
    "depassements_pct": 0.0
  },
  "collecte": {
    "lignes": 14,
    "evenements_mouvement": 0,
    "fenetre": 14,
    "horizon_temperature_s": 60
  },
  "model": {
    "charge": false,
    "version": 3,
    "mode": "collecte",
    "detail": "aucun modele entraine (mode collecte)"
  },
  "updated_at": "13:20:55"
}
```

Who consumes `ai`:

- **Publisher:** reads `activity` and `anomaly`; sets `ai_activity`/`ai_anomaly` in
  telemetry and raises/clears `ai_anomaly` alert (`source: "ai"`). It ignores
  prediction/recommendations but receives the full payload (4096-byte buffer).
- **Flask server:** merges all fields into `/api/etat` → dashboard AI panel.
- **ThingsBoard forwarder:** maps prediction, motion, recommendations and counts to
  ThingsBoard keys.
- The dashboard can also publish a small simulated message on `ai` through
  `POST /api/ai`; the server merges it without erasing detailed fields.

---

## Configuration (environment variables)

| Variable | Default | Meaning |
| --- | --- | --- |
| `SMARTSENSE_AI_DATA_DIR` | `AI/` | Directory for CSVs, model and report (tests/alternate data dir) |
| `MQTT_HOST` / `MQTT_PORT` | `127.0.0.1` / `1883` | Local broker |
| `DEVICE_ID` | `device01` | MQTT device segment |
| `AI_HORIZON_TEMPERATURE_S` | `60` | Prediction horizon |
| `AI_MOTION_BURST_WINDOW_S` | `60` | Burst detection window |
| `AI_MOTION_ANOMALY_HOLD_S` | `15` | How long a motion anomaly stays active |
| `AI_RECOMMANDATIONS_PERIODE_S` | `5` | Recommendation recompute period |
| `AI_PUBLISH_PERIODE_S` | `5` | Periodic publish period when complete payload changes |

Other constants in `config.py`: `FENETRE_MEMOIRE = 1200`, `FENETRE_FEATURES = 15`,
`MIN_LIGNES_TEMPERATURE = 120`, `MIN_EVENEMENTS_MOUVEMENT = 20`, `AI_VERSION = 3`.

`train.py` arguments:

```bash
python AI\train.py
python AI\train.py --historique mon.csv --mouvement mes_evenements.csv --activite donnees_capteurs.csv --modele mon_modele.joblib --rapport mon_rapport.txt --horizon 60 --seed 42
```

---

## Training output example

`python AI\train.py` prints and writes `rapport_entrainement.txt` with:

- collected history count and motion events count;
- temperature section: source, horizon, training rows (real/synthetic), accuracy,
  precision, recall, F1, classification report, confusion matrix;
- motion section: source, events used/real, burst limit/window, learned active
  hours, hours with zero events in history;
- recommendations note (computed live, no heavy model);
- legacy activity section: row count, accuracy, classification report, confusion
  matrix;
- combined metrics JSON.

If the report says `synthetique (amorcage)`, real data was insufficient — collect
more before interpreting metrics as real-world performance.

---

## Useful commands

```bash
# Start AI service (collect + predictions)
python AI\service.py

# Train models on collected history
python AI\train.py

# Watch live AI messages
tools\mosquitto\mosquitto_sub.exe -h localhost -t smartsense/device01/ai -v

# Check service/training syntax
python -m py_compile AI\config.py AI\features.py AI\recommandations.py AI\train.py AI\service.py

# Simulate AI anomaly from MQTT
tools\mosquitto\mosquitto_pub.exe -h localhost -t smartsense/device01/ai -m "{\"activity\":\"likely_occupied\",\"anomaly\":true}"
```

---

## AI troubleshooting

| Symptom | Cause / fix |
| --- | --- |
| AI panel stuck on `En attente du service IA…` | Start `python AI\service.py`; check Mosquitto; watch `smartsense/device01/ai` with `mosquitto_sub`; ensure server is connected to broker. |
| Service prints `mode collecte actif` | No v3 model yet. Normal before first training; data accumulates in CSV. Run `python AI\train.py` later. |
| Service prints `modele incompatible (version 3 requise)` | Old v1/v2 model placed at `AI/modele_ia.joblib`; retrain with `python AI\train.py` (old v1 archived under `AI/archive/`). |
| Model never loads after training | Check `AI/modele_ia.joblib` exists and training returned success; wait a few seconds and send telemetry; loading can take several seconds; check service log for `[IA] modele charge` or load error. If error mentions file permission, stop service, retrain, restart. |
| Report says `synthetique (amorcage)` | Real data insufficient (<120 usable temp rows or <5 positive/negative, or <20 PIR events). Collect more, including threshold crossings and varied hours, then retrain. |
| `Not enough data` / training exits | Training needs at least 20 temperature examples; synthetic warm-up normally covers this, so check `numpy`/`scikit-learn` install and stderr. |
| Motion anomaly always normal/always abnormal | Baseline learned from limited hours; synthetic default covers 07–22 h only. Collect across hours/days; inspect `active_hours` and burst limit in report; adjust `AI_MOTION_BURST_WINDOW_S` / `AI_MOTION_ANOMALY_HOLD_S`. |
| Recommendations stay "Collecte en cours" | Need at least 20 rows in memory; wait for telemetry. |
| CSV files not created | Check write permissions in `AI/`; if `SMARTSENSE_AI_DATA_DIR` is set, files go there; check service MQTT connection log. |
| Service error handling | Telemetry processing errors are caught and printed with traceback; the service keeps running. Invalid JSON on MQTT is ignored. |
| Extreme predicted temperature in fallback mode | Linear trend × horizon can extrapolate fast test data; real telemetry every 2 s behaves normally; train model for better prediction. |
| Large model / slow load | Bundle includes 3 ML models (~14 MB) and loading can take a few seconds; it happens only when a new model version is detected. |
| Permission error when training while service runs (Windows) | Stop AI service, run training, restart service (it reloads model on start). |
