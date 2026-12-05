#include "OLEDManager.h"

#include <U8g2lib.h>

#include <cstring>

namespace {

#if defined(OLED_CONTROLLER_SH1106) && OLED_CONTROLLER_SH1106
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
#else
U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
#endif

constexpr uint32_t kProbeIntervalMs = 5000;

const char *trafficLevel(float bps) {
  if (bps < 5000.0f) return "LOW";
  if (bps < 50000.0f) return "MED";
  return "HIGH";
}

const char *shortBand(SuspicionBand b) {
  switch (b) {
    case SuspicionBand::Weak: return "WEAK";
    case SuspicionBand::Suspicious: return "SUSP";
    case SuspicionBand::Strong: return "STRONG";
    default: return "LOW";
  }
}

}  // namespace

bool OLEDManager::begin(TwoWire &wire, int sda, int scl, uint32_t hz) {
  wire_ = &wire;
  wire_->begin(sda, scl, hz);
  wire_->setTimeOut(cfg::kI2cTimeoutMs);
  u8g2.setI2CAddress(OLED_I2C_ADDRESS << 1);
  u8g2.setBusClock(hz);
  probe();
  return present_;
}

bool OLEDManager::probe() {
  wire_->beginTransmission(OLED_I2C_ADDRESS);
  const bool ack = wire_->endTransmission() == 0;
  if (ack && !present_) {
    u8g2.begin();  // (re)initialise controller after power-up or re-connection
    u8g2.setContrast(200);
    initialised_ = true;
    force_ = true;
  }
  if (!ack && present_) Serial.println("[oled] display lost, continuing headless");
  if (ack && !present_) Serial.println("[oled] display detected");
  present_ = ack;
  return ack;
}

void OLEDManager::nextScreen() {
  uint8_t next = static_cast<uint8_t>(screen_) + 1;
  if (next == static_cast<uint8_t>(Screen::Alert) && !alertShown_) ++next;  // alert only while active
  if (next >= static_cast<uint8_t>(Screen::Count)) next = static_cast<uint8_t>(Screen::Dashboard);
  requested_ = static_cast<Screen>(next);
}

void OLEDManager::compose(const UiSnapshot &s, uint32_t nowMs) {
  // New alert: switch to the alert screen for kAlertScreenHoldMs.
  if (s.alertActive && s.lastAlert.seq != lastAlertSeq_) {
    lastAlertSeq_ = s.lastAlert.seq;
    if (screen_ != Screen::Alert) beforeAlert_ = screen_;
    screen_ = Screen::Alert;
    alertShown_ = true;
    alertShownMs_ = nowMs;
  }
  if (alertShown_ && screen_ == Screen::Alert && nowMs - alertShownMs_ > cfg::kAlertScreenHoldMs) {
    screen_ = beforeAlert_;
    alertShown_ = false;
  }
  if (requested_ != Screen::Count) {
    screen_ = requested_;
    requested_ = Screen::Count;
  }
  if (s.booting) screen_ = Screen::Startup;
  else if (screen_ == Screen::Startup) screen_ = Screen::Dashboard;

  std::memset(lines_, 0, sizeof(lines_));
  header_ = true;
  char *L0 = lines_[0], *L1 = lines_[1], *L2 = lines_[2], *L3 = lines_[3], *L4 = lines_[4];
  const size_t n = sizeof(lines_[0]);

  switch (screen_) {
    case Screen::Startup:
      std::snprintf(L0, n, "CAMERA DETECTOR");
      std::snprintf(L1, n, "Initializing...");
      for (int i = 0; i < 3; ++i) std::snprintf(lines_[2 + i], n, "%s", s.startupLines[i]);
      break;

    case Screen::Dashboard: {
      header_ = false;
      if (s.ir.health == HealthStatus::Failed || s.ir.health == HealthStatus::NotInstalled)
        std::snprintf(L0, n, "IR: --");
      else if (s.ir.calibrating)
        std::snprintf(L0, n, "IR: CALIBRATING");
      else if (s.ir.channelCount > 1)
        std::snprintf(L0, n, "IR%u: %u  z%+.1f", s.ir.channel + 1u, s.ir.score, s.ir.z);
      else
        std::snprintf(L0, n, "IR: %u  z%+.1f", s.ir.score, s.ir.z);
      if (s.thermal.health == HealthStatus::NotInstalled)
        std::snprintf(L1, n, "TEMP: OFF");
      else if (s.thermal.health == HealthStatus::Failed)
        std::snprintf(L1, n, "TEMP: SENSOR FAIL");
      else if (s.thermal.calibrating)
        std::snprintf(L1, n, "TEMP: CALIBRATING");
      else
        std::snprintf(L1, n, "TEMP: %+.1f C (%u)", s.thermal.relDeltaC, s.thermal.score);
      std::snprintf(L2, n, "WIFI: %u DEV  %u", s.wifi.devicesSeen, s.wifi.topScore);
      std::snprintf(L3, n, "STATUS: %s", s.stateName);
      std::snprintf(L4, n, "PHY:%s WL:%s", shortBand(s.detection.physicalBand), shortBand(s.detection.wirelessBand));
      break;
    }

    case Screen::WifiMonitor:
      std::snprintf(L0, n, "WIFI MONITOR");
      std::snprintf(L1, n, "CH: %u  DEV: %u", s.wifi.channel, s.wifi.devicesSeen);
      std::snprintf(L2, n, "TRAFFIC: %s", trafficLevel(s.wifi.totalBytesPerSec));
      std::snprintf(L3, n, "SUSPECT: %u", s.wifi.suspectCount);
      if (s.wifi.monitoring)
        std::snprintf(L4, n, "listening...");
      else
        std::snprintf(L4, n, "APs:%u drop:%lu", s.wifi.apCount, static_cast<unsigned long>(s.wifi.framesDropped));
      break;

    case Screen::Alert: {
      const DetectionEvent &e = s.lastAlert;
      std::snprintf(L0, n, "%s", e.band == SuspicionBand::Strong ? "STRONG ANOMALY" : "SUSPICIOUS");
      if (e.type == EventType::WifiActivityAnomaly)
        std::snprintf(L1, n, "WIFI ACTIVITY");
      else if (e.type == EventType::CombinedAnomaly)
        std::snprintf(L1, n, "IR/HEAT + WIFI");
      else
        std::snprintf(L1, n, "%s", e.irScore >= e.thermalScore ? "IR REFLECTION" : "HEAT SOURCE");
      std::snprintf(L2, n, "CHECK SOURCE");
      if (e.type == EventType::WifiActivityAnomaly)
        std::snprintf(L3, n, "ch%u %.0fkB/s", e.channel, e.bytesPerSec / 1000.0f);
      else
        std::snprintf(L3, n, "IR %u  T %+.1fC", e.irScore, e.thermalDeltaC);
      std::snprintf(L4, n, "source unverified");
      break;
    }

    case Screen::Cloud: {
      const CloudStatus &c = s.cloud;
      std::snprintf(L0, n, "CLOUD: %s", !c.configured ? "DISABLED" : (c.wifiConnected ? "ONLINE" : "OFFLINE"));
      std::snprintf(L1, n, "SYNC: %s", c.uploadsOk == 0 && c.uploadsFailed == 0 ? "PENDING"
                                         : (c.lastSyncOk ? "SUCCESS" : "FAILED"));
      std::snprintf(L2, n, "QUEUE: %u", c.queueDepth);
      if (c.consecutiveFailures > 0)
        std::snprintf(L3, n, "RETRY IN %lus", static_cast<unsigned long>(c.retryInSec));
      else
        std::snprintf(L3, n, "OK:%lu ERR:%lu", static_cast<unsigned long>(c.uploadsOk),
                      static_cast<unsigned long>(c.uploadsFailed));
      std::snprintf(L4, n, "%.21s", c.lastError);
      break;
    }

    case Screen::System:
    default:
      std::snprintf(L0, n, "SYSTEM");
      std::snprintf(L1, n, "UP: %lus", static_cast<unsigned long>(s.uptimeSec));
      std::snprintf(L2, n, "HEAP:%lu/%luk", static_cast<unsigned long>(s.freeHeap / 1024),
                    static_cast<unsigned long>(s.minFreeHeap / 1024));
      std::snprintf(L3, n, "IR:%s TH:%s", healthName(s.ir.health), healthName(s.thermal.health));
      std::snprintf(L4, n, "Q:%s", qualityName(s.detection.quality));
      break;
  }
}

void OLEDManager::draw() {
  const uint32_t t0 = micros();
  u8g2.clearBuffer();
  for (int i = 0; i < 5; ++i) {
    u8g2.setFont(i == 0 && header_ ? u8g2_font_7x13B_tr : u8g2_font_6x12_tr);
    u8g2.drawStr(0, 12 + i * 12 + (i > 0 ? 1 : 0), lines_[i]);
  }
  if (header_) u8g2.drawHLine(0, 15, 128);
  u8g2.sendBuffer();
  lastDrawUs_ = micros() - t0;
  ++redraws_;
}

void OLEDManager::render(const UiSnapshot &s, uint32_t nowMs) {
  if (wire_ == nullptr) return;
  if (nowMs - lastProbeMs_ >= kProbeIntervalMs) {
    lastProbeMs_ = nowMs;
    probe();
  }
  compose(s, nowMs);
  if (!present_ || !initialised_) return;
  if (!force_ && std::memcmp(lines_, drawn_, sizeof(lines_)) == 0) return;  // nothing changed
  if (!force_ && nowMs - lastDrawMs_ < cfg::kUiRefreshMinMs) return;        // rate limit
  draw();
  std::memcpy(drawn_, lines_, sizeof(lines_));
  lastDrawMs_ = nowMs;
  force_ = false;
}
