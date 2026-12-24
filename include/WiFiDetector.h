// Passive Wi-Fi observation (2.4 GHz only).
//
// Execution contexts
//   Wi-Fi driver task : promiscuous callback -> parse 24-byte MAC header ->
//                       xQueueSend (non-blocking; drops are counted)
//   analysis task     : service() drains the queue into TrafficAnalyzer,
//                       advances statistics and the channel plan
//   control task      : scanNetworks()/serviceScan(), startObservation(),
//                       getSummary() - all guarded by a mutex
//
// Channel plan per observation cycle
//   1. survey : hop channels first..last, kWifiSurveyDwellMs each, R rounds,
//               counting data bytes per channel
//   2. focus  : the kWifiFocusChannels busiest channels (a channel hosting a
//               camera-like SSID is always included) get kWifiFocusDwellMs
//               each; one TrafficAnalyzer session per focus channel
//   3. done   : promiscuous mode off, merged summary published
//
// The station interface must NOT be connected while observing: the ESP32 has
// one radio and cannot leave the AP's channel while associated.
#pragma once

#include <Arduino.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>

#include <atomic>

#include "AppConfig.h"
#include "SensorTypes.h"
#include "TrafficAnalyzer.h"

struct AccessPointInfo {
  char ssid[33];
  uint8_t bssid[6];
  uint8_t channel;
  int8_t rssi;
  uint8_t auth;  // wifi_auth_mode_t
  uint32_t seenMs;
  bool cameraLikeSsid;
};

class WiFiDetector {
 public:
  static constexpr size_t kMaxAps = 32;

  bool begin(uint32_t tagSalt);

  // Access-point discovery (passive scan, async). Call from the control task.
  bool scanNetworks();
  bool serviceScan();  // true once results are stored (or scan failed)
  size_t getAccessPoints(AccessPointInfo *out, size_t maxOut) const;

  // Promiscuous monitoring primitives.
  bool startMonitoring(uint8_t channel);
  void stopMonitoring();
  bool setChannel(uint8_t channel);

  // Observation cycle (control task starts it, analysis task runs it).
  void startObservation();
  bool observationActive() const { return obsActive_.load(); }
  void abortObservation();

  // Signal finder (control task). Listens on one channel for one transmitter
  // until stopFind(); the station must not be connected.
  void startFind(const uint8_t mac[6], uint8_t channel);
  void stopFind();
  bool monitoring() const { return monitoring_.load(); }  // the radio is still sniffing
  wifi::FinderReading findReading() const;

  // Analysis task entry point; returns quickly (waits <= waitMs for frames).
  void service(uint32_t waitMs);
  size_t processFrameMetadata(uint32_t waitMs);
  void updateTrafficStatistics(uint32_t nowMs);

  WifiSummary getSummary() const;  // last completed cycle (or live during focus)
  size_t getObservedDevices(WifiSuspect *out, size_t maxOut) const;
  uint8_t calculateTrafficSuspicion() const;

  uint32_t framesCaptured() const { return captured_.load(); }
  uint32_t framesDropped() const { return dropped_.load(); }
  UBaseType_t queueHighWater() const { return queueHighWater_; }

 private:
  enum class Phase : uint8_t { Idle, Survey, Focus, Find };

  static void promiscuousCallback(void *buf, wifi_promiscuous_pkt_type_t type);
  void planFocusChannels();
  void beginFocus(size_t idx, uint32_t nowMs);
  void finishFocus(uint32_t nowMs);
  void finishObservation(uint32_t nowMs);
  void mergeReports(const wifi::DeviceReport *reports, size_t n, uint8_t channel);
  void toSuspect(const wifi::DeviceReport &r, uint8_t channel, WifiSuspect &out) const;
  void logFeatures(const wifi::DeviceReport &r, uint8_t channel) const;
  void publishLive(uint32_t nowMs);
  void tagFor(const uint8_t *mac, char out[9]) const;

  static WiFiDetector *instance_;
  static QueueHandle_t queue_;
  static std::atomic<uint32_t> captured_;
  static std::atomic<uint32_t> dropped_;

  mutable SemaphoreHandle_t mutex_ = nullptr;
  wifi::TrafficAnalyzer analyzer_;
  uint32_t salt_ = 0;
  std::atomic<bool> monitoring_{false};
  wifi::CameraWatch watch_;  // analysis task
  UBaseType_t queueHighWater_ = 0;

  // AP table (mutex)
  AccessPointInfo aps_[kMaxAps] = {};
  size_t apCount_ = 0;
  bool scanRunning_ = false;
  uint32_t scanStartMs_ = 0;

  // Observation plan (analysis task, start flag atomic)
  std::atomic<bool> obsRequested_{false};
  std::atomic<bool> obsAbort_{false};
  std::atomic<bool> obsActive_{false};
  Phase phase_ = Phase::Idle;
  uint8_t surveyChannel_ = 0;
  uint8_t surveyRound_ = 0;
  uint32_t dwellStartMs_ = 0;
  uint32_t surveyBytes_[15] = {0};
  uint32_t surveyFrames_[15] = {0};
  uint8_t focusChannels_[cfg::kWifiFocusChannels + 1] = {0};
  size_t focusCount_ = 0;
  size_t focusIdx_ = 0;
  uint32_t lastLiveMs_ = 0;
  uint32_t cycleCapturedStart_ = 0;
  uint32_t cycleDroppedStart_ = 0;
  float cycleObservedSec_ = 0;
  uint16_t cycleDevices_ = 0;
  float cycleMaxBps_ = 0;
  uint32_t cycleUncertainty_ = 0;
  WifiSuspect cycleSuspects_[kMaxReportedSuspects];
  size_t cycleSuspectCount_ = 0;
  bool featureHeaderPrinted_ = false;

  // Signal finder: target set by the control task before findWanted_
  std::atomic<bool> findWanted_{false};
  uint8_t findMac_[6] = {0};
  uint8_t findChannel_ = 1;
  wifi::SignalFinder finder_;  // mutex

  // Published summaries (mutex)
  WifiSummary summary_;
};
