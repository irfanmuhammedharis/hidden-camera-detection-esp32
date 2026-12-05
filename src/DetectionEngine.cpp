#include "DetectionEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

bool usable(HealthStatus h) { return h == HealthStatus::Ok || h == HealthStatus::Degraded; }

uint8_t toPct(float unit) {
  return static_cast<uint8_t>(std::lround(std::min(1.0f, std::max(0.0f, unit)) * 100.0f));
}

DataQuality minQuality(DataQuality a, DataQuality b) { return static_cast<uint8_t>(a) < static_cast<uint8_t>(b) ? a : b; }

DataQuality wifiQuality(const WifiSummary &w, float minObsSec) {
  if (!usable(w.health) || w.observedSec <= 0.0f) return DataQuality::None;
  const uint32_t total = w.framesCaptured + w.framesDropped;
  const bool dropping = total > 0 && w.framesDropped * 20 > total;  // > 5 %
  if (w.observedSec < minObsSec) return DataQuality::Poor;
  return dropping ? DataQuality::Fair : DataQuality::Good;
}

}  // namespace

DetectionEngine::DetectionEngine(const EngineConfig &config) : cfg_(config) {}

SuspicionBand DetectionEngine::bandFor(uint8_t score) const {
  if (score >= cfg_.bandStrong) return SuspicionBand::Strong;
  if (score >= cfg_.bandSuspicious) return SuspicionBand::Suspicious;
  if (score >= cfg_.bandWeak) return SuspicionBand::Weak;
  return SuspicionBand::Low;
}

DetectionResult DetectionEngine::evaluate(const IrStatus &ir, const ThermalStatus &th, const WifiSummary &wifi,
                                          uint32_t nowMs) const {
  DetectionResult r;
  r.tMs = nowMs;
  r.associationConfirmed = association_;
  r.uncertainty = uncertainty::kHeuristicOnly;

  const bool irOk = usable(ir.health) && ir.calibrated;
  const bool thOk = usable(th.health) && th.calibrated;
  const bool wifiOk = usable(wifi.health) && wifi.observedSec > 0.0f;

  if (irOk) r.sensorsMask |= sensors::kIr;
  if (thOk) r.sensorsMask |= sensors::kThermal;
  if (wifiOk) r.sensorsMask |= sensors::kWifi;

  if (!usable(ir.health)) r.uncertainty |= uncertainty::kIrUnavailable;
  if (!usable(th.health)) r.uncertainty |= uncertainty::kThermalUnavailable;
  if (!usable(wifi.health)) r.uncertainty |= uncertainty::kWifiUnavailable;
  if ((usable(ir.health) && !ir.calibrated) || (usable(th.health) && !th.calibrated))
    r.uncertainty |= uncertainty::kSensorUncalibrated;

  // Physical: noisy-OR of weighted per-sensor scores.
  const float pIr = irOk ? cfg_.irWeight * ir.score / 100.0f : 0.0f;
  const float pTh = thOk ? cfg_.thermalWeight * th.score / 100.0f : 0.0f;
  r.physicalScore = toPct(1.0f - (1.0f - pIr) * (1.0f - pTh));
  if (thOk && th.score >= cfg_.bandWeak && (!irOk || ir.score < cfg_.bandWeak)) r.uncertainty |= uncertainty::kHeatOnly;

  r.wirelessScore = wifiOk ? wifi.topScore : 0;
  if (wifiOk) r.uncertainty |= wifi.uncertainty;

  if (association_) {
    const float a = r.physicalScore / 100.0f, b = r.wirelessScore / 100.0f;
    r.combinedScore = toPct(1.0f - (1.0f - a) * (1.0f - b));
    r.evidence |= evidence::kAssociationConfirmed;
  } else {
    r.combinedScore = std::max(r.physicalScore, r.wirelessScore);
    r.uncertainty |= uncertainty::kNotAssociated;
  }
  r.physicalBand = bandFor(r.physicalScore);
  r.wirelessBand = bandFor(r.wirelessScore);

  if (irOk) r.evidence |= ir.evidence;
  if (thOk) r.evidence |= th.evidence;
  if (wifiOk && wifi.reportedSuspects > 0 && wifi.suspects[0].score >= cfg_.bandWeak) r.evidence |= wifi.suspects[0].evidence;

  // Overall data quality = weakest contributing sensor.
  DataQuality q = DataQuality::Good;
  bool any = false;
  if (irOk) {
    q = minQuality(q, ir.quality);
    any = true;
  }
  if (thOk) {
    q = minQuality(q, th.quality);
    any = true;
  }
  if (wifiOk) {
    q = minQuality(q, wifiQuality(wifi, cfg_.minObservationSec));
    any = true;
  }
  r.quality = any ? q : DataQuality::None;

  // Recommendation: fix sensors first, then follow the strongest evidence.
  if (ir.health == HealthStatus::Failed || th.health == HealthStatus::Failed) {
    r.recommendation = Recommendation::CheckSensors;
  } else if (r.uncertainty & uncertainty::kSensorUncalibrated) {
    r.recommendation = Recommendation::Calibrate;
  } else if (r.wirelessScore >= cfg_.bandSuspicious && r.wirelessScore >= r.physicalScore) {
    r.recommendation = Recommendation::IdentifyWirelessDevice;
  } else if (irOk && ir.score >= cfg_.bandWeak && ir.score >= th.score) {
    r.recommendation = Recommendation::InspectReflectionPoint;
  } else if (thOk && th.score >= cfg_.bandWeak) {
    r.recommendation = Recommendation::InspectWarmObject;
  } else if (r.wirelessScore >= cfg_.bandWeak) {
    r.recommendation = Recommendation::RepeatObservation;
  }
  return r;
}

bool DetectionEngine::shouldRaise(Arm &a, uint8_t score, uint32_t nowMs) {
  const SuspicionBand band = bandFor(score);
  const int rearm = static_cast<int>(cfg_.eventThreshold) - cfg_.eventHysteresis;
  if (score < cfg_.eventThreshold) {
    if (static_cast<int>(score) < rearm) a.armed = true;
    return false;
  }
  const bool cooled = !a.everRaised || nowMs - a.lastRaisedMs >= cfg_.eventCooldownMs;
  // lastBand is the band last reported; within the cooldown only a higher
  // band is newsworthy, after it any re-armed episode is reported again.
  const bool escalated = a.everRaised && static_cast<uint8_t>(band) > static_cast<uint8_t>(a.lastBand);
  if ((a.armed && cooled) || escalated) {
    a.armed = false;
    a.everRaised = true;
    a.lastRaisedMs = nowMs;
    a.lastBand = band;
    return true;
  }
  return false;
}

void DetectionEngine::makeDeviceTag(const uint8_t mac[6], char out[9]) const {
  const uint32_t h = fnv1a32(mac, 6, 2166136261u ^ salt_);
  std::snprintf(out, 9, "%08lx", static_cast<unsigned long>(h));
}

size_t DetectionEngine::collectEvents(const DetectionResult &res, const IrStatus &ir, const ThermalStatus &th,
                                      const WifiSummary &wifi, uint32_t nowMs, DetectionEvent *out, size_t maxOut) {
  size_t n = 0;
  auto base = [&](EventType type, uint8_t score) {
    DetectionEvent e;
    e.uptimeMs = nowMs;
    e.type = type;
    e.band = bandFor(score);
    e.irScore = ir.score;
    e.thermalScore = th.score;
    e.thermalDeltaC = th.relDeltaC;
    e.wifiScore = res.wirelessScore;
    e.uncertainty = res.uncertainty;
    e.recommendation = static_cast<uint8_t>(res.recommendation);
    return e;
  };
  auto attachWifi = [&](DetectionEvent &e) {
    if (wifi.reportedSuspects == 0) return;
    const WifiSuspect &s = wifi.suspects[0];
    e.channel = s.channel;
    e.rssi = s.rssi;
    e.bytesPerSec = s.bytesPerSec;
    makeDeviceTag(s.mac, e.deviceTag);
    if (s.vendor != nullptr) std::snprintf(e.ouiVendor, sizeof(e.ouiVendor), "%s", s.vendor);
  };

  if (n < maxOut && shouldRaise(physical_, res.physicalScore, nowMs)) {
    DetectionEvent e = base(EventType::PhysicalAnomaly, res.physicalScore);
    e.evidence = res.evidence & 0xFFu;  // IR + thermal bits
    out[n++] = e;
  }

  // Wireless events are only evaluated on a fresh observation summary so an
  // unchanged summary is never reported twice.
  const bool freshWifi = !haveWifiSummary_ || wifi.tMs != lastWifiSummaryMs_;
  if (freshWifi && wifi.observedSec > 0.0f) {
    lastWifiSummaryMs_ = wifi.tMs;
    haveWifiSummary_ = true;
    if (n < maxOut && shouldRaise(wireless_, res.wirelessScore, nowMs)) {
      DetectionEvent e = base(EventType::WifiActivityAnomaly, res.wirelessScore);
      e.evidence = res.evidence & 0xFFFF00u;
      attachWifi(e);
      out[n++] = e;
    }
  }

  if (association_ && n < maxOut && shouldRaise(combined_, res.combinedScore, nowMs)) {
    DetectionEvent e = base(EventType::CombinedAnomaly, res.combinedScore);
    e.evidence = res.evidence;
    attachWifi(e);
    out[n++] = e;
  }
  return n;
}
