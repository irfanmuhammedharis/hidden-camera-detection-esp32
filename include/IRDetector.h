// IR sensor front-end. Converts the modules' analog / digital output into a
// reflection-oriented signal for IrAnalyzer according to IR_SENSOR_MODE:
//
//   IR_MODE_ACTIVE_CONSTANT  emitter always on (stock FC-51 / TCRT5000 module).
//                            Ambient IR cannot be separated from reflection.
//   IR_MODE_ACTIVE_MODULATED emitter switched by PIN_IR_EMITTER; each sample is
//                            the average of (on - off) pairs, which cancels
//                            sunlight / lamp IR (synchronous detection).
//   IR_MODE_PASSIVE          receiver only; measures incoming IR intensity
//                            (e.g. a camera's own IR illuminator LEDs).
//
// Up to IR_SENSOR_COUNT modules are sampled one after another, each with its
// own IrAnalyzer (own baseline, noise and peaks). status() combines them: the
// module with the strongest evidence supplies the score, health / calibration
// / quality are merged conservatively.
//
// Only sample() touches the hardware; it must be called from one task.
// calibrate()/setSensitivity() may be called from any task.
#pragma once

#include <Arduino.h>

#include <atomic>

#include "AppConfig.h"
#include "IrAnalyzer.h"
#include "SensorTypes.h"

class IRDetector {
 public:
  static constexpr size_t kChannels = IR_SENSOR_COUNT;

  bool begin();
  void sample(uint32_t nowMs);
  void calibrate() { calibrateRequested_.store(true); }
  void clearHistory() { clearRequested_.store(true); }
  void setSensitivity(float s) { sensitivityRequested_.store(s); }
  IrStatus status(uint32_t nowMs) const;
  IrStatus channelStatus(size_t i, uint32_t nowMs) const;
  static IrStatus combine(const IrStatus *channels, size_t n);
  static const char *modeName();

 private:
  struct Channel {
    int pin = -1;
    int emitter = -1;
    IrAnalyzer analyzer;
    HealthStatus health = HealthStatus::Unknown;
    int lastRaw = 0;
    uint32_t railSinceMs = 0;
    bool atRail = false;
  };

  static int readAdc(int pin);
  static void sampleChannel(Channel &c, uint32_t nowMs);
  static void updateHealth(Channel &c, int raw, uint32_t nowMs);

  Channel ch_[kChannels];
  std::atomic<bool> calibrateRequested_{false};
  std::atomic<bool> clearRequested_{false};
  std::atomic<float> sensitivityRequested_{-1.0f};
};
