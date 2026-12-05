#include "SensorTypes.h"

const char *healthName(HealthStatus h) {
  switch (h) {
    case HealthStatus::Ok: return "ok";
    case HealthStatus::Degraded: return "degraded";
    case HealthStatus::Failed: return "failed";
    case HealthStatus::NotInstalled: return "not_installed";
    default: return "unknown";
  }
}

const char *qualityName(DataQuality q) {
  switch (q) {
    case DataQuality::Poor: return "poor";
    case DataQuality::Fair: return "fair";
    case DataQuality::Good: return "good";
    default: return "none";
  }
}

const char *bandName(SuspicionBand b) {
  switch (b) {
    case SuspicionBand::Weak: return "Weak indication";
    case SuspicionBand::Suspicious: return "Suspicious observation";
    case SuspicionBand::Strong: return "Strong anomaly - verify manually";
    default: return "Low observed suspicion";
  }
}

const char *bandSlug(SuspicionBand b) {
  switch (b) {
    case SuspicionBand::Weak: return "weak_indication";
    case SuspicionBand::Suspicious: return "requires_verification";
    case SuspicionBand::Strong: return "strong_anomaly_verify_manually";
    default: return "low";
  }
}

const char *recommendationText(Recommendation r) {
  switch (r) {
    case Recommendation::Calibrate: return "Calibrate sensors on a plain surface";
    case Recommendation::CheckSensors: return "Check sensor wiring";
    case Recommendation::InspectReflectionPoint: return "Inspect aimed spot with a flashlight";
    case Recommendation::InspectWarmObject: return "Inspect the warm object";
    case Recommendation::IdentifyWirelessDevice: return "Identify device: router list / power-cycle test";
    case Recommendation::RepeatObservation: return "Repeat observation";
    default: return "No action";
  }
}

const char *recommendationSlug(Recommendation r) {
  switch (r) {
    case Recommendation::Calibrate: return "calibrate";
    case Recommendation::CheckSensors: return "check_sensors";
    case Recommendation::InspectReflectionPoint: return "inspect_reflection_point";
    case Recommendation::InspectWarmObject: return "inspect_warm_object";
    case Recommendation::IdentifyWirelessDevice: return "identify_wireless_device";
    case Recommendation::RepeatObservation: return "repeat_observation";
    default: return "none";
  }
}

const char *eventTypeSlug(EventType t) {
  switch (t) {
    case EventType::WifiActivityAnomaly: return "wifi_activity_anomaly";
    case EventType::CombinedAnomaly: return "combined_anomaly";
    default: return "physical_anomaly";
  }
}

namespace evidence {
size_t toSlugs(uint32_t mask, const char **out, size_t maxItems) {
  static const struct {
    uint32_t bit;
    const char *slug;
  } kMap[] = {
      {kIrPeak, "ir_reflection_peak"},
      {kIrRepeatedPeaks, "ir_repeatable_peaks"},
      {kIrBroadReflection, "ir_broad_reflection"},
      {kIrSaturated, "ir_saturated"},
      {kThermalHotSpot, "thermal_hot_spot"},
      {kThermalRepeated, "thermal_repeated"},
      {kWifiSustainedData, "sustained_data_frames"},
      {kWifiUpstreamDominant, "upstream_dominant"},
      {kWifiRepeatedBursts, "repeated_activity_bursts"},
      {kWifiLargeFrames, "large_frames"},
      {kWifiPersistent, "persistent_across_sessions"},
      {kWifiCameraVendorOui, "camera_vendor_oui"},
      {kWifiIotModuleOui, "iot_module_oui"},
      {kWifiCameraLikeSsid, "camera_like_ssid"},
      {kWifiRandomizedMac, "randomized_mac"},
      {kWifiBulkTransferLike, "bulk_transfer_like"},
      {kWifiApSource, "access_point_source"},
      {kAssociationConfirmed, "association_confirmed"},
  };
  size_t n = 0;
  for (const auto &m : kMap) {
    if (n >= maxItems) break;
    if (mask & m.bit) out[n++] = m.slug;
  }
  return n;
}
}  // namespace evidence

namespace uncertainty {
size_t toSlugs(uint32_t mask, const char **out, size_t maxItems) {
  static const struct {
    uint32_t bit;
    const char *slug;
  } kMap[] = {
      {kHeuristicOnly, "heuristic_only"},
      {kNo5GHzCoverage, "no_5ghz_coverage"},
      {kEncryptedPayload, "encrypted_payload_metadata_only"},
      {kShortObservation, "short_observation"},
      {kWeakSignal, "weak_signal"},
      {kFramesDropped, "frames_dropped"},
      {kIrUnavailable, "ir_unavailable"},
      {kThermalUnavailable, "thermal_unavailable"},
      {kWifiUnavailable, "wifi_unavailable"},
      {kHeatOnly, "heat_only"},
      {kSensorUncalibrated, "sensor_uncalibrated"},
      {kNotAssociated, "physical_and_wireless_not_associated"},
  };
  size_t n = 0;
  for (const auto &m : kMap) {
    if (n >= maxItems) break;
    if (mask & m.bit) out[n++] = m.slug;
  }
  return n;
}
}  // namespace uncertainty

uint32_t fnv1a32(const uint8_t *data, size_t len, uint32_t seed) {
  uint32_t h = seed;
  for (size_t i = 0; i < len; ++i) {
    h ^= data[i];
    h *= 16777619u;
  }
  return h;
}
