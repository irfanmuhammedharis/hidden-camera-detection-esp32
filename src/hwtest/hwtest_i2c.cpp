// Hardware bring-up 1/5: I2C buses.
//   pio run -e hwtest_i2c -t upload && pio device monitor
//
// Checks idle line levels (pull-ups present, no short to GND) and scans both
// buses. Expected: OLED at 0x3C (or 0x3D) on the OLED bus, MLX90614 at 0x5A
// on the MLX bus (or both on one bus if MLX_SHARE_OLED_BUS=1).
#include <Arduino.h>
#include <Wire.h>

#include "AppConfig.h"

static void checkIdle(const char *name, int sda, int scl) {
  pinMode(sda, INPUT);
  pinMode(scl, INPUT);
  delay(5);
  const int s = digitalRead(sda), c = digitalRead(scl);
  Serial.printf("%s idle: SDA(GPIO%d)=%s SCL(GPIO%d)=%s %s\n", name, sda, s ? "HIGH" : "LOW", scl, c ? "HIGH" : "LOW",
                (s && c) ? "OK (pull-ups present)"
                         : "FAIL: line held low -> missing pull-up, unpowered module or short");
}

static void scan(TwoWire &w, const char *name) {
  Serial.printf("Scanning %s...\n", name);
  int found = 0;
  for (uint8_t a = 1; a < 127; ++a) {
    w.beginTransmission(a);
    const uint8_t r = w.endTransmission();
    if (r == 0) {
      const char *what = a == 0x3C || a == 0x3D ? "OLED (SSD1306/SH1106)" : (a == 0x5A ? "MLX90614" : "unknown");
      Serial.printf("  0x%02X  %s\n", a, what);
      ++found;
    } else if (r == 4) {
      Serial.printf("  0x%02X  bus error\n", a);
    }
  }
  if (!found) Serial.println("  no devices: check VCC/GND, SDA/SCL swap, 3.3 V supply");
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== hwtest_i2c ===");
  checkIdle("OLED bus", PIN_I2C_OLED_SDA, PIN_I2C_OLED_SCL);
#if !MLX_SHARE_OLED_BUS
  checkIdle("MLX bus ", PIN_I2C_MLX_SDA, PIN_I2C_MLX_SCL);
#endif
  Wire.begin(PIN_I2C_OLED_SDA, PIN_I2C_OLED_SCL, cfg::kMlxI2cHz);
  Wire.setTimeOut(cfg::kI2cTimeoutMs);
  scan(Wire, "OLED bus (I2C0)");
#if !MLX_SHARE_OLED_BUS
  Wire1.begin(PIN_I2C_MLX_SDA, PIN_I2C_MLX_SCL, cfg::kMlxI2cHz);
  Wire1.setTimeOut(cfg::kI2cTimeoutMs);
  scan(Wire1, "MLX bus (I2C1)");
#endif
  Serial.println("Done. Re-scanning every 5 s.");
}

void loop() {
  delay(5000);
  scan(Wire, "OLED bus (I2C0)");
#if !MLX_SHARE_OLED_BUS
  scan(Wire1, "MLX bus (I2C1)");
#endif
}
