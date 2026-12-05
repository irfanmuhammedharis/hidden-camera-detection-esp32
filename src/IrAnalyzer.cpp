#include "IrAnalyzer.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr uint32_t kSaturationHoldMs = 2000;
}

IrAnalyzer::IrAnalyzer(const IrAnalyzerConfig &config) : cfg_(config) {}

void IrAnalyzer::setSensitivity(float s) { cfg_.sensitivity = std::min(4.0f, std::max(0.25f, s)); }

void IrAnalyzer::startCalibration() {
  calib_.reset();
  median_.reset();
  calibrating_ = true;
  inRun_ = false;
  peaks_.clear();
  everBroad_ = false;
}

void IrAnalyzer::clearHistory() {
  inRun_ = false;
  peaks_.clear();
  everBroad_ = false;
  everSaturated_ = false;
}

float IrAnalyzer::threshold() const { return cfg_.thresholdSigma / std::max(cfg_.sensitivity, 0.25f); }

void IrAnalyzer::update(float signal, bool saturated, uint32_t tMs) {
  lastMs_ = tMs;
  if (!std::isfinite(signal)) return;
  filtered_ = median_.update(signal);

  if (saturated) {
    lastSaturatedMs_ = tMs;
    everSaturated_ = true;
  }

  if (calibrating_) {
    if (!saturated) calib_.add(filtered_);
    if (calib_.count() >= cfg_.calibrationSamples) {
      baseline_ = static_cast<float>(calib_.mean());
      noise_ = std::max(static_cast<float>(calib_.stddev()), cfg_.digital ? 0.1f : cfg_.minNoise);
      calibrating_ = false;
      calibrated_ = true;
    }
    z_ = 0;
    return;
  }
  if (!calibrated_) {
    z_ = 0;
    return;
  }

  const float thr = threshold();
  if (cfg_.digital) {
    // Comparator output: the module's potentiometer sets the real threshold.
    // A hit is reported at mid strength; it cannot be graded further.
    const bool hit = filtered_ > 0.5f && baseline_ < 0.5f;
    z_ = hit ? 0.5f * (thr + cfg_.fullScaleSigma) : 0.0f;
  } else {
    z_ = (filtered_ - baseline_) / noise_;
  }

  const bool above = !saturated && z_ > thr;
  if (above) {
    if (!inRun_) {
      inRun_ = true;
      runStartMs_ = tMs;
      runSamples_ = 0;
      runPeakZ_ = 0;
      runBroad_ = false;
    }
    if (runSamples_ < 0xFFFF) ++runSamples_;
    runPeakZ_ = std::max(runPeakZ_, z_);
    const uint32_t dur = tMs - runStartMs_;
    if (dur > cfg_.maxPeakMs) {
      runBroad_ = true;
      lastBroadMs_ = tMs;
      everBroad_ = true;
    }
    // A plateau much longer than any glint means the scene changed (sensor
    // parked in front of a surface): let the baseline follow slowly.
    if (dur > 4 * cfg_.maxPeakMs && !cfg_.digital) baseline_ += cfg_.baselineAlpha * (filtered_ - baseline_);
  } else {
    if (inRun_) endRun(tMs);
    // Track slow drift (temperature, ambient light) only well below threshold.
    if (!saturated && !cfg_.digital && z_ < 0.5f * thr) baseline_ += cfg_.baselineAlpha * (filtered_ - baseline_);
  }
}

void IrAnalyzer::endRun(uint32_t tMs) {
  inRun_ = false;
  if (runSamples_ < cfg_.confirmSamples) return;  // isolated noise spike
  if (runBroad_) return;                         // already recorded as broad reflection
  peaks_.push({tMs, runPeakZ_});
}

float IrAnalyzer::bestPeakZ(uint32_t nowMs) const {
  float best = 0;
  for (size_t i = 0; i < peaks_.size(); ++i)
    if (nowMs - peaks_[i].tMs <= cfg_.repeatWindowMs) best = std::max(best, peaks_[i].z);
  return best;
}

uint8_t IrAnalyzer::peaksInWindow(uint32_t nowMs) const {
  uint8_t n = 0;
  for (size_t i = 0; i < peaks_.size(); ++i)
    if (nowMs - peaks_[i].tMs <= cfg_.repeatWindowMs) ++n;
  return n;
}

bool IrAnalyzer::broadRecently(uint32_t nowMs) const {
  return (inRun_ && runBroad_) || (everBroad_ && nowMs - lastBroadMs_ <= cfg_.repeatWindowMs);
}

uint8_t IrAnalyzer::score(uint32_t nowMs) const {
  if (!calibrated_ || calibrating_) return 0;
  const float thr = threshold();
  const uint8_t n = peaksInWindow(nowMs);
  const float strength = sig::clamp01((bestPeakZ(nowMs) - thr) / std::max(cfg_.fullScaleSigma - thr, 1.0f));

  float s;
  if (n == 0) {
    s = 24.0f * sig::clamp01(z_ / thr);
  } else if (n == 1) {
    s = 25.0f + 24.0f * strength;
  } else {
    s = 50.0f + 30.0f * strength + 20.0f * sig::clamp01((n - 2) / 2.0f);
  }
  if (broadRecently(nowMs)) s = std::min(s, 49.0f);
  if (everSaturated_ && nowMs - lastSaturatedMs_ <= kSaturationHoldMs) s = std::min(s, 24.0f);
  return static_cast<uint8_t>(std::lround(std::min(100.0f, std::max(0.0f, s))));
}

uint32_t IrAnalyzer::evidence(uint32_t nowMs) const {
  uint32_t e = 0;
  const uint8_t n = peaksInWindow(nowMs);
  if (n >= 1) e |= evidence::kIrPeak;
  if (n >= 2) e |= evidence::kIrRepeatedPeaks;
  if (broadRecently(nowMs)) e |= evidence::kIrBroadReflection;
  if (everSaturated_ && nowMs - lastSaturatedMs_ <= kSaturationHoldMs) e |= evidence::kIrSaturated;
  return e;
}

DataQuality IrAnalyzer::quality(uint32_t nowMs) const {
  if (!calibrated_) return DataQuality::None;
  if (everSaturated_ && nowMs - lastSaturatedMs_ <= kSaturationHoldMs) return DataQuality::Poor;
  if (cfg_.digital) return DataQuality::Fair;  // binary output, no grading possible
  // Noise above ~3% of ADC range leaves little headroom for small reflections.
  return noise_ > 0.03f * cfg::kAdcMaxCounts ? DataQuality::Fair : DataQuality::Good;
}

void IrAnalyzer::fillStatus(IrStatus &st, uint32_t nowMs) const {
  st.calibrated = calibrated_;
  st.calibrating = calibrating_;
  st.signal = filtered_;
  st.baseline = baseline_;
  st.noise = noise_;
  st.z = z_;
  st.peaksInWindow = peaksInWindow(nowMs);
  st.score = score(nowMs);
  st.evidence = evidence(nowMs);
  st.quality = quality(nowMs);
}
