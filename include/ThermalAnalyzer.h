// Platform-independent MLX90614 temperature analysis.
//
// deltaC    = objectC - ambientC
// relDeltaC = deltaC - reference delta measured during calibration
//
// A "hot spot" is relDeltaC > anomalyC for >= confirmSamples consecutive
// accepted samples. Repeated hot spots inside repeatWindowMs (re-aiming at the
// same object during a manual sweep) raise the score.
//
// The MLX90614 reports the average temperature over its whole field of view
// (90 deg for the common ESF-BAA). A small camera filling a few percent of
// that cone changes the reading very little, so heat is weak, supporting
// evidence only. The DetectionEngine caps heat-only results below "strong".
#pragma once

#include <cstdint>

#include "AppConfig.h"
#include "SensorTypes.h"
#include "SignalFilters.h"

struct ThermalAnalyzerConfig {
  float ambientMinC = cfg::kMlxAmbientMinC;
  float ambientMaxC = cfg::kMlxAmbientMaxC;
  float objectMinC = cfg::kMlxObjectMinC;
  float objectMaxC = cfg::kMlxObjectMaxC;
  float spikeC = cfg::kThermalSpikeC;
  uint16_t calibrationSamples = cfg::kThermalCalibrationSamples;
  float anomalyC = cfg::kThermalAnomalyC;
  float fullScaleC = cfg::kThermalFullScaleC;
  uint8_t confirmSamples = cfg::kThermalConfirmSamples;
  uint32_t repeatWindowMs = cfg::kThermalRepeatWindowMs;
  float ambientDriftCPerMin = cfg::kThermalAmbientDriftCPerMin;
};

class ThermalAnalyzer {
 public:
  enum class SampleResult : uint8_t { Accepted, RejectedInvalid, RejectedSpike };

  explicit ThermalAnalyzer(const ThermalAnalyzerConfig &config = ThermalAnalyzerConfig());

  const ThermalAnalyzerConfig &config() const { return cfg_; }
  void setAnomalyThreshold(float c) { cfg_.anomalyC = c; }

  bool isValidAmbient(float c) const;
  bool isValidObject(float c) const;

  void startCalibration();
  bool calibrating() const { return calibrating_; }
  bool calibrated() const { return calibrated_; }

  SampleResult update(float ambientC, float objectC, uint32_t tMs);

  float ambientC() const { return ambient_; }
  float objectC() const { return object_; }
  float deltaC() const { return object_ - ambient_; }
  float relDeltaC() const { return calibrated_ ? deltaC() - refDelta_ : 0.0f; }
  float variationC() const;
  float ambientSlopeCPerMin() const { return ambientSlope_.value(); }
  uint8_t anomaliesInWindow(uint32_t nowMs) const;

  uint8_t score(uint32_t nowMs) const;
  uint32_t evidence(uint32_t nowMs) const;
  DataQuality quality() const;
  uint32_t rejectedSamples() const { return rejected_; }

  void fillStatus(ThermalStatus &st, uint32_t nowMs) const;

 private:
  struct Anomaly {
    uint32_t tMs;
    float relC;
  };
  float bestAnomaly(uint32_t nowMs) const;

  ThermalAnalyzerConfig cfg_;
  sig::MedianFilter<5> objMedian_;
  sig::MedianFilter<5> ambMedian_;
  sig::RingBuffer<float, 12> recentObj_;
  sig::RunningStats calib_;
  sig::Ema ambientSlope_{0.1f};
  float ambient_ = 0;
  float object_ = 0;
  float refDelta_ = 0;
  float prevAmbient_ = 0;
  uint32_t prevMs_ = 0;
  bool havePrev_ = false;
  bool calibrated_ = false;
  bool calibrating_ = false;
  uint8_t consecutiveSpikes_ = 0;
  uint32_t rejected_ = 0;
  uint32_t accepted_ = 0;

  uint8_t aboveCount_ = 0;
  bool runRegistered_ = false;
  sig::RingBuffer<Anomaly, 16> anomalies_;
};
