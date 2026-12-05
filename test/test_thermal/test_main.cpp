// Host unit tests for ThermalAnalyzer.  Run: pio test -e native -f test_thermal
#include <unity.h>

#include <cmath>

#include "ThermalAnalyzer.h"

namespace {
uint32_t gT = 0;
using R = ThermalAnalyzer::SampleResult;

void feed(ThermalAnalyzer &a, float amb, float obj, uint32_t ms) {
  for (uint32_t t = 0; t < ms; t += 250) {
    gT += 250;
    a.update(amb, obj, gT);
  }
}

ThermalAnalyzer calibrated(float amb = 24.0f, float obj = 23.5f) {
  ThermalAnalyzer a;
  a.startCalibration();
  feed(a, amb, obj, 250 * (cfg::kThermalCalibrationSamples + 2));
  return a;
}
}  // namespace

void setUp() { gT = 0; }
void tearDown() {}

void test_rejects_invalid_readings() {
  ThermalAnalyzer a;
  TEST_ASSERT_EQUAL(static_cast<int>(R::RejectedInvalid), static_cast<int>(a.update(NAN, 25.0f, 1)));
  TEST_ASSERT_EQUAL(static_cast<int>(R::RejectedInvalid), static_cast<int>(a.update(25.0f, INFINITY, 2)));
  TEST_ASSERT_EQUAL(static_cast<int>(R::RejectedInvalid), static_cast<int>(a.update(25.0f, 1000.0f, 3)));
  TEST_ASSERT_EQUAL(static_cast<int>(R::RejectedInvalid), static_cast<int>(a.update(-60.0f, 25.0f, 4)));
  TEST_ASSERT_EQUAL(static_cast<int>(R::Accepted), static_cast<int>(a.update(25.0f, 25.0f, 5)));
  TEST_ASSERT_EQUAL_UINT32(4, a.rejectedSamples());
}

void test_spike_rejected_but_step_change_accepted() {
  ThermalAnalyzer a;
  feed(a, 25.0f, 25.0f, 2000);
  TEST_ASSERT_EQUAL(static_cast<int>(R::RejectedSpike), static_cast<int>(a.update(25.0f, 60.0f, ++gT)));
  TEST_ASSERT_EQUAL(static_cast<int>(R::RejectedSpike), static_cast<int>(a.update(25.0f, 60.0f, ++gT)));
  // third consecutive -> genuine change (sensor re-aimed at a hot object)
  TEST_ASSERT_EQUAL(static_cast<int>(R::Accepted), static_cast<int>(a.update(25.0f, 60.0f, ++gT)));
}

void test_delta_and_reference_calibration() {
  ThermalAnalyzer a = calibrated(24.0f, 23.5f);
  TEST_ASSERT_TRUE(a.calibrated());
  TEST_ASSERT_FLOAT_WITHIN(0.01f, -0.5f, a.deltaC());
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.0f, a.relDeltaC());
  feed(a, 24.0f, 25.5f, 2000);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 1.5f, a.deltaC());
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 2.0f, a.relDeltaC());
}

void test_single_hot_spot_is_weak_or_suspicious_not_strong() {
  ThermalAnalyzer a = calibrated();
  feed(a, 24.0f, 27.5f, 2000);  // +4 C over reference
  feed(a, 24.0f, 23.5f, 2000);
  TEST_ASSERT_EQUAL_UINT8(1, a.anomaliesInWindow(gT));
  const uint8_t s = a.score(gT);
  TEST_ASSERT_TRUE(s >= cfg::kBandWeak);
  TEST_ASSERT_TRUE(s < cfg::kBandStrong);
}

void test_repeated_hot_spot_raises_score() {
  ThermalAnalyzer a = calibrated();
  for (int i = 0; i < 2; ++i) {
    feed(a, 24.0f, 27.5f, 2000);
    feed(a, 24.0f, 23.5f, 2000);
  }
  TEST_ASSERT_EQUAL_UINT8(2, a.anomaliesInWindow(gT));
  TEST_ASSERT_TRUE(a.score(gT) >= cfg::kBandSuspicious);
  TEST_ASSERT_TRUE(a.evidence(gT) & evidence::kThermalRepeated);
}

void test_brief_warm_blip_not_confirmed() {
  ThermalAnalyzer a = calibrated();
  feed(a, 24.0f, 27.5f, 500);  // 2 samples < confirmSamples
  feed(a, 24.0f, 23.5f, 2000);
  TEST_ASSERT_EQUAL_UINT8(0, a.anomaliesInWindow(gT));
}

void test_cold_spot_scores_zero() {
  ThermalAnalyzer a = calibrated();
  feed(a, 24.0f, 18.0f, 3000);  // window / air-conditioning vent
  TEST_ASSERT_EQUAL_UINT8(0, a.score(gT));
}

void test_ambient_drift_marks_poor_quality_and_caps() {
  ThermalAnalyzer a = calibrated();
  // ambient rising 3 C/min: module held in a warm hand
  for (int i = 0; i < 40; ++i) {
    gT += 250;
    const float amb = 24.0f + i * (3.0f / 240.0f);
    a.update(amb, amb + 4.0f, gT);
  }
  TEST_ASSERT_EQUAL(static_cast<int>(DataQuality::Poor), static_cast<int>(a.quality()));
  TEST_ASSERT_TRUE(a.score(gT) < cfg::kBandSuspicious);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_rejects_invalid_readings);
  RUN_TEST(test_spike_rejected_but_step_change_accepted);
  RUN_TEST(test_delta_and_reference_calibration);
  RUN_TEST(test_single_hot_spot_is_weak_or_suspicious_not_strong);
  RUN_TEST(test_repeated_hot_spot_raises_score);
  RUN_TEST(test_brief_warm_blip_not_confirmed);
  RUN_TEST(test_cold_spot_scores_zero);
  RUN_TEST(test_ambient_drift_marks_poor_quality_and_caps);
  return UNITY_END();
}
