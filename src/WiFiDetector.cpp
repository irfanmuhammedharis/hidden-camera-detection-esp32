#include "WiFiDetector.h"

#include <WiFi.h>

#include <cstring>

#include "SecretsConfig.h"

WiFiDetector *WiFiDetector::instance_ = nullptr;
QueueHandle_t WiFiDetector::queue_ = nullptr;
std::atomic<uint32_t> WiFiDetector::captured_{0};
std::atomic<uint32_t> WiFiDetector::dropped_{0};

namespace {

class Lock {
 public:
  explicit Lock(SemaphoreHandle_t m) : m_(m) { xSemaphoreTake(m_, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(m_); }

 private:
  SemaphoreHandle_t m_;
};

void loadMacList(const char *const *list, bool (wifi::TrafficAnalyzer::*add)(const uint8_t *),
                 wifi::TrafficAnalyzer &a, const char *what) {
  for (size_t i = 0; list[i] != nullptr; ++i) {
    uint8_t mac[6];
    if (wifi::parseMac(list[i], mac)) {
      (a.*add)(mac);
    } else {
      Serial.printf("[wifi] ignoring invalid %s MAC '%s'\n", what, list[i]);
    }
  }
}

}  // namespace

// Runs in the Wi-Fi driver task: keep it tiny, no locks, no logging.
void WiFiDetector::promiscuousCallback(void *buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT && type != WIFI_PKT_DATA) return;
  const auto *pkt = static_cast<const wifi_promiscuous_pkt_t *>(buf);
  const uint16_t len = pkt->rx_ctrl.sig_len;
  wifi::FrameMeta m;
  if (!wifi::parseFrame(pkt->payload, len, len, static_cast<int8_t>(pkt->rx_ctrl.rssi),
                        static_cast<uint8_t>(pkt->rx_ctrl.channel), millis(), m))
    return;
  if (queue_ != nullptr && xQueueSend(queue_, &m, 0) == pdTRUE)
    captured_.fetch_add(1, std::memory_order_relaxed);
  else
    dropped_.fetch_add(1, std::memory_order_relaxed);
}

bool WiFiDetector::begin(uint32_t tagSalt) {
  salt_ = tagSalt;
  instance_ = this;
  if (mutex_ == nullptr) mutex_ = xSemaphoreCreateMutex();
  if (queue_ == nullptr) queue_ = xQueueCreate(cfg::kWifiFrameQueueDepth, sizeof(wifi::FrameMeta));
  if (mutex_ == nullptr || queue_ == nullptr) {
    summary_.health = HealthStatus::Failed;
    return false;
  }

  WiFi.persistent(false);  // no flash writes for credentials
  WiFi.setAutoReconnect(false);
  if (!WiFi.mode(WIFI_STA)) {
    summary_.health = HealthStatus::Failed;
    return false;
  }
  WiFi.setSleep(false);

  wifi_country_t country = {};
  std::memcpy(country.cc, cfg::kWifiCountryCode, 3);
  country.schan = cfg::kWifiFirstChannel;
  country.nchan = static_cast<uint8_t>(cfg::kWifiLastChannel - cfg::kWifiFirstChannel + 1);
  country.policy = WIFI_COUNTRY_POLICY_AUTO;  // adopt the AP's country IE once associated
  const esp_err_t ce = esp_wifi_set_country(&country);
  if (ce != ESP_OK) Serial.printf("[wifi] esp_wifi_set_country failed: %s\n", esp_err_to_name(ce));

  uint8_t own[6];
  WiFi.macAddress(own);
  analyzer_.setOwnMac(own);
  static bool listsLoaded = false;  // begin() is re-run by Wi-Fi recovery
  if (!listsLoaded) {
    static const char *const kKnown[] = SECRET_KNOWN_DEVICE_MACS;
    static const char *const kKnownCams[] = SECRET_KNOWN_CAMERA_MACS;
    loadMacList(kKnown, &wifi::TrafficAnalyzer::addKnownDevice, analyzer_, "known device");
    loadMacList(kKnownCams, &wifi::TrafficAnalyzer::addKnownCamera, analyzer_, "known camera");
    listsLoaded = true;
  }

  summary_.health = HealthStatus::Ok;
  summary_.uncertainty = uncertainty::kHeuristicOnly | uncertainty::kNo5GHzCoverage | uncertainty::kEncryptedPayload;
  return true;
}

// ---- Access point discovery ---------------------------------------------------

bool WiFiDetector::scanNetworks() {
  if (scanRunning_ || monitoring_) return false;
  // async, show hidden, passive (listen for beacons only - nothing is transmitted)
  const int16_t r = WiFi.scanNetworks(true, true, true, cfg::kApScanMsPerChannel);
  if (r == WIFI_SCAN_FAILED) {
    Serial.println("[wifi] AP scan failed to start");
    return false;
  }
  scanRunning_ = true;
  scanStartMs_ = millis();
  return true;
}

bool WiFiDetector::serviceScan() {
  if (!scanRunning_) return true;
  const int16_t n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) {
    if (millis() - scanStartMs_ < 15000) return false;
    Serial.println("[wifi] AP scan timeout");
    WiFi.scanDelete();
    scanRunning_ = false;
    return true;
  }
  scanRunning_ = false;
  if (n < 0) return true;

  const uint32_t now = millis();
  {
    Lock l(mutex_);
    apCount_ = 0;
    for (int16_t i = 0; i < n && apCount_ < kMaxAps; ++i) {
      AccessPointInfo &ap = aps_[apCount_++];
      std::snprintf(ap.ssid, sizeof(ap.ssid), "%s", WiFi.SSID(i).c_str());
      std::memcpy(ap.bssid, WiFi.BSSID(i), 6);
      ap.channel = static_cast<uint8_t>(WiFi.channel(i));
      ap.rssi = static_cast<int8_t>(WiFi.RSSI(i));
      ap.auth = static_cast<uint8_t>(WiFi.encryptionType(i));
      ap.seenMs = now;
      ap.cameraLikeSsid = wifi::ssidLooksLikeCamera(ap.ssid);
    }
    summary_.apCount = static_cast<uint16_t>(apCount_);
  }
  WiFi.scanDelete();
  Serial.printf("[wifi] AP scan: %d networks\n", n);
  for (size_t i = 0; i < apCount_; ++i) {
    char b[18];
    wifi::formatMac(aps_[i].bssid, b, sizeof(b));
    Serial.printf("[wifi]   ch%2u %4d dBm %s auth=%u %s%s\n", aps_[i].channel, aps_[i].rssi, b, aps_[i].auth,
                  aps_[i].ssid[0] ? aps_[i].ssid : "<hidden>", aps_[i].cameraLikeSsid ? "  [camera-like SSID]" : "");
  }
  return true;
}

size_t WiFiDetector::getAccessPoints(AccessPointInfo *out, size_t maxOut) const {
  Lock l(mutex_);
  const size_t n = apCount_ < maxOut ? apCount_ : maxOut;
  std::memcpy(out, aps_, n * sizeof(AccessPointInfo));
  return n;
}

// ---- Monitoring primitives ----------------------------------------------------

bool WiFiDetector::setChannel(uint8_t channel) {
  const esp_err_t e = esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
  if (e != ESP_OK) {
    Serial.printf("[wifi] set channel %u failed: %s\n", channel, esp_err_to_name(e));
    return false;
  }
  return true;
}

bool WiFiDetector::startMonitoring(uint8_t channel) {
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("[wifi] refusing to monitor while associated (single radio)");
    return false;
  }
  wifi_promiscuous_filter_t filter = {};
  filter.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA;
  esp_wifi_set_promiscuous(false);
  esp_err_t e = esp_wifi_set_promiscuous_filter(&filter);
  if (e == ESP_OK) e = esp_wifi_set_promiscuous_rx_cb(&WiFiDetector::promiscuousCallback);
  if (e == ESP_OK) e = esp_wifi_set_promiscuous(true);
  if (e != ESP_OK) {
    Serial.printf("[wifi] promiscuous enable failed: %s\n", esp_err_to_name(e));
    Lock l(mutex_);
    summary_.health = HealthStatus::Degraded;
    return false;
  }
  monitoring_ = true;
  return setChannel(channel);
}

void WiFiDetector::stopMonitoring() {
  esp_wifi_set_promiscuous(false);
  monitoring_ = false;
  if (queue_ != nullptr) xQueueReset(queue_);
}

// ---- Signal finder ------------------------------------------------------------

void WiFiDetector::startFind(const uint8_t mac[6], uint8_t channel) {
  {
    Lock l(mutex_);
    std::memcpy(findMac_, mac, 6);
    findChannel_ = channel;
    finder_.reset();
  }
  findWanted_.store(true);
}

void WiFiDetector::stopFind() {
  findWanted_.store(false);
  Lock l(mutex_);
  finder_.reset();  // the next search must not show this one's marks
}

wifi::FinderReading WiFiDetector::findReading() const {
  Lock l(mutex_);
  return finder_.read(millis());
}

// ---- Observation cycle --------------------------------------------------------

void WiFiDetector::startObservation() {
  obsAbort_.store(false);
  obsActive_.store(true);
  obsRequested_.store(true);
}

void WiFiDetector::abortObservation() { obsAbort_.store(true); }

void WiFiDetector::service(uint32_t waitMs) {
  processFrameMetadata(waitMs);
  const uint32_t now = millis();

  if (findWanted_.load()) {
    if (phase_ == Phase::Find) return;
    stopMonitoring();  // drops any observation in progress
    obsRequested_.store(false);
    obsActive_.store(false);
    {
      Lock l(mutex_);
      summary_.monitoring = false;
    }
    phase_ = startMonitoring(findChannel_) ? Phase::Find : Phase::Idle;
    return;
  }
  // Leaving the finder, including a start that only half succeeded.
  if (phase_ == Phase::Find || (phase_ == Phase::Idle && monitoring_.load())) {
    stopMonitoring();
    phase_ = Phase::Idle;
  }

  if (obsRequested_.exchange(false)) {
    phase_ = Phase::Survey;
    surveyChannel_ = cfg::kWifiFirstChannel;
    surveyRound_ = 0;
    std::memset(surveyBytes_, 0, sizeof(surveyBytes_));
    std::memset(surveyFrames_, 0, sizeof(surveyFrames_));
    cycleCapturedStart_ = captured_.load();
    cycleDroppedStart_ = dropped_.load();
    cycleObservedSec_ = 0;
    cycleDevices_ = 0;
    cycleMaxBps_ = 0;
    cycleSuspectCount_ = 0;
    cycleUncertainty_ = 0;
    {
      Lock l(mutex_);
      analyzer_.clearCameraBssids();
      watch_.beginCycle();
      for (size_t i = 0; i < apCount_; ++i) {
        const AccessPointInfo &ap = aps_[i];
        if (ap.cameraLikeSsid) analyzer_.addCameraBssid(ap.bssid);
        const uint32_t ev = analyzer_.cameraIdentity(ap.bssid, ap.ssid);
        if (ev != 0) watch_.add(ap.bssid, ev, ap.ssid, ap.channel, ap.rssi, true);
      }
      summary_.monitoring = true;
    }
    if (!startMonitoring(surveyChannel_)) {
      phase_ = Phase::Idle;
      obsActive_.store(false);
      Lock l(mutex_);
      summary_.monitoring = false;
      return;
    }
    dwellStartMs_ = now;
  }

  if (phase_ == Phase::Idle) return;
  if (obsAbort_.exchange(false)) {
    stopMonitoring();
    phase_ = Phase::Idle;
    obsActive_.store(false);
    Lock l(mutex_);
    summary_.monitoring = false;
    return;
  }

  if (phase_ == Phase::Survey) {
    if (now - dwellStartMs_ < cfg::kWifiSurveyDwellMs) return;
    if (++surveyChannel_ > cfg::kWifiLastChannel) {
      surveyChannel_ = cfg::kWifiFirstChannel;
      ++surveyRound_;
    }
    if (surveyRound_ >= cfg::kWifiSurveyRounds) {
      planFocusChannels();
      beginFocus(0, now);
      return;
    }
    setChannel(surveyChannel_);
    dwellStartMs_ = now;
    return;
  }

  // Focus
  updateTrafficStatistics(now);
  if (now - lastLiveMs_ >= 1000) publishLive(now);
  if (now - dwellStartMs_ < cfg::kWifiFocusDwellMs) return;
  finishFocus(now);
  if (focusIdx_ + 1 < focusCount_) {
    beginFocus(focusIdx_ + 1, now);
  } else {
    finishObservation(now);
  }
}

size_t WiFiDetector::processFrameMetadata(uint32_t waitMs) {
  if (queue_ == nullptr) return 0;
  const UBaseType_t waiting = uxQueueMessagesWaiting(queue_);
  if (waiting > queueHighWater_) queueHighWater_ = waiting;

  size_t n = 0;
  wifi::FrameMeta m;
  TickType_t wait = pdMS_TO_TICKS(waitMs);
  // Bounded drain so statistics and the channel plan keep advancing.
  while (n < cfg::kWifiFrameQueueDepth && xQueueReceive(queue_, &m, wait) == pdTRUE) {
    wait = 0;
    ++n;
    if (phase_ == Phase::Find) {
      Lock l(mutex_);
      if (findWanted_.load() && wifi::macEqual(m.addr2, findMac_)) finder_.add(m.rssi, m.tMs);
      continue;
    }
    // Checked on every channel heard, so an idle camera is not missed.
    if (phase_ != Phase::Idle) {
      const uint32_t ev = analyzer_.cameraIdentity(m.addr2, nullptr);
      if (ev != 0 || watch_.knows(m.addr2)) watch_.add(m.addr2, ev, nullptr, m.channel, m.rssi, false);
    }
    if (phase_ == Phase::Survey) {
      if (m.channel < 15 && m.type == wifi::kTypeData) {
        surveyBytes_[m.channel] += m.len;
        ++surveyFrames_[m.channel];
      }
    } else if (phase_ == Phase::Focus) {
      if (m.channel == analyzer_.channel()) analyzer_.onFrame(m);
    }
  }
  return n;
}

void WiFiDetector::updateTrafficStatistics(uint32_t nowMs) { analyzer_.tick(nowMs); }

void WiFiDetector::planFocusChannels() {
  focusCount_ = 0;
  // A channel carrying a camera-like SSID is always observed.
  {
    Lock l(mutex_);
    for (size_t i = 0; i < apCount_ && focusCount_ < 1; ++i)
      if (aps_[i].cameraLikeSsid && aps_[i].channel >= cfg::kWifiFirstChannel &&
          aps_[i].channel <= cfg::kWifiLastChannel)
        focusChannels_[focusCount_++] = aps_[i].channel;
  }
  // Then the busiest channels by observed data bytes.
  const size_t target = focusCount_ + cfg::kWifiFocusChannels;
  while (focusCount_ < target && focusCount_ < sizeof(focusChannels_)) {
    uint8_t best = 0;
    uint32_t bestBytes = 0;
    for (uint8_t ch = cfg::kWifiFirstChannel; ch <= cfg::kWifiLastChannel; ++ch) {
      bool taken = false;
      for (size_t i = 0; i < focusCount_; ++i) taken |= focusChannels_[i] == ch;
      if (!taken && surveyBytes_[ch] > bestBytes) {
        best = ch;
        bestBytes = surveyBytes_[ch];
      }
    }
    if (best == 0) break;
    focusChannels_[focusCount_++] = best;
  }
  if (focusCount_ == 0) focusChannels_[focusCount_++] = 6;  // quiet air: observe the most common channel
  Serial.printf("[wifi] survey done, focus channels:");
  for (size_t i = 0; i < focusCount_; ++i)
    Serial.printf(" %u(%lu B)", focusChannels_[i], static_cast<unsigned long>(surveyBytes_[focusChannels_[i]]));
  Serial.println();
}

void WiFiDetector::beginFocus(size_t idx, uint32_t nowMs) {
  focusIdx_ = idx;
  phase_ = Phase::Focus;
  setChannel(focusChannels_[idx]);
  if (queue_ != nullptr) xQueueReset(queue_);  // discard frames from the previous channel
  analyzer_.beginSession(focusChannels_[idx], nowMs);
  dwellStartMs_ = nowMs;
  lastLiveMs_ = nowMs;
}

void WiFiDetector::tagFor(const uint8_t *mac, char out[9]) const {
  const uint32_t h = fnv1a32(mac, 6, 2166136261u ^ salt_);
  std::snprintf(out, 9, "%08lx", static_cast<unsigned long>(h));
}

void WiFiDetector::toSuspect(const wifi::DeviceReport &r, uint8_t channel, WifiSuspect &s) const {
  std::memcpy(s.mac, r.dev->mac, 6);
  s.channel = channel;
  s.rssi = static_cast<int8_t>(r.features.rssiMean);
  s.score = r.cls.score;
  s.sessions = r.sessions;
  s.evidence = r.cls.evidence;
  s.bytesPerSec = r.features.txBytesPerSec;
  s.continuity = r.features.continuity;
  s.upstreamRatio = r.features.upstreamRatio;
  s.vendor = r.vendor != nullptr ? r.vendor->name : nullptr;
}

void WiFiDetector::logFeatures(const wifi::DeviceReport &r, uint8_t channel) const {
  // CSV for offline dataset collection / threshold tuning (tools/evaluate_features.py).
  const wifi::DeviceFeatures &f = r.features;
  char id[18];
  if (cfg::kFeatureLogFullMac)
    wifi::formatMac(r.dev->mac, id, sizeof(id));
  else
    tagFor(r.dev->mac, id);
  const char *label = r.knownCamera ? "known_camera" : (r.known ? "known_device" : "unlabeled");
  Serial.printf("FEAT,%lu,%lu,%u,%s,%s,%s,%.1f,%.0f,%.2f,%.2f,%.2f,%.0f,%.0f,%.2f,%.1f,%.2f,%.1f,%.1f,%.2f,%d,%u,%u,%08lx\n",
                static_cast<unsigned long>(millis()), static_cast<unsigned long>(analyzer_.sessionId()), channel, id,
                r.vendor ? r.vendor->name : "-", label, f.observedSec, f.txBytesPerSec, f.continuity, f.binCov,
                f.upstreamRatio, f.meanFrameLen, f.stdFrameLen, f.largeFrac, f.burstsPerSec, f.burstPeriodicity,
                f.rssiMean, f.rssiStd, f.retryFrac, f.isAp ? 1 : 0, r.sessions, r.cls.score,
                static_cast<unsigned long>(r.cls.evidence));
}

void WiFiDetector::mergeReports(const wifi::DeviceReport *reports, size_t n, uint8_t channel) {
  for (size_t i = 0; i < n; ++i) {
    if (reports[i].known) continue;
    WifiSuspect s;
    toSuspect(reports[i], channel, s);
    wifi::upsertSuspect(cycleSuspects_, cycleSuspectCount_, kMaxReportedSuspects, s);
  }
}

void WiFiDetector::finishFocus(uint32_t nowMs) {
  static wifi::DeviceReport reports[wifi::kMaxDevices];  // analysis task only
  const uint8_t ch = analyzer_.channel();
  const float bps = analyzer_.totalBytesPerSec(nowMs);
  const size_t n = analyzer_.finishSession(nowMs, reports, wifi::kMaxDevices);

  if (!featureHeaderPrinted_) {
    Serial.println(
        "FEATHDR,uptime_ms,session,channel,device,vendor,label,observed_s,bytes_per_s,continuity,bin_cov,up_ratio,"
        "mean_len,std_len,large_frac,bursts_per_s,periodicity,rssi_mean,rssi_std,retry_frac,is_ap,sessions,score,"
        "evidence");
    featureHeaderPrinted_ = true;
  }
  for (size_t i = 0; i < n; ++i)
    if (reports[i].features.dataFrames > 0) logFeatures(reports[i], ch);

  mergeReports(reports, n, ch);
  cycleObservedSec_ += analyzer_.observedSec(nowMs);
  cycleDevices_ = static_cast<uint16_t>(cycleDevices_ + analyzer_.deviceCount());
  if (bps > cycleMaxBps_) cycleMaxBps_ = bps;
  if (analyzer_.tableFullDrops() > 0) cycleUncertainty_ |= uncertainty::kFramesDropped;
  for (size_t i = 0; i < n && i < 1; ++i) cycleUncertainty_ |= reports[i].cls.uncertainty;
  Serial.printf("[wifi] ch%u session %lu: %u devices, %.0f B/s observed, top score %u\n", ch,
                static_cast<unsigned long>(analyzer_.sessionId()), analyzer_.deviceCount(), bps,
                n ? reports[0].cls.score : 0);
}

void WiFiDetector::finishObservation(uint32_t nowMs) {
  stopMonitoring();
  phase_ = Phase::Idle;
  watch_.finish(cycleSuspects_, cycleSuspectCount_, kMaxReportedSuspects);

  const uint32_t cap = captured_.load() - cycleCapturedStart_;
  const uint32_t drop = dropped_.load() - cycleDroppedStart_;
  WifiSummary s;
  s.tMs = nowMs;
  s.health = HealthStatus::Ok;
  s.monitoring = false;
  s.channel = focusChannels_[focusCount_ ? focusCount_ - 1 : 0];
  s.devicesSeen = cycleDevices_;
  s.framesCaptured = cap;
  s.framesDropped = drop;
  s.totalBytesPerSec = cycleMaxBps_;
  s.observedSec = cycleObservedSec_;
  s.reportedSuspects = cycleSuspectCount_;
  for (size_t i = 0; i < cycleSuspectCount_; ++i) s.suspects[i] = cycleSuspects_[i];
  s.topScore = cycleSuspectCount_ ? cycleSuspects_[0].score : 0;
  for (size_t i = 0; i < cycleSuspectCount_; ++i)
    if (cycleSuspects_[i].score >= cfg::kBandSuspicious) ++s.suspectCount;
  s.uncertainty = uncertainty::kHeuristicOnly | uncertainty::kNo5GHzCoverage | uncertainty::kEncryptedPayload |
                  cycleUncertainty_;
  if (cap + drop > 0 && drop * 100 > (cap + drop)) s.uncertainty |= uncertainty::kFramesDropped;
  if (cycleSuspectCount_ && cycleSuspects_[0].rssi < cfg::kWeakRssiDbm) s.uncertainty |= uncertainty::kWeakSignal;
  {
    Lock l(mutex_);
    s.apCount = static_cast<uint16_t>(apCount_);
    summary_ = s;
  }
  obsActive_.store(false);
  Serial.printf("[wifi] observation done: %u frames (%u dropped), top score %u\n", static_cast<unsigned>(cap),
                static_cast<unsigned>(drop), s.topScore);
}

void WiFiDetector::publishLive(uint32_t nowMs) {
  lastLiveMs_ = nowMs;
  wifi::DeviceReport top[kMaxReportedSuspects];
  const size_t n = analyzer_.evaluate(nowMs, top, kMaxReportedSuspects);
  Lock l(mutex_);
  summary_.monitoring = true;
  summary_.channel = analyzer_.channel();
  summary_.devicesSeen = analyzer_.deviceCount();
  summary_.totalBytesPerSec = analyzer_.totalBytesPerSec(nowMs);
  summary_.framesCaptured = captured_.load() - cycleCapturedStart_;
  summary_.framesDropped = dropped_.load() - cycleDroppedStart_;
  // live suspect count only; scores/events are taken from completed cycles
  uint16_t suspects = 0;
  for (size_t i = 0; i < n; ++i)
    if (top[i].cls.score >= cfg::kBandSuspicious && !top[i].known) ++suspects;
  summary_.suspectCount = suspects;
}

WifiSummary WiFiDetector::getSummary() const {
  Lock l(mutex_);
  return summary_;
}

size_t WiFiDetector::getObservedDevices(WifiSuspect *out, size_t maxOut) const {
  Lock l(mutex_);
  const size_t n = summary_.reportedSuspects < maxOut ? summary_.reportedSuspects : maxOut;
  for (size_t i = 0; i < n; ++i) out[i] = summary_.suspects[i];
  return n;
}

uint8_t WiFiDetector::calculateTrafficSuspicion() const {
  Lock l(mutex_);
  return summary_.topScore;
}
