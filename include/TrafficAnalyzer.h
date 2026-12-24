// Platform-independent 802.11 frame-metadata analysis.
//
// Works ONLY on header metadata (addresses, type/subtype, length, RSSI,
// timing). Payloads are never stored or inspected; WPA2/WPA3 payloads are
// encrypted anyway. Observed byte rates are over-the-air frame lengths and
// are not application-layer throughput.
//
// The classifier looks for devices that, during a finite observation window
// on one channel, transmit data frames that are
//   (1) sustained above a minimum video-like bitrate,
//   (2) continuous (most 1 s bins active),
//   (3) upstream dominant (station -> AP),
//   (4) made of large frames,
//   (5) in regular bursts,
//   (6) at a stable rate below bulk-transfer levels,
// and that repeat this behaviour across observation sessions. A high score
// means "sustained wireless activity - source unverified", never "camera".
#pragma once

#include <cstddef>
#include <cstdint>

#include "AppConfig.h"
#include "OuiTable.h"
#include "SensorTypes.h"
#include "SignalFilters.h"

namespace wifi {

// ---- Frame metadata ----------------------------------------------------------
constexpr uint8_t kTypeMgmt = 0;
constexpr uint8_t kTypeCtrl = 1;
constexpr uint8_t kTypeData = 2;

constexpr uint8_t kFlagToDs = 1u << 0;
constexpr uint8_t kFlagFromDs = 1u << 1;
constexpr uint8_t kFlagRetry = 1u << 2;
constexpr uint8_t kFlagProtected = 1u << 3;

struct FrameMeta {
  uint32_t tMs;
  uint16_t len;  // captured frame length on air (bytes)
  int8_t rssi;
  uint8_t channel;
  uint8_t type;
  uint8_t subtype;
  uint8_t flags;
  uint8_t addr1[6];  // receiver
  uint8_t addr2[6];  // transmitter
  uint8_t addr3[6];  // BSSID / SA / DA depending on DS bits
};

// Parses the fixed 24-byte MAC header of management and data frames.
// Returns false for control frames, truncated buffers or invalid versions.
bool parseFrame(const uint8_t *buf, size_t bufLen, uint16_t frameLen, int8_t rssi, uint8_t channel, uint32_t tMs,
                FrameMeta &out);

inline bool isGroupAddress(const uint8_t *m) { return (m[0] & 0x01) != 0; }
inline bool isLocallyAdministered(const uint8_t *m) { return (m[0] & 0x02) != 0; }
bool macEqual(const uint8_t *a, const uint8_t *b);
bool parseMac(const char *text, uint8_t out[6]);  // "AA:BB:CC:DD:EE:FF"
void formatMac(const uint8_t *mac, char *out, size_t outLen);
uint32_t ouiOf(const uint8_t *mac);
const oui::VendorInfo *lookupVendor(const uint8_t *mac);  // nullptr if randomized / unknown
bool ssidNamesCamera(const char *ssid);      // brand or camera-only name: enough to warn on its own
bool ssidLooksLikeCamera(const char *ssid);  // the above, or a generic hint such as "cam"
// Adds s to a list kept sorted by score. A device already listed is merged, not repeated.
void upsertSuspect(WifiSuspect *list, size_t &count, size_t maxCount, const WifiSuspect &s);

// ---- Signal finder ----------------------------------------------------------------
// Warmer/colder guidance from the signal strength of one transmitter. Idea
// adapted from github.com/NifftySwiggle/ESP32-RF-Sweeper-Camera-Detector.
enum class Trend : uint8_t { Same = 0, Warmer, Colder };

struct FinderReading {
  bool heard = false;  // false: nothing received recently, the rest is meaningless
  uint8_t level = 0;   // 0-100
  uint8_t peak = 0;    // highest level since the search started
  Trend trend = Trend::Same;
};

class SignalFinder {
 public:
  void reset() { *this = SignalFinder(); }
  void add(int8_t rssi, uint32_t tMs);
  FinderReading read(uint32_t nowMs) const;

 private:
  bool started_ = false;
  float fast_ = 0;
  float slow_ = 0;
  uint8_t readings_ = 0;
  uint32_t lastMs_ = 0;
  uint8_t peak_ = 0;
  Trend trend_ = Trend::Same;
};

// ---- What the screen says about a suspect ------------------------------------------
// The device gave itself away by name or maker, not only by how much it sends.
inline bool namesCamera(uint32_t ev) { return ev & (evidence::kWifiCameraVendorOui | evidence::kWifiCameraLikeSsid); }
// The suspect to show and search for: a named camera before a merely busy device.
const WifiSuspect *featuredSuspect(const WifiSummary &w);  // nullptr if there is none
const char *brandName(const char *vendor);                 // short camera brand, or nullptr
// Network name, else "<Brand> camera", else an empty string.
void deviceLabel(const WifiSuspect &s, char *out, size_t outLen);

// ---- Cameras that identify themselves ----------------------------------------------
// Collects the readings of one scan cycle and reports the devices that are close
// on average, so that a single strong packet from next door is not enough.
constexpr size_t kMaxCameraWatch = 12;
class CameraWatch {
 public:
  void beginCycle();  // drops the readings, remembers who was reported
  bool knows(const uint8_t mac[6]) const;
  // advertised: channel comes from the access-point scan and is authoritative.
  void add(const uint8_t mac[6], uint32_t ev, const char *name, uint8_t channel, int8_t rssi, bool advertised);
  void finish(WifiSuspect *list, size_t &count, size_t maxCount);

 private:
  struct Entry {
    bool used;
    uint8_t mac[6];
    uint32_t evidence;
    char name[sizeof(WifiSuspect::name)];
    uint8_t fixedChannel;  // 0 = not known from a scan
    int8_t peak;
    int32_t sum[15];
    uint8_t readings[15];
  };
  Entry *find(const uint8_t mac[6]);
  bool wasReported(const uint8_t mac[6]) const;

  Entry entries_[kMaxCameraWatch] = {};
  uint8_t reported_[kMaxCameraWatch][6] = {};
  size_t reportedCount_ = 0;
};

// ---- Classifier ------------------------------------------------------------------
struct ClassifierConfig {
  float minVideoBps = cfg::kVideoMinBytesPerSec;
  float strongVideoBps = cfg::kVideoStrongBytesPerSec;
  float maxPlausibleBps = cfg::kVideoMaxPlausibleBytesPerSec;
  float activeBinMinBytes = cfg::kActiveBinMinBytes;
  float largeFrameBytes = cfg::kLargeFrameBytes;
  uint32_t burstGapMs = cfg::kBurstGapMs;
  float minObservationSec = cfg::kMinObservationSec;
  int8_t weakRssiDbm = cfg::kWeakRssiDbm;
  uint8_t persistenceSessionsForStrong = cfg::kPersistenceSessionsForStrong;
  uint32_t suspectMemoryMs = cfg::kSuspectMemoryMs;
  // Feature weights (sum to 1). Volume and continuity dominate because they
  // are the most robust observations under partial frame capture.
  float wVolume = 0.30f;
  float wContinuity = 0.25f;
  float wDirection = 0.20f;
  float wFrameSize = 0.10f;
  float wPeriodicity = 0.10f;
  float wStability = 0.05f;
  float randomizedMacFactor = 0.85f;  // phones/laptops randomize; most cameras do not
  uint8_t vendorBonus = 8;            // supporting evidence only, applied when score >= weak band
  uint8_t iotModuleBonus = 4;
  uint8_t ssidBonus = 8;
};

struct DeviceFeatures {
  float observedSec = 0;
  float txBytesPerSec = 0;   // non-retry data bytes transmitted, per completed second
  float peakBinBytes = 0;
  float continuity = 0;      // fraction of completed bins >= activeBinMinBytes
  float binCov = 0;          // coefficient of variation of active-bin bytes
  float upstreamRatio = 0;   // up / (up + down) for stations
  float meanFrameLen = 0;
  float stdFrameLen = 0;
  float largeFrac = 0;
  float burstsPerSec = 0;
  float burstPeriodicity = 0;  // 1 - CoV of burst intervals, 0 if too few bursts
  float rssiMean = 0;
  float rssiStd = 0;
  float retryFrac = 0;
  uint32_t dataFrames = 0;
  uint16_t completedBins = 0;
  bool isAp = false;
  bool cameraSsid = false;  // network hint (scan), not a traffic observation
};

struct Classification {
  uint8_t score = 0;
  uint32_t evidence = 0;
  uint32_t uncertainty = 0;
};

// Pure function of the features: no persistence, no vendor hints.
Classification classifyFeatures(const DeviceFeatures &f, const ClassifierConfig &c);

// ---- Device table -----------------------------------------------------------------
constexpr size_t kMaxDevices = 48;
constexpr size_t kBins = 32;  // 1 s bins; covers the focus dwell
constexpr size_t kMaxSuspectMemory = 16;
constexpr size_t kMaxListEntries = 16;

struct DeviceStats {
  bool used = false;
  bool isAp = false;
  bool cameraSsid = false;  // device is, or is associated with, a camera-like SSID
  uint8_t mac[6] = {0};
  uint8_t bssid[6] = {0};
  uint32_t firstSeenMs = 0;
  uint32_t lastSeenMs = 0;
  uint32_t firstBin = 0;
  uint32_t frames = 0;
  uint32_t dataFrames = 0;
  uint32_t mgmtFrames = 0;
  uint32_t retryFrames = 0;
  uint32_t txDataBytes = 0;
  uint32_t upBytes = 0;    // ToDS data transmitted by this station
  uint32_t downBytes = 0;  // FromDS data addressed to this station
  uint32_t largeFrames = 0;
  sig::RunningStats frameLen;
  sig::RunningStats rssi;
  uint32_t binBytes[kBins] = {0};
  uint32_t lastDataMs = 0;
  uint32_t lastBurstStartMs = 0;
  uint32_t bursts = 0;
  sig::RunningStats burstInterval;
};

struct DeviceReport {
  const DeviceStats *dev;
  DeviceFeatures features;
  Classification cls;
  uint8_t sessions;          // persistence count including this session
  const oui::VendorInfo *vendor;
  bool known;
  bool knownCamera;          // ground-truth label for dataset collection
};

class TrafficAnalyzer {
 public:
  explicit TrafficAnalyzer(const ClassifierConfig &config = ClassifierConfig());

  const ClassifierConfig &config() const { return cfg_; }
  void setConfig(const ClassifierConfig &c) { cfg_ = c; }

  void setOwnMac(const uint8_t mac[6]);
  bool addKnownDevice(const uint8_t mac[6]);   // excluded from suspicion
  bool addKnownCamera(const uint8_t mac[6]);   // labelled in feature logs
  void clearCameraBssids();
  bool addCameraBssid(const uint8_t bssid[6]); // from AP scan SSID hints

  // Starts a new observation session on one channel; clears the device table.
  void beginSession(uint8_t channel, uint32_t nowMs);
  // Who the device says it is, independent of how much it sends. Returns the
  // matching evidence bits, or 0 if it is not a camera or is a known device.
  // ssid is the network name for an access point, otherwise nullptr.
  uint32_t cameraIdentity(const uint8_t mac[6], const char *ssid) const;
  void onFrame(const FrameMeta &m);
  void tick(uint32_t nowMs);  // advances 1 s bins

  // Computes features + scores for every device, updates persistence memory
  // (call once at the end of a session) and returns the number of reports.
  size_t finishSession(uint32_t nowMs, DeviceReport *out, size_t maxOut);
  // Same as finishSession but read-only (live view, no persistence update).
  size_t evaluate(uint32_t nowMs, DeviceReport *out, size_t maxOut) const;

  DeviceFeatures computeFeatures(const DeviceStats &d, uint32_t nowMs) const;

  uint8_t channel() const { return channel_; }
  uint32_t sessionId() const { return sessionId_; }
  float observedSec(uint32_t nowMs) const;
  uint16_t deviceCount() const;
  uint32_t framesProcessed() const { return framesProcessed_; }
  uint32_t tableFullDrops() const { return tableFullDrops_; }
  float totalBytesPerSec(uint32_t nowMs) const;

 private:
  struct SuspectMemory {
    bool used;
    uint8_t mac[6];
    uint8_t sessions;
    uint32_t lastSessionId;
    uint32_t lastMs;
  };

  DeviceStats *findOrCreate(const uint8_t mac[6], uint32_t nowMs);
  bool inList(const uint8_t (*list)[6], size_t n, const uint8_t *mac) const;
  DeviceReport makeReport(const DeviceStats &d, uint32_t nowMs, uint8_t priorSessions) const;
  uint8_t priorSessions(const uint8_t *mac, uint32_t nowMs) const;
  void rememberSuspect(const uint8_t *mac, uint32_t nowMs);

  ClassifierConfig cfg_;
  DeviceStats devices_[kMaxDevices];
  SuspectMemory memory_[kMaxSuspectMemory] = {};
  uint8_t ownMac_[6] = {0};
  bool haveOwnMac_ = false;
  uint8_t known_[kMaxListEntries][6] = {};
  size_t knownCount_ = 0;
  uint8_t knownCameras_[kMaxListEntries][6] = {};
  size_t knownCameraCount_ = 0;
  uint8_t cameraBssids_[kMaxListEntries][6] = {};
  size_t cameraBssidCount_ = 0;

  uint8_t channel_ = 0;
  uint32_t sessionId_ = 0;
  uint32_t sessionStartMs_ = 0;
  uint32_t binStartMs_ = 0;
  uint32_t binIndex_ = 0;  // index of the bin currently being filled
  uint32_t framesProcessed_ = 0;
  uint32_t tableFullDrops_ = 0;
};

}  // namespace wifi
