# Validation plan and results

**Status:** the firmware has been compiled and the platform-independent
algorithms have passed host unit tests (below). **No hardware validation has
been performed yet**: the device has not been flashed, and every "Observed"
cell below is empty until you measure it. Do not quote detection accuracy
before these experiments have been run on separate tuning and validation
captures.

## 1. What has been verified

| Check | Result | How |
|---|---|---|
| Main firmware build (`esp32dev`) | pass, 0 warnings in project code | `pio run` |
| Static RAM | 80,796 B of 327,680 B (24.7 %) | build report |
| Flash | 1,057,805 B of 1,966,080 B app partition (53.8 %) | build report (`min_spiffs.csv`) |
| Variant builds: `ACTIVE_MODULATED`, `IR_HAS_ANALOG=0`, `PASSIVE + SH1106 + shared bus` | pass | `PLATFORMIO_BUILD_FLAGS=... pio run` |
| Bring-up programs `hwtest_i2c/oled/mlx/ir/wifi` | build pass | `pio run -e hwtest_*` |
| Host unit tests | 43 / 43 pass | `pio test -e native` |
| Cloud Function | loads, trigger `users/{userId}/devices/{deviceId}/detections/{eventId}` (created) | `node -e "require('./index.js')"` |
| Rules JSON | parses | `python3 -m json.tool` |
| Flash / serial monitor on a board | **not performed** | no board was attached |

The unit tests drive the algorithms with **synthetic** traffic and sensor
models (e.g. a 25 fps, ~175 kB/s upstream stream). They check the logic
(capping, persistence, rejection rules), not real-world detection quality.

## 2. Test scenarios

Run each scenario at least 5 times, on at least two different days or rooms.
Pass criteria are about *correct behaviour and honest reporting*, not about
catching every camera.

| # | Scenario | Setup / input | Expected behaviour | Pass criterion | Observed |
|---|---|---|---|---|---|
| 1 | IR-reflective camera lens | Known camera module, sweep at 1–3 cm, 3 passes | Repeatable IR peaks if the lens is detectable at that range | ≥ 2 peaks in ≥ 3 of 5 runs; otherwise document "not detectable at X cm" | |
| 2 | Mirror / shiny metal | Mirror and polished steel, same sweep | `ir_broad_reflection`, score ≤ 49 when held; record peak scores during fast sweeps | Score ≥ 50 in ≤ 1 of 5 runs; record false-positive rate | |
| 3 | Warm inactive camera | Powered camera, no network | Thermal hot spot recorded, `heat_only` uncertainty, physical score < 75 | Never "strong" from heat alone | |
| 4 | Warm router / power adapter | Router, USB charger | Same as 3: no camera claim from heat | Physical score < 75; event text says "verify" | |
| 5 | Camera streaming on 2.4 GHz | Known camera streaming to its app for 10 min | Score ≥ 50 after one cycle, ≥ 75 only after ≥ 2 sessions; text "source unverified" | Record per-session scores and FEAT features | |
| 6 | Laptop uploading a large file | Laptop uploading ≥ 1 GB over 2.4 GHz | `bulk_transfer_like` if > 1.5 MB/s; otherwise record the score | Record score; contributes to the false-positive rate | |
| 7 | Smartphone video call | 10 min call on 2.4 GHz | Bidirectional traffic, lower direction score | Record score; contributes to the false-positive rate | |
| 8 | Camera recording only to SD card | Camera with Wi-Fi off | No wireless evidence; physical evidence only | Report must not claim wireless detection | |
| 9 | Camera on 5 GHz | Camera associated to a 5 GHz SSID | Not observable; `no_5ghz_coverage` always listed | Uncertainty present in every report | |
| 10 | Camera powered off | — | Low scores, no claims | No events from the camera | |
| 11 | Firebase disconnected | Block internet at the router during 2 events | Events queued (`QUEUE: n` on OLED), retry with backoff, uploaded once after restore, no duplicates | Same event ids, each exactly once in the database | |
| 12 | OLED disconnected | Unplug OLED during operation | `[oled] display lost`, detection and cloud continue; re-plugging restores display | No reset, no task watchdog | |
| 13 | I2C sensor unavailable | Boot without GY-906; unplug during operation | `MLX90614 FAIL` / health `failed`, thermal excluded, auto-recovery when re-plugged | No crash; `thermal_unavailable` in uncertainty | |

Also record: free heap and stack high-water marks from `[diag]` lines after
1 h and 24 h, `bootId` changes (unexpected resets), frames dropped per cycle,
Firebase upload latency (`lat` in `[diag]`), and OLED draw time.

## 3. Measuring detection quality

1. Collect captures with `pio device monitor | tee capture.log`. Label devices
   via `SECRET_KNOWN_CAMERA_MACS` / `SECRET_KNOWN_DEVICE_MACS` or a labels CSV.
2. Use separate captures for tuning and validation. Include unseen devices in
   the validation set (cameras and non-cameras that were never used for tuning).
3. `python3 tools/evaluate_features.py validation.log [--labels labels.csv]`
   prints precision, recall and false-positive rate for thresholds 25/50/75
   and a per-device score table.
4. Report results per device class (camera, phone, laptop, TV, IoT idle,
   video-conferencing device, background) with the number of sessions.

## 4. Machine-learning assessment

| Approach | Status | Notes |
|---|---|---|
| Rule-based weighted heuristic | **implemented** (`classifyFeatures`) | Transparent, needs no training data, thresholds in `AppConfig.h` |
| Statistical anomaly detection | not implemented; recommended next | e.g. z-score of each device's features against all devices seen in the same room. Needs no labels, but answers "unusual here", not "camera" |
| Supervised classifier | **not implemented**, no labelled dataset exists | Logistic regression or a depth ≤ 4 decision tree on the FEAT columns would fit easily in flash. Train offline only after collecting labelled captures from several camera models and the non-camera classes above, and evaluate on held-out devices |

No ML accuracy is claimed. Encrypted video stays unreadable whatever the
classifier: any model only sees the same timing/size metadata as the rules.
