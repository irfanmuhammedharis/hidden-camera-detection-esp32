// Hardware bring-up 3/5: MLX90614 thermometer.
//   pio run -e hwtest_mlx -t upload && pio device monitor
//
// Prints the factory ID, EEPROM config register and ambient/object
// temperatures at 4 Hz with PEC error statistics. Point at your palm
// (~30-34 C), then at a wall; object temperature must follow within ~1 s.
#include <Arduino.h>
#include <Wire.h>

#include "AppConfig.h"
#include "Mlx90614.h"

static Mlx90614 mlx;
static TwoWire &bus = MLX_SHARE_OLED_BUS ? Wire : Wire1;
static uint32_t ok = 0, errs[5] = {0};

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== hwtest_mlx ===");
#if MLX_SHARE_OLED_BUS
  bus.begin(PIN_I2C_OLED_SDA, PIN_I2C_OLED_SCL, cfg::kMlxI2cHz);
#else
  bus.begin(PIN_I2C_MLX_SDA, PIN_I2C_MLX_SCL, cfg::kMlxI2cHz);
#endif
  bus.setTimeOut(cfg::kI2cTimeoutMs);
  if (!mlx.begin(bus, cfg::kMlxI2cAddress)) {
    Serial.println("FAIL: MLX90614 not answering at 0x5A. Run hwtest_i2c; check 3.3 V and pull-ups.");
    return;
  }
  uint16_t id[4];
  if (mlx.readId(id) == Mlx90614::Status::Ok)
    Serial.printf("ID: %04X-%04X-%04X-%04X\n", id[0], id[1], id[2], id[3]);
  uint16_t c1;
  if (mlx.readConfig1(c1) == Mlx90614::Status::Ok) {
    // bit 6: dual-zone thermopile (TOBJ2 valid) ; bits 2..0: IIR ; bits 10..8: FIR
    Serial.printf("Config1: 0x%04X  IIR=%u FIR=%u dual-zone=%s\n", c1, c1 & 0x7, (c1 >> 8) & 0x7,
                  (c1 & 0x40) ? "yes" : "no");
  }
  Serial.println("Field of view depends on the suffix printed on the can (ESF-BAA ~90 deg, -BCC ~35 deg, -DCI ~5 deg).");
}

void loop() {
  float ta = NAN, to = NAN;
  const Mlx90614::Status a = mlx.readAmbientC(ta);
  const Mlx90614::Status b = mlx.readObjectC(to);
  if (a == Mlx90614::Status::Ok && b == Mlx90614::Status::Ok) {
    ++ok;
    Serial.printf("Ta %6.2f C  To %6.2f C  delta %+6.2f C", ta, to, to - ta);
  } else {
    ++errs[static_cast<int>(a != Mlx90614::Status::Ok ? a : b)];
    Serial.printf("read error: ambient=%s object=%s", Mlx90614::statusName(a), Mlx90614::statusName(b));
  }
  Serial.printf("   [ok %lu, i2c %lu, pec %lu, flag %lu]\n", static_cast<unsigned long>(ok),
                static_cast<unsigned long>(errs[1]), static_cast<unsigned long>(errs[2]),
                static_cast<unsigned long>(errs[3]));
  delay(cfg::kThermalSampleIntervalMs);
}
