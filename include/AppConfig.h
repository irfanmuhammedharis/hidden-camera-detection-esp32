// Central configuration for the hidden camera detector.
//
// Every numeric threshold used by the detection algorithms lives here (or in
// the per-analyzer config structs whose defaults are set here) together with
// the reason it was chosen. They are INITIAL ENGINEERING VALUES, not
// calibrated constants: tune them with docs/calibration.md and record the
// measurements in docs/validation.md.
//
// Hardware options can be overridden from platformio.ini build_flags, e.g.
//   -DPIN_IR_ANALOG=32 -DOLED_CONTROLLER_SH1106=1
#pragma once

#include <cstdint>

// ---------------------------------------------------------------------------
// IR sensing modes (select with -DIR_SENSOR_MODE=...)
// ---------------------------------------------------------------------------
#define IR_MODE_PASSIVE 0          // receiver / photodiode only, no emitter
#define IR_MODE_ACTIVE_CONSTANT 1  // reflective module, emitter always on (FC-51, TCRT5000)
#define IR_MODE_ACTIVE_MODULATED 2 // emitter switched by PIN_IR_EMITTER (on/off subtraction)

#ifndef IR_SENSOR_MODE
#define IR_SENSOR_MODE IR_MODE_ACTIVE_CONSTANT
#endif

// 1 = module exposes an analog output (AO). 0 = digital comparator output only.
#ifndef IR_HAS_ANALOG
#define IR_HAS_ANALOG 1
#endif

// TCRT5000/FC-51 modules pull AO DOWN as reflected light increases.
#ifndef IR_ANALOG_INVERTED
#define IR_ANALOG_INVERTED 1
#endif

// LM393 comparator output on these modules is LOW when an object is detected.
#ifndef IR_DIGITAL_ACTIVE_LOW
#define IR_DIGITAL_ACTIVE_LOW 1
#endif

// Number of IR modules in the sensor head (1-4). Each is analysed on its own;
// the strongest one drives the IR score. More than one needs analog modules.
#ifndef IR_SENSOR_COUNT
#define IR_SENSOR_COUNT 1
#endif
#if IR_SENSOR_COUNT < 1 || IR_SENSOR_COUNT > 4
#error "IR_SENSOR_COUNT must be 1-4"
#endif
#if IR_SENSOR_COUNT > 1 && !IR_HAS_ANALOG
#error "IR_SENSOR_COUNT > 1 requires analog (AO) modules"
#endif

// 0 = MLX90614 not fitted or paused: thermal reports not_installed, no I2C traffic.
#ifndef MLX_ENABLED
#define MLX_ENABLED 1
#endif

// ---------------------------------------------------------------------------
// GPIO map for ESP32-WROOM-32 DevKit (esp32dev). See docs/hardware.md.
// ---------------------------------------------------------------------------
#ifndef PIN_I2C_OLED_SDA
#define PIN_I2C_OLED_SDA 21
#endif
#ifndef PIN_I2C_OLED_SCL
#define PIN_I2C_OLED_SCL 22
#endif
// MLX90614 is an SMBus device limited to 100 kHz, so it gets its own bus
// (I2C1) and the OLED can run at 400 kHz on I2C0. Set MLX_SHARE_OLED_BUS=1
// to wire both on GPIO21/22 instead (bus then runs at 100 kHz).
#ifndef MLX_SHARE_OLED_BUS
#define MLX_SHARE_OLED_BUS 0
#endif
#ifndef PIN_I2C_MLX_SDA
#define PIN_I2C_MLX_SDA 18
#endif
#ifndef PIN_I2C_MLX_SCL
#define PIN_I2C_MLX_SCL 19
#endif
// ADC1 only: ADC2 cannot be read while Wi-Fi is active.
#ifndef PIN_IR_ANALOG
#define PIN_IR_ANALOG 34
#endif
#ifndef PIN_IR_DIGITAL
#define PIN_IR_DIGITAL 35
#endif
// Drives an NPN/N-MOSFET low-side switch on the IR LED. -1 = not fitted.
#ifndef PIN_IR_EMITTER
#if IR_SENSOR_MODE == IR_MODE_ACTIVE_MODULATED
#define PIN_IR_EMITTER 27
#else
#define PIN_IR_EMITTER -1
#endif
#endif
// AO of IR modules 2-4 (module 1 is PIN_IR_ANALOG). ADC1 only; GPIO36/39 are
// avoided because of ESP32 errata 3.11. With several modules DO is not read,
// so GPIO35 is reused as an analog input.
#ifndef PIN_IR_ANALOG_2
#define PIN_IR_ANALOG_2 35
#endif
#ifndef PIN_IR_ANALOG_3
#define PIN_IR_ANALOG_3 32
#endif
#ifndef PIN_IR_ANALOG_4
#define PIN_IR_ANALOG_4 33
#endif
// Emitter switches of IR modules 2-4 (IR_MODE_ACTIVE_MODULATED only). Modules
// are sampled one after another, so each emitter is on only during its own
// module's reading and neighbouring modules cannot see it.
#if IR_SENSOR_MODE == IR_MODE_ACTIVE_MODULATED
#ifndef PIN_IR_EMITTER_2
#define PIN_IR_EMITTER_2 26
#endif
#ifndef PIN_IR_EMITTER_3
#define PIN_IR_EMITTER_3 25
#endif
#ifndef PIN_IR_EMITTER_4
#define PIN_IR_EMITTER_4 13
#endif
#else
#define PIN_IR_EMITTER_2 -1
#define PIN_IR_EMITTER_3 -1
#define PIN_IR_EMITTER_4 -1
#endif
// DevKit BOOT button (active low, external pull-up on the board).
#ifndef PIN_BUTTON
#define PIN_BUTTON 0
#endif
// Optional active buzzer via transistor. -1 = not fitted.
#ifndef PIN_BUZZER
#define PIN_BUZZER -1
#endif
// DevKit V1 on-board blue LED.
#ifndef PIN_STATUS_LED
#define PIN_STATUS_LED 2
#endif

// ---------------------------------------------------------------------------
// OLED
// ---------------------------------------------------------------------------
#if !defined(OLED_CONTROLLER_SSD1306) && !defined(OLED_CONTROLLER_SH1106)
#define OLED_CONTROLLER_SSD1306 1
#endif
#ifndef OLED_I2C_ADDRESS
#define OLED_I2C_ADDRESS 0x3C
#endif

namespace cfg {

// ---- I2C -------------------------------------------------------------------
constexpr uint32_t kOledI2cHz = 400000;
constexpr uint32_t kMlxI2cHz = 100000;   // MLX90614 datasheet SMBus maximum
constexpr uint16_t kI2cTimeoutMs = 20;   // bounded wait; a stuck bus must not stall tasks
constexpr uint8_t kMlxI2cAddress = 0x5A; // factory default

// ---- Task timing -------------------------------------------------------------
constexpr uint32_t kIrSampleIntervalMs = 20;       // 50 Hz: resolves a hand sweep of ~10 cm/s
constexpr uint32_t kThermalSampleIntervalMs = 250; // MLX90614 refreshes its RAM roughly every 100-150 ms
constexpr uint32_t kUiRefreshMinMs = 200;          // max 5 redraws/s, only when content changes
constexpr uint32_t kEngineEvalIntervalMs = 250;
constexpr uint32_t kDiagnosticsIntervalMs = 10000;
constexpr uint32_t kTaskWatchdogSec = 30;          // TLS handshakes can block ~10 s
constexpr uint32_t kButtonLongPressMs = 1500;
constexpr uint32_t kAlertScreenHoldMs = 8000;

// ---- IR analyzer -------------------------------------------------------------
constexpr float kAdcMaxCounts = 4095.0f;
constexpr float kIrSaturationMarginCounts = 40.0f; // within 1% of either rail = clipped
constexpr uint16_t kIrCalibrationSamples = 100;    // 2 s at 50 Hz
constexpr float kIrMinNoiseCounts = 6.0f;          // ESP32 ADC noise floor is ~5-10 counts
constexpr float kIrThresholdSigma = 4.0f;          // 4 sigma: ~1 false sample in 15k for Gaussian noise
constexpr float kIrFullScaleSigma = 20.0f;         // deviation treated as "maximal" reflection
constexpr uint8_t kIrConfirmSamples = 3;           // 60 ms above threshold before a peak counts
constexpr uint32_t kIrMaxPeakMs = 1500;            // longer plateaus = flat glossy surface, not a lens glint
constexpr uint32_t kIrRepeatWindowMs = 15000;      // peaks must repeat inside one manual sweep session
constexpr float kIrBaselineAlpha = 0.002f;         // ~10 s time constant at 50 Hz, drift tracking only
constexpr uint8_t kIrModulatedPairs = 4;           // on/off pairs averaged per sample
constexpr uint32_t kIrEmitterSettleUs = 300;       // phototransistor rise time (TCRT5000 ~15 us) + margin

// ---- Thermal analyzer --------------------------------------------------------
constexpr float kMlxAmbientMinC = -40.0f; // MLX90614 Ta operating range
constexpr float kMlxAmbientMaxC = 125.0f;
constexpr float kMlxObjectMinC = -70.0f;  // MLX90614 To measurement range
constexpr float kMlxObjectMaxC = 380.0f;
constexpr float kThermalSpikeC = 8.0f;     // jump vs. median of recent samples = glitch
constexpr uint16_t kThermalCalibrationSamples = 20; // 5 s at 4 Hz
constexpr float kThermalAnomalyC = 1.5f;   // above calibrated delta; ~3x the MLX90614 0.5 C accuracy band
constexpr float kThermalFullScaleC = 8.0f; // small electronics rarely exceed ambient +8 C at FOV-averaged scale
constexpr uint8_t kThermalConfirmSamples = 3;   // 750 ms persistent
constexpr uint32_t kThermalRepeatWindowMs = 30000;
constexpr float kThermalAmbientDriftCPerMin = 1.0f; // faster = sensor body is being heated (hand)

// ---- Wi-Fi observation -------------------------------------------------------
constexpr uint8_t kWifiFirstChannel = 1;
// Cameras can sit on channels 12-13 (EU, India, most of Asia), so listen there
// too. Passive sniffing does not transmit.
constexpr uint8_t kWifiLastChannel = 13;
constexpr char kWifiCountryCode[] = "01";       // "01" = world-safe; AP country IE is honoured
constexpr uint32_t kWifiSurveyDwellMs = 300;    // ~3 beacon intervals per channel
constexpr uint8_t kWifiSurveyRounds = 2;
constexpr uint8_t kWifiFocusChannels = 2;       // busiest channels get a long dwell
constexpr uint32_t kWifiFocusDwellMs = 20000;   // >= 20 one-second bins for continuity statistics
constexpr uint16_t kWifiFrameQueueDepth = 256;  // ~7 KB; callback drops (and counts) beyond this
constexpr uint32_t kApScanMsPerChannel = 150;   // passive scan, beacons every ~102 ms

// ---- Wi-Fi traffic classifier -------------------------------------------------
// Bitrates are OBSERVED over-the-air bytes (802.11 frame length incl. headers
// and encryption overhead), not application throughput.
constexpr float kVideoMinBytesPerSec = 15000.0f;    // ~120 kbit/s: lowest-bitrate sub-streams
constexpr float kVideoStrongBytesPerSec = 120000.0f; // ~1 Mbit/s: typical 720p/1080p H.264 camera
constexpr float kVideoMaxPlausibleBytesPerSec = 1500000.0f; // above ~12 Mbit/s sustained = bulk transfer
constexpr float kActiveBinMinBytes = 2000.0f;       // a 1 s bin counts as "active" above this
constexpr float kLargeFrameBytes = 1000.0f;         // near-MTU frames carry media payloads
constexpr uint32_t kBurstGapMs = 15;                // gap that separates transmission bursts
constexpr float kMinObservationSec = 8.0f;          // shorter = insufficient evidence
constexpr int8_t kWeakRssiDbm = -85;                // below this many frames are missed
constexpr uint8_t kPersistenceSessionsForStrong = 2; // "strong" needs repeated sessions
// A camera maker's address or a camera hotspot name raises a warning on its own,
// but only this close: weaker signals are usually a neighbour's device.
constexpr int8_t kCameraNearbyRssiDbm = -70;
// The limit applies to the average of several readings. A device already being
// reported is kept until it falls to this, so the warning does not flicker.
constexpr int8_t kCameraKeepRssiDbm = -75;
constexpr uint8_t kCameraMinReadings = 2;
// A camera mostly uploads. A station receiving more than this share back is
// more likely a call or a browser, so traffic alone does not raise a warning.
constexpr float kCameraMinUpstreamRatio = 0.75f;

// ---- Signal finder (walking towards one transmitter) --------------------------
constexpr int8_t kFinderFloorDbm = -90;       // shown as an empty bar
constexpr int8_t kFinderCeilingDbm = -30;     // shown as a full bar
// Warmer/colder compares a quick average with a slow one. Chosen with a walking
// simulation; adjust after trials on real hardware.
constexpr float kFinderFastSec = 1.0f;
constexpr float kFinderSlowSec = 4.0f;
constexpr float kFinderMaxWeight = 0.5f;      // one sparse reading never replaces the average
constexpr float kFinderTrendOnDb = 1.5f;      // difference that starts warmer/colder
constexpr float kFinderTrendOffDb = 0.7f;     // and the one that ends it
constexpr uint8_t kFinderMinReadings = 4;
constexpr uint32_t kFinderLostMs = 6000;      // nothing heard for this long
constexpr uint8_t kFinderCloseLevel = 85;     // about -39 dBm: within reach
constexpr uint32_t kFindTimeoutMs = 120000;   // then resume normal scanning
constexpr uint32_t kSuspectMemoryMs = 15UL * 60UL * 1000UL;

// ---- Detection engine ----------------------------------------------------------
constexpr uint8_t kBandWeak = 25;       // UI bands from the specification; not probabilities
constexpr uint8_t kBandSuspicious = 50;
constexpr uint8_t kBandStrong = 75;
constexpr float kFusionIrWeight = 0.85f;      // IR alone can reach "strong" only with repeated peaks
constexpr float kFusionThermalWeight = 0.60f; // heat alone is capped below "strong"
constexpr uint8_t kEventThreshold = kBandSuspicious;
constexpr uint32_t kEventCooldownMs = 120000; // same event type is not re-raised for 2 min
constexpr uint8_t kEventHysteresis = 10;      // score must fall this far below threshold to re-arm

// ---- Cloud -------------------------------------------------------------------
constexpr uint32_t kSensorScanPhaseMs = 15000;
constexpr uint32_t kWifiConnectTimeoutMs = 15000;
constexpr uint32_t kNtpTimeoutMs = 10000;
constexpr uint32_t kUploadPhaseMaxMs = 25000;
constexpr uint32_t kUploadMinIntervalMs = 500;   // rate limit between requests
constexpr uint32_t kRetryBaseMs = 5000;
constexpr uint32_t kRetryMaxMs = 10UL * 60UL * 1000UL;
constexpr uint8_t kMaxEventsPerCycle = 8;
constexpr uint8_t kEventQueueCapacity = 24;      // persisted in NVS across reboots
constexpr uint32_t kFirebaseTokenTtlSec = 3000;  // ID tokens last 3600 s; refresh early
constexpr char kNtpServer1[] = "pool.ntp.org";
constexpr char kNtpServer2[] = "time.google.com";

// ---- Privacy -----------------------------------------------------------------
// 0: serial feature logs show a salted hash + OUI. 1: full MAC (use only while
// collecting a labelled dataset from your own devices).
constexpr bool kFeatureLogFullMac = false;

}  // namespace cfg
