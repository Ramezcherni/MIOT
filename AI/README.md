# SmartSense AI — Module IA (`AI/`)

This folder contains everything related to artificial intelligence. The AI is a
separate MQTT client on the local Mosquitto broker; it **never talks directly to the
ESP32 boards or the Flask server**. It reads telemetry/status from MQTT, writes its
files in `AI/`, and publishes results on `smartsense/device01/ai`.

Main capabilities:

1. **Temperature prediction** — will temperature exceed the threshold within the
   next 60 s?
2. **Temperature supervision** — trend and threshold context from collected history.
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
| `features.py` | Normalization, temperature features/label builder, fallback rules, synthetic warm-up generators, legacy synthetic activity generator |
| `recommandations.py` | Usage statistics and recommendation rules |
| `service.py` | Live MQTT service: data collection, fallback predictions, model hot-reload, publishing on `ai` |
| `train.py` | Trains model v3 from collected CSV, writes report, keeps legacy activity/env models |
| `donnees_capteurs.csv` | Existing synthetic dataset (2500 rows) for the legacy activity/environment models; **not** the live collection file |
| `donnees_historiques.csv` | Created automatically by `service.py`: real telemetry + status history |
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
2. The AI service creates `donnees_historiques.csv` if missing and appends every
   telemetry row. It publishes fallback AI results (`mode: "heuristique"`) on the
   `ai` topic so the dashboard and Publisher alerts already work.
3. Let the 5 IoT scenarios run for a while (temperature below/above threshold,
   lamp/door usage).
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
- Training uses collected temperature history. If real rows are insufficient,
  synthetic warm-up data is mixed in and the report says so.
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
   `modele_ia.joblib` and `rapport_entrainement.txt`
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
timestamp, epoch, temperature, humidity, pressure, pot,
brightness_pot, threshold, alert, hour, weekday, mode, light, brightness, servo,
door_open, buzzer
```

- `brightness_pot` = Publisher pot brightness 0–100 % from telemetry `brightness`.
- `brightness` = actual Subscriber lamp brightness from status.
- `door_open` = 1 if status `door` is OPEN or servo > 0.
- `mode` = `auto`/`manual` (from Subscriber status; may be empty before first status).
- Files are opened in append mode and flushed after each row.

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
`trend_per_min`, `mean_15`, `std_15`, `hour`, `brightness`.
The unused historical field stays at 0.

- Segments are cut when telemetry has a gap > 30 s.
- Trend per minute uses up to the last 10 rows in the current segment.
- Fallback heuristic (no model): linear projection
  `predicted = current + trend_per_min * (horizon_s / 60)` and logistic probability
  against threshold; if current temperature is already above threshold, probability
  is at least 0.95 and `exceeds_threshold = true`.
- Model prediction clamps `exceeds_threshold` to true when current temperature is
  already above threshold; otherwise uses `probability >= 0.5`.

### Legacy activity and environment models

`train.py` always retrains them from `AI/donnees_capteurs.csv` (synthetic 2500-row
dataset; regenerated if missing):

- Activity: RandomForest classifier on `temperature`, `humidity`, `pressure`,
  `hour` → labels `likely_empty`, `sleeping`,
  `likely_occupied`.
- Environment anomaly: IsolationForest on `temperature`, `humidity`, `pressure`
  trained on normal ranges (temp 16–30 °C, humidity 30–70 %, pressure 990–1030 hPa).

In `service.py`, `anomaly` (published to Publisher) is
`env_anomaly`; `activity` is the legacy class or
`inconnue` fallback when no model is loaded.

### Recommendations rules (`recommandations.py`)

Computed live every `AI_RECOMMANDATIONS_PERIODE_S` (5 s default) from the memory
window:

- < 20 rows → "Collecte en cours" info.
- Manual mode > 50 % of known mode rows → suggest mode auto.
- Average ON brightness > 78 % → suggest ~80 % of average brightness rounded to
  5 (clamped 30–80).
- Vent open ≥ 30 % of the time → check manual mode.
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
    "luminosite_moyenne": 0.0,
    "porte_ouverte_pct": 0.0,
    "temp_min": 24.5,
    "temp_moyenne": 24.5,
    "temp_max": 24.5,
    "seuil_median": 30.0,
    "depassements_pct": 0.0
  },
  "collecte": {
    "lignes": 14,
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
- **ThingsBoard forwarder:** maps prediction, recommendations and counts to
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
| `AI_RECOMMANDATIONS_PERIODE_S` | `5` | Recommendation recompute period |
| `AI_PUBLISH_PERIODE_S` | `5` | Periodic publish period when complete payload changes |

Other constants in `config.py`: `FENETRE_MEMOIRE = 1200`, `FENETRE_FEATURES = 15`,
`MIN_LIGNES_TEMPERATURE = 120`, `AI_VERSION = 3`.

`train.py` arguments:

```bash
python AI\train.py
python AI\train.py --historique mon.csv --activite donnees_capteurs.csv --modele mon_modele.joblib --rapport mon_rapport.txt --horizon 60 --seed 42
```

---

## Training output example

`python AI\train.py` prints and writes `rapport_entrainement.txt` with:

- collected history count;
- temperature section: source, horizon, training rows (real/synthetic), accuracy,
  precision, recall, F1, classification report, confusion matrix;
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
| Report says `synthetique (amorcage)` | Real data insufficient (<120 usable temp rows or <5 positive/negative). Collect more, including threshold crossings and varied hours, then retrain. |
| `Not enough data` / training exits | Training needs at least 20 temperature examples; synthetic warm-up normally covers this, so check `numpy`/`scikit-learn` install and stderr. |
| Recommendations stay "Collecte en cours" | Need at least 20 rows in memory; wait for telemetry. |
| CSV files not created | Check write permissions in `AI/`; if `SMARTSENSE_AI_DATA_DIR` is set, files go there; check service MQTT connection log. |
| Service error handling | Telemetry processing errors are caught and printed with traceback; the service keeps running. Invalid JSON on MQTT is ignored. |
| Extreme predicted temperature in fallback mode | Linear trend × horizon can extrapolate fast test data; real telemetry every 2 s behaves normally; train model for better prediction. |
| Large model / slow load | Bundle includes 3 ML models (~14 MB) and loading can take a few seconds; it happens only when a new model version is detected. |
| Permission error when training while service runs (Windows) | Stop AI service, run training, restart service (it reloads model on start). |
