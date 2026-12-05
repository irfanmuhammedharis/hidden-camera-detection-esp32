#include "ThermalDetector.h"

namespace {
constexpr uint16_t kDegradedAfter = 3;
constexpr uint16_t kFailedAfter = 10;
constexpr uint32_t kRecoverIntervalMs = 5000;
}  // namespace

bool ThermalDetector::begin(TwoWire &wire, int sda, int scl, uint32_t hz) {
  wire_ = &wire;
  sda_ = sda;
  scl_ = scl;
  hz_ = hz;
#if !MLX_SHARE_OLED_BUS
  wire_->begin(sda_, scl_, hz_);
#endif
  wire_->setTimeOut(cfg::kI2cTimeoutMs);
  const bool ok = mlx_.begin(*wire_, cfg::kMlxI2cAddress);
  health_ = ok ? HealthStatus::Ok : HealthStatus::Failed;
  lastStatus_ = ok ? Mlx90614::Status::Ok : Mlx90614::Status::I2cError;
  if (ok) analyzer_.startCalibration();
  return ok;
}

void ThermalDetector::noteResult(Mlx90614::Status s) {
  lastStatus_ = s;
  if (s == Mlx90614::Status::Ok) {
    consecutiveErrors_ = 0;
    health_ = HealthStatus::Ok;
    return;
  }
  ++readErrors_;
  if (consecutiveErrors_ < 0xFFFF) ++consecutiveErrors_;
  if (consecutiveErrors_ >= kFailedAfter)
    health_ = HealthStatus::Failed;
  else if (consecutiveErrors_ >= kDegradedAfter)
    health_ = HealthStatus::Degraded;
}

bool ThermalDetector::readAmbientTemperature(float &c) {
  const Mlx90614::Status s = mlx_.readAmbientC(c);
  noteResult(s);
  return s == Mlx90614::Status::Ok;
}

bool ThermalDetector::readObjectTemperature(float &c) {
  const Mlx90614::Status s = mlx_.readObjectC(c);
  noteResult(s);
  return s == Mlx90614::Status::Ok;
}

void ThermalDetector::tryRecover(uint32_t nowMs) {
  if (nowMs - lastRecoverMs_ < kRecoverIntervalMs) return;
  lastRecoverMs_ = nowMs;
#if !MLX_SHARE_OLED_BUS
  // Re-initialising the dedicated bus clears a slave holding SDA low.
  wire_->end();
  wire_->begin(sda_, scl_, hz_);
  wire_->setTimeOut(cfg::kI2cTimeoutMs);
#endif
  if (mlx_.begin(*wire_, cfg::kMlxI2cAddress)) {
    consecutiveErrors_ = 0;
    health_ = HealthStatus::Ok;
    if (!analyzer_.calibrated()) analyzer_.startCalibration();
  }
}

void ThermalDetector::sample(uint32_t nowMs) {
  if (wire_ == nullptr) return;
  if (calibrateRequested_.exchange(false)) analyzer_.startCalibration();
  const float a = anomalyRequested_.exchange(-1.0f);
  if (a > 0) analyzer_.setAnomalyThreshold(a);

  if (health_ == HealthStatus::Failed) {
    tryRecover(nowMs);
    return;
  }
  float amb = NAN, obj = NAN;
  if (!readAmbientTemperature(amb)) return;
  if (!readObjectTemperature(obj)) return;
  analyzer_.update(amb, obj, nowMs);
}

ThermalStatus ThermalDetector::status(uint32_t nowMs) const {
  ThermalStatus st;
  st.tMs = nowMs;
  st.health = health_;
  st.readErrors = readErrors_;
  analyzer_.fillStatus(st, nowMs);
  return st;
}
