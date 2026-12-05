# Troubleshooting

| Symptom | Likely cause | Fix |
|---|---|---|
| `OLED absent` at boot | Wrong address, SDA/SCL swapped, no power | `hwtest_i2c`; try `-DOLED_CONTROLLER_SH1106=1` or `-DOLED_I2C_ADDRESS=0x3D` |
| Picture shifted 2 px / garbage at right edge | Panel is SH1106 | build with `-DOLED_CONTROLLER_SH1106=1` |
| `MLX90614 FAIL` | Wrong bus pins, missing pull-ups, 5 V-only "A" grade part without regulator | `hwtest_i2c` (idle levels), `hwtest_mlx`; check the module marking |
| Frequent `pec_mismatch` | Bus too fast or too long, noise | keep MLX on its own 100 kHz bus, shorten wires (< 20 cm), add 4.7 kΩ pull-ups |
| Thermal quality `poor` | Module warming (hand, near regulator) | mount the GY-906 away from the ESP32 regulator; don't hold it |
| IR stuck at 0 or 4095, health `degraded` | Saturated (too close, sunlight) or AO unconnected | increase distance, shade the sensor, check AO wiring |
| IR never peaks | Wrong polarity, threshold too high | check direction with `hwtest_ir`, set `IR_ANALOG_INVERTED`, raise `irSensitivity` |
| IR peaks everywhere | Noise floor too low, vibration | recalibrate while still; lower `irSensitivity` |
| `promiscuous enable failed` | Station connected or driver error | firmware disconnects before observing; after 3 failures it re-initialises Wi-Fi |
| `set channel N failed` | Channel outside country range or STA busy | keep `kWifiLastChannel` within your region; check that no scan is running |
| Many `frames dropped` | Busy channel, analysis task starved | normal on very busy channels (flagged as uncertainty); raise `kWifiFrameQueueDepth` if RAM allows |
| No devices seen | Quiet air, 5 GHz-only network, wrong channel range | run `hwtest_wifi`; remember 5 GHz is invisible |
| `wifi connect timeout` | Wrong SSID/password, 5 GHz-only SSID | ESP32 needs a 2.4 GHz SSID |
| `ntp timeout` | No internet / NTP blocked | TLS needs a valid clock; allow UDP 123 or fix DNS |
| `auth timeout`, auth errors | Wrong API key / email / password, Email/Password sign-in disabled | check `secrets.h` and the Firebase console |
| HTTP 401/403 on writes | Missing `/deviceRegistry/{deviceUid}` entry, owner/deviceId mismatch | see `docs/firebase-schema.md` step 4 |
| TLS handshake errors | Clock wrong, Google root rotated | check NTP; add the new root to `include/RootCA.h` (never `setInsecure()`) |
| Resets with reason `task watchdog` | A task blocked > 30 s | check `[diag]` stack values and the last log line before reset |
| Resets with reason `brownout` | Weak USB supply during Wi-Fi bursts | better cable / supply, 470 µF across 3V3 |
| Build cannot find `secrets.h` | — | not needed: the template is used and the cloud is disabled |

Serial console commands: `c` calibrate, `n` next screen, `s` detection report,
`w` start Wi-Fi observation now, `a` toggle confirmed association, `h` help.
