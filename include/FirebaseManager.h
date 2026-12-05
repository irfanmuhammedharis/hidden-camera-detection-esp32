// Firebase Realtime Database synchronisation (FirebaseClient 2.2.x).
//
// Security
//   - TLS with certificate verification against the pinned Google roots in
//     RootCA.h (no setInsecure()).
//   - Device signs in with its own email/password Firebase Auth account; the
//     database rules (firebase/database.rules.json) restrict it to
//     /users/{owner}/devices/{deviceId}.
//   - Observed MAC addresses are uploaded only as salted pseudonymous tags.
//
// Reliability
//   - Events are queued in RAM and persisted to NVS, so they survive reboots
//     and offline periods (bounded queue, oldest dropped first).
//   - Event ids are derived from a persisted sequence number and written with
//     PUT, so a retried upload overwrites rather than duplicates.
//   - Failures back off exponentially (base 5 s, cap 10 min, +jitter).
//   - One request in flight at a time, kUploadMinIntervalMs between requests.
//
// Threading: everything except enqueueEvent()/status() must be called from
// the control (Arduino loop) task, which also runs the FirebaseClient loop.
#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "AppConfig.h"
#include "EventQueue.h"
#include "SensorTypes.h"

class AsyncResult;  // FirebaseClient

struct CloudStatus {
  bool configured = false;
  bool wifiConnected = false;
  bool authenticated = false;
  bool lastSyncOk = false;
  uint32_t lastSyncEpoch = 0;
  uint16_t queueDepth = 0;
  uint32_t uploadsOk = 0;
  uint32_t uploadsFailed = 0;
  uint32_t droppedEvents = 0;
  uint16_t consecutiveFailures = 0;
  uint32_t retryInSec = 0;
  uint32_t lastLatencyMs = 0;
  int lastErrorCode = 0;
  char lastError[48] = {0};
};

struct DeviceSettings {
  bool hasIrSensitivity = false;
  float irSensitivity = 1.0f;          // 0.25 .. 4
  bool hasThermalAnomalyC = false;
  float thermalAnomalyC = cfg::kThermalAnomalyC;  // 0.5 .. 10
  bool hasAssociation = false;
  bool associationConfirmed = false;
  bool hasBuzzer = false;
  bool buzzerEnabled = true;
};

// Everything the cloud needs from the rest of the system for one sync.
struct CloudSnapshot {
  IrStatus ir;
  ThermalStatus thermal;
  WifiSummary wifi;
  DetectionResult detection;
  const char *state = "";
  bool oledPresent = false;
  uint32_t freeHeap = 0;
  uint32_t minFreeHeap = 0;
};

class FirebaseManager {
 public:
  using SettingsHandler = void (*)(const DeviceSettings &);

  bool begin(const char *deviceId);
  bool configured() const { return configured_; }
  const char *deviceId() const { return deviceId_; }
  uint32_t bootId() const { return bootId_; }

  // Assigns seq / epoch, persists, returns the stored copy.
  DetectionEvent enqueueEvent(const DetectionEvent &e);

  void setSettingsHandler(SettingsHandler h) { settingsHandler_ = h; }
  void setSnapshot(const CloudSnapshot &s);

  bool retryDue(uint32_t nowMs) const;
  void noteConnectFailure(uint32_t nowMs, const char *why);
  void setWifiConnected(bool c);

  // Upload session (control task). startSession() requires Wi-Fi + valid time.
  void startSession(uint32_t nowMs);
  void loop(uint32_t nowMs);
  bool sessionDone() const { return step_ == Step::Done || step_ == Step::Idle; }
  void endSession();

  CloudStatus status() const;

 private:
  enum class Step : uint8_t { Idle, WaitAuth, Status, Readings, Events, Settings, Done };
  enum class Pending : uint8_t { None, InFlight, Ok, Failed };

  static void resultCallback(AsyncResult &r);
  void handleResult(AsyncResult &r);
  void advance(Step next);
  void sendStatus();
  void sendReadings();
  bool sendNextEvent();
  void requestSettings();
  void applySettings(const char *json);
  void fail(uint32_t nowMs, int code, const char *msg);
  void succeedSession(uint32_t nowMs);
  void persistQueue();
  void loadQueue();
  void fixEpoch(DetectionEvent &e) const;
  size_t buildEventJson(const DetectionEvent &e, char *buf, size_t len) const;

  static FirebaseManager *instance_;
  mutable SemaphoreHandle_t mutex_ = nullptr;
  bool configured_ = false;
  bool appInitialised_ = false;
  char deviceId_[24] = {0};
  uint32_t bootId_ = 0;
  uint32_t nextSeq_ = 1;
  EventQueue<DetectionEvent, cfg::kEventQueueCapacity> queue_;
  CloudSnapshot snapshot_;
  CloudStatus status_;
  SettingsHandler settingsHandler_ = nullptr;

  Step step_ = Step::Idle;
  Pending pending_ = Pending::None;
  uint32_t stepStartMs_ = 0;
  uint32_t lastRequestMs_ = 0;
  uint32_t requestSentMs_ = 0;
  uint32_t inFlightSeq_ = 0;
  uint8_t eventsThisSession_ = 0;
  bool stepSent_ = false;
  uint32_t nextRetryMs_ = 0;
  uint32_t rejectedEvents_ = 0;
  String basePath_;
};
