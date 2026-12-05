// Evidence fusion. Platform independent.
//
// Two separate outputs are produced:
//   physical  = IR + thermal, aimed at the same spot by the same sensor head,
//               so they may be fused (noisy-OR with per-sensor weights);
//   wireless  = Wi-Fi traffic of some device within radio range.
// They are only combined when the user has confirmed an association (e.g. a
// synchronized power-cycle test showed the warm object and the Wi-Fi device
// are the same). Otherwise "combined" is just the larger of the two and the
// kNotAssociated uncertainty flag is set.
#pragma once

#include <cstddef>
#include <cstdint>

#include "AppConfig.h"
#include "SensorTypes.h"

struct EngineConfig {
  uint8_t bandWeak = cfg::kBandWeak;
  uint8_t bandSuspicious = cfg::kBandSuspicious;
  uint8_t bandStrong = cfg::kBandStrong;
  float irWeight = cfg::kFusionIrWeight;
  float thermalWeight = cfg::kFusionThermalWeight;
  uint8_t eventThreshold = cfg::kEventThreshold;
  uint32_t eventCooldownMs = cfg::kEventCooldownMs;
  uint8_t eventHysteresis = cfg::kEventHysteresis;
  float minObservationSec = cfg::kMinObservationSec;
};

class DetectionEngine {
 public:
  explicit DetectionEngine(const EngineConfig &config = EngineConfig());

  const EngineConfig &config() const { return cfg_; }
  void setConfig(const EngineConfig &c) { cfg_ = c; }
  void setAssociationConfirmed(bool v) { association_ = v; }
  bool associationConfirmed() const { return association_; }
  void setTagSalt(uint32_t salt) { salt_ = salt; }

  SuspicionBand bandFor(uint8_t score) const;

  DetectionResult evaluate(const IrStatus &ir, const ThermalStatus &th, const WifiSummary &wifi,
                           uint32_t nowMs) const;

  // Applies threshold, hysteresis, cooldown and de-duplication. Returns the
  // number of new events written to out (seq/epoch are left for the caller).
  size_t collectEvents(const DetectionResult &res, const IrStatus &ir, const ThermalStatus &th,
                       const WifiSummary &wifi, uint32_t nowMs, DetectionEvent *out, size_t maxOut);

  void makeDeviceTag(const uint8_t mac[6], char out[9]) const;

 private:
  struct Arm {
    bool armed = true;
    bool everRaised = false;
    uint32_t lastRaisedMs = 0;
    SuspicionBand lastBand = SuspicionBand::Low;
  };
  bool shouldRaise(Arm &a, uint8_t score, uint32_t nowMs);

  EngineConfig cfg_;
  bool association_ = false;
  uint32_t salt_ = 0;
  Arm physical_;
  Arm wireless_;
  Arm combined_;
  uint32_t lastWifiSummaryMs_ = 0;
  bool haveWifiSummary_ = false;
};
