#include "FirebaseManager.h"

#include <ArduinoJson.h>
#include <FirebaseClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_random.h>

#include <ctime>

#include "RootCA.h"
#include "SecretsConfig.h"

#ifndef FW_VERSION
#define FW_VERSION "1.0.0"
#endif

namespace {

// FirebaseClient objects. Only touched from the control task.
WiFiClientSecure sslClient;
AsyncClientClass aClient(sslClient);
UserAuth userAuth(SECRET_FIREBASE_API_KEY, SECRET_DEVICE_EMAIL, SECRET_DEVICE_PASSWORD, cfg::kFirebaseTokenTtlSec);
FirebaseApp app;
RealtimeDatabase database;

constexpr uint32_t kRequestTimeoutMs = 20000;
constexpr uint32_t kAuthTimeoutMs = 20000;
constexpr uint32_t kQueueBlobVersion = 2;  // bump when DetectionEvent layout changes
constexpr time_t kValidEpoch = 1700000000;  // 2023-11; earlier = clock not synchronised

constexpr char kNvsNamespace[] = "hcd";

class Lock {
 public:
  explicit Lock(SemaphoreHandle_t m) : m_(m) { xSemaphoreTake(m_, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(m_); }

 private:
  SemaphoreHandle_t m_;
};

bool nonEmpty(const char *s) { return s != nullptr && s[0] != '\0'; }

bool networkUp() { return WiFi.status() == WL_CONNECTED; }

template <typename T>
void addSlugs(JsonArray arr, T fn, uint32_t mask) {
  const char *slugs[24];
  const size_t n = fn(mask, slugs, 24);
  for (size_t i = 0; i < n; ++i) arr.add(slugs[i]);
}

}  // namespace

FirebaseManager *FirebaseManager::instance_ = nullptr;

bool FirebaseManager::begin(const char *deviceId) {
  instance_ = this;
  mutex_ = xSemaphoreCreateMutex();
  std::snprintf(deviceId_, sizeof(deviceId_), "%s", deviceId);

  Preferences prefs;
  if (prefs.begin(kNvsNamespace, false)) {
    bootId_ = prefs.getUInt("boot", 0) + 1;
    prefs.putUInt("boot", bootId_);
    nextSeq_ = prefs.getUInt("seq", 1);
    prefs.end();
  }
  loadQueue();

  configured_ = nonEmpty(SECRET_WIFI_SSID) && nonEmpty(SECRET_FIREBASE_API_KEY) &&
                nonEmpty(SECRET_FIREBASE_DATABASE_URL) && nonEmpty(SECRET_DEVICE_EMAIL) &&
                nonEmpty(SECRET_DEVICE_PASSWORD);
  status_.configured = configured_;
  status_.queueDepth = static_cast<uint16_t>(queue_.size());
  if (!configured_) std::snprintf(status_.lastError, sizeof(status_.lastError), "no credentials");
  Serial.printf("[cloud] device %s boot #%lu, %u queued event(s), cloud %s\n", deviceId_,
                static_cast<unsigned long>(bootId_), static_cast<unsigned>(queue_.size()),
                configured_ ? "configured" : "DISABLED (fill include/secrets.h)");
  return configured_;
}

// ---- Event queue -------------------------------------------------------------------

void FirebaseManager::persistQueue() {
  static DetectionEvent buf[cfg::kEventQueueCapacity];  // persistence scratch, callers hold mutex_
  const size_t n = queue_.copyOut(buf, cfg::kEventQueueCapacity);
  Preferences prefs;
  if (!prefs.begin(kNvsNamespace, false)) return;
  prefs.putUInt("qver", kQueueBlobVersion);
  prefs.putUInt("seq", nextSeq_);
  if (n == 0)
    prefs.remove("q");
  else
    prefs.putBytes("q", buf, n * sizeof(DetectionEvent));
  prefs.end();
}

void FirebaseManager::loadQueue() {
  static DetectionEvent buf[cfg::kEventQueueCapacity];
  Preferences prefs;
  if (!prefs.begin(kNvsNamespace, true)) return;
  if (prefs.getUInt("qver", 0) == kQueueBlobVersion) {
    const size_t bytes = prefs.getBytesLength("q");
    if (bytes > 0 && bytes % sizeof(DetectionEvent) == 0 && bytes <= sizeof(buf)) {
      prefs.getBytes("q", buf, bytes);
      for (size_t i = 0; i < bytes / sizeof(DetectionEvent); ++i) queue_.push(buf[i]);
    }
  }
  prefs.end();
}

DetectionEvent FirebaseManager::enqueueEvent(const DetectionEvent &in) {
  DetectionEvent e = in;
  const time_t now = time(nullptr);
  Lock l(mutex_);
  e.seq = nextSeq_++;
  e.bootId = bootId_;
  if (now >= kValidEpoch) {
    e.epoch = static_cast<uint32_t>(now);
    e.timeSource = 1;
  }
  queue_.push(e);
  status_.queueDepth = static_cast<uint16_t>(queue_.size());
  status_.droppedEvents = queue_.dropped();
  persistQueue();
  return e;
}

void FirebaseManager::fixEpoch(DetectionEvent &e) const {
  if (e.epoch != 0 || e.bootId != bootId_) return;  // other boot: uptime base unknown
  const time_t now = time(nullptr);
  if (now < kValidEpoch) return;
  e.epoch = static_cast<uint32_t>(now - static_cast<time_t>((millis() - e.uptimeMs) / 1000));
  e.timeSource = 2;
}

// ---- Status / retry ------------------------------------------------------------------

void FirebaseManager::setSnapshot(const CloudSnapshot &s) {
  Lock l(mutex_);
  snapshot_ = s;
}

void FirebaseManager::setWifiConnected(bool c) {
  Lock l(mutex_);
  status_.wifiConnected = c;
}

bool FirebaseManager::retryDue(uint32_t nowMs) const {
  Lock l(mutex_);
  return status_.consecutiveFailures == 0 || static_cast<int32_t>(nowMs - nextRetryMs_) >= 0;
}

void FirebaseManager::noteConnectFailure(uint32_t nowMs, const char *why) { fail(nowMs, -10, why); }

void FirebaseManager::fail(uint32_t nowMs, int code, const char *msg) {
  Lock l(mutex_);
  ++status_.uploadsFailed;
  if (status_.consecutiveFailures < 0xFFFF) ++status_.consecutiveFailures;
  const uint8_t shift = status_.consecutiveFailures > 8 ? 8 : status_.consecutiveFailures - 1;
  uint32_t delayMs = cfg::kRetryBaseMs << shift;
  if (delayMs > cfg::kRetryMaxMs) delayMs = cfg::kRetryMaxMs;
  delayMs += esp_random() % 1000;  // jitter: avoid synchronised retries
  nextRetryMs_ = nowMs + delayMs;
  status_.lastSyncOk = false;
  status_.lastErrorCode = code;
  std::snprintf(status_.lastError, sizeof(status_.lastError), "%s", msg);
  step_ = Step::Done;
  pending_ = Pending::None;
  Serial.printf("[cloud] sync failed (%d: %s), retry in %lu s\n", code, msg,
                static_cast<unsigned long>(delayMs / 1000));
}

void FirebaseManager::succeedSession(uint32_t nowMs) {
  Lock l(mutex_);
  status_.consecutiveFailures = 0;
  status_.lastSyncOk = true;
  status_.lastSyncEpoch = static_cast<uint32_t>(time(nullptr));
  status_.lastError[0] = '\0';
  status_.lastErrorCode = 0;
  nextRetryMs_ = nowMs;
  step_ = Step::Done;
  Serial.printf("[cloud] sync ok, %u event(s) left in queue\n", static_cast<unsigned>(queue_.size()));
}

CloudStatus FirebaseManager::status() const {
  Lock l(mutex_);
  CloudStatus s = status_;
  s.queueDepth = static_cast<uint16_t>(queue_.size());
  s.droppedEvents = queue_.dropped();
  const int32_t left = static_cast<int32_t>(nextRetryMs_ - millis());
  s.retryInSec = (s.consecutiveFailures > 0 && left > 0) ? static_cast<uint32_t>(left) / 1000 : 0;
  return s;
}

// ---- Session ---------------------------------------------------------------------

void FirebaseManager::startSession(uint32_t nowMs) {
  if (!configured_) return;
  if (!appInitialised_) {
    sslClient.setCACert(kFirebaseRootCAs);  // verify the server chain; never setInsecure()
    sslClient.setHandshakeTimeout(12);
    aClient.setNetworkStatusCallback(networkUp);
    aClient.setSessionTimeout(30);
    initializeApp(aClient, app, getAuth(userAuth), resultCallback, "auth");
    app.getApp<RealtimeDatabase>(database);
    database.url(SECRET_FIREBASE_DATABASE_URL);
    appInitialised_ = true;
  }
  step_ = Step::WaitAuth;
  stepSent_ = false;
  pending_ = Pending::None;
  stepStartMs_ = nowMs;
  eventsThisSession_ = 0;
}

void FirebaseManager::endSession() {
  if (!appInitialised_) return;
  aClient.stopAsync(true);
  sslClient.stop();
  if (step_ != Step::Done) step_ = Step::Idle;
  Lock l(mutex_);
  status_.authenticated = false;
}

void FirebaseManager::advance(Step next) {
  step_ = next;
  stepSent_ = false;
}

void FirebaseManager::resultCallback(AsyncResult &r) {
  if (instance_ != nullptr) instance_->handleResult(r);
}

void FirebaseManager::handleResult(AsyncResult &r) {
  if (r.isEvent()) Serial.printf("[cloud] %s: %s (%d)\n", r.uid().c_str(), r.eventLog().message().c_str(), r.eventLog().code());
  if (r.isError()) {
    Serial.printf("[cloud] %s error: %s (%d)\n", r.uid().c_str(), r.error().message().c_str(), r.error().code());
    Lock l(mutex_);
    status_.lastErrorCode = r.error().code();
    std::snprintf(status_.lastError, sizeof(status_.lastError), "%s", r.error().message().c_str());
    if (r.uid() != "auth" && pending_ == Pending::InFlight) pending_ = Pending::Failed;
    return;
  }
  if (r.available()) {
    if (r.uid() == "settings") applySettings(r.c_str());
    if (r.uid() != "auth" && pending_ == Pending::InFlight) pending_ = Pending::Ok;
  }
}

void FirebaseManager::loop(uint32_t nowMs) {
  if (!configured_ || !appInitialised_) return;
  app.loop();  // auth refresh + async request processing (invokes handleResult)
  if (step_ == Step::Idle || step_ == Step::Done) return;

  if (pending_ == Pending::InFlight) {
    if (nowMs - requestSentMs_ > kRequestTimeoutMs) fail(nowMs, -1, "request timeout");
    return;
  }
  if (pending_ == Pending::Failed) {
    char msg[sizeof(status_.lastError)];
    int code;
    {
      Lock l(mutex_);
      std::snprintf(msg, sizeof(msg), "%s", status_.lastError);
      code = status_.lastErrorCode;
    }
    // Status and readings already succeeded with the same credentials, so a
    // 400/403 here means the server rejects this event's content. Retrying
    // would block the queue forever: drop it (logged) and continue.
    if (step_ == Step::Events && (code == FIREBASE_ERROR_HTTP_CODE_BAD_REQUEST ||
                                  code == FIREBASE_ERROR_HTTP_CODE_FORBIDDEN)) {
      Lock l(mutex_);
      const DetectionEvent *f = queue_.front();
      if (f != nullptr && f->seq == inFlightSeq_) {
        Serial.printf("[cloud] event %lu rejected by server (%d: %s), dropped\n",
                      static_cast<unsigned long>(inFlightSeq_), code, msg);
        queue_.pop();
        ++rejectedEvents_;
        persistQueue();
      }
      pending_ = Pending::None;
      return;
    }
    fail(nowMs, code, msg);
    return;
  }
  const bool justOk = pending_ == Pending::Ok;
  if (justOk) {
    pending_ = Pending::None;
    Lock l(mutex_);
    ++status_.uploadsOk;
    status_.lastLatencyMs = nowMs - requestSentMs_;
  }
  if (!justOk && nowMs - lastRequestMs_ < cfg::kUploadMinIntervalMs) return;  // rate limit

  switch (step_) {
    case Step::WaitAuth:
      if (app.ready()) {
        const char *owner = nonEmpty(SECRET_OWNER_UID) ? SECRET_OWNER_UID : nullptr;
        basePath_ = String("/users/") + (owner ? String(owner) : app.getUid()) + "/devices/" + deviceId_;
        {
          Lock l(mutex_);
          status_.authenticated = true;
        }
        advance(Step::Status);
      } else if (nowMs - stepStartMs_ > kAuthTimeoutMs) {
        fail(nowMs, -2, "auth timeout");
      }
      break;
    case Step::Status:
      if (!stepSent_) {
        sendStatus();
        stepSent_ = true;
      } else if (justOk) {
        advance(Step::Readings);
      }
      break;
    case Step::Readings:
      if (!stepSent_) {
        sendReadings();
        stepSent_ = true;
      } else if (justOk) {
        advance(Step::Events);
      }
      break;
    case Step::Events:
      if (justOk) {
        Lock l(mutex_);
        const DetectionEvent *f = queue_.front();
        if (f != nullptr && f->seq == inFlightSeq_) {
          queue_.pop();
          persistQueue();
        }
        ++eventsThisSession_;
      }
      if (pending_ == Pending::None && !(eventsThisSession_ < cfg::kMaxEventsPerCycle && sendNextEvent()))
        advance(Step::Settings);
      break;
    case Step::Settings:
      if (!stepSent_) {
        requestSettings();
        stepSent_ = true;
      } else if (justOk) {
        succeedSession(nowMs);
      }
      break;
    default:
      break;
  }
}

// ---- Requests --------------------------------------------------------------------

void FirebaseManager::sendStatus() {
  CloudSnapshot s;
  {
    Lock l(mutex_);
    s = snapshot_;
  }
  JsonDocument doc;
  doc["online"] = true;
  doc["deviceId"] = deviceId_;
  doc["firmware"] = FW_VERSION;
  doc["lastSeen"] = static_cast<uint32_t>(time(nullptr));
  doc["lastSeenServer"][".sv"] = "timestamp";
  doc["state"] = s.state;
  doc["uptimeSec"] = millis() / 1000;
  doc["bootId"] = bootId_;
  doc["freeHeap"] = s.freeHeap;
  doc["minFreeHeap"] = s.minFreeHeap;
  doc["queueDepth"] = queue_.size();
  doc["droppedEvents"] = queue_.dropped();
  doc["rejectedEvents"] = rejectedEvents_;
  JsonObject h = doc["health"].to<JsonObject>();
  h["ir"] = healthName(s.ir.health);
  h["thermal"] = healthName(s.thermal.health);
  h["wifi"] = healthName(s.wifi.health);
  h["oled"] = s.oledPresent ? "ok" : "absent";
  char buf[768];
  serializeJson(doc, buf, sizeof(buf));
  pending_ = Pending::InFlight;
  requestSentMs_ = lastRequestMs_ = millis();
  database.set<object_t>(aClient, basePath_ + "/status", object_t(String(buf)), resultCallback, "status");
}

void FirebaseManager::sendReadings() {
  CloudSnapshot s;
  {
    Lock l(mutex_);
    s = snapshot_;
  }
  JsonDocument doc;
  doc["timestamp"] = static_cast<uint32_t>(time(nullptr));
  JsonObject ir = doc["ir"].to<JsonObject>();
  ir["score"] = s.ir.score;
  ir["signal"] = serialized(String(s.ir.signal, 1));
  ir["baseline"] = serialized(String(s.ir.baseline, 1));
  ir["z"] = serialized(String(s.ir.z, 2));
  ir["peaks"] = s.ir.peaksInWindow;
  ir["calibrated"] = s.ir.calibrated;
  ir["quality"] = qualityName(s.ir.quality);
  ir["module"] = s.ir.channel + 1;
  ir["modules"] = s.ir.channelCount;
  JsonObject th = doc["thermal"].to<JsonObject>();
  th["ambientC"] = serialized(String(s.thermal.ambientC, 2));
  th["objectC"] = serialized(String(s.thermal.objectC, 2));
  th["deltaC"] = serialized(String(s.thermal.deltaC, 2));
  th["relDeltaC"] = serialized(String(s.thermal.relDeltaC, 2));
  th["variationC"] = serialized(String(s.thermal.variationC, 2));
  th["score"] = s.thermal.score;
  th["calibrated"] = s.thermal.calibrated;
  th["quality"] = qualityName(s.thermal.quality);
  JsonObject w = doc["wifi"].to<JsonObject>();
  w["channel"] = s.wifi.channel;
  w["apCount"] = s.wifi.apCount;
  w["devicesSeen"] = s.wifi.devicesSeen;
  w["suspectCount"] = s.wifi.suspectCount;
  w["observedSec"] = serialized(String(s.wifi.observedSec, 1));
  w["busiestChannelBytesPerSecond"] = static_cast<uint32_t>(s.wifi.totalBytesPerSec);
  w["topScore"] = s.wifi.topScore;
  w["framesCaptured"] = s.wifi.framesCaptured;
  w["framesDropped"] = s.wifi.framesDropped;
  JsonObject d = doc["detection"].to<JsonObject>();
  d["physicalScore"] = s.detection.physicalScore;
  d["wirelessScore"] = s.detection.wirelessScore;
  d["physicalBand"] = bandSlug(s.detection.physicalBand);
  d["wirelessBand"] = bandSlug(s.detection.wirelessBand);
  d["quality"] = qualityName(s.detection.quality);
  d["recommendation"] = recommendationSlug(s.detection.recommendation);
  d["confidenceBasis"] = "heuristic";
  addSlugs(d["uncertainty"].to<JsonArray>(), uncertainty::toSlugs, s.detection.uncertainty);
  char buf[1400];
  serializeJson(doc, buf, sizeof(buf));
  pending_ = Pending::InFlight;
  requestSentMs_ = lastRequestMs_ = millis();
  database.set<object_t>(aClient, basePath_ + "/readings/latest", object_t(String(buf)), resultCallback, "readings");
}

size_t FirebaseManager::buildEventJson(const DetectionEvent &e, char *buf, size_t len) const {
  char id[16];
  std::snprintf(id, sizeof(id), "evt_%08lu", static_cast<unsigned long>(e.seq));
  JsonDocument doc;
  doc["eventId"] = id;
  doc["deviceId"] = deviceId_;
  if (e.epoch != 0)
    doc["timestamp"] = e.epoch;
  else
    doc["timestamp"] = nullptr;
  doc["timeSource"] = e.timeSource == 1 ? "ntp" : (e.timeSource == 2 ? "estimated_from_uptime" : "unknown");
  doc["receivedAt"][".sv"] = "timestamp";
  doc["bootId"] = e.bootId;
  doc["uptimeMs"] = e.uptimeMs;
  doc["eventType"] = eventTypeSlug(e.type);
  doc["classification"] = bandSlug(e.band);
  doc["irScore"] = e.irScore;
  doc["thermalScore"] = e.thermalScore;
  doc["thermalDeltaC"] = serialized(String(e.thermalDeltaC, 2));
  doc["wifiSuspicionScore"] = e.wifiScore;
  if (e.type != EventType::PhysicalAnomaly) {
    doc["observedTrafficBytesPerSecond"] = static_cast<uint32_t>(e.bytesPerSec);
    doc["wifiChannel"] = e.channel;
    doc["rssi"] = e.rssi;
    if (e.deviceTag[0]) doc["deviceTag"] = e.deviceTag;
    if (e.ouiVendor[0]) doc["vendorHint"] = e.ouiVendor;
    doc["summary"] = "Sustained wireless activity - source unverified";
  }
  doc["confidenceBasis"] = "heuristic";
  doc["recommendation"] = recommendationSlug(static_cast<Recommendation>(e.recommendation));
  addSlugs(doc["evidence"].to<JsonArray>(), evidence::toSlugs, e.evidence);
  addSlugs(doc["uncertainty"].to<JsonArray>(), uncertainty::toSlugs, e.uncertainty);
  return serializeJson(doc, buf, len);
}

bool FirebaseManager::sendNextEvent() {
  DetectionEvent e;
  {
    Lock l(mutex_);
    const DetectionEvent *f = queue_.front();
    if (f == nullptr) return false;
    e = *f;
  }
  fixEpoch(e);
  char buf[1200];
  if (buildEventJson(e, buf, sizeof(buf)) == 0) return false;
  char path[40];
  std::snprintf(path, sizeof(path), "/detections/evt_%08lu", static_cast<unsigned long>(e.seq));
  inFlightSeq_ = e.seq;
  pending_ = Pending::InFlight;
  requestSentMs_ = lastRequestMs_ = millis();
  // PUT to a deterministic id: a retry after an ambiguous failure overwrites, never duplicates.
  database.set<object_t>(aClient, basePath_ + path, object_t(String(buf)), resultCallback, "event");
  return true;
}

void FirebaseManager::requestSettings() {
  pending_ = Pending::InFlight;
  requestSentMs_ = lastRequestMs_ = millis();
  database.get(aClient, basePath_ + "/settings", resultCallback, false, "settings");
}

void FirebaseManager::applySettings(const char *json) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok || !doc.is<JsonObject>()) return;  // "null" = none
  DeviceSettings s;
  if (doc["irSensitivity"].is<float>()) {
    const float v = doc["irSensitivity"].as<float>();
    if (v >= 0.25f && v <= 4.0f) {
      s.hasIrSensitivity = true;
      s.irSensitivity = v;
    }
  }
  if (doc["thermalAnomalyC"].is<float>()) {
    const float v = doc["thermalAnomalyC"].as<float>();
    if (v >= 0.5f && v <= 10.0f) {
      s.hasThermalAnomalyC = true;
      s.thermalAnomalyC = v;
    }
  }
  if (doc["associationConfirmed"].is<bool>()) {
    s.hasAssociation = true;
    s.associationConfirmed = doc["associationConfirmed"].as<bool>();
  }
  if (doc["buzzerEnabled"].is<bool>()) {
    s.hasBuzzer = true;
    s.buzzerEnabled = doc["buzzerEnabled"].as<bool>();
  }
  if (settingsHandler_ != nullptr) settingsHandler_(s);
}
