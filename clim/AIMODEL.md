# AI Model — SmartSense AI

## What the model does

The server runs the AI every 10 seconds. It predicts the temperature 30 seconds ahead. It estimates the chance that the temperature will exceed the configured threshold. It flags anomalies. It then sends recommendations, for example "open the air conditioning".

## Data used

- Up to 180 recent sensor samples (about 6 minutes at 2 seconds per sample).
- Each sample holds temperature, humidity, luminosity, and threshold.
- If fewer than 5 samples exist, the AI returns a "collecting data" result and waits.

## Model

- Type: linear regression on temperature over time.
- Implementation: scikit-learn `LinearRegression` if installed. Otherwise a manual least-squares fit.
- Input: time index (0, 1, 2, ...) as X, temperature as Y.
- Output: slope and intercept.

## Prediction

- Horizon: 15 samples ahead = about 30 seconds.
- Predicted temperature = intercept + slope * (last index + 15).
- Trend per minute = slope * 30.

## Threshold probability

- Residual standard deviation of the fit (minimum 0.3).
- z = (threshold - predicted) / std.
- Probability of exceeding = 1 - normal CDF(z).
- Exceeds threshold if predicted > threshold.

## Anomaly detection

- Environment anomaly if current temperature > threshold + 1 degree, or if the last two readings differ by more than 2 degrees.
- Final anomaly = previous anomaly OR environment anomaly.

## Recommendations

- If predicted exceeds threshold: recommend opening the air conditioning (priority 1).
- If current temperature exceeds threshold: recommend opening the air conditioning (priority 2).
- If threshold is below 22 C: recommend raising it (priority 2).
- If temperature is falling and below threshold minus 0.5: recommend closing the air conditioning (priority 3).

## Output

- Published to MQTT topic `smartsense/device01/ai`.
- Sent to ThingsBoard as telemetry (kind "ai").
- Shown on the local dashboard with "Apply" buttons.