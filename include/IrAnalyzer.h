// Platform-independent IR reflection / activity analysis.
//
// Input is a "reflection-oriented" signal: larger values mean more infrared
// reaching the detector (the IRDetector converts raw ADC counts, inversion and
// emitter on/off subtraction into this form).
//
// Processing chain:
//   median(5) -> baseline subtraction -> z = deviation / noise
//   -> adaptive threshold (thresholdSigma / sensitivity)
//   -> peak detection: >= confirmSamples consecutive samples above threshold
//   -> peaks lasting longer than maxPeakMs are classified as broad reflections
//      (mirror, glossy panel, wall) and do not count as lens-like glints
//   -> score from number of repeatable peaks within repeatWindowMs
//
// The score is an engineering heuristic, NOT a probability of a camera.
#pragma once

#include <cstdint>

#include "AppConfig.h"
#include "SensorTypes.h"
#include "SignalFilters.h"

struct IrAnalyzerConfig {
  uint16_t calibrationSamples = cfg::kIrCalibrationSamples;
  float minNoise = cfg::kIrMinNoiseCounts;
  float thresholdSigma = cfg::kIrThresholdSigma;
  float fullScaleSigma = cfg::kIrFullScaleSigma;
  uint8_t confirmSamples = cfg::kIrConfirmSamples;
  uint32_t maxPeakMs = cfg::kIrMaxPeakMs;
  uint32_t repeatWindowMs = cfg::kIrRepeatWindowMs;
  float baselineAlpha = cfg::kIrBaselineAlpha;
  float sensitivity = 1.0f;  // >1 lowers the threshold, <1 raises it
  bool digital = false;      // comparator output (0/1) instead of analog counts
};

class IrAnalyzer {
 public:
  explicit IrAnalyzer(const IrAnalyzerConfig &config = IrAnalyzerConfig());

  void setConfig(const IrAnalyzerConfig &config) { cfg_ = config; }
  const IrAnalyzerConfig &config() const { return cfg_; }
  void setSensitivity(float s);

  // Collect calibrationSamples while aimed at a reference area with no
  // suspected objects; the mean becomes the baseline, the spread the noise.
  void startCalibration();
  bool calibrating() const { return calibrating_; }
  bool calibrated() const { return calibrated_; }

  // Forgets peaks, broad-reflection and saturation history but keeps the
  // calibration, so back-to-back test trials do not inherit earlier peaks.
  void clearHistory();

  void update(float signal, bool saturated, uint32_t tMs);

  float threshold() const;
  uint8_t score(uint32_t nowMs) const;
  uint32_t evidence(uint32_t nowMs) const;
  DataQuality quality(uint32_t nowMs) const;
  uint8_t peaksInWindow(uint32_t nowMs) const;

  // Fills the analysis fields of an IrStatus (health/raw are set by the caller).
  void fillStatus(IrStatus &st, uint32_t nowMs) const;

  float filtered() const { return filtered_; }
  float baseline() const { return baseline_; }
  float noise() const { return noise_; }
  float z() const { return z_; }

 private:
  struct Peak {
    uint32_t tMs;
    float z;
  };

  void endRun(uint32_t tMs);
  float bestPeakZ(uint32_t nowMs) const;
  bool broadRecently(uint32_t nowMs) const;

  IrAnalyzerConfig cfg_;
  sig::MedianFilter<5> median_;
  sig::RunningStats calib_;
  float filtered_ = 0;
  float baseline_ = 0;
  float noise_ = 1;
  float z_ = 0;
  bool calibrated_ = false;
  bool calibrating_ = false;

  bool inRun_ = false;
  uint32_t runStartMs_ = 0;
  uint16_t runSamples_ = 0;
  float runPeakZ_ = 0;
  bool runBroad_ = false;
  uint32_t lastBroadMs_ = 0;
  bool everBroad_ = false;
  uint32_t lastSaturatedMs_ = 0;
  bool everSaturated_ = false;
  uint32_t lastMs_ = 0;

  sig::RingBuffer<Peak, 16> peaks_;
};
