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
constexpr uint32_t kPanelRefreshMs = 2000;  // see refreshPanelSettings()
constexpr uint32_t kBootBarSec = 10;        // length of the start-up progress bar
constexpr uint8_t kContrast = 200;

const uint8_t *const kBigFont = u8g2_font_helvB12_tr;
const uint8_t *const kHintFont = u8g2_font_7x13_tr;  // 18 characters per line
const uint8_t *const kTextFont = u8g2_font_6x10_tr;  // 21 characters per line

bool usable(HealthStatus h) { return h == HealthStatus::Ok || h == HealthStatus::Degraded; }

// A short power dip or electrical noise can reset the panel. It then still
// answers on I2C, so the probe sees nothing wrong, but it stays dark. Sending
// the settings again (without "display off", so no flicker) brings it back.
void refreshPanelSettings() {
  u8g2.sendF("ca", 0xD5, 0x80);  // clock
  u8g2.sendF("ca", 0xA8, 0x3F);  // 64 rows
  u8g2.sendF("ca", 0xD3, 0x00);  // no vertical offset
  u8g2.sendF("c", 0x40);         // start line 0
#if !(defined(OLED_CONTROLLER_SH1106) && OLED_CONTROLLER_SH1106)
  u8g2.sendF("ca", 0x8D, 0x14);  // SSD1306 charge pump on (off after a reset)
  u8g2.sendF("ca", 0x20, 0x00);  // horizontal addressing
#endif
  u8g2.sendF("c", 0xA1);         // orientation
  u8g2.sendF("c", 0xC8);
  u8g2.sendF("ca", 0xDA, 0x12);
  u8g2.sendF("ca", 0x81, kContrast);
  u8g2.sendF("ca", 0xD9, 0xF1);
  u8g2.sendF("ca", 0xDB, 0x40);
  u8g2.sendF("c", 0xA4);  // show memory, not "all pixels on"
  u8g2.sendF("c", 0xA6);  // not inverted
}

// ---- Graphics ------------------------------------------------------------------

void text(int x, int y, const char *s) { u8g2.drawStr(x, y, s); }

void centred(int y, const char *s) { text((128 - static_cast<int>(u8g2.getStrWidth(s))) / 2, y, s); }

// A line three pixels thick.
void thickLine(int x0, int y0, int x1, int y1) {
  for (int d = -1; d <= 1; ++d) {
    u8g2.drawLine(x0 + d, y0, x1 + d, y1);
    u8g2.drawLine(x0, y0 + d, x1, y1 + d);
  }
}

// The pictures all fit the 36 x 36 area at the top left.
void tickIcon() {
  u8g2.drawCircle(18, 18, 17);
  u8g2.drawCircle(18, 18, 16);
  thickLine(10, 19, 15, 24);
  thickLine(15, 24, 26, 12);
}

void crossIcon() {
  u8g2.drawCircle(18, 18, 17);
  u8g2.drawCircle(18, 18, 16);
  thickLine(11, 11, 25, 25);
  thickLine(25, 11, 11, 25);
}

void warningIcon() {
  u8g2.drawTriangle(18, 1, 0, 35, 37, 35);
  u8g2.setDrawColor(0);
  u8g2.drawBox(16, 12, 5, 13);
  u8g2.drawBox(16, 28, 5, 4);
  u8g2.setDrawColor(1);
}

void searchIcon() {  // magnifying glass
  u8g2.drawCircle(14, 14, 12);
  u8g2.drawCircle(14, 14, 11);
  thickLine(23, 23, 33, 33);
  thickLine(24, 22, 34, 32);
}

void cameraIcon() {
  u8g2.drawBox(8, 6, 12, 4);
  u8g2.drawFrame(1, 10, 34, 22);
  u8g2.drawCircle(18, 21, 8);
  u8g2.drawDisc(18, 21, 3);
}

// Picture on the left, two big words beside it.
void headline(void (*icon)(), const char *first, const char *second) {
  icon();
  u8g2.setFont(kBigFont);
  text(44, 16, first);
  text(44, 33, second);
  u8g2.setFont(kTextFont);
}

// Level bar, 0-100. mark draws a notch where a value becomes worth checking.
void bar(int x, int y, int w, int h, uint32_t value, bool mark = false) {
  if (value > 100) value = 100;
  u8g2.drawFrame(x, y, w, h);
  const int fill = static_cast<int>((w - 2) * value / 100);
  if (fill > 0) u8g2.drawBox(x + 1, y + 1, fill, h - 2);
  if (mark) {
    const int mx = x + 1 + (w - 2) * cfg::kBandSuspicious / 100;
    u8g2.drawVLine(mx, y - 2, 2);
    u8g2.drawVLine(mx, y + h, 2);
  }
}

// The line that tells the customer what the button does, white on black.
void prompt(const char *s) {
  u8g2.setFont(kTextFont);
  u8g2.drawBox(0, 55, 128, 9);
  u8g2.setDrawColor(0);
  centred(63, s);
  u8g2.setDrawColor(1);
}

// ---- Wi-Fi wording -------------------------------------------------------------

bool isCamera(const UiSnapshot &s) { return s.hasTarget && wifi::namesCamera(s.target.evidence); }

// What was found, in at most 21 characters.
void whatWasFound(const UiSnapshot &s, char *out, size_t len) {
  if (!isCamera(s)) {
    std::snprintf(out, len, "A device is sending");
    return;
  }
  wifi::deviceLabel(s.target, out, len);
  if (out[0] == '\0') std::snprintf(out, len, "A camera device");
}

const char *howStrong(int8_t rssi) {
  return rssi >= -50 ? "Signal: strong" : rssi >= -65 ? "Signal: medium" : "Signal: weak";
}

// ---- Pages ---------------------------------------------------------------------

void drawStartup(const UiSnapshot &s) {
  headline(cameraIcon, "PLEASE", "WAIT");
  const uint32_t done = s.uptimeSec >= kBootBarSec ? 100 : s.uptimeSec * 100 / kBootBarSec;
  bar(0, 40, 128, 9, done);
  u8g2.setFont(kHintFont);
  centred(63, "Face a plain wall");
}

// The home page answers one question: "what should I do now?"
void drawHome(const UiSnapshot &s) {
  const DetectionResult &d = s.detection;
  // A failed heat sensor never finishes calibrating (it takes no readings), so
  // only a working one may hold the screen on "please wait".
  const bool setting = s.ir.calibrating || (usable(s.thermal.health) && s.thermal.calibrating);
  // Only the IR modules make the scanner unusable. A failed heat sensor is
  // reported on serial; the screen keeps showing the IR result.
  const bool fault = s.ir.health == HealthStatus::Failed;

  const char *hint;
  char buf[24];
  if (setting) {
    headline(cameraIcon, "PLEASE", "WAIT");
    hint = "Face a plain wall";
  } else if (d.physicalBand >= SuspicionBand::Suspicious) {
    headline(warningIcon, "CHECK", "HERE!");
    if (s.ir.channelCount > 1 && s.ir.score >= s.thermal.score) {
      std::snprintf(buf, sizeof(buf), "Near sensor %u", s.ir.channel + 1u);
      hint = buf;
    } else {
      hint = "Look with a torch";
    }
  } else if (d.wirelessBand >= SuspicionBand::Suspicious) {
    // Says what was found, so it takes the place of the signal bar.
    const bool camera = isCamera(s);
    headline(warningIcon, camera ? "CAMERA" : "CHECK", camera ? "SIGNAL" : "WI-FI");
    char who[22];
    whatWasFound(s, who, sizeof(who));
    centred(44, who);
    centred(53, camera ? howStrong(s.target.rssi) : "Camera or video call");
    prompt(s.canFind ? "Press to find it" : "Search the room");
    return;
  } else if (fault) {
    headline(crossIcon, "NOT", "WORKING");
    hint = "Restart device";
  } else if (!s.ir.calibrated) {
    headline(crossIcon, "NOT", "READY");
    hint = "Hold button 2 sec";
  } else if (d.physicalBand == SuspicionBand::Weak) {
    headline(searchIcon, "KEEP", "LOOKING");
    hint = "Move closer";
  } else {
    headline(tickIcon, "NOTHING", "FOUND");
    // Takes turns with the walking advice, so the Wi-Fi check is visible too.
    hint = (s.uptimeSec / 3) % 2 == 0                       ? "Move slowly around"
           : s.wifiFailed                                   ? "Wi-Fi not working"
           : !s.wifiChecked                                 ? "Wi-Fi: checking..."
           : d.wirelessBand == SuspicionBand::Weak          ? "Wi-Fi: not sure"
                                                            : "Wi-Fi: none found";
  }

  // Live signal bar, only while the sensors can be trusted.
  if (!setting && usable(s.ir.health) && s.ir.calibrated) {
    uint8_t level = s.ir.score;
    if (usable(s.thermal.health) && s.thermal.calibrated && s.thermal.score > level) level = s.thermal.score;
    text(0, 48, "Signal");
    bar(40, 41, 88, 8, level, true);
  }
  u8g2.setFont(kHintFont);
  centred(63, hint);
}

void drawHelp() {
  u8g2.drawBox(0, 0, 128, 13);
  u8g2.setDrawColor(0);
  u8g2.setFont(kHintFont);
  centred(11, "HOW TO USE");
  u8g2.setDrawColor(1);
  u8g2.setFont(kTextFont);
  text(0, 24, "1. Move slowly");
  text(0, 34, "2. Warning? Look");
  text(0, 43, "   with a torch");
  text(0, 53, "3. Wi-Fi? Press, walk");
  text(0, 63, "Hold button: set up");
}

void drawAlert(const UiSnapshot &s, uint8_t irChannel) {
  const DetectionEvent &e = s.lastAlert;
  char buf[24];
  if (e.type == EventType::WifiActivityAnomaly) {
    const bool camera = isCamera(s);
    headline(warningIcon, camera ? "CAMERA" : "CHECK", camera ? "SIGNAL" : "WI-FI");
    whatWasFound(s, buf, sizeof(buf));
    centred(44, buf);
    centred(53, camera ? "May not be a camera" : "Camera or video call");
    prompt(s.canFind ? "Press to find it" : "Search the room");
    return;
  }
  headline(warningIcon, "CHECK", "HERE!");
  const char *action = "Look with a torch";
  if (s.ir.channelCount > 1 && e.irScore >= e.thermalScore) {
    std::snprintf(buf, sizeof(buf), "Near sensor %u", irChannel + 1u);
    action = buf;
  }
  u8g2.setFont(kHintFont);
  centred(50, action);
  u8g2.setFont(kTextFont);
  centred(63, "May not be a camera");
}

// Walking towards the transmitter: one instruction and a strength bar.
void drawFind(const UiSnapshot &s) {
  u8g2.drawBox(0, 0, 128, 13);
  u8g2.setDrawColor(0);
  char label[22] = "";
  if (s.hasTarget) wifi::deviceLabel(s.target, label, sizeof(label));
  // Never cut a name short: "FIND:" is dropped first, then the letters shrink.
  char title[28] = "FIND SIGNAL";
  const size_t n = std::strlen(label);
  if (n > 0) std::snprintf(title, sizeof(title), n <= 12 ? "FIND: %s" : "%s", label);
  u8g2.setFont(std::strlen(title) <= 18 ? kHintFont : kTextFont);
  centred(11, title);
  u8g2.setDrawColor(1);

  const wifi::FinderReading &f = s.find;
  const char *word = "LISTENING";
  if (f.heard) {
    word = f.level >= cfg::kFinderCloseLevel   ? "VERY CLOSE"
           : f.trend == wifi::Trend::Warmer ? "WARMER"
           : f.trend == wifi::Trend::Colder ? "COLDER"
                                            : "KEEP GOING";
  }
  u8g2.setFont(kBigFont);
  centred(31, word);

  bar(0, 37, 128, 10, f.level);
  if (f.peak > 0) u8g2.drawVLine(1 + 125 * f.peak / 100, 35, 14);  // best so far

  // A reflection seen on the way matters more than the walking advice.
  if (s.detection.physicalBand >= SuspicionBand::Suspicious) {
    u8g2.setFont(kHintFont);
    centred(63, "CHECK HERE!");
  } else {
    prompt("Walk. Press to stop");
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
    u8g2.setContrast(kContrast);
    initialised_ = true;
    force_ = true;
  }
  if (!ack && present_) Serial.println("[oled] display lost, continuing headless");
  if (ack && !present_) Serial.println("[oled] display detected");
  present_ = ack;
  return ack;
}

void OLEDManager::selectScreen(const UiSnapshot &s, uint32_t nowMs) {
  const Screen before = screen_;
  // New alert: switch to the alert screen for kAlertScreenHoldMs.
  // A search in progress is not interrupted; its screen shows reflections itself.
  if (s.alertActive && s.lastAlert.seq != lastAlertSeq_ && screen_ != Screen::Find) {
    lastAlertSeq_ = s.lastAlert.seq;
    alertIrChannel_ = s.ir.channel;  // remember which module saw it
    screen_ = Screen::Alert;
    alertShownMs_ = nowMs;
    force_ = true;
  }
  if (screen_ == Screen::Alert && nowMs - alertShownMs_ > cfg::kAlertScreenHoldMs) screen_ = Screen::Dashboard;
  // Button: home -> find (only with a Wi-Fi warning) -> help -> home.
  if (nextPressed_) {
    nextPressed_ = false;
    const bool wifiAlert = screen_ == Screen::Alert && s.lastAlert.type == EventType::WifiActivityAnomaly;
    if (s.canFind && (screen_ == Screen::Dashboard || wifiAlert)) {
      screen_ = Screen::Find;
      findStartMs_ = nowMs;
    } else {
      screen_ = screen_ == Screen::Dashboard || screen_ == Screen::Find ? Screen::Help : Screen::Dashboard;
    }
  }
  if (screen_ == Screen::Find && nowMs - findStartMs_ > cfg::kFindTimeoutMs) screen_ = Screen::Dashboard;
  if (s.booting) screen_ = Screen::Startup;
  else if (screen_ == Screen::Startup) screen_ = Screen::Dashboard;
  if (screen_ != before) force_ = true;
}

void OLEDManager::draw(const UiSnapshot &s) {
  u8g2.clearBuffer();
  u8g2.setDrawColor(1);
  u8g2.setFont(kTextFont);
  switch (screen_) {
    case Screen::Startup: drawStartup(s); break;
    case Screen::Help: drawHelp(); break;
    case Screen::Alert: drawAlert(s, alertIrChannel_); break;
    case Screen::Find: drawFind(s); break;
    default: drawHome(s); break;
  }
}

void OLEDManager::render(const UiSnapshot &s, uint32_t nowMs) {
  if (wire_ == nullptr) return;
  if (nowMs - lastProbeMs_ >= kProbeIntervalMs) {
    lastProbeMs_ = nowMs;
    probe();
  }
  selectScreen(s, nowMs);
  if (!present_ || !initialised_) return;
  const bool refresh = nowMs - lastRefreshMs_ >= kPanelRefreshMs;
  if (!force_ && !refresh && nowMs - lastDrawMs_ < cfg::kUiRefreshMinMs) return;  // rate limit
  lastDrawMs_ = nowMs;

  const uint32_t t0 = micros();
  draw(s);
  // Drawing in RAM is cheap; the I2C transfer is not, so skip unchanged frames
  // until the next refresh is due.
  const size_t bytes = static_cast<size_t>(u8g2.getBufferTileWidth()) * u8g2.getBufferTileHeight() * 8;
  const uint32_t hash = fnv1a32(u8g2.getBufferPtr(), bytes);
  if (!force_ && !refresh && hash == frameHash_) return;
  if (refresh) refreshPanelSettings();
  u8g2.sendBuffer();
  if (refresh) {
    u8g2.setPowerSave(0);  // display on, after the picture is back in the panel
    lastRefreshMs_ = nowMs;
  }
  frameHash_ = hash;
  lastDrawUs_ = micros() - t0;
  ++redraws_;
  force_ = false;
}
