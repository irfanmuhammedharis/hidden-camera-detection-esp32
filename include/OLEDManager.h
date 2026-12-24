// 128x64 I2C OLED user interface (SSD1306 or SH1106 via U8g2).
//
// - Non-blocking from the caller's point of view: render() returns
//   immediately until kUiRefreshMinMs elapsed (or the page changed), and only
//   sends a frame over I2C if the picture changed.
// - Screens use big words and pictures; technical numbers stay on serial.
// - The display is optional: if it does not ACK on I2C the manager reports
//   "absent", skips all drawing and re-probes every 5 s (hot-plug recovery).
// - The screen stays on. Its settings are re-sent every 2 s so a panel that
//   was reset by a power dip lights up again.
// - Only the UI task may call render()/nextScreen().
#pragma once

#include <Arduino.h>
#include <Wire.h>

#include "AppConfig.h"
#include "SensorTypes.h"
#include "TrafficAnalyzer.h"

enum class Screen : uint8_t { Startup = 0, Dashboard, Help, Alert, Find };

struct UiSnapshot {
  IrStatus ir;
  ThermalStatus thermal;
  DetectionResult detection;
  bool booting = true;
  bool alertActive = false;
  DetectionEvent lastAlert;
  uint32_t uptimeSec = 0;
  bool canFind = false;  // there is a Wi-Fi warning whose source can be searched for
  bool hasTarget = false;
  WifiSuspect target;    // what the Wi-Fi screens talk about
  bool wifiChecked = false;  // at least one scan cycle has finished
  bool wifiFailed = false;
  wifi::FinderReading find;
};

class OLEDManager {
 public:
  bool begin(TwoWire &wire, int sda, int scl, uint32_t hz);
  void render(const UiSnapshot &s, uint32_t nowMs);
  void nextScreen() { nextPressed_ = true; }  // takes effect on the next render()
  Screen current() const { return screen_; }
  bool present() const { return present_; }
  uint32_t redraws() const { return redraws_; }
  uint32_t lastDrawUs() const { return lastDrawUs_; }

 private:
  bool probe();
  void selectScreen(const UiSnapshot &s, uint32_t nowMs);
  void draw(const UiSnapshot &s);

  TwoWire *wire_ = nullptr;
  bool present_ = false;
  bool initialised_ = false;
  uint32_t lastProbeMs_ = 0;
  uint32_t lastDrawMs_ = 0;
  uint32_t redraws_ = 0;
  uint32_t lastDrawUs_ = 0;
  Screen screen_ = Screen::Startup;
  bool nextPressed_ = false;
  uint32_t findStartMs_ = 0;
  uint32_t alertShownMs_ = 0;
  uint32_t lastAlertSeq_ = 0;
  uint8_t alertIrChannel_ = 0;
  uint32_t frameHash_ = 0;
  bool force_ = true;
  uint32_t lastRefreshMs_ = 0;
};
