# Calibration procedure

All thresholds in `include/AppConfig.h` are initial engineering values. Calibrate
on your own hardware and record the results in `docs/validation.md`.

## 1. Boot / reference calibration (every power-up)

At boot both sensors calibrate automatically (IR 2 s, thermal 5 s). The OLED
shows *Calibrate: hold 1-2cm over plain surface*. The baseline must be the
reflection of a surface at sweep distance: calibrated in open air, every
nearby surface looks like a large peak and peaks stop meaning anything.

1. Hold the sensor head 1–2 cm from a **matte, room-temperature** surface
   (painted wall, cardboard) with no suspect objects.
2. Keep it still until the dashboard appears.
3. Recalibrate any time by **long-pressing BOOT (1.5 s)** or sending `c` on the
   serial console, e.g. when moving to a different room or surface.

What is stored: IR baseline (mean) and noise (std-dev, floor 6 counts);
thermal reference delta (object − ambient on the reference surface).

## 2. IR sensor

1. Run `hwtest_ir`. Record with nothing in front: AO mean (baseline) and
   std-dev (noise). A std-dev above ~100 counts usually means AO is unconnected.
2. Confirm polarity: white paper at 1 cm must move the mean clearly. Falling
   mean → `IR_ANALOG_INVERTED=1` (default for TCRT5000/FC-51).
3. DO-only modules: turn the potentiometer until DO switches with the paper
   at the distance you will scan at, and build with `-DIR_HAS_ANALOG=0`.
4. Saturation: if AO sits within 40 counts of 0 or 4095 at your scan distance,
   increase the distance; saturated samples are ignored by design.
5. Sensitivity: the threshold is `kIrThresholdSigma / sensitivity` (default
   4 σ). Set `irSensitivity` (0.25–4) in the app settings or Firebase console.
   Raise it if real reflections from your test lens give only one peak; lower
   it if a matte surface produces peaks.
6. Sweep test: pass slowly (≈5–10 cm/s) over a known lens at 1–3 cm, three
   times. Expect `peaks 3` and a score ≥ 50 in the serial report (`s`). Repeat
   over a mirror: expect `ir_broad_reflection` and a score capped at 49 when the
   reflection lasts longer than `kIrMaxPeakMs` (1.5 s).

## 3. Thermal sensor

1. Run `hwtest_mlx`. Check ambient against a room thermometer (±0.5 °C typical).
2. Check the field of view from the marking on the sensor can (see
   `docs/hardware.md`). For 90° parts scan at ≤ 2 cm; for 5° parts 10–30 cm works.
3. Hot-spot threshold: `thermalAnomalyC` (default 1.5 °C above the reference).
   Measure your reference surface's `variationC` over a sweep (serial `s`); the
   threshold should be at least 3× that value.
4. Avoid touching the GY-906: a warming module raises ambient faster than
   1 °C/min, which sets quality to *poor* and caps the score.

## 4. Wi-Fi traffic baseline

1. Put your own phones, laptops and TVs in `SECRET_KNOWN_DEVICE_MACS` and any
   camera you own for testing in `SECRET_KNOWN_CAMERA_MACS` (`include/secrets.h`).
2. Run the firmware for at least 5 observation cycles (~8 min) with the test
   camera **off**. Capture the serial log:
   `pio device monitor | tee baseline.log`.
3. Turn the camera on, streaming to its app, and capture another 5 cycles.
4. Run `python3 tools/evaluate_features.py camera_on.log` and compare the
   per-device scores and the FEAT feature columns (bytes/s, continuity,
   up_ratio, periodicity) between the two logs.
5. Adjust `kVideoMinBytesPerSec`, `kVideoStrongBytesPerSec` and
   `kActiveBinMinBytes` so that the camera clears the "suspicious" band in
   most sessions while your known devices stay below it. Validate on a
   **different** capture before relying on the new values.

## 5. Association test (optional)

The physical (IR/thermal) and wireless results are reported separately because
a warm object and a nearby transmitter are not automatically the same device.
To associate them:

1. With the sensor head on the warm/reflective object, note the suspect's
   device tag in the serial report.
2. Unplug or cover the object, wait for one observation cycle, then restore it.
3. If the suspect's traffic disappears and returns in step, set
   `associationConfirmed: true` in the device settings (or press `a` on the
   serial console). Combined events are then raised. Clear it afterwards.
