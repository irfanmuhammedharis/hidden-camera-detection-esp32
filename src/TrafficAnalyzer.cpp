#include "TrafficAnalyzer.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace wifi {

// ---- Frame parsing ------------------------------------------------------------

bool parseFrame(const uint8_t *buf, size_t bufLen, uint16_t frameLen, int8_t rssi, uint8_t channel, uint32_t tMs,
                FrameMeta &out) {
  if (buf == nullptr || bufLen < 24) return false;
  const uint8_t fc0 = buf[0];
  const uint8_t fc1 = buf[1];
  if ((fc0 & 0x03) != 0) return false;  // protocol version must be 0
  const uint8_t type = (fc0 >> 2) & 0x03;
  if (type != kTypeMgmt && type != kTypeData) return false;

  out.tMs = tMs;
  out.len = frameLen;
  out.rssi = rssi;
  out.channel = channel;
  out.type = type;
  out.subtype = (fc0 >> 4) & 0x0F;
  out.flags = 0;
  if (fc1 & 0x01) out.flags |= kFlagToDs;
  if (fc1 & 0x02) out.flags |= kFlagFromDs;
  if (fc1 & 0x08) out.flags |= kFlagRetry;
  if (fc1 & 0x40) out.flags |= kFlagProtected;
  std::memcpy(out.addr1, buf + 4, 6);
  std::memcpy(out.addr2, buf + 10, 6);
  std::memcpy(out.addr3, buf + 16, 6);
  return true;
}

bool macEqual(const uint8_t *a, const uint8_t *b) { return std::memcmp(a, b, 6) == 0; }

static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

bool parseMac(const char *text, uint8_t out[6]) {
  if (text == nullptr) return false;
  uint8_t tmp[6];
  size_t i = 0;
  for (int b = 0; b < 6; ++b) {
    const int hi = hexVal(text[i]);
    const int lo = hi < 0 ? -1 : hexVal(text[i + 1]);
    if (hi < 0 || lo < 0) return false;
    tmp[b] = static_cast<uint8_t>((hi << 4) | lo);
    i += 2;
    if (b < 5) {
      if (text[i] != ':' && text[i] != '-') return false;
      ++i;
    }
  }
  if (text[i] != '\0') return false;
  std::memcpy(out, tmp, 6);  // only written on success
  return true;
}

void formatMac(const uint8_t *mac, char *out, size_t outLen) {
  std::snprintf(out, outLen, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

uint32_t ouiOf(const uint8_t *mac) {
  return (static_cast<uint32_t>(mac[0]) << 16) | (static_cast<uint32_t>(mac[1]) << 8) | mac[2];
}

const oui::VendorInfo *lookupVendor(const uint8_t *mac) {
  if (isLocallyAdministered(mac) || isGroupAddress(mac)) return nullptr;
  const uint32_t key = ouiOf(mac);
  size_t lo = 0, hi = oui::kOuiTableSize;
  while (lo < hi) {
    const size_t mid = (lo + hi) / 2;
    if (oui::kOuiTable[mid].prefix < key)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo < oui::kOuiTableSize && oui::kOuiTable[lo].prefix == key) return &oui::kVendors[oui::kOuiTable[lo].vendor];
  return nullptr;
}

static bool lowerName(const char *ssid, char (&lower)[33]) {
  if (ssid == nullptr || ssid[0] == '\0') return false;
  size_t n = 0;
  for (; ssid[n] != '\0' && n < sizeof(lower) - 1; ++n)
    lower[n] = static_cast<char>(std::tolower(static_cast<unsigned char>(ssid[n])));
  lower[n] = '\0';
  return true;
}

static bool isLetter(char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; }

// p occurs starting a word; with wholeWord it must not run on into more letters.
static bool containsWord(const char *name, const char *p, bool wholeWord) {
  const size_t len = std::strlen(p);
  for (const char *at = std::strstr(name, p); at != nullptr; at = std::strstr(at + 1, p)) {
    if (at != name && isLetter(at[-1])) continue;
    if (wholeWord && isLetter(at[len])) continue;
    return true;
  }
  return false;
}

// prefix, an optional underscore, then six or more digits and nothing else.
static bool isSerialName(const char *name, const char *prefix) {
  const size_t len = std::strlen(prefix);
  if (std::strncmp(name, prefix, len) != 0) return false;
  const char *p = name + len;
  if (*p == '_') ++p;
  size_t digits = 0;
  for (; std::isdigit(static_cast<unsigned char>(*p)); ++p) ++digits;
  return digits >= 6 && *p == '\0';
}

bool ssidNamesCamera(const char *ssid) {
  // Set-up hotspot names of camera brands, and words used only for cameras.
  // Brands that also sell plugs or bulbs are narrowed to their camera prefix.
  static const char *const kBrands[] = {
      "ipcam",    "spycam",   "webcam",  "hdwificam", "wyze",    "ezviz",    "hikvision", "dahua",
      "reolink",  "foscam",   "amcrest", "tapo_cam",  "eufycam", "victure",  "netvue",    "wansview",
      "blurams",  "peephole", "yi home", "yi iot"};
  // Short words that also sit inside ordinary ones ("limousine", "wificampus").
  static const char *const kShort[] = {"ipc", "imou", "annke", "wificam", "lookcam"};
  char lower[33];
  if (!lowerName(ssid, lower)) return false;
  for (const char *p : kBrands)
    if (containsWord(lower, p, false)) return true;
  for (const char *p : kShort)
    if (containsWord(lower, p, true)) return true;
  return isSerialName(lower, "mv") || isSerialName(lower, "hsc");  // V380 cameras
}

bool ssidLooksLikeCamera(const char *ssid) {
  // Generic substrings are a hint only: "cam" also matches ordinary names.
  // Extend with SSIDs observed during validation.
  static const char *const kHints[] = {"cam", "ipc", "dvr", "nvr", "spy", "nanny", "covert", "onvif", "p2p_"};
  if (ssidNamesCamera(ssid)) return true;
  char lower[33];
  if (!lowerName(ssid, lower)) return false;
  for (const char *p : kHints)
    if (std::strstr(lower, p) != nullptr) return true;
  return false;
}

void upsertSuspect(WifiSuspect *list, size_t &count, size_t maxCount, const WifiSuspect &s) {
  WifiSuspect entry = s;
  for (size_t i = 0; i < count; ++i) {
    if (!macEqual(list[i].mac, s.mac)) continue;
    const WifiSuspect &old = list[i];
    if (old.bytesPerSec > s.bytesPerSec) entry = old;  // keep the one carrying traffic figures
    entry.score = std::max(old.score, s.score);
    entry.sessions = std::max(old.sessions, s.sessions);
    entry.rssi = std::max(old.rssi, s.rssi);
    entry.evidence = old.evidence | s.evidence;
    if (entry.vendor == nullptr) entry.vendor = old.vendor != nullptr ? old.vendor : s.vendor;
    if (entry.name[0] == '\0') std::memcpy(entry.name, old.name[0] != '\0' ? old.name : s.name, sizeof(entry.name));
    for (size_t k = i + 1; k < count; ++k) list[k - 1] = list[k];
    --count;
    break;
  }
  size_t pos = count;
  while (pos > 0 && list[pos - 1].score < entry.score) --pos;
  if (pos >= maxCount) return;
  for (size_t k = std::min(count, maxCount - 1); k > pos; --k) list[k] = list[k - 1];
  list[pos] = entry;
  if (count < maxCount) ++count;
}

// ---- Signal finder ------------------------------------------------------------

static uint8_t finderLevel(float dbm) {
  const float span = cfg::kFinderCeilingDbm - cfg::kFinderFloorDbm;
  return static_cast<uint8_t>(std::lround(100.0f * sig::clamp01((dbm - cfg::kFinderFloorDbm) / span)));
}

void SignalFinder::add(int8_t rssi, uint32_t tMs) {
  // After a silence the old averages say nothing about where we are now.
  if (!started_ || tMs - lastMs_ > cfg::kFinderLostMs) {
    started_ = true;
    fast_ = slow_ = rssi;
    readings_ = 1;
    trend_ = Trend::Same;
    lastMs_ = tMs;
  } else {
    // Weights follow elapsed time, so 10 beacons a second and one frame every
    // two seconds behave alike.
    const float dt = static_cast<float>(tMs - lastMs_) / 1000.0f;
    lastMs_ = tMs;
    fast_ += std::min(cfg::kFinderMaxWeight, 1.0f - std::exp(-dt / cfg::kFinderFastSec)) * (rssi - fast_);
    slow_ += std::min(cfg::kFinderMaxWeight, 1.0f - std::exp(-dt / cfg::kFinderSlowSec)) * (rssi - slow_);
    if (readings_ < 0xFF) ++readings_;
    const float change = fast_ - slow_;
    if (readings_ >= cfg::kFinderMinReadings) {
      if (change > cfg::kFinderTrendOnDb)
        trend_ = Trend::Warmer;
      else if (change < -cfg::kFinderTrendOnDb)
        trend_ = Trend::Colder;
      else if (std::fabs(change) < cfg::kFinderTrendOffDb)
        trend_ = Trend::Same;
    }
  }
  peak_ = std::max(peak_, finderLevel(fast_));
}

FinderReading SignalFinder::read(uint32_t nowMs) const {
  FinderReading r;
  r.peak = peak_;
  // Signed: a frame stamped by the Wi-Fi task can be newer than nowMs.
  if (!started_ || static_cast<int32_t>(nowMs - lastMs_) > static_cast<int32_t>(cfg::kFinderLostMs)) return r;
  r.heard = true;
  r.level = finderLevel(fast_);
  r.trend = trend_;
  return r;
}

// ---- What the screen says about a suspect --------------------------------------

const WifiSuspect *featuredSuspect(const WifiSummary &w) {
  for (size_t i = 0; i < w.reportedSuspects; ++i)
    if (namesCamera(w.suspects[i].evidence) && w.suspects[i].score >= cfg::kBandSuspicious) return &w.suspects[i];
  return w.reportedSuspects > 0 ? &w.suspects[0] : nullptr;
}

const char *brandName(const char *vendor) {
  static const char *const kBrands[][2] = {
      {"hikvision", "Hikvision"}, {"dahua", "Dahua"},     {"ezviz", "EZVIZ"},       {"uniview", "Uniview"},
      {"axis", "Axis"},           {"vivotek", "Vivotek"}, {"reolink", "Reolink"},   {"wyze", "Wyze"},
      {"arlo", "Arlo"},           {"amcrest", "Amcrest"}, {"hanwha", "Hanwha"},     {"immedia", "Blink"},
      {"avigilon", "Avigilon"},   {"mobotix", "Mobotix"}, {"geovision", "GeoVision"}, {"pelco", "Pelco"},
      {"march", "March"},         {"arecont", "Arecont"}, {"sunell", "Sunell"},     {"bosch", "Bosch"},
      {"flir", "FLIR"},           {"honeywell", "Honeywell"}, {"lt security", "LTS"}};
  if (vendor == nullptr) return nullptr;
  char lower[33];
  size_t n = 0;
  for (; vendor[n] != '\0' && n < sizeof(lower) - 1; ++n)
    lower[n] = static_cast<char>(std::tolower(static_cast<unsigned char>(vendor[n])));
  lower[n] = '\0';
  for (const auto &b : kBrands)
    if (std::strstr(lower, b[0]) != nullptr) return b[1];
  return nullptr;
}

void deviceLabel(const WifiSuspect &s, char *out, size_t outLen) {
  const char *brand = brandName(s.vendor);
  if (s.name[0] != '\0')
    std::snprintf(out, outLen, "%s", s.name);
  else if (brand != nullptr)
    std::snprintf(out, outLen, "%s camera", brand);
  else if (outLen > 0)
    out[0] = '\0';
}

// ---- Cameras that identify themselves ------------------------------------------

CameraWatch::Entry *CameraWatch::find(const uint8_t mac[6]) {
  for (auto &e : entries_)
    if (e.used && macEqual(e.mac, mac)) return &e;
  return nullptr;
}

bool CameraWatch::knows(const uint8_t mac[6]) const {
  for (const auto &e : entries_)
    if (e.used && macEqual(e.mac, mac)) return true;
  return false;
}

bool CameraWatch::wasReported(const uint8_t mac[6]) const {
  for (size_t i = 0; i < reportedCount_; ++i)
    if (macEqual(reported_[i], mac)) return true;
  return false;
}

void CameraWatch::beginCycle() {
  for (auto &e : entries_) e = Entry{};
}

void CameraWatch::add(const uint8_t mac[6], uint32_t ev, const char *name, uint8_t channel, int8_t rssi,
                      bool advertised) {
  if (channel >= 15) return;
  Entry *e = find(mac);
  if (e == nullptr) {
    // A free slot, else the faintest device if this one is louder.
    e = &entries_[0];
    for (auto &c : entries_) {
      if (!c.used) {
        e = &c;
        break;
      }
      if (c.peak < e->peak) e = &c;
    }
    if (e->used && e->peak >= rssi) return;
    *e = Entry{};
    e->used = true;
    std::memcpy(e->mac, mac, 6);
    e->peak = rssi;
  }
  e->evidence |= ev;
  e->peak = std::max(e->peak, rssi);
  if (advertised) e->fixedChannel = channel;
  if (name != nullptr && name[0] != '\0') {
    size_t n = 0;  // the screen font has ASCII only
    for (; name[n] != '\0' && n < sizeof(e->name) - 1; ++n)
      e->name[n] = (name[n] >= 32 && name[n] < 127) ? name[n] : '?';
    e->name[n] = '\0';
  }
  if (e->readings[channel] < 0xFF) {
    e->sum[channel] += rssi;
    ++e->readings[channel];
  }
}

void CameraWatch::finish(WifiSuspect *list, size_t &count, size_t maxCount) {
  uint8_t now[kMaxCameraWatch][6];
  size_t nowCount = 0;
  for (const auto &e : entries_) {
    if (!e.used) continue;
    // Copies leaking into neighbouring channels are fainter, so judge the device
    // on its own channel: the advertised one, else the loudest on average.
    uint8_t channel = 0;
    float mean = -128.0f;
    for (uint8_t ch = 0; ch < 15; ++ch) {
      if (e.readings[ch] < cfg::kCameraMinReadings || (e.fixedChannel != 0 && ch != e.fixedChannel)) continue;
      const float m = static_cast<float>(e.sum[ch]) / e.readings[ch];
      if (m > mean) {
        mean = m;
        channel = ch;
      }
    }
    const int8_t limit = wasReported(e.mac) ? cfg::kCameraKeepRssiDbm : cfg::kCameraNearbyRssiDbm;
    if (channel == 0 || mean < limit) continue;
    WifiSuspect s;
    std::memcpy(s.mac, e.mac, 6);
    std::memcpy(s.name, e.name, sizeof(s.name));
    s.channel = channel;
    s.rssi = static_cast<int8_t>(std::lround(mean));
    s.score = cfg::kBandSuspicious;  // worth checking; only traffic can raise it further
    s.evidence = e.evidence;
    const oui::VendorInfo *v = lookupVendor(e.mac);
    s.vendor = v != nullptr ? v->name : nullptr;
    upsertSuspect(list, count, maxCount, s);
    std::memcpy(now[nowCount++], e.mac, 6);
  }
  std::memcpy(reported_, now, sizeof(now[0]) * nowCount);
  reportedCount_ = nowCount;
}

// ---- Classifier ---------------------------------------------------------------------

Classification classifyFeatures(const DeviceFeatures &f, const ClassifierConfig &c) {
  Classification r;
  if (f.completedBins == 0 || f.dataFrames == 0) {
    if (f.observedSec < c.minObservationSec) r.uncertainty |= uncertainty::kShortObservation;
    return r;
  }

  const float bps = f.txBytesPerSec;
  const float gate = sig::clamp01(bps / c.minVideoBps);
  const float sVol = sig::clamp01((bps - c.minVideoBps) / std::max(c.strongVideoBps - c.minVideoBps, 1.0f));
  const float sCont = sig::clamp01((f.continuity - 0.5f) / 0.4f);
  const float sDir = f.isAp ? 0.5f : sig::clamp01((f.upstreamRatio - 0.5f) / 0.4f);
  const float sSize = sig::clamp01((f.largeFrac - 0.2f) / 0.5f);
  const float sPer = f.burstPeriodicity;
  const float sStab = sig::clamp01(1.0f - f.binCov);

  float raw = c.wVolume * sVol + c.wContinuity * sCont + c.wDirection * sDir + c.wFrameSize * sSize +
              c.wPeriodicity * sPer + c.wStability * sStab;
  raw *= gate;  // nothing below the minimum video bitrate can score highly

  if (bps > c.maxPlausibleBps) {
    raw *= sig::clamp01(1.0f - (bps - c.maxPlausibleBps) / c.maxPlausibleBps);
    r.evidence |= evidence::kWifiBulkTransferLike;
  }

  float score = 100.0f * raw;
  if (f.observedSec < c.minObservationSec) {
    score = std::min(score, 24.0f);
    r.uncertainty |= uncertainty::kShortObservation;
  }
  // A single high packet rate is not enough: require sustained activity.
  if (f.continuity < 0.5f) score = std::min(score, 49.0f);
  // Two-way traffic is a call or browsing; a camera sends far more than it gets.
  if (!f.isAp && f.upstreamRatio < cfg::kCameraMinUpstreamRatio) score = std::min(score, 49.0f);
  // Routers forward everyone's downloads; an AP is only interesting when its
  // SSID looks like a camera set-up hotspot.
  if (f.isAp) {
    r.evidence |= evidence::kWifiApSource;
    if (!f.cameraSsid) score = std::min(score, 49.0f);
  }
  if (f.rssiMean < c.weakRssiDbm) r.uncertainty |= uncertainty::kWeakSignal;

  if (gate >= 1.0f && sCont >= 0.6f) r.evidence |= evidence::kWifiSustainedData;
  if (gate >= 1.0f && !f.isAp && f.upstreamRatio >= 0.7f) r.evidence |= evidence::kWifiUpstreamDominant;
  if (sPer >= 0.6f && f.burstsPerSec >= 1.0f) r.evidence |= evidence::kWifiRepeatedBursts;
  if (gate >= 1.0f && f.largeFrac >= 0.5f) r.evidence |= evidence::kWifiLargeFrames;

  r.score = static_cast<uint8_t>(std::lround(std::min(100.0f, std::max(0.0f, score))));
  return r;
}

// ---- TrafficAnalyzer ----------------------------------------------------------------

TrafficAnalyzer::TrafficAnalyzer(const ClassifierConfig &config) : cfg_(config) {}

void TrafficAnalyzer::setOwnMac(const uint8_t mac[6]) {
  std::memcpy(ownMac_, mac, 6);
  haveOwnMac_ = true;
}

bool TrafficAnalyzer::addKnownDevice(const uint8_t mac[6]) {
  if (knownCount_ >= kMaxListEntries) return false;
  std::memcpy(known_[knownCount_++], mac, 6);
  return true;
}

bool TrafficAnalyzer::addKnownCamera(const uint8_t mac[6]) {
  if (knownCameraCount_ >= kMaxListEntries) return false;
  std::memcpy(knownCameras_[knownCameraCount_++], mac, 6);
  return true;
}

void TrafficAnalyzer::clearCameraBssids() { cameraBssidCount_ = 0; }

bool TrafficAnalyzer::addCameraBssid(const uint8_t bssid[6]) {
  if (cameraBssidCount_ >= kMaxListEntries) return false;
  std::memcpy(cameraBssids_[cameraBssidCount_++], bssid, 6);
  return true;
}

bool TrafficAnalyzer::inList(const uint8_t (*list)[6], size_t n, const uint8_t *mac) const {
  for (size_t i = 0; i < n; ++i)
    if (macEqual(list[i], mac)) return true;
  return false;
}

uint32_t TrafficAnalyzer::cameraIdentity(const uint8_t mac[6], const char *ssid) const {
  if (isGroupAddress(mac)) return 0;
  if ((haveOwnMac_ && macEqual(mac, ownMac_)) || inList(known_, knownCount_, mac)) return 0;
  uint32_t found = 0;
  const oui::VendorInfo *v = lookupVendor(mac);
  if (v != nullptr && v->category == oui::VendorCategory::CameraVendor) found |= evidence::kWifiCameraVendorOui;
  if (ssidNamesCamera(ssid)) found |= evidence::kWifiCameraLikeSsid;
  return found;
}

void TrafficAnalyzer::beginSession(uint8_t channel, uint32_t nowMs) {
  for (auto &d : devices_) d = DeviceStats();
  channel_ = channel;
  ++sessionId_;
  sessionStartMs_ = nowMs;
  binStartMs_ = nowMs;
  binIndex_ = 0;
  framesProcessed_ = 0;
  tableFullDrops_ = 0;
}

void TrafficAnalyzer::tick(uint32_t nowMs) {
  if (static_cast<int32_t>(nowMs - binStartMs_) < 1000) return;
  uint32_t steps = (nowMs - binStartMs_) / 1000;
  binStartMs_ += steps * 1000;
  if (steps > kBins) steps = kBins;  // everything older is overwritten anyway
  for (uint32_t s = 0; s < steps; ++s) {
    ++binIndex_;
    const size_t slot = binIndex_ % kBins;
    for (auto &d : devices_)
      if (d.used) d.binBytes[slot] = 0;
  }
  // keep binIndex_ consistent with elapsed time when steps were clamped
  const uint32_t elapsedBins = (binStartMs_ - sessionStartMs_) / 1000;
  if (elapsedBins > binIndex_) binIndex_ = elapsedBins;
}

DeviceStats *TrafficAnalyzer::findOrCreate(const uint8_t mac[6], uint32_t nowMs) {
  DeviceStats *freeSlot = nullptr;
  DeviceStats *oldest = nullptr;
  for (auto &d : devices_) {
    if (d.used) {
      if (macEqual(d.mac, mac)) return &d;
      if (oldest == nullptr || d.lastSeenMs < oldest->lastSeenMs) oldest = &d;
    } else if (freeSlot == nullptr) {
      freeSlot = &d;
    }
  }
  if (freeSlot == nullptr) {
    // Evict the least recently seen device only if it has gone quiet.
    if (oldest != nullptr && nowMs - oldest->lastSeenMs > 3000) {
      freeSlot = oldest;
    } else {
      ++tableFullDrops_;
      return nullptr;
    }
  }
  *freeSlot = DeviceStats();
  freeSlot->used = true;
  std::memcpy(freeSlot->mac, mac, 6);
  freeSlot->firstSeenMs = nowMs;
  freeSlot->lastSeenMs = nowMs;
  freeSlot->firstBin = binIndex_;
  return freeSlot;
}

void TrafficAnalyzer::onFrame(const FrameMeta &m) {
  ++framesProcessed_;
  tick(m.tMs);
  if (isGroupAddress(m.addr2)) return;  // a transmitter address is never multicast
  if (haveOwnMac_ && (macEqual(m.addr2, ownMac_) || macEqual(m.addr1, ownMac_))) return;

  DeviceStats *tx = findOrCreate(m.addr2, m.tMs);
  if (tx == nullptr) return;
  ++tx->frames;
  tx->lastSeenMs = m.tMs;
  tx->rssi.add(m.rssi);

  if (m.type == kTypeMgmt) {
    ++tx->mgmtFrames;
    if (m.subtype == 8 || m.subtype == 5) {  // beacon / probe response
      tx->isAp = true;
      std::memcpy(tx->bssid, m.addr3, 6);
      if (inList(cameraBssids_, cameraBssidCount_, m.addr3)) tx->cameraSsid = true;
    }
    return;
  }

  // Data frame
  if (m.flags & kFlagRetry) {
    ++tx->retryFrames;  // retransmission: same payload already counted
    return;
  }
  ++tx->dataFrames;
  if (m.subtype & 0x04) return;  // Null / QoS-Null: power-save signalling, no payload

  const bool toDs = (m.flags & kFlagToDs) != 0;
  const bool fromDs = (m.flags & kFlagFromDs) != 0;
  if (toDs && !fromDs) {
    tx->upBytes += m.len;
    std::memcpy(tx->bssid, m.addr1, 6);
    if (inList(cameraBssids_, cameraBssidCount_, m.addr1)) tx->cameraSsid = true;
  } else if (fromDs && !toDs) {
    tx->isAp = true;
    std::memcpy(tx->bssid, m.addr2, 6);
    if (!isGroupAddress(m.addr1) && !(haveOwnMac_ && macEqual(m.addr1, ownMac_))) {
      DeviceStats *rx = findOrCreate(m.addr1, m.tMs);
      if (rx != nullptr) {
        rx->downBytes += m.len;
        rx->lastSeenMs = m.tMs;
        std::memcpy(rx->bssid, m.addr2, 6);
      }
    }
  }

  tx->txDataBytes += m.len;
  tx->binBytes[binIndex_ % kBins] += m.len;
  tx->frameLen.add(m.len);
  if (m.len >= cfg_.largeFrameBytes) ++tx->largeFrames;

  if (tx->bursts == 0 || m.tMs - tx->lastDataMs > cfg_.burstGapMs) {
    if (tx->bursts > 0) tx->burstInterval.add(static_cast<double>(m.tMs - tx->lastBurstStartMs));
    tx->lastBurstStartMs = m.tMs;
    ++tx->bursts;
  }
  tx->lastDataMs = m.tMs;
}

DeviceFeatures TrafficAnalyzer::computeFeatures(const DeviceStats &d, uint32_t nowMs) const {
  DeviceFeatures f;
  f.isAp = d.isAp;
  f.cameraSsid = d.cameraSsid;
  f.dataFrames = d.dataFrames;

  // Completed bins only; skip the device's first (partial) bin. Bins older
  // than kBins have been overwritten.
  uint32_t start = d.firstBin + 1;
  if (binIndex_ + 1 > kBins && start < binIndex_ + 1 - kBins) start = binIndex_ + 1 - kBins;
  const uint32_t nb = binIndex_ > start ? binIndex_ - start : 0;
  f.completedBins = static_cast<uint16_t>(nb);

  sig::RunningStats active;
  double sum = 0;
  for (uint32_t b = start; b < binIndex_; ++b) {
    const uint32_t v = d.binBytes[b % kBins];
    sum += v;
    if (v >= cfg_.activeBinMinBytes) active.add(v);
    f.peakBinBytes = std::max(f.peakBinBytes, static_cast<float>(v));
  }
  if (nb > 0) {
    f.txBytesPerSec = static_cast<float>(sum / nb);
    f.continuity = static_cast<float>(active.count()) / static_cast<float>(nb);
  }
  f.binCov = active.count() >= 2 ? static_cast<float>(active.cov()) : 0.0f;

  const uint32_t sessionEnd = nowMs;
  f.observedSec = static_cast<float>(sessionEnd - std::max(d.firstSeenMs, sessionStartMs_)) / 1000.0f;

  const uint32_t dirTotal = d.upBytes + d.downBytes;
  f.upstreamRatio = dirTotal > 0 ? static_cast<float>(d.upBytes) / static_cast<float>(dirTotal) : 0.0f;
  f.meanFrameLen = static_cast<float>(d.frameLen.mean());
  f.stdFrameLen = static_cast<float>(d.frameLen.stddev());
  f.largeFrac = d.frameLen.count() ? static_cast<float>(d.largeFrames) / static_cast<float>(d.frameLen.count()) : 0;
  f.burstsPerSec = f.observedSec > 1.0f ? static_cast<float>(d.bursts) / f.observedSec : 0.0f;
  f.burstPeriodicity =
      d.burstInterval.count() >= 10 ? sig::clamp01(1.0f - static_cast<float>(d.burstInterval.cov())) : 0.0f;
  f.rssiMean = static_cast<float>(d.rssi.mean());
  f.rssiStd = static_cast<float>(d.rssi.stddev());
  const uint32_t allData = d.dataFrames + d.retryFrames;
  f.retryFrac = allData ? static_cast<float>(d.retryFrames) / static_cast<float>(allData) : 0.0f;
  return f;
}

uint8_t TrafficAnalyzer::priorSessions(const uint8_t *mac, uint32_t nowMs) const {
  for (const auto &m : memory_) {
    if (!m.used || !macEqual(m.mac, mac)) continue;
    if (nowMs - m.lastMs > cfg_.suspectMemoryMs) return 0;
    return m.lastSessionId == sessionId_ ? static_cast<uint8_t>(m.sessions - 1) : m.sessions;
  }
  return 0;
}

void TrafficAnalyzer::rememberSuspect(const uint8_t *mac, uint32_t nowMs) {
  SuspectMemory *slot = nullptr;
  SuspectMemory *oldest = nullptr;
  for (auto &m : memory_) {
    if (m.used && macEqual(m.mac, mac)) {
      slot = &m;
      break;
    }
    if (!m.used && slot == nullptr) slot = &m;
    if (m.used && (oldest == nullptr || m.lastMs < oldest->lastMs)) oldest = &m;
  }
  if (slot == nullptr) slot = oldest;
  if (slot == nullptr) return;
  if (!slot->used || !macEqual(slot->mac, mac) || nowMs - slot->lastMs > cfg_.suspectMemoryMs) {
    *slot = SuspectMemory{true, {0}, 0, 0, 0};
    std::memcpy(slot->mac, mac, 6);
  }
  if (slot->lastSessionId != sessionId_ && slot->sessions < 0xFF) ++slot->sessions;
  slot->lastSessionId = sessionId_;
  slot->lastMs = nowMs;
}

DeviceReport TrafficAnalyzer::makeReport(const DeviceStats &d, uint32_t nowMs, uint8_t prior) const {
  DeviceReport r{};
  r.dev = &d;
  r.features = computeFeatures(d, nowMs);
  r.vendor = lookupVendor(d.mac);
  r.known = inList(known_, knownCount_, d.mac);
  r.knownCamera = inList(knownCameras_, knownCameraCount_, d.mac);
  r.cls = classifyFeatures(r.features, cfg_);
  if (r.known) {
    r.cls.score = 0;
    r.sessions = 0;
    return r;
  }

  float score = r.cls.score;
  if (isLocallyAdministered(d.mac)) {
    r.cls.evidence |= evidence::kWifiRandomizedMac;
    score *= cfg_.randomizedMacFactor;
    // Phones and laptops hide their address, cameras hardly ever do.
    if (!d.cameraSsid) score = std::min(score, static_cast<float>(cfg::kBandSuspicious - 1));
  }
  if (score >= cfg::kBandWeak) {
    if (r.vendor != nullptr && r.vendor->category == oui::VendorCategory::CameraVendor) {
      score += cfg_.vendorBonus;
      r.cls.evidence |= evidence::kWifiCameraVendorOui;
    } else if (r.vendor != nullptr && r.vendor->category == oui::VendorCategory::IotModule) {
      score += cfg_.iotModuleBonus;
      r.cls.evidence |= evidence::kWifiIotModuleOui;
    }
    if (d.cameraSsid) {
      score += cfg_.ssidBonus;
      r.cls.evidence |= evidence::kWifiCameraLikeSsid;
    }
  }
  r.sessions = static_cast<uint8_t>(prior + (score >= cfg::kBandSuspicious ? 1 : 0));
  if (r.sessions >= cfg_.persistenceSessionsForStrong) {
    r.cls.evidence |= evidence::kWifiPersistent;
  } else {
    score = std::min(score, static_cast<float>(cfg::kBandStrong - 1));
  }
  r.cls.score = static_cast<uint8_t>(std::lround(std::min(100.0f, std::max(0.0f, score))));
  return r;
}

static void insertTop(DeviceReport *out, size_t &n, size_t maxOut, const DeviceReport &r) {
  size_t pos = n;
  while (pos > 0 && out[pos - 1].cls.score < r.cls.score) --pos;
  if (pos >= maxOut) return;
  const size_t last = std::min(n, maxOut - 1);
  for (size_t i = last; i > pos; --i) out[i] = out[i - 1];
  out[pos] = r;
  if (n < maxOut) ++n;
}

size_t TrafficAnalyzer::evaluate(uint32_t nowMs, DeviceReport *out, size_t maxOut) const {
  size_t n = 0;
  for (const auto &d : devices_) {
    if (!d.used) continue;
    const DeviceReport r = makeReport(d, nowMs, priorSessions(d.mac, nowMs));
    if (out != nullptr && maxOut > 0) insertTop(out, n, maxOut, r);
  }
  return n;
}

size_t TrafficAnalyzer::finishSession(uint32_t nowMs, DeviceReport *out, size_t maxOut) {
  tick(nowMs);
  size_t n = 0;
  for (const auto &d : devices_) {
    if (!d.used) continue;
    const uint8_t prior = priorSessions(d.mac, nowMs);
    const DeviceReport r = makeReport(d, nowMs, prior);
    if (r.sessions > prior) rememberSuspect(d.mac, nowMs);
    if (out != nullptr && maxOut > 0) insertTop(out, n, maxOut, r);
  }
  return n;
}

float TrafficAnalyzer::observedSec(uint32_t nowMs) const {
  return static_cast<float>(nowMs - sessionStartMs_) / 1000.0f;
}

uint16_t TrafficAnalyzer::deviceCount() const {
  uint16_t n = 0;
  for (const auto &d : devices_)
    if (d.used) ++n;
  return n;
}

float TrafficAnalyzer::totalBytesPerSec(uint32_t nowMs) const {
  float total = 0;
  for (const auto &d : devices_)
    if (d.used) total += computeFeatures(d, nowMs).txBytesPerSec;
  return total;
}

}  // namespace wifi
