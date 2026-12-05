// Hardware bring-up 4/5: IR modules.
//   pio run -e hwtest_ir -t upload && pio device monitor
//
// Prints 1-second statistics of each module's analog output (mean/min/max/
// std-dev), plus the digital comparator state for a single module. Procedure
// (docs/hardware.md):
//   1. nothing in front           -> note mean (baseline) and std (noise)
//   2. white paper at 1 cm / 5 cm -> mean must move clearly; note direction
//      (falling = IR_ANALOG_INVERTED=1, which is normal for TCRT5000/FC-51)
//   3. if emitter switches are wired: on/off difference is printed; it must be
//      ~0 with nothing in front and grow with reflection.
// With IR_SENSOR_COUNT > 1, cover one module at a time to confirm the wiring
// order: only that module's line may move.
#include <Arduino.h>

#include <algorithm>
#include <cmath>

#include "AppConfig.h"

static constexpr int kAnalogPins[4] = {PIN_IR_ANALOG, PIN_IR_ANALOG_2, PIN_IR_ANALOG_3, PIN_IR_ANALOG_4};
static constexpr int kEmitterPins[4] = {PIN_IR_EMITTER, PIN_IR_EMITTER_2, PIN_IR_EMITTER_3, PIN_IR_EMITTER_4};

struct Stats {
  double sum = 0, sum2 = 0, diffSum = 0;
  int mn = 4095, mx = 0;
};

static int readAdc(int pin) {
  int s = 0;
  for (int i = 0; i < 4; ++i) s += analogRead(pin);
  return s / 4;
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== hwtest_ir ===");
  analogReadResolution(12);
  for (int m = 0; m < IR_SENSOR_COUNT; ++m) {
    analogSetPinAttenuation(kAnalogPins[m], ADC_11db);
    pinMode(kAnalogPins[m], INPUT);
    if (kEmitterPins[m] >= 0) {
      pinMode(kEmitterPins[m], OUTPUT);
      digitalWrite(kEmitterPins[m], LOW);
    }
    Serial.printf("module %d: AO=GPIO%d", m + 1, kAnalogPins[m]);
    if (kEmitterPins[m] >= 0) Serial.printf(" emitter=GPIO%d", kEmitterPins[m]);
    Serial.println();
  }
#if IR_SENSOR_COUNT == 1
  pinMode(PIN_IR_DIGITAL, INPUT);
  Serial.printf("DO=GPIO%d\n", PIN_IR_DIGITAL);
#endif
  Serial.println("A floating (unconnected) AO shows large random std-dev.");
}

void loop() {
  Stats st[IR_SENSOR_COUNT];
  int n = 0;
#if IR_SENSOR_COUNT == 1
  int doActive = 0;
#endif
  const uint32_t start = millis();
  while (millis() - start < 1000) {
    for (int m = 0; m < IR_SENSOR_COUNT; ++m) {
      const int pin = kAnalogPins[m], em = kEmitterPins[m];
      int v;
      if (em >= 0) {
        digitalWrite(em, HIGH);
        delayMicroseconds(cfg::kIrEmitterSettleUs);
        const int on = readAdc(pin);
        digitalWrite(em, LOW);
        delayMicroseconds(cfg::kIrEmitterSettleUs);
        const int off = readAdc(pin);
        st[m].diffSum += IR_ANALOG_INVERTED ? (off - on) : (on - off);
        v = on;
      } else {
        v = readAdc(pin);
      }
      st[m].sum += v;
      st[m].sum2 += static_cast<double>(v) * v;
      st[m].mn = std::min(st[m].mn, v);
      st[m].mx = std::max(st[m].mx, v);
    }
#if IR_SENSOR_COUNT == 1
    doActive += digitalRead(PIN_IR_DIGITAL) == (IR_DIGITAL_ACTIVE_LOW ? LOW : HIGH);
#endif
    ++n;
    delay(cfg::kIrSampleIntervalMs);
  }
  for (int m = 0; m < IR_SENSOR_COUNT; ++m) {
    const double mean = st[m].sum / n;
    const double sd = std::sqrt(std::max(0.0, st[m].sum2 / n - mean * mean));
    Serial.printf("#%d AO mean %7.1f  min %4d  max %4d  std %5.1f", m + 1, mean, st[m].mn, st[m].mx, sd);
#if IR_SENSOR_COUNT == 1
    Serial.printf(" | DO active %3d%%", 100 * doActive / n);
#endif
    if (kEmitterPins[m] >= 0) Serial.printf(" | on-off reflection %+7.1f", st[m].diffSum / n);
    // Only the rail strong reflection drives the output to is clipping; the
    // other is the idle "nothing in range" level.
    const bool clip = IR_ANALOG_INVERTED ? st[m].mn <= cfg::kIrSaturationMarginCounts
                                         : st[m].mx >= 4095 - cfg::kIrSaturationMarginCounts;
    if (clip) Serial.print("  SATURATED");
    Serial.println();
  }
  if (IR_SENSOR_COUNT > 1) Serial.println();
}
