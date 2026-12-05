// Host unit tests for IrAnalyzer.  Run: pio test -e native -f test_ir
#include <unity.h>

#include "IrAnalyzer.h"

namespace {

uint32_t gT = 0;
uint32_t gRng = 12345;

// deterministic pseudo-noise in [-amp, amp]
float noise(float amp) {
  gRng = gRng * 1103515245u + 12345u;
  return amp * ((static_cast<float>((gRng >> 8) & 0xFFFF) / 32767.5f) - 1.0f);
}

void feed(IrAnalyzer &a, float level, uint32_t ms, float amp = 3.0f, bool sat = false) {
  for (uint32_t t = 0; t < ms; t += 20) {
    gT += 20;
    a.update(level + noise(amp), sat, gT);
  }
}

IrAnalyzer calibrated(float base = 1000.0f) {
  IrAnalyzer a;
  a.startCalibration();
  feed(a, base, 20 * (cfg::kIrCalibrationSamples + 5));
  return a;
}

}  // namespace

void setUp() {
  gT = 0;
  gRng = 12345;
}
void tearDown() {}

void test_calibration_sets_baseline_and_noise_floor() {
  IrAnalyzer a = calibrated(1000.0f);
  TEST_ASSERT_TRUE(a.calibrated());
  TEST_ASSERT_FALSE(a.calibrating());
  TEST_ASSERT_FLOAT_WITHIN(3.0f, 1000.0f, a.baseline());
  TEST_ASSERT_TRUE(a.noise() >= cfg::kIrMinNoiseCounts);
}

void test_uncalibrated_scores_zero() {
  IrAnalyzer a;
  feed(a, 3000.0f, 1000);
  TEST_ASSERT_EQUAL_UINT8(0, a.score(gT));
}

void test_single_sample_spike_rejected() {
  IrAnalyzer a = calibrated();
  feed(a, 1000.0f, 500);
  gT += 20;
  a.update(1800.0f, false, gT);  // one-sample glitch
  feed(a, 1000.0f, 500);
  TEST_ASSERT_EQUAL_UINT8(0, a.peaksInWindow(gT));
  TEST_ASSERT_TRUE(a.score(gT) < cfg::kBandWeak);
}

void test_short_peak_counts_once_as_weak() {
  IrAnalyzer a = calibrated();
  feed(a, 1000.0f, 400);
  feed(a, 1200.0f, 200);  // 10 samples ~ a lens glint during a sweep
  feed(a, 1000.0f, 400);
  TEST_ASSERT_EQUAL_UINT8(1, a.peaksInWindow(gT));
  const uint8_t s = a.score(gT);
  TEST_ASSERT_TRUE(s >= cfg::kBandWeak);
  TEST_ASSERT_TRUE(s < cfg::kBandSuspicious);
  TEST_ASSERT_TRUE(a.evidence(gT) & evidence::kIrPeak);
}

void test_repeated_peaks_reach_suspicious() {
  IrAnalyzer a = calibrated();
  for (int i = 0; i < 3; ++i) {
    feed(a, 1000.0f, 800);
    feed(a, 1200.0f, 200);
  }
  feed(a, 1000.0f, 400);
  TEST_ASSERT_EQUAL_UINT8(3, a.peaksInWindow(gT));
  TEST_ASSERT_TRUE(a.score(gT) >= cfg::kBandSuspicious);
  TEST_ASSERT_TRUE(a.evidence(gT) & evidence::kIrRepeatedPeaks);
}

void test_peaks_expire_after_repeat_window() {
  IrAnalyzer a = calibrated();
  feed(a, 1200.0f, 200);
  feed(a, 1000.0f, 200);
  TEST_ASSERT_EQUAL_UINT8(1, a.peaksInWindow(gT));
  feed(a, 1000.0f, cfg::kIrRepeatWindowMs + 1000);
  TEST_ASSERT_EQUAL_UINT8(0, a.peaksInWindow(gT));
}

void test_clear_history_keeps_calibration() {
  IrAnalyzer a = calibrated();
  for (int i = 0; i < 2; ++i) {
    feed(a, 1000.0f, 400);
    feed(a, 1200.0f, 200);
  }
  feed(a, 1000.0f, 200);
  TEST_ASSERT_EQUAL_UINT8(2, a.peaksInWindow(gT));
  a.clearHistory();
  TEST_ASSERT_EQUAL_UINT8(0, a.peaksInWindow(gT));
  TEST_ASSERT_TRUE(a.calibrated());
  TEST_ASSERT_FLOAT_WITHIN(3.0f, 1000.0f, a.baseline());
  feed(a, 1200.0f, 200);  // still detects new peaks without recalibration
  feed(a, 1000.0f, 200);
  TEST_ASSERT_EQUAL_UINT8(1, a.peaksInWindow(gT));
}

void test_broad_plateau_is_not_a_lens_peak() {
  IrAnalyzer a = calibrated();
  feed(a, 1300.0f, 3000);  // mirror / glossy panel held in view
  feed(a, 1000.0f, 400);
  TEST_ASSERT_EQUAL_UINT8(0, a.peaksInWindow(gT));
  TEST_ASSERT_TRUE(a.evidence(gT) & evidence::kIrBroadReflection);
  // even later short peaks stay capped while the broad reflection is recent
  for (int i = 0; i < 3; ++i) {
    feed(a, 1200.0f, 200);
    feed(a, 1000.0f, 400);
  }
  TEST_ASSERT_TRUE(a.score(gT) < cfg::kBandSuspicious);
}

void test_saturation_caps_score() {
  IrAnalyzer a = calibrated();
  for (int i = 0; i < 3; ++i) {
    feed(a, 1000.0f, 400);
    feed(a, 4095.0f, 200, 0.0f, true);
  }
  TEST_ASSERT_EQUAL_UINT8(0, a.peaksInWindow(gT));
  TEST_ASSERT_TRUE(a.evidence(gT) & evidence::kIrSaturated);
  TEST_ASSERT_TRUE(a.score(gT) < cfg::kBandWeak);
  TEST_ASSERT_EQUAL(static_cast<int>(DataQuality::Poor), static_cast<int>(a.quality(gT)));
}

void test_sensitivity_scales_threshold() {
  IrAnalyzer a;
  const float t1 = a.threshold();
  a.setSensitivity(2.0f);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, t1 / 2.0f, a.threshold());
  a.setSensitivity(100.0f);  // clamped
  TEST_ASSERT_FLOAT_WITHIN(0.01f, t1 / 4.0f, a.threshold());
}

void test_baseline_tracks_slow_drift() {
  IrAnalyzer a = calibrated(1000.0f);
  // +20 counts drift over 30 s (ambient light change) must not create peaks
  for (int step = 0; step < 30; ++step) feed(a, 1000.0f + step * (20.0f / 30.0f), 1000);
  TEST_ASSERT_EQUAL_UINT8(0, a.peaksInWindow(gT));
  TEST_ASSERT_TRUE(a.baseline() > 1005.0f);
}

void test_digital_mode_peaks() {
  IrAnalyzerConfig c;
  c.digital = true;
  IrAnalyzer a(c);
  a.startCalibration();
  feed(a, 0.0f, 20 * (cfg::kIrCalibrationSamples + 5), 0.0f);
  TEST_ASSERT_TRUE(a.calibrated());
  for (int i = 0; i < 2; ++i) {
    feed(a, 0.0f, 400, 0.0f);
    feed(a, 1.0f, 200, 0.0f);
  }
  feed(a, 0.0f, 200, 0.0f);
  TEST_ASSERT_EQUAL_UINT8(2, a.peaksInWindow(gT));
  TEST_ASSERT_TRUE(a.score(gT) >= cfg::kBandSuspicious);
  TEST_ASSERT_EQUAL(static_cast<int>(DataQuality::Fair), static_cast<int>(a.quality(gT)));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_calibration_sets_baseline_and_noise_floor);
  RUN_TEST(test_uncalibrated_scores_zero);
  RUN_TEST(test_single_sample_spike_rejected);
  RUN_TEST(test_short_peak_counts_once_as_weak);
  RUN_TEST(test_repeated_peaks_reach_suspicious);
  RUN_TEST(test_peaks_expire_after_repeat_window);
  RUN_TEST(test_clear_history_keeps_calibration);
  RUN_TEST(test_broad_plateau_is_not_a_lens_peak);
  RUN_TEST(test_saturation_caps_score);
  RUN_TEST(test_sensitivity_scales_threshold);
  RUN_TEST(test_baseline_tracks_slow_drift);
  RUN_TEST(test_digital_mode_peaks);
  return UNITY_END();
}
