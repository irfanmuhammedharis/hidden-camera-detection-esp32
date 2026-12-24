// Plain data types shared between the sensor, analysis, UI and cloud modules.
// Platform independent: no Arduino or ESP-IDF headers.
#pragma once

#include <cstddef>
#include <cstdint>

enum class HealthStatus : uint8_t {
  Unknown = 0,
  Ok,
  Degraded,      // working but with errors / saturation / poor data
  Failed,        // not responding
  NotInstalled,  // disabled by configuration
};

enum class DataQuality : uint8_t { None = 0, Poor, Fair, Good };

enum class SuspicionBand : uint8_t { Low = 0, Weak, Suspicious, Strong };

const char *healthName(HealthStatus h);
const char *qualityName(DataQuality q);
const char *bandName(SuspicionBand b);
const char *bandSlug(SuspicionBand b);

// ---- Evidence flags (bit mask) ----------------------------------------------
namespace evidence {
constexpr uint32_t kIrPeak = 1u << 0;               // single confirmed reflection peak
constexpr uint32_t kIrRepeatedPeaks = 1u << 1;      // repeatable peaks during a sweep
constexpr uint32_t kIrBroadReflection = 1u << 2;    // plateau: mirror / glossy surface likely
constexpr uint32_t kIrSaturated = 1u << 3;
constexpr uint32_t kThermalHotSpot = 1u << 4;
constexpr uint32_t kThermalRepeated = 1u << 5;
constexpr uint32_t kWifiSustainedData = 1u << 8;    // continuous data frames
constexpr uint32_t kWifiUpstreamDominant = 1u << 9; // station -> AP heavy
constexpr uint32_t kWifiRepeatedBursts = 1u << 10;  // periodic bursts
constexpr uint32_t kWifiLargeFrames = 1u << 11;
constexpr uint32_t kWifiPersistent = 1u << 12;      // flagged in >= 2 sessions
constexpr uint32_t kWifiCameraVendorOui = 1u << 13;
constexpr uint32_t kWifiIotModuleOui = 1u << 14;
constexpr uint32_t kWifiCameraLikeSsid = 1u << 15;
constexpr uint32_t kWifiRandomizedMac = 1u << 16;   // locally administered address
constexpr uint32_t kWifiBulkTransferLike = 1u << 17;
constexpr uint32_t kWifiApSource = 1u << 18;        // transmitter is an access point
constexpr uint32_t kAssociationConfirmed = 1u << 24;

// Writes up to maxItems slug strings for the set bits; returns count.
size_t toSlugs(uint32_t mask, const char **out, size_t maxItems);
}  // namespace evidence

// ---- Uncertainty flags -----------------------------------------------------------
namespace uncertainty {
constexpr uint32_t kHeuristicOnly = 1u << 0;        // always set: no validated model
constexpr uint32_t kNo5GHzCoverage = 1u << 1;       // ESP32 is 2.4 GHz only
constexpr uint32_t kEncryptedPayload = 1u << 2;     // WPA2/3: only metadata visible
constexpr uint32_t kShortObservation = 1u << 3;
constexpr uint32_t kWeakSignal = 1u << 4;
constexpr uint32_t kFramesDropped = 1u << 5;
constexpr uint32_t kIrUnavailable = 1u << 6;
constexpr uint32_t kThermalUnavailable = 1u << 7;
constexpr uint32_t kWifiUnavailable = 1u << 8;
constexpr uint32_t kHeatOnly = 1u << 9;
constexpr uint32_t kSensorUncalibrated = 1u << 10;
constexpr uint32_t kNotAssociated = 1u << 11;       // physical vs wireless kept separate

size_t toSlugs(uint32_t mask, const char **out, size_t maxItems);
}  // namespace uncertainty

enum class Recommendation : uint8_t {
  None = 0,
  Calibrate,
  CheckSensors,
  InspectReflectionPoint,  // examine the aimed spot with a flashlight / phone camera
  InspectWarmObject,
  IdentifyWirelessDevice,  // router client list, power-cycle test
  RepeatObservation,
};
const char *recommendationText(Recommendation r);
const char *recommendationSlug(Recommendation r);

// ---- Sensor snapshots -------------------------------------------------------------
struct IrStatus {
  uint32_t tMs = 0;
  HealthStatus health = HealthStatus::Unknown;
  bool calibrated = false;
  bool calibrating = false;
  int16_t raw = 0;          // last ADC counts (or 0/1 in digital mode)
  float signal = 0;         // reflection-oriented signal (higher = more IR)
  float baseline = 0;
  float noise = 0;
  float z = 0;              // deviation in noise units
  uint8_t peaksInWindow = 0;
  uint8_t score = 0;        // 0-100 engineering heuristic
  uint32_t evidence = 0;
  DataQuality quality = DataQuality::None;
  uint8_t channel = 0;      // 0-based IR module this status comes from (strongest one when combined)
  uint8_t channelCount = 1;
};

struct ThermalStatus {
  uint32_t tMs = 0;
  HealthStatus health = HealthStatus::Unknown;
  bool calibrated = false;
  bool calibrating = false;
  float ambientC = 0;
  float objectC = 0;
  float deltaC = 0;         // object - ambient
  float relDeltaC = 0;      // delta minus calibrated reference delta
  float variationC = 0;     // std-dev of recent object temperatures
  uint8_t anomaliesInWindow = 0;
  uint8_t score = 0;
  uint32_t evidence = 0;
  uint32_t readErrors = 0;
  uint32_t rejectedSamples = 0;
  DataQuality quality = DataQuality::None;
};

struct WifiSuspect {
  uint8_t mac[6] = {0};
  uint8_t channel = 0;
  int8_t rssi = 0;
  uint8_t score = 0;
  uint8_t sessions = 0;           // observation sessions in which it was flagged
  uint32_t evidence = 0;
  float bytesPerSec = 0;          // observed over-the-air
  float continuity = 0;           // 0..1
  float upstreamRatio = 0;        // 0..1
  const char *vendor = nullptr;   // OUI hint (static string) or nullptr
  char name[22] = {0};            // network name, for the screen only (never uploaded)
};

constexpr size_t kMaxReportedSuspects = 4;

struct WifiSummary {
  uint32_t tMs = 0;
  HealthStatus health = HealthStatus::Unknown;
  bool monitoring = false;
  uint8_t channel = 0;            // current / last focus channel
  uint16_t apCount = 0;
  uint16_t devicesSeen = 0;
  uint16_t suspectCount = 0;      // devices with score >= suspicious band
  uint32_t framesCaptured = 0;
  uint32_t framesDropped = 0;     // queue overflow in callback
  float totalBytesPerSec = 0;
  float observedSec = 0;
  uint8_t topScore = 0;
  uint32_t uncertainty = 0;
  size_t reportedSuspects = 0;
  WifiSuspect suspects[kMaxReportedSuspects];
};

struct DetectionResult {
  uint32_t tMs = 0;
  uint8_t physicalScore = 0;   // IR + thermal
  uint8_t wirelessScore = 0;   // Wi-Fi activity
  uint8_t combinedScore = 0;   // only when association is confirmed, else max of the two
  SuspicionBand physicalBand = SuspicionBand::Low;
  SuspicionBand wirelessBand = SuspicionBand::Low;
  uint32_t evidence = 0;
  uint32_t uncertainty = 0;
  uint8_t sensorsMask = 0;     // bit0 IR, bit1 thermal, bit2 Wi-Fi
  DataQuality quality = DataQuality::None;
  Recommendation recommendation = Recommendation::None;
  bool associationConfirmed = false;
};

namespace sensors {
constexpr uint8_t kIr = 1u << 0;
constexpr uint8_t kThermal = 1u << 1;
constexpr uint8_t kWifi = 1u << 2;
}  // namespace sensors

enum class EventType : uint8_t {
  PhysicalAnomaly = 1,   // IR / thermal
  WifiActivityAnomaly = 2,
  CombinedAnomaly = 3,   // only with confirmed association
};
const char *eventTypeSlug(EventType t);

// Fixed-size, POD so it can be persisted as a blob in NVS.
struct DetectionEvent {
  uint32_t seq = 0;          // monotonically increasing, persisted -> unique event id
  uint32_t epoch = 0;        // UNIX seconds, 0 if time not yet synchronised
  uint32_t uptimeMs = 0;
  uint32_t bootId = 0;       // persisted boot counter, used to back-date offline events
  uint8_t timeSource = 0;    // 0 unknown, 1 NTP at detection, 2 estimated from uptime
  EventType type = EventType::PhysicalAnomaly;
  SuspicionBand band = SuspicionBand::Low;
  uint8_t irScore = 0;
  uint8_t thermalScore = 0;
  uint8_t wifiScore = 0;
  uint8_t channel = 0;
  int8_t rssi = 0;
  uint8_t recommendation = 0;
  float thermalDeltaC = 0;
  float bytesPerSec = 0;
  uint32_t evidence = 0;
  uint32_t uncertainty = 0;
  char deviceTag[9] = {0};   // salted hash of the suspect MAC (pseudonymous, not the MAC)
  char ouiVendor[21] = {0};
};

// 32-bit FNV-1a, used to derive pseudonymous device tags. Not cryptographic:
// with the salt known, a 24-bit NIC suffix can be brute-forced, so the salt
// is kept in secrets.h and the tag is only a privacy-reducing measure.
uint32_t fnv1a32(const uint8_t *data, size_t len, uint32_t seed = 2166136261u);
