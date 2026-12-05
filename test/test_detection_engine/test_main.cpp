// Host unit tests for DetectionEngine fusion and event generation.
// Run: pio test -e native -f test_detection_engine
#include <unity.h>

#include <cstring>

#include "DetectionEngine.h"
#include "EventQueue.h"

namespace {

IrStatus ir(uint8_t score, HealthStatus h = HealthStatus::Ok) {
  IrStatus s;
  s.health = h;
  s.calibrated = true;
  s.score = score;
  s.quality = DataQuality::Good;
  return s;
}

ThermalStatus th(uint8_t score, HealthStatus h = HealthStatus::Ok) {
  ThermalStatus s;
  s.health = h;
  s.calibrated = true;
  s.score = score;
  s.quality = DataQuality::Good;
  return s;
}

WifiSummary wifiSum(uint8_t score, uint32_t tMs = 1000) {
  WifiSummary w;
  w.tMs = tMs;
  w.health = HealthStatus::Ok;
  w.observedSec = 40;
  w.framesCaptured = 1000;
  w.topScore = score;
  w.reportedSuspects = 1;
  w.suspects[0].score = score;
  w.suspects[0].channel = 6;
  for (int i = 0; i < 6; ++i) w.suspects[0].mac[i] = static_cast<uint8_t>(i + 1);
  w.suspects[0].evidence = evidence::kWifiSustainedData;
  return w;
}

WifiSummary noWifi() {
  WifiSummary w;
  w.health = HealthStatus::Ok;
  return w;
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_bands_match_specification() {
  DetectionEngine e;
  TEST_ASSERT_EQUAL(static_cast<int>(SuspicionBand::Low), static_cast<int>(e.bandFor(24)));
  TEST_ASSERT_EQUAL(static_cast<int>(SuspicionBand::Weak), static_cast<int>(e.bandFor(25)));
  TEST_ASSERT_EQUAL(static_cast<int>(SuspicionBand::Weak), static_cast<int>(e.bandFor(49)));
  TEST_ASSERT_EQUAL(static_cast<int>(SuspicionBand::Suspicious), static_cast<int>(e.bandFor(50)));
  TEST_ASSERT_EQUAL(static_cast<int>(SuspicionBand::Suspicious), static_cast<int>(e.bandFor(74)));
  TEST_ASSERT_EQUAL(static_cast<int>(SuspicionBand::Strong), static_cast<int>(e.bandFor(75)));
}

void test_heat_only_never_strong() {
  DetectionEngine e;
  const DetectionResult r = e.evaluate(ir(0), th(100), noWifi(), 0);
  TEST_ASSERT_TRUE(r.physicalScore < cfg::kBandStrong);
  TEST_ASSERT_TRUE(r.uncertainty & uncertainty::kHeatOnly);
  TEST_ASSERT_EQUAL(static_cast<int>(Recommendation::InspectWarmObject), static_cast<int>(r.recommendation));
}

void test_ir_and_thermal_fuse_to_strong() {
  DetectionEngine e;
  const DetectionResult r = e.evaluate(ir(80), th(80), noWifi(), 0);
  TEST_ASSERT_TRUE(r.physicalScore >= cfg::kBandStrong);
  TEST_ASSERT_FALSE(r.uncertainty & uncertainty::kHeatOnly);
  TEST_ASSERT_EQUAL(static_cast<int>(Recommendation::InspectReflectionPoint), static_cast<int>(r.recommendation));
  TEST_ASSERT_EQUAL_UINT8(sensors::kIr | sensors::kThermal, r.sensorsMask);
}

void test_wireless_kept_separate_without_association() {
  DetectionEngine e;
  DetectionResult r = e.evaluate(ir(40), th(0), wifiSum(80), 0);
  TEST_ASSERT_EQUAL_UINT8(80, r.wirelessScore);
  TEST_ASSERT_EQUAL_UINT8(80, r.combinedScore);  // max, not fused
  TEST_ASSERT_TRUE(r.uncertainty & uncertainty::kNotAssociated);
  TEST_ASSERT_EQUAL(static_cast<int>(Recommendation::IdentifyWirelessDevice), static_cast<int>(r.recommendation));

  e.setAssociationConfirmed(true);
  r = e.evaluate(ir(40), th(0), wifiSum(80), 0);
  TEST_ASSERT_TRUE(r.combinedScore > 80);
  TEST_ASSERT_TRUE(r.evidence & evidence::kAssociationConfirmed);
  TEST_ASSERT_FALSE(r.uncertainty & uncertainty::kNotAssociated);
}

void test_failed_sensors_do_not_contribute() {
  DetectionEngine e;
  const DetectionResult r = e.evaluate(ir(90, HealthStatus::Failed), th(90, HealthStatus::NotInstalled), noWifi(), 0);
  TEST_ASSERT_EQUAL_UINT8(0, r.physicalScore);
  TEST_ASSERT_EQUAL_UINT8(0, r.sensorsMask);
  TEST_ASSERT_TRUE(r.uncertainty & uncertainty::kIrUnavailable);
  TEST_ASSERT_TRUE(r.uncertainty & uncertainty::kThermalUnavailable);
  TEST_ASSERT_EQUAL(static_cast<int>(Recommendation::CheckSensors), static_cast<int>(r.recommendation));
  TEST_ASSERT_EQUAL(static_cast<int>(DataQuality::None), static_cast<int>(r.quality));
}

void test_uncalibrated_sensor_requests_calibration() {
  DetectionEngine e;
  IrStatus i = ir(90);
  i.calibrated = false;
  const DetectionResult r = e.evaluate(i, th(0), noWifi(), 0);
  TEST_ASSERT_EQUAL_UINT8(0, r.physicalScore);
  TEST_ASSERT_EQUAL(static_cast<int>(Recommendation::Calibrate), static_cast<int>(r.recommendation));
}

void test_physical_event_dedup_hysteresis_and_cooldown() {
  DetectionEngine e;
  DetectionEvent ev[3];
  const WifiSummary w = noWifi();
  uint32_t t = 0;
  auto step = [&](uint8_t irScore) {
    const IrStatus i = ir(irScore);
    const ThermalStatus h = th(0);
    const DetectionResult r = e.evaluate(i, h, w, t);
    return e.collectEvents(r, i, h, w, t, ev, 3);
  };
  TEST_ASSERT_EQUAL_UINT32(1, step(70));  // 0.85*70 = 60 -> suspicious
  t += 1000;
  TEST_ASSERT_EQUAL_UINT32(0, step(70));  // still high: no duplicate
  t += 1000;
  TEST_ASSERT_EQUAL_UINT32(0, step(55));  // 47: inside hysteresis band, not re-armed
  t += 1000;
  TEST_ASSERT_EQUAL_UINT32(0, step(70));
  t += 1000;
  TEST_ASSERT_EQUAL_UINT32(0, step(10));  // re-armed
  t += 1000;
  TEST_ASSERT_EQUAL_UINT32(0, step(70));  // re-armed but cooldown not over
  t += cfg::kEventCooldownMs;
  TEST_ASSERT_EQUAL_UINT32(0, step(10));
  TEST_ASSERT_EQUAL_UINT32(1, step(70));  // re-armed and cooled down
  t += 1000;
  TEST_ASSERT_EQUAL_UINT32(1, step(100));  // escalation to strong is always reported
  TEST_ASSERT_EQUAL(static_cast<int>(SuspicionBand::Strong), static_cast<int>(ev[0].band));
  TEST_ASSERT_EQUAL(static_cast<int>(EventType::PhysicalAnomaly), static_cast<int>(ev[0].type));
}

void test_wifi_event_only_on_fresh_summary_with_tag() {
  DetectionEngine e;
  e.setTagSalt(0xABCD1234u);
  DetectionEvent ev[3];
  const IrStatus i = ir(0);
  const ThermalStatus h = th(0);
  WifiSummary w = wifiSum(60, 5000);
  DetectionResult r = e.evaluate(i, h, w, 5000);
  TEST_ASSERT_EQUAL_UINT32(1, e.collectEvents(r, i, h, w, 5000, ev, 3));
  TEST_ASSERT_EQUAL(static_cast<int>(EventType::WifiActivityAnomaly), static_cast<int>(ev[0].type));
  TEST_ASSERT_EQUAL_UINT8(6, ev[0].channel);
  TEST_ASSERT_EQUAL_UINT32(8, strlen(ev[0].deviceTag));
  TEST_ASSERT_TRUE(ev[0].evidence & evidence::kWifiSustainedData);
  // same summary evaluated again much later: no duplicate
  r = e.evaluate(i, h, w, 500000);
  TEST_ASSERT_EQUAL_UINT32(0, e.collectEvents(r, i, h, w, 500000, ev, 3));

  char a[9], b[9];
  e.makeDeviceTag(w.suspects[0].mac, a);
  e.setTagSalt(1);
  e.makeDeviceTag(w.suspects[0].mac, b);
  TEST_ASSERT_TRUE(strcmp(a, b) != 0);  // salt changes the pseudonym
}

void test_event_queue_bounded_drop_oldest() {
  EventQueue<DetectionEvent, 3> q;
  for (uint32_t i = 1; i <= 5; ++i) {
    DetectionEvent e;
    e.seq = i;
    q.push(e);
  }
  TEST_ASSERT_EQUAL_UINT32(3, q.size());
  TEST_ASSERT_EQUAL_UINT32(2, q.dropped());
  TEST_ASSERT_EQUAL_UINT32(3, q.front()->seq);
  q.pop();
  TEST_ASSERT_EQUAL_UINT32(4, q.front()->seq);
  DetectionEvent out[3];
  TEST_ASSERT_EQUAL_UINT32(2, q.copyOut(out, 3));
  TEST_ASSERT_EQUAL_UINT32(5, out[1].seq);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_bands_match_specification);
  RUN_TEST(test_heat_only_never_strong);
  RUN_TEST(test_ir_and_thermal_fuse_to_strong);
  RUN_TEST(test_wireless_kept_separate_without_association);
  RUN_TEST(test_failed_sensors_do_not_contribute);
  RUN_TEST(test_uncalibrated_sensor_requests_calibration);
  RUN_TEST(test_physical_event_dedup_hysteresis_and_cooldown);
  RUN_TEST(test_wifi_event_only_on_fresh_summary_with_tag);
  RUN_TEST(test_event_queue_bounded_drop_oldest);
  return UNITY_END();
}
