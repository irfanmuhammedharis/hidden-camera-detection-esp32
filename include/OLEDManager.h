// 128x64 I2C OLED user interface (SSD1306 or SH1106 via U8g2).
//
// - Non-blocking from the caller's point of view: render() returns
//   immediately unless the visible text changed AND kUiRefreshMinMs elapsed.
// - The display is optional: if it does not ACK on I2C the manager reports
//   "absent", skips all drawing and re-probes every 5 s (hot-plug recovery).
// - Only the UI task may call render()/nextScreen().
#pragma once

#include <Arduino.h>
#include <Wire.h>

#include "AppConfig.h"
#include "FirebaseManager.h"
#include "SensorTypes.h"

enum class Screen : uint8_t { Startup = 0, Dashboard, WifiMonitor, Alert, Cloud, System, Count };

struct UiSnapshot {
  IrStatus ir;
  ThermalStatus thermal;
  WifiSummary wifi;
  DetectionResult detection;
  CloudStatus cloud;
  const char *stateName = "";
  bool booting = true;
  char startupLines[4][22] = {};
  bool alertActive = false;
  DetectionEvent lastAlert;
  uint32_t uptimeSec = 0;
  uint32_t freeHeap = 0;
  uint32_t minFreeHeap = 0;
};

class OLEDManager {
 public:
  bool begin(TwoWire &wire, int sda, int scl, uint32_t hz);
  void render(const UiSnapshot &s, uint32_t nowMs);
  void nextScreen();
  void showScreen(Screen s) { requested_ = s; }
  Screen current() const { return screen_; }
  bool present() const { return present_; }
  uint32_t redraws() const { return redraws_; }
  uint32_t lastDrawUs() const { return lastDrawUs_; }

 private:
  bool probe();
  void compose(const UiSnapshot &s, uint32_t nowMs);
  void draw();

  TwoWire *wire_ = nullptr;
  bool present_ = false;
  bool initialised_ = false;
  uint32_t lastProbeMs_ = 0;
  uint32_t lastDrawMs_ = 0;
  uint32_t redraws_ = 0;
  uint32_t lastDrawUs_ = 0;
  Screen screen_ = Screen::Startup;
  Screen requested_ = Screen::Count;
  Screen beforeAlert_ = Screen::Dashboard;
  bool alertShown_ = false;
  uint32_t alertShownMs_ = 0;
  uint32_t lastAlertSeq_ = 0;
  bool header_ = true;  // first line drawn in bold
  char lines_[5][22] = {};
  char drawn_[5][22] = {};
  bool force_ = true;
};
