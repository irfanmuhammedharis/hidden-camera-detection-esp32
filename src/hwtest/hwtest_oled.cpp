// Hardware bring-up 2/5: OLED display.
//   pio run -e hwtest_oled -t upload && pio device monitor
//
// Draws a border, the five UI fonts/lines and a moving bar, and reports the
// measured full-frame transfer time. If the picture is shifted by 2 columns
// or shows noise on the right edge, the panel is an SH1106: rebuild with
// -DOLED_CONTROLLER_SH1106=1 (and remove OLED_CONTROLLER_SSD1306).
#include <Arduino.h>
#include <U8g2lib.h>
#include <Wire.h>

#include "AppConfig.h"

#if defined(OLED_CONTROLLER_SH1106) && OLED_CONTROLLER_SH1106
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
static const char *kCtrl = "SH1106";
#else
U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
static const char *kCtrl = "SSD1306";
#endif

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.printf("\n=== hwtest_oled (%s @ 0x%02X) ===\n", kCtrl, OLED_I2C_ADDRESS);
  Wire.begin(PIN_I2C_OLED_SDA, PIN_I2C_OLED_SCL, cfg::kOledI2cHz);
  Wire.beginTransmission(OLED_I2C_ADDRESS);
  if (Wire.endTransmission() != 0) {
    Serial.println("FAIL: no ACK from display address. Try OLED_I2C_ADDRESS=0x3D or run hwtest_i2c.");
  }
  u8g2.setI2CAddress(OLED_I2C_ADDRESS << 1);
  u8g2.setBusClock(cfg::kOledI2cHz);
  u8g2.begin();
}

void loop() {
  static uint32_t frame = 0;
  const uint32_t t0 = micros();
  u8g2.clearBuffer();
  u8g2.drawFrame(0, 0, 128, 64);
  u8g2.setFont(u8g2_font_7x13B_tr);
  u8g2.drawStr(3, 13, "CAMERA DETECTOR");
  u8g2.setFont(u8g2_font_6x12_tr);
  u8g2.drawStr(3, 26, "IR: 42");
  u8g2.drawStr(3, 38, "TEMP: +2.1 C");
  u8g2.drawStr(3, 50, "WIFI: 3 DEV");
  u8g2.drawBox(3 + (frame % 100), 55, 22, 6);
  u8g2.sendBuffer();
  const uint32_t dt = micros() - t0;
  if (frame % 50 == 0) Serial.printf("frame %lu: %lu us per full redraw (%.1f fps max)\n", static_cast<unsigned long>(frame),
                                     static_cast<unsigned long>(dt), 1e6f / dt);
  ++frame;
  delay(20);
}
