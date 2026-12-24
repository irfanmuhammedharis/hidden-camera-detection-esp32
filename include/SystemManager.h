// Top-level orchestration: FreeRTOS tasks, shared state, the radio/cloud
// state machine, user input and diagnostics.
//
// Tasks (all registered with the 30 s task watchdog)
//   sensors  core 1 prio 3  IR @ 50 Hz, MLX90614 @ 4 Hz      (never blocks on network)
//   wifi     core 0 prio 2  frame-queue drain + traffic statistics + channel plan
//   ui       core 1 prio 1  OLED, button, status LED, buzzer
//   loop     core 1 prio 1  state machine, detection engine, Firebase, serial console
//
// State machine (single 2.4 GHz radio):
//   INITIALIZE -> SENSOR_SCAN -> WIFI_OBSERVATION -> LOCAL_ANALYSIS
//              -> CONNECT_CLOUD -> UPLOAD_RESULTS -> RESUME_SCAN -> SENSOR_SCAN ...
// The find screen interrupts any state with FIND_SIGNAL, then RESUME_SCAN.
// IR and thermal sampling continue in every state.
#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <atomic>

#include "DetectionEngine.h"
#include "FirebaseManager.h"
#include "IRDetector.h"
#include "OLEDManager.h"
#include "SensorTypes.h"
#include "ThermalDetector.h"
#include "WiFiDetector.h"

enum class SystemState : uint8_t {
  Initialize = 0,
  SensorScan,
  WifiObservation,
  LocalAnalysis,
  ConnectCloud,
  UploadResults,
  ResumeScan,
  FindSignal,
};
const char *stateName(SystemState s);

class SystemManager {
 public:
  void begin();
  void loop();

 private:
  enum class ConnectPhase : uint8_t { Associating, Ntp };

  static void sensorTaskEntry(void *arg);
  static void wifiTaskEntry(void *arg);
  static void uiTaskEntry(void *arg);
  static void settingsTrampoline(const DeviceSettings &s);
  void sensorTask();
  void wifiTask();
  void uiTask();

  void enterState(SystemState s, uint32_t nowMs);
  void serviceState(uint32_t nowMs);
  void evaluateDetection(uint32_t nowMs);
  void handleSerial();
  void printDiagnostics(uint32_t nowMs);
  void printReport();
  void startupLog(const char *fmt, ...);
  void requestCalibration();
  void applySettings(const DeviceSettings &s);
  void reinitWifi();
  void deriveDeviceId();
  uint32_t tagSalt() const;

  UiSnapshot uiSnapshot();
  CloudSnapshot cloudSnapshot();

  static SystemManager *instance_;

  IRDetector ir_;
  ThermalDetector thermal_;
  WiFiDetector wifi_;
  OLEDManager oled_;
  FirebaseManager cloud_;
  DetectionEngine engine_;

  SemaphoreHandle_t mutex_ = nullptr;
  // ---- shared (mutex_) ----
  IrStatus irStatus_;
  IrStatus irChannels_[IRDetector::kChannels];
  ThermalStatus thermalStatus_;
  WifiSummary wifiSummary_;
  DetectionResult detection_;
  DetectionEvent lastAlert_;
  bool alertActive_ = false;
  uint32_t lastAlertMs_ = 0;
  // --------------------------

  std::atomic<bool> booting_{true};
  std::atomic<bool> buzzerEnabled_{true};
  std::atomic<uint32_t> buzzerUntilMs_{0};
  std::atomic<uint8_t> state_{static_cast<uint8_t>(SystemState::Initialize)};
  std::atomic<bool> nextScreenRequested_{false};
  std::atomic<bool> findRequested_{false};  // the find screen is showing

  TaskHandle_t sensorTaskHandle_ = nullptr;
  TaskHandle_t wifiTaskHandle_ = nullptr;
  TaskHandle_t uiTaskHandle_ = nullptr;
  TaskHandle_t loopTaskHandle_ = nullptr;

  char deviceId_[24] = {0};
  uint32_t stateEnteredMs_ = 0;
  uint32_t lastEvalMs_ = 0;
  uint32_t lastDiagMs_ = 0;
  uint32_t bootMs_ = 0;
  ConnectPhase connectPhase_ = ConnectPhase::Associating;
  uint32_t connectPhaseMs_ = 0;
  uint8_t observationFailures_ = 0;
  bool ntpConfigured_ = false;
  bool forceObservation_ = false;
  uint32_t cycles_ = 0;
  bool findStarted_ = false;
};
