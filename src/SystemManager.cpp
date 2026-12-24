#include "SystemManager.h"

#include <WiFi.h>
#include <Wire.h>
#include <esp_system.h>
#include <esp_task_wdt.h>

#include <cstdarg>
#include <cstring>
#include <ctime>

#include "SecretsConfig.h"

SystemManager *SystemManager::instance_ = nullptr;

namespace {

constexpr uint32_t kBootCalibrationMaxMs = 10000;
constexpr uint32_t kObservationTimeoutMs =
    cfg::kWifiSurveyDwellMs * (cfg::kWifiLastChannel - cfg::kWifiFirstChannel + 1) * cfg::kWifiSurveyRounds +
    cfg::kWifiFocusDwellMs * (cfg::kWifiFocusChannels + 1) + 15000;
constexpr time_t kValidEpoch = 1700000000;

class Lock {
 public:
  explicit Lock(SemaphoreHandle_t m) : m_(m) { xSemaphoreTake(m_, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(m_); }

 private:
  SemaphoreHandle_t m_;
};

const char *resetReasonName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "other watchdog";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    default: return "other";
  }
}

}  // namespace

const char *stateName(SystemState s) {
  switch (s) {
    case SystemState::Initialize: return "INITIALIZE";
    case SystemState::SensorScan: return "SENSOR_SCAN";
    case SystemState::WifiObservation: return "WIFI_OBSERVATION";
    case SystemState::LocalAnalysis: return "LOCAL_ANALYSIS";
    case SystemState::ConnectCloud: return "CONNECT_CLOUD";
    case SystemState::UploadResults: return "UPLOAD_RESULTS";
    case SystemState::ResumeScan: return "RESUME_SCAN";
    case SystemState::FindSignal: return "FIND_SIGNAL";
  }
  return "?";
}

// ---- Setup ---------------------------------------------------------------------

void SystemManager::startupLog(const char *fmt, ...) {
  char line[32];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  Serial.printf("[boot] %s\n", line);
}

void SystemManager::deriveDeviceId() {
  if (SECRET_DEVICE_ID[0] != '\0') {
    std::snprintf(deviceId_, sizeof(deviceId_), "%s", SECRET_DEVICE_ID);
    return;
  }
  const uint64_t mac = ESP.getEfuseMac();
  std::snprintf(deviceId_, sizeof(deviceId_), "HCD-%02X%02X%02X", static_cast<unsigned>((mac >> 24) & 0xFF),
                static_cast<unsigned>((mac >> 32) & 0xFF), static_cast<unsigned>((mac >> 40) & 0xFF));
}

uint32_t SystemManager::tagSalt() const {
  if (SECRET_TAG_SALT != 0) return SECRET_TAG_SALT;
  const uint64_t mac = ESP.getEfuseMac();
  return static_cast<uint32_t>(mac ^ (mac >> 32)) ^ 0x5bd1e995u;
}

void SystemManager::begin() {
  instance_ = this;
  bootMs_ = millis();
  Serial.begin(115200);
  delay(50);
  mutex_ = xSemaphoreCreateMutex();
  loopTaskHandle_ = xTaskGetCurrentTaskHandle();

  Serial.println();
  Serial.println("=== ESP32 Hidden Camera Detector ===");
  Serial.printf("reset reason: %s, SDK %s, free heap %u\n", resetReasonName(esp_reset_reason()), ESP.getSdkVersion(),
                ESP.getFreeHeap());
  Serial.println("Detection results are heuristic evidence for MANUAL inspection, not proof.");

  // Watchdog: 30 s covers the longest blocking TLS handshake; panic -> reboot.
  esp_task_wdt_init(cfg::kTaskWatchdogSec, true);
  enableLoopWDT();

  pinMode(PIN_BUTTON, INPUT_PULLUP);
  pinMode(PIN_STATUS_LED, OUTPUT);
  digitalWrite(PIN_STATUS_LED, LOW);
#if PIN_BUZZER >= 0
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
#endif

  deriveDeviceId();

  // OLED first. Absent display is not fatal.
  const uint32_t oledHz = (MLX_ENABLED && MLX_SHARE_OLED_BUS) ? cfg::kMlxI2cHz : cfg::kOledI2cHz;
  startupLog(oled_.begin(Wire, PIN_I2C_OLED_SDA, PIN_I2C_OLED_SCL, oledHz) ? "OLED ok" : "OLED absent");

#if !MLX_ENABLED
  thermal_.setNotInstalled();
  startupLog("MLX90614 off");
#else
#if MLX_SHARE_OLED_BUS
  const bool mlxOk = thermal_.begin(Wire, PIN_I2C_OLED_SDA, PIN_I2C_OLED_SCL, cfg::kMlxI2cHz);
#else
  const bool mlxOk = thermal_.begin(Wire1, PIN_I2C_MLX_SDA, PIN_I2C_MLX_SCL, cfg::kMlxI2cHz);
#endif
  startupLog(mlxOk ? "MLX90614 ok" : "MLX90614 FAIL");
#endif

  ir_.begin();
  startupLog("IR x%u %s", static_cast<unsigned>(IRDetector::kChannels), IRDetector::modeName());

  const uint32_t salt = tagSalt();
  engine_.setTagSalt(salt);
  startupLog(wifi_.begin(salt) ? "WiFi ok" : "WiFi FAIL");

  cloud_.setSettingsHandler(&SystemManager::settingsTrampoline);
  startupLog(cloud_.begin(deviceId_) ? "Cloud configured" : "Cloud disabled");
  startupLog("Calibrate: hold 1-2cm");
  startupLog("over plain surface");

  xTaskCreatePinnedToCore(sensorTaskEntry, "sensors", 4096, this, 3, &sensorTaskHandle_, 1);
  xTaskCreatePinnedToCore(wifiTaskEntry, "wifi", 6144, this, 2, &wifiTaskHandle_, 0);
  xTaskCreatePinnedToCore(uiTaskEntry, "ui", 4096, this, 1, &uiTaskHandle_, 1);

  Serial.println("Serial commands: c=calibrate n=next screen s=status w=observe now a=toggle association h=help");
  enterState(SystemState::Initialize, millis());
}

// ---- Tasks -------------------------------------------------------------------------

void SystemManager::sensorTaskEntry(void *arg) { static_cast<SystemManager *>(arg)->sensorTask(); }
void SystemManager::wifiTaskEntry(void *arg) { static_cast<SystemManager *>(arg)->wifiTask(); }
void SystemManager::uiTaskEntry(void *arg) { static_cast<SystemManager *>(arg)->uiTask(); }

void SystemManager::sensorTask() {
  esp_task_wdt_add(nullptr);
  TickType_t last = xTaskGetTickCount();
  uint32_t lastThermalMs = 0;
  for (;;) {
    const uint32_t now = millis();
    ir_.sample(now);
    if (now - lastThermalMs >= cfg::kThermalSampleIntervalMs) {
      lastThermalMs = now;
      thermal_.sample(now);
    }
    IrStatus irch[IRDetector::kChannels];
    for (size_t i = 0; i < IRDetector::kChannels; ++i) irch[i] = ir_.channelStatus(i, now);
    const IrStatus irs = IRDetector::combine(irch, IRDetector::kChannels);
    const ThermalStatus ths = thermal_.status(now);
    {
      Lock l(mutex_);
      irStatus_ = irs;
      std::memcpy(irChannels_, irch, sizeof(irChannels_));
      thermalStatus_ = ths;
    }
    esp_task_wdt_reset();
    vTaskDelayUntil(&last, pdMS_TO_TICKS(cfg::kIrSampleIntervalMs));
  }
}

void SystemManager::wifiTask() {
  esp_task_wdt_add(nullptr);
  for (;;) {
    wifi_.service(20);  // waits up to 20 ms for frames
    esp_task_wdt_reset();
  }
}

void SystemManager::uiTask() {
  esp_task_wdt_add(nullptr);
  bool lastPressed = false;
  uint32_t pressStartMs = 0;
  bool longHandled = false;
  for (;;) {
    const uint32_t now = millis();

    // Button: short press = next screen, long press = recalibrate.
    const bool pressed = digitalRead(PIN_BUTTON) == LOW;
    if (pressed && !lastPressed) {
      pressStartMs = now;
      longHandled = false;
    }
    if (pressed && !longHandled && now - pressStartMs >= cfg::kButtonLongPressMs) {
      longHandled = true;
      requestCalibration();
    }
    if (!pressed && lastPressed && !longHandled && now - pressStartMs >= 30) oled_.nextScreen();
    lastPressed = pressed;
    if (nextScreenRequested_.exchange(false)) oled_.nextScreen();

    oled_.render(uiSnapshot(), now);
    findRequested_.store(oled_.current() == Screen::Find);

    // Status LED: off / 1 Hz / 4 Hz / solid by the highest band, heartbeat when low.
    SuspicionBand band;
    {
      Lock l(mutex_);
      band = static_cast<uint8_t>(detection_.physicalBand) > static_cast<uint8_t>(detection_.wirelessBand)
                 ? detection_.physicalBand
                 : detection_.wirelessBand;
    }
    bool led;
    switch (band) {
      case SuspicionBand::Strong: led = true; break;
      case SuspicionBand::Suspicious: led = (now / 125) % 2; break;
      case SuspicionBand::Weak: led = (now / 500) % 2; break;
      default: led = (now % 3000) < 40; break;
    }
    digitalWrite(PIN_STATUS_LED, led ? HIGH : LOW);
#if PIN_BUZZER >= 0
    digitalWrite(PIN_BUZZER, static_cast<int32_t>(buzzerUntilMs_.load() - now) > 0 ? HIGH : LOW);
#endif
    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

UiSnapshot SystemManager::uiSnapshot() {
  UiSnapshot s;
  {
    Lock l(mutex_);
    s.ir = irStatus_;
    s.thermal = thermalStatus_;
    s.detection = detection_;
    s.alertActive = alertActive_;
    s.lastAlert = lastAlert_;
    if (const WifiSuspect *target = wifi::featuredSuspect(wifiSummary_)) {
      s.target = *target;
      s.hasTarget = true;
    }
    s.canFind = oled_.present() && s.hasTarget && detection_.wirelessBand >= SuspicionBand::Suspicious;
    s.wifiChecked = wifiSummary_.observedSec > 0.0f;
    s.wifiFailed = wifiSummary_.health == HealthStatus::Failed;
  }
  s.find = wifi_.findReading();
  s.booting = booting_.load();
  s.uptimeSec = (millis() - bootMs_) / 1000;
  return s;
}

CloudSnapshot SystemManager::cloudSnapshot() {
  CloudSnapshot s;
  {
    Lock l(mutex_);
    s.ir = irStatus_;
    s.thermal = thermalStatus_;
    s.wifi = wifiSummary_;
    s.detection = detection_;
  }
  s.state = stateName(static_cast<SystemState>(state_.load()));
  s.oledPresent = oled_.present();
  s.freeHeap = ESP.getFreeHeap();
  s.minFreeHeap = ESP.getMinFreeHeap();
  return s;
}

// ---- Settings / commands -------------------------------------------------------------

void SystemManager::requestCalibration() {
  Serial.println("[sys] calibration requested: aim the sensor head at a clear reference area");
  ir_.calibrate();
  thermal_.calibrate();
}

void SystemManager::settingsTrampoline(const DeviceSettings &s) {
  if (instance_ != nullptr) instance_->applySettings(s);
}

void SystemManager::applySettings(const DeviceSettings &s) {
  if (s.hasIrSensitivity) ir_.setSensitivity(s.irSensitivity);
  if (s.hasThermalAnomalyC) thermal_.setAnomalyThreshold(s.thermalAnomalyC);
  if (s.hasAssociation) engine_.setAssociationConfirmed(s.associationConfirmed);
  if (s.hasBuzzer) buzzerEnabled_.store(s.buzzerEnabled);
  Serial.printf("[sys] settings applied: irSens=%s thermal=%s assoc=%s buzzer=%s\n",
                s.hasIrSensitivity ? String(s.irSensitivity, 2).c_str() : "-",
                s.hasThermalAnomalyC ? String(s.thermalAnomalyC, 2).c_str() : "-",
                s.hasAssociation ? (s.associationConfirmed ? "on" : "off") : "-",
                s.hasBuzzer ? (s.buzzerEnabled ? "on" : "off") : "-");
}

void SystemManager::handleSerial() {
  while (Serial.available() > 0) {
    const int c = Serial.read();
    switch (c) {
      case 'c': requestCalibration(); break;
      case 'n': nextScreenRequested_.store(true); break;
      case 's': printReport(); break;
      case 'w':
        forceObservation_ = true;
        Serial.println("[sys] Wi-Fi observation will start at the next opportunity");
        break;
      case 'a':
        engine_.setAssociationConfirmed(!engine_.associationConfirmed());
        Serial.printf("[sys] physical/wireless association %s (use only after a synchronized test)\n",
                      engine_.associationConfirmed() ? "CONFIRMED" : "cleared");
        break;
      case 'h':
        Serial.println("c=calibrate n=next screen s=status w=observe now a=toggle association h=help");
        break;
      default: break;
    }
  }
}

// ---- Detection ---------------------------------------------------------------------

void SystemManager::evaluateDetection(uint32_t nowMs) {
  IrStatus irs;
  ThermalStatus ths;
  const WifiSummary ws = wifi_.getSummary();
  {
    Lock l(mutex_);
    irs = irStatus_;
    ths = thermalStatus_;
    wifiSummary_ = ws;
  }
  const DetectionResult res = engine_.evaluate(irs, ths, ws, nowMs);
  DetectionEvent events[3];
  const size_t n = engine_.collectEvents(res, irs, ths, ws, nowMs, events, 3);
  {
    Lock l(mutex_);
    detection_ = res;
  }
  for (size_t i = 0; i < n; ++i) {
    const DetectionEvent stored = cloud_.enqueueEvent(events[i]);
    {
      Lock l(mutex_);
      lastAlert_ = stored;
      alertActive_ = true;
      lastAlertMs_ = nowMs;
    }
    if (buzzerEnabled_.load()) buzzerUntilMs_.store(nowMs + 150);
    const char *ev[12];
    const size_t ne = evidence::toSlugs(stored.evidence, ev, 12);
    Serial.printf("[ALERT] #%lu %s: %s (phys %u, wifi %u)", static_cast<unsigned long>(stored.seq),
                  eventTypeSlug(stored.type), bandName(stored.band), res.physicalScore, res.wirelessScore);
    for (size_t k = 0; k < ne; ++k) Serial.printf(" %s", ev[k]);
    Serial.println();
    if (stored.type != EventType::PhysicalAnomaly)
      Serial.println((stored.evidence & evidence::kWifiSustainedData)
                         ? "[ALERT]   Sustained wireless activity - source unverified. Check router client list / power-cycle test."
                         : "[ALERT]   Wireless device to check - source unverified. Search the room and check the router client list.");
    Serial.printf("[ALERT]   Recommended: %s\n", recommendationText(res.recommendation));
  }
}

// ---- State machine -----------------------------------------------------------------

void SystemManager::enterState(SystemState s, uint32_t nowMs) {
  state_.store(static_cast<uint8_t>(s));
  stateEnteredMs_ = nowMs;
  Serial.printf("[state] -> %s\n", stateName(s));

  switch (s) {
    case SystemState::SensorScan:
      ++cycles_;
      wifi_.scanNetworks();  // passive AP scan while sensors keep sampling
      break;
    case SystemState::WifiObservation:
      if (WiFi.status() == WL_CONNECTED) WiFi.disconnect();
      wifi_.startObservation();
      break;
    case SystemState::ConnectCloud:
      if (!cloud_.configured() || !cloud_.retryDue(nowMs)) {
        enterState(SystemState::ResumeScan, nowMs);
        return;
      }
      WiFi.begin(SECRET_WIFI_SSID, SECRET_WIFI_PASSWORD);
      connectPhase_ = ConnectPhase::Associating;
      connectPhaseMs_ = nowMs;
      break;
    case SystemState::UploadResults:
      cloud_.setSnapshot(cloudSnapshot());
      cloud_.startSession(nowMs);
      break;
    case SystemState::FindSignal:
      WiFi.disconnect();
      cloud_.setWifiConnected(false);
      findStarted_ = false;
      break;
    case SystemState::ResumeScan:
      WiFi.disconnect();  // frees the radio for the next observation window
      cloud_.setWifiConnected(false);
      break;
    default:
      break;
  }
}

void SystemManager::reinitWifi() {
  Serial.println("[wifi] re-initialising Wi-Fi driver after repeated failures");
  wifi_.stopMonitoring();
  WiFi.mode(WIFI_OFF);
  delay(100);
  wifi_.begin(tagSalt());
  observationFailures_ = 0;
}

void SystemManager::serviceState(uint32_t nowMs) {
  const SystemState s = static_cast<SystemState>(state_.load());
  const uint32_t inState = nowMs - stateEnteredMs_;

  if (findRequested_.load() && s != SystemState::FindSignal && s != SystemState::Initialize) {
    if (s == SystemState::UploadResults) cloud_.endSession();  // unsent events stay queued
    enterState(SystemState::FindSignal, nowMs);
    return;
  }

  switch (s) {
    case SystemState::Initialize: {
      bool done;
      {
        Lock l(mutex_);
        const bool irDone = !irStatus_.calibrating && irStatus_.calibrated;
        const bool thDone = thermalStatus_.health == HealthStatus::Failed ||
                            thermalStatus_.health == HealthStatus::NotInstalled || thermalStatus_.calibrated;
        done = (irDone && thDone) || inState > kBootCalibrationMaxMs;
      }
      if (done) {
        booting_.store(false);
        Serial.println("[sys] boot calibration finished");
        enterState(SystemState::SensorScan, nowMs);
      }
      break;
    }

    case SystemState::SensorScan:
      if (wifi_.serviceScan() && (inState >= cfg::kSensorScanPhaseMs || forceObservation_)) {
        forceObservation_ = false;
        enterState(SystemState::WifiObservation, nowMs);
      }
      break;

    case SystemState::WifiObservation:
      if (!wifi_.observationActive()) {
        const WifiSummary ws = wifi_.getSummary();
        if (ws.health != HealthStatus::Ok) ++observationFailures_;
        else observationFailures_ = 0;
        enterState(SystemState::LocalAnalysis, nowMs);
      } else if (inState > kObservationTimeoutMs) {
        Serial.println("[wifi] observation timeout, aborting");
        wifi_.abortObservation();
        ++observationFailures_;
        enterState(SystemState::LocalAnalysis, nowMs);
      }
      break;

    case SystemState::LocalAnalysis:
      evaluateDetection(nowMs);  // fresh Wi-Fi summary -> wireless events
      printReport();
      enterState(SystemState::ConnectCloud, nowMs);
      break;

    case SystemState::ConnectCloud:
      if (connectPhase_ == ConnectPhase::Associating) {
        if (WiFi.status() == WL_CONNECTED) {
          cloud_.setWifiConnected(true);
          Serial.printf("[net] connected, IP %s, ch %d, RSSI %d dBm\n", WiFi.localIP().toString().c_str(),
                        WiFi.channel(), WiFi.RSSI());
          if (!ntpConfigured_) {
            configTime(0, 0, cfg::kNtpServer1, cfg::kNtpServer2);  // UTC; SNTP keeps syncing
            ntpConfigured_ = true;
          }
          connectPhase_ = ConnectPhase::Ntp;
          connectPhaseMs_ = nowMs;
        } else if (nowMs - connectPhaseMs_ > cfg::kWifiConnectTimeoutMs) {
          cloud_.noteConnectFailure(nowMs, "wifi connect timeout");
          enterState(SystemState::ResumeScan, nowMs);
        }
      } else {
        // TLS certificate validity checks need a correct clock.
        if (time(nullptr) >= kValidEpoch) {
          enterState(SystemState::UploadResults, nowMs);
        } else if (nowMs - connectPhaseMs_ > cfg::kNtpTimeoutMs) {
          cloud_.noteConnectFailure(nowMs, "ntp timeout");
          enterState(SystemState::ResumeScan, nowMs);
        }
      }
      break;

    case SystemState::UploadResults:
      cloud_.loop(nowMs);
      if (WiFi.status() != WL_CONNECTED && !cloud_.sessionDone()) {
        cloud_.noteConnectFailure(nowMs, "wifi lost during upload");
      }
      if (cloud_.sessionDone()) {
        cloud_.endSession();
        enterState(SystemState::ResumeScan, nowMs);
      } else if (inState > cfg::kUploadPhaseMaxMs) {
        cloud_.noteConnectFailure(nowMs, "upload phase timeout");
        cloud_.endSession();
        enterState(SystemState::ResumeScan, nowMs);
      }
      break;

    case SystemState::ResumeScan:
      if (observationFailures_ >= 3) reinitWifi();
      enterState(SystemState::SensorScan, nowMs);
      break;

    case SystemState::FindSignal:
      if (!findRequested_.load()) {
        wifi_.stopFind();
        wifi_.abortObservation();
        // Wait for the radio: a new network scan cannot start while it sniffs.
        if (!wifi_.monitoring()) enterState(SystemState::ResumeScan, nowMs);
      } else if (!findStarted_ && wifi_.serviceScan() && WiFi.status() != WL_CONNECTED) {
        // The radio is free: search for the device the screen is talking about.
        WifiSuspect target;
        {
          Lock l(mutex_);
          if (const WifiSuspect *t = wifi::featuredSuspect(wifiSummary_)) target = *t;
        }
        wifi_.startFind(target.mac, target.channel);
        findStarted_ = true;
      }
      break;
  }
}

// ---- Loop --------------------------------------------------------------------------

void SystemManager::loop() {
  const uint32_t now = millis();
  handleSerial();
  serviceState(now);
  if (!booting_.load() && now - lastEvalMs_ >= cfg::kEngineEvalIntervalMs) {
    lastEvalMs_ = now;
    evaluateDetection(now);
  }
  {
    Lock l(mutex_);
    if (alertActive_ && now - lastAlertMs_ > cfg::kAlertScreenHoldMs) alertActive_ = false;
  }
  if (now - lastDiagMs_ >= cfg::kDiagnosticsIntervalMs) {
    lastDiagMs_ = now;
    printDiagnostics(now);
  }
  delay(5);  // yield; loop WDT is fed by the Arduino core after each iteration
}

void SystemManager::printReport() {
  IrStatus irs;
  IrStatus irch[IRDetector::kChannels];
  ThermalStatus ths;
  WifiSummary ws;
  DetectionResult det;
  {
    Lock l(mutex_);
    irs = irStatus_;
    std::memcpy(irch, irChannels_, sizeof(irch));
    ths = thermalStatus_;
    ws = wifiSummary_;
    det = detection_;
  }
  Serial.println("---------------- detection report ----------------");
  Serial.printf("IR      : score %3u  raw %d  signal %.1f  base %.1f  noise %.1f  z %.1f  peaks %u  [%s, %s]",
                irs.score, irs.raw, irs.signal, irs.baseline, irs.noise, irs.z, irs.peaksInWindow,
                healthName(irs.health), qualityName(irs.quality));
  if (IRDetector::kChannels > 1) Serial.printf("  strongest: module %u", irs.channel + 1u);
  Serial.println();
  for (size_t i = 0; IRDetector::kChannels > 1 && i < IRDetector::kChannels; ++i) {
    const IrStatus &c = irch[i];
    Serial.printf("          #%u score %3u  raw %4d  base %.1f  noise %.1f  z %+.1f  peaks %u  [%s, %s%s]\n",
                  static_cast<unsigned>(i + 1), c.score, c.raw, c.baseline, c.noise, c.z, c.peaksInWindow,
                  healthName(c.health), qualityName(c.quality), c.calibrating ? ", calibrating" : "");
  }
  Serial.printf("Thermal : score %3u  Ta %.2f C  To %.2f C  delta %+.2f  rel %+.2f  var %.2f  hot %u  err %lu [%s, %s]\n",
                ths.score, ths.ambientC, ths.objectC, ths.deltaC, ths.relDeltaC, ths.variationC,
                ths.anomaliesInWindow, static_cast<unsigned long>(ths.readErrors), healthName(ths.health),
                qualityName(ths.quality));
  Serial.printf("Wi-Fi   : top %3u  APs %u  devices %u  suspects %u  observed %.0f s  frames %lu (+%lu dropped)\n",
                ws.topScore, ws.apCount, ws.devicesSeen, ws.suspectCount, ws.observedSec,
                static_cast<unsigned long>(ws.framesCaptured), static_cast<unsigned long>(ws.framesDropped));
  for (size_t i = 0; i < ws.reportedSuspects; ++i) {
    const WifiSuspect &w = ws.suspects[i];
    char tag[9];
    engine_.makeDeviceTag(w.mac, tag);
    Serial.printf("          #%u tag %s ch%u %d dBm score %u sessions %u  %.0f B/s cont %.2f up %.2f %s\n",
                  static_cast<unsigned>(i + 1), tag, w.channel, w.rssi, w.score, w.sessions, w.bytesPerSec,
                  w.continuity, w.upstreamRatio, w.vendor ? w.vendor : "");
  }
  if (ws.topScore >= cfg::kBandSuspicious)
    Serial.println("          => Wireless device to check - source unverified");
  Serial.printf("Result  : physical %u (%s)  wireless %u (%s)  quality %s  association %s\n", det.physicalScore,
                bandName(det.physicalBand), det.wirelessScore, bandName(det.wirelessBand), qualityName(det.quality),
                det.associationConfirmed ? "confirmed" : "not established");
  const char *unc[16];
  const size_t nu = uncertainty::toSlugs(det.uncertainty, unc, 16);
  Serial.print("Uncert. :");
  for (size_t i = 0; i < nu; ++i) Serial.printf(" %s", unc[i]);
  Serial.printf("\nAction  : %s\n", recommendationText(det.recommendation));
  Serial.println("---------------------------------------------------");
}

void SystemManager::printDiagnostics(uint32_t nowMs) {
  const CloudStatus c = cloud_.status();
  Serial.printf(
      "[diag] up %lus state %s cycle %lu | heap %u min %u maxblk %u | stack free: sens %u wifi %u ui %u loop %u | "
      "frames %lu drop %lu qHW %u | oled %s %lu draws %luus | cloud q%u ok%lu err%lu lat %lums\n",
      static_cast<unsigned long>((nowMs - bootMs_) / 1000), stateName(static_cast<SystemState>(state_.load())),
      static_cast<unsigned long>(cycles_), ESP.getFreeHeap(), ESP.getMinFreeHeap(), ESP.getMaxAllocHeap(),
      sensorTaskHandle_ ? uxTaskGetStackHighWaterMark(sensorTaskHandle_) : 0,
      wifiTaskHandle_ ? uxTaskGetStackHighWaterMark(wifiTaskHandle_) : 0,
      uiTaskHandle_ ? uxTaskGetStackHighWaterMark(uiTaskHandle_) : 0, uxTaskGetStackHighWaterMark(nullptr),
      static_cast<unsigned long>(wifi_.framesCaptured()), static_cast<unsigned long>(wifi_.framesDropped()),
      static_cast<unsigned>(wifi_.queueHighWater()), oled_.present() ? "ok" : "absent",
      static_cast<unsigned long>(oled_.redraws()), static_cast<unsigned long>(oled_.lastDrawUs()), c.queueDepth,
      static_cast<unsigned long>(c.uploadsOk), static_cast<unsigned long>(c.uploadsFailed),
      static_cast<unsigned long>(c.lastLatencyMs));
}
