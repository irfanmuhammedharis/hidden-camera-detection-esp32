// MLX90614 thermal subsystem: I2C driver + validation + ThermalAnalyzer.
//
// Health:
//   Ok        reads succeed
//   Degraded  >= 3 consecutive read errors (PEC / NACK / error flag)
//   Failed    sensor absent at boot or >= 10 consecutive errors; the bus is
//             re-initialised every 5 s until the sensor answers again
#pragma once

#include <Arduino.h>
#include <Wire.h>

#include <atomic>

#include "AppConfig.h"
#include "Mlx90614.h"
#include "SensorTypes.h"
#include "ThermalAnalyzer.h"

class ThermalDetector {
 public:
  bool begin(TwoWire &wire, int sda, int scl, uint32_t hz);
  // Sensor disabled by configuration (MLX_ENABLED=0): never sampled.
  void setNotInstalled() { health_ = HealthStatus::NotInstalled; }

  // Single-shot reads (also used by sample()). Return false on any error.
  bool readAmbientTemperature(float &c);
  bool readObjectTemperature(float &c);

  void calibrate() { calibrateRequested_.store(true); }
  float calculateDeltaTemperature() const { return analyzer_.deltaC(); }
  uint8_t calculateSuspicionScore(uint32_t nowMs) const { return analyzer_.score(nowMs); }
  HealthStatus getHealthStatus() const { return health_; }
  void setAnomalyThreshold(float c) { anomalyRequested_.store(c); }

  void sample(uint32_t nowMs);
  ThermalStatus status(uint32_t nowMs) const;
  uint32_t readErrors() const { return readErrors_; }
  Mlx90614::Status lastStatus() const { return lastStatus_; }

 private:
  void noteResult(Mlx90614::Status s);
  void tryRecover(uint32_t nowMs);

  TwoWire *wire_ = nullptr;
  int sda_ = -1, scl_ = -1;
  uint32_t hz_ = 100000;
  Mlx90614 mlx_;
  ThermalAnalyzer analyzer_;
  HealthStatus health_ = HealthStatus::Unknown;
  Mlx90614::Status lastStatus_ = Mlx90614::Status::NotStarted;
  uint32_t readErrors_ = 0;
  uint16_t consecutiveErrors_ = 0;
  uint32_t lastRecoverMs_ = 0;
  std::atomic<bool> calibrateRequested_{false};
  std::atomic<float> anomalyRequested_{-1.0f};
};
