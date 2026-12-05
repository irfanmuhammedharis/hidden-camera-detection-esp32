# Hardware feasibility report and wiring

The exact part numbers of the supplied modules were not given. This document
states the **assumed** parts, what each one can and cannot do, and the
configuration switch that changes the assumption. Confirm every assumption
with the bring-up programs (`hwtest_*`) before using the main firmware.

## 1. Compatibility matrix

| Component | Assumed part | Interface | Supply / logic | Confirm with | Config switch |
|---|---|---|---|---|---|
| MCU | ESP32-WROOM-32 DevKit V1 (`esp32dev`), dual-core 240 MHz, 520 KB SRAM, 4 MB flash, 2.4 GHz 802.11 b/g/n only | — | 3.3 V logic, **not 5 V tolerant** | boot log | `board =` in `platformio.ini` |
| IR module | Reflective IR module: TCRT5000 board (AO + DO) or FC-51 (DO only). IR LED + phototransistor/photodiode + LM393 comparator; emitter permanently on | ADC (AO), GPIO (DO) | Power from **3.3 V** so DO stays 3.3 V | `hwtest_ir` | `IR_SENSOR_MODE`, `IR_HAS_ANALOG`, `IR_ANALOG_INVERTED`, `IR_DIGITAL_ACTIVE_LOW` |
| Thermometer | MLX90614ESF on a GY-906 board (3 V "B" grade, or 5 V "A" grade with on-board regulator). Field of view set by suffix: -BAA/-AAA 90°, -BCC 35°, -BCF 10°, -DCI 5° | SMBus/I2C, addr 0x5A, **max 100 kHz** | 3.3 V; board has ~10 kΩ pull-ups | `hwtest_i2c`, `hwtest_mlx` | `MLX_SHARE_OLED_BUS`, `PIN_I2C_MLX_*` |
| Display | "0.9 inch" = 0.96" 128×64 monochrome OLED, SSD1306 controller (1.3" boards are usually SH1106) | I2C, addr 0x3C (some 0x3D) | 3.3 V; board has 4.7–10 kΩ pull-ups | `hwtest_i2c`, `hwtest_oled` | `OLED_CONTROLLER_SH1106`, `OLED_I2C_ADDRESS` |
| Button | DevKit BOOT button (GPIO0) | GPIO | active low | serial `[sys]` messages | `PIN_BUTTON` |
| Status LED | DevKit blue LED (GPIO2) | GPIO | — | blinks at boot | `PIN_STATUS_LED` |
| Buzzer (optional) | 3.3 V active buzzer via NPN | GPIO | — | — | `PIN_BUZZER` (default -1) |

### Software stack (pinned and built in this repository)

| Item | Version | Notes |
|---|---|---|
| PlatformIO platform | `platformio/espressif32@7.0.0` | official platform; 8.0.0 (Arduino 3.x) is 3 days old at time of writing and not adopted |
| Arduino core | framework-arduinoespressif32 3.20017 = Arduino-ESP32 **2.0.17** on ESP-IDF 4.4 | stable promiscuous-mode API (`wifi_promiscuous_pkt_t`) |
| Compiler | xtensa-esp32-elf-gcc 8.4.0 (2021r2-patch5) | builds with `-std=gnu++17` |
| Firebase | mobizt/FirebaseClient 2.2.13 + ESP_SSLClient 3.1.3 | maintained successor of the deprecated Firebase-ESP-Client |
| OLED | olikraus/U8g2 2.36.18 | supports SSD1306 and SH1106 with one switch |
| JSON | bblanchon/ArduinoJson 7.4.3 | |
| MLX90614 | own driver (`src/Mlx90614.cpp`) | verifies the SMBus PEC byte on every read |

## 2. GPIO and wiring table

| Module pin | ESP32 pin | Notes |
|---|---|---|
| OLED VCC | 3V3 | |
| OLED GND | GND | |
| OLED SDA | **GPIO21** | I2C0, 400 kHz |
| OLED SCL | **GPIO22** | |
| GY-906 VIN | 3V3 | |
| GY-906 GND | GND | |
| GY-906 SDA | **GPIO18** | I2C1, 100 kHz (SMBus limit) |
| GY-906 SCL | **GPIO19** | |
| IR module VCC | 3V3 | **not 5 V** — DO would then swing to 5 V |
| IR module GND | GND | |
| IR module AO | **GPIO34** | ADC1_CH6, input-only. ADC2 pins cannot be read while Wi-Fi is on |
| IR module DO | **GPIO35** | input-only; the module drives it with its own pull-up |
| IR emitter switch (Mode B only) | **GPIO27** | 1 kΩ to an NPN base (2N2222/BC547) or 100 Ω to a logic-level N-MOSFET gate (AO3400) with 100 kΩ gate pull-down; transistor switches the IR LED cathode |
| Button | GPIO0 | on-board BOOT button; do not hold during reset |
| Status LED | GPIO2 | on-board LED |
| Buzzer (optional) | GPIO25 | `-DPIN_BUZZER=25`, via NPN |

Pins deliberately avoided: GPIO6–11 (SPI flash), GPIO12 (flash-voltage strap),
GPIO15/5 (boot straps), ADC2 pins for analog input (unusable with Wi-Fi).

**Several IR modules (`-DIR_SENSOR_COUNT=2..4`).** Every module needs an AO
pin; DO is not used, so GPIO35 becomes module 2's analog input. All modules
share 3V3 and GND.

| Module | AO | Emitter switch (Mode B only) |
|---|---|---|
| 1 | GPIO34 | GPIO27 |
| 2 | GPIO35 | GPIO26 |
| 3 | GPIO32 | GPIO25 (move the buzzer elsewhere) |
| 4 | GPIO33 | GPIO13 |

Override with `PIN_IR_ANALOG_2..4` / `PIN_IR_EMITTER_2..4`. Each module keeps
its own baseline and peak history; the module with the strongest evidence sets
the IR score and is reported as `module N`. Mount them side by side, facing
the same way, about 1–2 cm apart, so one sweep covers a strip 4× wider. With
emitters permanently on (Mode A) a module also sees its neighbours' IR; the
constant part is absorbed by calibration, but a black divider between modules
reduces it. In Mode B modules are sampled one at a time, so they do not
interfere. Four modules take ~11 ms per sample in Mode B, within the 20 ms
sample period.

**Single-bus alternative.** Many builds wire the OLED and the GY-906 to the same
two pins. Build with `-DMLX_SHARE_OLED_BUS=1`; both then share GPIO21/22 at
100 kHz, a full OLED frame takes ~4× longer, and a failing device can stall
the other one's transfers. Two buses is the default for that reason.

**Pull-ups.** Both breakout boards normally carry pull-ups; the ESP32 internal
~45 kΩ pull-ups are too weak for 400 kHz. `hwtest_i2c` checks that both lines
idle HIGH. If a bare sensor without pull-ups is used, add 4.7 kΩ from SDA and
SCL to 3V3.

**Power budget.** ESP32 Wi-Fi bursts up to ~240 mA, OLED ~20 mA, IR module
~20 mA, MLX90614 ~2 mA. The DevKit's 3.3 V regulator handles this from USB.
Brown-out resets during Wi-Fi bursts point to a poor USB cable or supply.

## 3. Subsystem feasibility

### 3.1 Infrared

* **A PIR sensor cannot detect camera lenses.** PIR elements respond only to
  *changes* in far-infrared (body heat) radiation and are not used here.
* **Stock reflective modules (Mode `ACTIVE_CONSTANT`).** TCRT5000 is specified
  for 0.2–15 mm (peak ~2.5 mm); FC-51 is sold as a 2–30 cm *obstacle*
  detector. The emitter and detector sit side by side with wide beams, so they
  measure diffuse reflectance at very short range. They **cannot** find a lens
  across a room. What they can do: during a close sweep (1–3 cm) over a
  suspect spot (a hole in a smoke detector, charger or clock face) they show
  reflectance changes. The firmware counts short, repeatable peaks and rejects
  long plateaus (mirrors, glossy panels) and saturated readings. Ambient IR
  (sunlight, incandescent lamps) cannot be separated from reflection in this
  mode.
* **Modulated (Mode B, `ACTIVE_MODULATED`).** Supported in firmware: the
  emitter is switched by GPIO27 and each sample averages 4 (on − off) pairs,
  which cancels ambient IR. It needs the module's IR LED to be switchable: cut
  the LED's ground trace and route it through the transistor in the table
  above, or use a bare TCRT5000 with its own ~100 Ω LED resistor. Range is
  still limited by the optics.
* **Passive (Mode A, `PASSIVE`).** With the emitter off, the photodetector
  sees incoming IR, e.g. a camera's 850 nm night-vision LEDs when they are on.
  Many cameras have no IR illuminator, or have it off in daylight.
  **A 38 kHz remote-control receiver (VS1838B and similar) is unsuitable**: it
  only reports modulated bursts and ignores steady illuminators.
* **Minimum extra hardware for useful lens retro-reflection** (not validated,
  not built here): a narrow-beam 850 nm LED (e.g. a ±3° part) pulsed at
  ~100 mA through a MOSFET on GPIO27; a photodiode with daylight filter
  (e.g. BPW34 / SFH 213 FA) and a transimpedance amplifier (e.g. MCP6001 with
  a ~1 MΩ feedback resistor) into GPIO34; LED and detector coaxial behind one
  aperture tube so the detector sees the "cat's-eye" return from a lens. The
  existing `ACTIVE_MODULATED` firmware path works with this front-end.
  The cheapest proven complement remains a ring of red LEDs viewed through a
  small aperture by a human, which commercial lens finders use.

### 3.2 MLX90614ESF

* Ta range −40…125 °C, To range −70…380 °C, typical accuracy ±0.5 °C near room
  temperature. Readings outside these ranges, failed PEC checks and the error
  flag are rejected.
* **The reading is averaged over the field of view.** Geometric estimate (not a
  measurement) for a 2 cm × 2 cm camera face 5 °C warmer than its
  surroundings, at 30 cm:

  | Variant | FOV | Spot diameter at 30 cm | Spot area | Expected rise |
  |---|---|---|---|---|
  | ESF-BAA/AAA | 90° | 60 cm | ~2830 cm² | ~0.01 °C (undetectable) |
  | ESF-BCC | 35° | 19 cm | ~280 cm² | ~0.07 °C (undetectable) |
  | ESF-DCI | 5° | 2.6 cm | ~5.4 cm² | ~3.7 °C (detectable) |

  With the common 90° part the object must fill roughly a third of the view to
  pass the 1.5 °C threshold, i.e. the sensor must be within **~2 cm** of the
  object. The calibration procedure therefore uses a close sweep.
* Camera electronics have no unique temperature signature: routers, chargers,
  LED drivers and sun-warmed surfaces look the same. The engine caps
  heat-only results below "strong" (`kFusionThermalWeight = 0.6`).

### 3.3 Wi-Fi (2.4 GHz, passive)

Feasible: AP discovery from beacons (passive scan), and header-only metadata
of management and data frames on one channel at a time (addresses, type,
DS direction bits, length, RSSI, timing). This gives per-transmitter rate,
continuity, direction, frame size and burst periodicity.

Not feasible / not attempted:

* payload content (WPA2/WPA3 encrypted), video recovery or decryption;
* 5 GHz and 6 GHz traffic (radio is 2.4 GHz only);
* cameras on Ethernet, recording to SD card only, or motion-triggered and idle
  during the observation window;
* frames on other channels while the radio dwells elsewhere, and weak frames
  missed below ~−85 dBm (both handled as "unobserved", not "absent");
* reliable attribution: MAC addresses can be randomized or spoofed, and
  smartphones, laptops and smart TVs can stream too. The strongest wireless
  output is *"Sustained wireless activity — source unverified"*.

No deauthentication, injection, jamming or connection attempts exist in the
code. The AP scan is passive (listen only).

### 3.4 Single radio: monitoring vs. cloud

The ESP32 has one radio. While associated to an AP it can only sniff the AP's
channel, and its own TLS traffic shares the air. The firmware therefore runs
finite observation windows with the station disconnected, then reconnects for
a short upload window (state machine in `README.md`). Same-channel monitoring
while connected was evaluated and not used: it covers one channel only and
mixes the detector's own uploads into the statistics.

If continuous all-channel monitoring **and** real-time cloud access are
required, use two radios: a second ESP32 as a dedicated sniffer that sends
summaries over UART, or move cloud traffic to Ethernet (e.g. a W5500 module)
so the Wi-Fi radio never leaves monitoring.

## 4. Bring-up order

1. `pio run -e hwtest_i2c -t upload && pio device monitor`: both buses idle
   HIGH, 0x3C on I2C0, 0x5A on I2C1.
2. `hwtest_oled`: text sharp and centred. Shifted or noisy → SH1106.
3. `hwtest_mlx`: ID printed, palm reads ~30–34 °C, PEC errors stay at 0.
4. `hwtest_ir`: note baseline and noise; bring white paper to 1 cm and confirm
   the direction of change (falling = `IR_ANALOG_INVERTED=1`).
5. `hwtest_wifi`: APs listed, data frames counted on busy channels.
6. Main firmware: `pio run -t upload && pio device monitor`.
