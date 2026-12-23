# ESP32 Smart Hidden Camera Detector

A PlatformIO / Arduino-ESP32 prototype that gathers **evidence for manual
hidden-camera inspection** from three independent sources:

* **IR**: short peaks seen by bare IR receiver LEDs during a close sweep;
* **Thermal**: localized heating measured with an MLX90614ESF;
* **Wi-Fi**: passive 802.11 header metadata showing devices with sustained,
  video-like upload patterns.

Results appear on a 128×64 OLED and on the serial console, and are synced to
Firebase Realtime Database for a mobile app. Every score is an **engineering
heuristic**, not a probability. The strongest possible wireless result reads
*"Sustained wireless activity — source unverified"*.

> Status: compiles, and 43/43 host unit tests pass. **Not yet flashed or
> validated on hardware** (no board was attached). See `docs/validation.md`.

## What it can and cannot do

| Can | Cannot |
|---|---|
| Flag short, repeatable IR peaks at close range with bare receiver LEDs | Find lenses across a room with a TCRT5000/FC-51 (see `docs/hardware.md` §3.1) |
| Reject mirrors and glossy panels (long plateaus) and saturated readings | Use a PIR or a 38 kHz IR receiver to find lenses |
| Detect warm objects that fill the MLX90614's field of view (≤ 2 cm for 90° parts) | Tell camera electronics from any other warm object |
| Rank 2.4 GHz transmitters by sustained, continuous, upstream, periodic traffic | See 5 GHz, Ethernet, SD-card-only or idle cameras; read encrypted payloads |
| Use camera-vendor OUIs and camera-like SSIDs as *supporting* hints | Identify a camera from its MAC address |
| Queue events offline and upload them securely, without duplicates | Monitor all channels and stay online at the same time (single radio) |

## Quick start

```bash
# 1. host unit tests (no hardware)
pio test -e native

# 2. bring-up, one sensor at a time (docs/hardware.md §4)
pio run -e hwtest_i2c -t upload && pio device monitor
pio run -e hwtest_oled -t upload && pio device monitor
pio run -e hwtest_mlx -t upload && pio device monitor
pio run -e hwtest_ir -t upload && pio device monitor
pio run -e hwtest_wifi -t upload && pio device monitor

# 3. main firmware (runs offline until include/secrets.h exists)
pio run -t upload && pio device monitor
```

Cloud: copy `include/secrets.example.h` to `include/secrets.h`, then follow
`docs/firebase-schema.md` §3 (Auth user, registry entry, rules, function).

Hardware options are build flags, e.g. in `platformio.ini`:
`-DIR_SENSOR_MODE=IR_MODE_ACTIVE_MODULATED`, `-DIR_HAS_ANALOG=0`,
`-DOLED_CONTROLLER_SH1106=1`, `-DMLX_SHARE_OLED_BUS=1`, `-DPIN_BUZZER=25`.

## Wiring (ESP32 DevKit V1)

| Signal | GPIO | | Signal | GPIO |
|---|---|---|---|---|
| OLED SDA / SCL | 21 / 22 (I2C0, 400 kHz) | | IR receivers 1–4 | 34 / 35 / 32 / 33 |
| MLX90614 SDA / SCL | 18 / 19 (I2C1, 100 kHz) | | IR emitter switch (Mode B) | 27 |
| Button (BOOT) | 0 | | Status LED / buzzer | 2 / 25 (optional) |

All parts are powered from **3V3**. Each IR receiver LED needs a 100 kΩ pull-up. Full table, pull-ups and power budget:
`docs/hardware.md`.

## Architecture

```text
            core 1                              core 0
 ┌──────────────────────────┐        ┌──────────────────────────────┐
 │ sensors task (prio 3)    │        │ Wi-Fi driver task            │
 │  IRDetector  50 Hz       │        │  promiscuous cb: parse 24 B  │
 │  ThermalDetector 4 Hz    │        │  header -> FreeRTOS queue    │
 └───────────┬──────────────┘        └──────────────┬───────────────┘
             │ snapshots (mutex)                    │ FrameMeta (256 deep)
 ┌───────────▼──────────────┐        ┌──────────────▼───────────────┐
 │ loop task (control)      │◄───────┤ wifi task (prio 2)           │
 │  state machine           │summary │  TrafficAnalyzer, 1 s bins   │
 │  DetectionEngine         │        │  survey -> focus channel plan│
 │  FirebaseManager (TLS)   │        └──────────────────────────────┘
 │  serial console          │        ┌──────────────────────────────┐
 └───────────┬──────────────┘        │ ui task (prio 1)             │
             └──────────────────────►│  OLED, button, LED, buzzer   │
                                     └──────────────────────────────┘
```

State machine (single radio):

```text
INITIALIZE ──► SENSOR_SCAN ──► WIFI_OBSERVATION ──► LOCAL_ANALYSIS ──► CONNECT_CLOUD
 (calibrate)   15 s, passive    survey 1..11 ×2,     summary, events     Wi-Fi + NTP
               AP scan          then 2-3 channels                         │   (skipped when
     ▲                          × 20 s focus                              │    offline/backoff)
     └───────────────── RESUME_SCAN ◄──── UPLOAD_RESULTS ◄────────────────┘
                         disconnect        status, readings, ≤8 events, settings
```

IR and thermal sampling never stop. A task watchdog (30 s, panic → reboot)
watches all four tasks.

### Algorithms (platform independent, unit tested)

* `IrAnalyzer`: median(5) → baseline/noise from calibration → z-score →
  adaptive threshold (4 σ / sensitivity) → peaks need 3 samples (60 ms) and must
  end within 1.5 s → score from the number of peaks repeated within 15 s.
  Score bands: 0 peaks ≤ 24, 1 peak 25–49, ≥ 2 peaks 50–100.
  Broad reflections cap the score at 49, saturation at 24.
* `ThermalAnalyzer`: range + PEC validation, spike rejection, median filter,
  reference delta, hot spot = +1.5 °C for 3 samples, repeat counting,
  ambient-drift quality check.
* `TrafficAnalyzer`: per-transmitter table (48 devices, 32 × 1 s bins),
  excluding retries and null frames. Features: bytes/s, continuity, bin CoV,
  upstream ratio, frame-size stats, burst periodicity, RSSI, retry fraction.
  Weighted score (volume 0.30, continuity 0.25, direction 0.20, size 0.10,
  periodicity 0.10, stability 0.05), gated by a minimum video bitrate,
  penalised above bulk-transfer rates. Capped at 24 for < 8 s observation, at
  49 if not continuous or a router without a camera-like SSID, and at 74 until
  seen in ≥ 2 sessions.
* `DetectionEngine`: physical = noisy-OR(0.85·IR, 0.60·thermal), so heat alone
  can never reach "strong". Wireless is kept separate unless an association is
  confirmed. Events use threshold 50, hysteresis 10, a 2 min cooldown, and
  always report escalations.

Bands (UI only, not validated): 0–24 low · 25–49 weak · 50–74 suspicious ·
75–100 strong anomaly — verify manually.

## Repository layout

```text
platformio.ini               pinned toolchain, main + hwtest_* + native envs
include/AppConfig.h          every pin and threshold, with rationale
include/secrets.example.h    template for include/secrets.h (git-ignored)
include/OuiTable.h           generated from the IEEE registry (tools/build_oui_table.py)
include/RootCA.h             GTS Root R1 + R4 for Firebase TLS verification
src/                         IR/Thermal/WiFi detectors, analyzers, engine, OLED, Firebase, SystemManager
src/hwtest/                  five stand-alone bring-up programs
test/                        Unity tests: test_ir, test_thermal, test_wifi_statistics, test_detection_engine
firebase/                    database.rules.json, notification Cloud Function
mobile/                      Flutter and Android listener examples
tools/                       OUI table generator, feature-log evaluator
docs/                        hardware, calibration, firebase-schema, validation, troubleshooting
```

## Build results (2026-10-22, real builds)

| Target | Result |
|---|---|
| `esp32dev` | success, 0 warnings in project code; RAM 80,796 B (24.7 %); flash 1,057,805 B (53.8 % of the 1.9 MB app partition) |
| `hwtest_i2c`, `hwtest_oled`, `hwtest_mlx`, `hwtest_ir`, `hwtest_wifi` | success |
| IR modulated / digital-only / passive + SH1106 + shared-bus variants | success |
| `pio test -e native` | 43 / 43 passed |

Upload (`pio run -t upload`) and the serial monitor (`pio device monitor`,
115200 baud, exception decoder) are configured but **untested**: no board was
connected. Runtime heap, stack margins, packet throughput, upload latency and
reconnection behaviour are printed every 10 s (`[diag]` lines) and must be
measured on hardware.

## Known limitations

* The stock IR module only works at a few centimetres, and the 90° MLX90614
  only at about 2 cm. Both need close, manual sweeps.
* 2.4 GHz only; one channel at a time; ~60 s observation per 2-minute cycle;
  frames can be missed under load (reported as `frames_dropped`).
* Phones on video calls, laptops, smart TVs and IoT hubs can look camera-like.
  Persistence, the bitrate band and the direction checks reduce but do not
  remove this.
* Event timestamps from a boot that never reached NTP stay `null`.
* Thresholds are initial values that have not been calibrated on real devices.
* The physical/wireless association must be confirmed by a user test.

## Recommendations for better accuracy

1. Use a narrow-FOV MLX90614 (ESF-BCC 35° or ESF-DCI 5°) so heat is
   detectable at working distance.
2. Build the coaxial, modulated IR front-end in `docs/hardware.md` §3.1, or
   pair the device with a red-LED lens finder or a phone camera.
3. Add a second radio (second ESP32 as a dedicated sniffer, or Ethernet for
   the cloud) for continuous all-channel monitoring.
4. Collect labelled captures (`docs/validation.md` §3) and tune thresholds on
   a tuning set, then report precision, recall and FPR on a separate set.
5. Add statistical anomaly scoring relative to the room's own device
   population, then consider a small supervised model once labelled data from
   several camera models exists.
6. Use router-assisted telemetry where you administer the network: per-client
   upload counters from the router's API, compared over time with the
   suspect's device tag. Keep this outside the standalone firmware.

## Privacy and legality

Passive reception only: no deauthentication, injection, jamming or
connection attempts, no payload storage, no decryption. Only header metadata
is kept, in RAM, for the current observation window. Uploaded events carry a
salted pseudonymous device tag instead of a MAC address. Use the device only
where you are entitled to inspect the premises and in line with local radio
and privacy laws.
