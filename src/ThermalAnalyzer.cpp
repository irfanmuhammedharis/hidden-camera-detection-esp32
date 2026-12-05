#include "ThermalAnalyzer.h"

#include <algorithm>
#include <cmath>

ThermalAnalyzer::ThermalAnalyzer(const ThermalAnalyzerConfig &config) : cfg_(config) {}

bool ThermalAnalyzer::isValidAmbient(float c) const {
  return std::isfinite(c) && c >= cfg_.ambientMinC && c <= cfg_.ambientMaxC;
}

bool ThermalAnalyzer::isValidObject(float c) const {
  return std::isfinite(c) && c >= cfg_.objectMinC && c <= cfg_.objectMaxC;
}

void ThermalAnalyzer::startCalibration() {
  calib_.reset();
  calibrating_ = true;
  aboveCount_ = 0;
  runRegistered_ = false;
  anomalies_.clear();
}

ThermalAnalyzer::SampleResult ThermalAnalyzer::update(float ambientC, float objectC, uint32_t tMs) {
  if (!isValidAmbient(ambientC) || !isValidObject(objectC)) {
    ++rejected_;
    return SampleResult::RejectedInvalid;
  }

  // Glitch rejection: a single sample far from the recent median is dropped.
  // Three in a row means a genuine step change (sensor re-aimed) and is kept.
  if (objMedian_.size() >= 3 && std::fabs(objectC - objMedian_.value()) > cfg_.spikeC) {
    if (++consecutiveSpikes_ < 3) {
      ++rejected_;
      return SampleResult::RejectedSpike;
    }
    objMedian_.reset();
  }
  consecutiveSpikes_ = 0;
  ++accepted_;

  object_ = objMedian_.update(objectC);
  ambient_ = ambMedian_.update(ambientC);
  recentObj_.push(object_);

  if (havePrev_ && tMs > prevMs_) {
    const float perMin = (ambient_ - prevAmbient_) / (static_cast<float>(tMs - prevMs_) / 60000.0f);
    ambientSlope_.update(perMin);
  }
  prevAmbient_ = ambient_;
  prevMs_ = tMs;
  havePrev_ = true;

  if (calibrating_) {
    calib_.add(deltaC());
    if (calib_.count() >= cfg_.calibrationSamples) {
      refDelta_ = static_cast<float>(calib_.mean());
      calibrating_ = false;
      calibrated_ = true;
    }
    return SampleResult::Accepted;
  }
  if (!calibrated_) return SampleResult::Accepted;

  const float rel = relDeltaC();
  if (rel > cfg_.anomalyC) {
    if (aboveCount_ < 0xFF) ++aboveCount_;
    if (aboveCount_ >= cfg_.confirmSamples) {
      if (!runRegistered_) {
        anomalies_.push({tMs, rel});
        runRegistered_ = true;
      } else {
        Anomaly &a = anomalies_[anomalies_.size() - 1];
        a.relC = std::max(a.relC, rel);
        a.tMs = tMs;
      }
    }
  } else {
    aboveCount_ = 0;
    runRegistered_ = false;
  }
  return SampleResult::Accepted;
}

float ThermalAnalyzer::variationC() const {
  sig::RunningStats s;
  for (size_t i = 0; i < recentObj_.size(); ++i) s.add(recentObj_[i]);
  return static_cast<float>(s.stddev());
}

uint8_t ThermalAnalyzer::anomaliesInWindow(uint32_t nowMs) const {
  uint8_t n = 0;
  for (size_t i = 0; i < anomalies_.size(); ++i)
    if (nowMs - anomalies_[i].tMs <= cfg_.repeatWindowMs) ++n;
  return n;
}

float ThermalAnalyzer::bestAnomaly(uint32_t nowMs) const {
  float best = 0;
  for (size_t i = 0; i < anomalies_.size(); ++i)
    if (nowMs - anomalies_[i].tMs <= cfg_.repeatWindowMs) best = std::max(best, anomalies_[i].relC);
  return best;
}

uint8_t ThermalAnalyzer::score(uint32_t nowMs) const {
  if (!calibrated_ || calibrating_) return 0;
  const uint8_t n = anomaliesInWindow(nowMs);
  const float strength =
      sig::clamp01((bestAnomaly(nowMs) - cfg_.anomalyC) / std::max(cfg_.fullScaleC - cfg_.anomalyC, 0.1f));
  float s;
  if (n == 0) {
    s = 24.0f * sig::clamp01(relDeltaC() / cfg_.anomalyC);
  } else if (n == 1) {
    s = 25.0f + 35.0f * strength;
  } else {
    s = 50.0f + 40.0f * strength;
  }
  if (quality() == DataQuality::Poor) s = std::min(s, 49.0f);
  return static_cast<uint8_t>(std::lround(std::min(100.0f, std::max(0.0f, s))));
}

uint32_t ThermalAnalyzer::evidence(uint32_t nowMs) const {
  uint32_t e = 0;
  const uint8_t n = anomaliesInWindow(nowMs);
  if (n >= 1) e |= evidence::kThermalHotSpot;
  if (n >= 2) e |= evidence::kThermalRepeated;
  return e;
}

DataQuality ThermalAnalyzer::quality() const {
  if (accepted_ == 0) return DataQuality::None;
  if (!calibrated_) return DataQuality::Poor;
  // The thermopile compensates using its own die temperature; if the module
  // itself is warming quickly (held in a hand, next to the ESP32 regulator),
  // object readings lag and differentials are unreliable.
  if (std::fabs(ambientSlope_.value()) > cfg_.ambientDriftCPerMin) return DataQuality::Poor;
  const uint32_t total = accepted_ + rejected_;
  if (total > 20 && rejected_ * 10 > total) return DataQuality::Fair;  // >10% rejected
  return DataQuality::Good;
}

void ThermalAnalyzer::fillStatus(ThermalStatus &st, uint32_t nowMs) const {
  st.calibrated = calibrated_;
  st.calibrating = calibrating_;
  st.ambientC = ambient_;
  st.objectC = object_;
  st.deltaC = deltaC();
  st.relDeltaC = relDeltaC();
  st.variationC = variationC();
  st.anomaliesInWindow = anomaliesInWindow(nowMs);
  st.score = score(nowMs);
  st.evidence = evidence(nowMs);
  st.rejectedSamples = rejected_;
  st.quality = quality();
}
