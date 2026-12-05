// Labelled IR trials: measures how well the IR head separates "camera" from
// "no camera" spots.
//   pio run -e hwtest_label -t upload && pio device monitor
//
// Serial commands:
//   1  trial with NO camera in front (sweep a plain object / empty spot)
//   2  trial WITH a camera in front (sweep over the lens)
//   c  recalibrate (hold still 1-2 cm over a plain matte surface, ~2 s)
//   s  summary of all trials so far      r  reset the summary      h  help
//
// Each trial first recalibrates: hold the head still 1-2 cm over a plain
// matte surface (next to the spot you will sweep) during the countdown, so
// the baseline is the reflection of a surface at sweep distance and not of
// open air (with an open-air baseline every nearby surface looks like a huge
// peak). The scan starts once calibration is done and kCountdownMs has passed,
// then samples all IR modules for kTrialMs exactly like the main firmware
// (50 Hz, same IrAnalyzer). A trial counts as "camera-like"
// when its highest IR score reaches the Suspicious band (cfg::kBandSuspicious),
// which is where the main firmware raises an event. Every trial also prints a
// CSV line (prefix "CSV,") for a spreadsheet or tools/evaluate_features.py.
#include <Arduino.h>

#include <algorithm>

#include "AppConfig.h"
#include "IRDetector.h"

namespace {

constexpr uint32_t kTrialMs = 10000;
constexpr uint32_t kCountdownMs = 3000;  // >= IR calibration time (kIrCalibrationSamples x 20 ms = 2 s)
constexpr size_t kModules = IRDetector::kChannels;

enum class Label : uint8_t { NoCamera = 1, Camera = 2 };

struct Trial {
  bool active = false;
  bool counting = false;
  Label label = Label::NoCamera;
  uint32_t startMs = 0;
  uint32_t lastReportMs = 0;
  uint8_t maxScore = 0;
  uint8_t bestModule = 0;
  uint8_t peaks[kModules] = {};
  float maxZ[kModules] = {};
  bool broad = false;
  bool saturated = false;
};

struct Totals {
  uint16_t tp = 0, fn = 0, tn = 0, fp = 0;  // positive = "camera-like"
  uint32_t scoreSum[2] = {0, 0};           // [0] no camera, [1] camera
};

IRDetector detector;
Trial trial;
Totals totals;
uint16_t trialCount = 0;
uint32_t lastSampleMs = 0;
bool wasCalibrating = true;

const char *labelName(Label l) { return l == Label::Camera ? "CAMERA" : "NO_CAMERA"; }

void printHelp() {
  Serial.println("Commands: 1 = no camera trial, 2 = camera trial, c = recalibrate,");
  Serial.println("          s = summary, r = reset summary, h = help");
  Serial.printf("Trial: %lu s calibration (hold still 1-2 cm over a plain surface), then %lu s scan.\n",
                static_cast<unsigned long>(kCountdownMs / 1000), static_cast<unsigned long>(kTrialMs / 1000));
  Serial.println("       Sweep slowly at the same 1-2 cm distance.");
}

void printCsvHeader() {
  Serial.print("CSV,trial,label,max_score,best_module");
  for (size_t m = 0; m < kModules; ++m) Serial.printf(",peaks_m%u", static_cast<unsigned>(m + 1));
  for (size_t m = 0; m < kModules; ++m) Serial.printf(",maxz_m%u", static_cast<unsigned>(m + 1));
  Serial.println(",broad,saturated,verdict,correct");
}

bool calibrating(uint32_t nowMs) { return detector.status(nowMs).calibrating; }

void startTrial(Label label, uint32_t nowMs) {
  if (trial.active) {
    Serial.println("[label] trial already running");
    return;
  }
  trial = Trial();
  trial.active = true;
  trial.counting = true;
  trial.label = label;
  trial.startMs = nowMs;
  trial.lastReportMs = nowMs;
  detector.calibrate();  // applied on the next sample; also clears the peak history
  Serial.printf("\n[label] trial %u: %s. Calibrating: hold STILL 1-2 cm over a plain surface...\n",
                static_cast<unsigned>(trialCount + 1), labelName(label));
}

void beginScan(uint32_t nowMs) {
  trial.counting = false;
  trial.startMs = nowMs;
  trial.lastReportMs = nowMs;
  detector.clearHistory();  // applied on the next sample, before anything is recorded
  Serial.println("[label] calibrated:");
  for (size_t m = 0; m < kModules; ++m) {
    const IrStatus c = detector.channelStatus(m, nowMs);
    Serial.printf("  module %u: baseline %6.0f  noise %5.1f\n", static_cast<unsigned>(m + 1), c.baseline, c.noise);
  }
  Serial.printf("[label] SCANNING %lu s - sweep now\n", static_cast<unsigned long>(kTrialMs / 1000));
}

void recordSample(uint32_t nowMs) {
  for (size_t m = 0; m < kModules; ++m) {
    const IrStatus st = detector.channelStatus(m, nowMs);
    trial.peaks[m] = std::max(trial.peaks[m], st.peaksInWindow);
    trial.maxZ[m] = std::max(trial.maxZ[m], st.z);
    if (st.score > trial.maxScore) {
      trial.maxScore = st.score;
      trial.bestModule = static_cast<uint8_t>(m);
    }
    if (st.evidence & evidence::kIrBroadReflection) trial.broad = true;
    if (st.evidence & evidence::kIrSaturated) trial.saturated = true;
  }
}

void reportProgress(uint32_t nowMs) {
  const IrStatus best = detector.status(nowMs);
  Serial.printf("  t=%2lus  score %3u (module %u)  z:", static_cast<unsigned long>((nowMs - trial.startMs) / 1000),
                best.score, static_cast<unsigned>(best.channel + 1));
  for (size_t m = 0; m < kModules; ++m) Serial.printf(" %6.1f", detector.channelStatus(m, nowMs).z);
  Serial.println();
}

void finishTrial() {
  trial.active = false;
  ++trialCount;
  const bool cameraLike = trial.maxScore >= cfg::kBandSuspicious;
  const bool isCamera = trial.label == Label::Camera;
  const bool correct = cameraLike == isCamera;
  if (isCamera) {
    cameraLike ? ++totals.tp : ++totals.fn;
  } else {
    cameraLike ? ++totals.fp : ++totals.tn;
  }
  totals.scoreSum[isCamera ? 1 : 0] += trial.maxScore;

  Serial.printf("[label] trial %u %s done: max score %u (module %u) -> %s  [%s]\n",
                static_cast<unsigned>(trialCount), labelName(trial.label), trial.maxScore,
                static_cast<unsigned>(trial.bestModule + 1), cameraLike ? "CAMERA-LIKE" : "clear",
                correct ? "CORRECT" : "WRONG");
  for (size_t m = 0; m < kModules; ++m)
    Serial.printf("  module %u: peaks %u  max z %.1f\n", static_cast<unsigned>(m + 1), trial.peaks[m], trial.maxZ[m]);
  if (trial.broad) Serial.println("  note: broad reflection seen (flat glossy surface), score capped at 49");
  if (trial.saturated) Serial.println("  note: sensor saturated (too close / too bright), score capped at 24");

  Serial.printf("CSV,%u,%s,%u,%u", static_cast<unsigned>(trialCount), labelName(trial.label), trial.maxScore,
                static_cast<unsigned>(trial.bestModule + 1));
  for (size_t m = 0; m < kModules; ++m) Serial.printf(",%u", trial.peaks[m]);
  for (size_t m = 0; m < kModules; ++m) Serial.printf(",%.1f", trial.maxZ[m]);
  Serial.printf(",%d,%d,%s,%d\n", trial.broad, trial.saturated, cameraLike ? "camera_like" : "clear", correct);
}

void printSummary() {
  const unsigned cams = totals.tp + totals.fn, clears = totals.tn + totals.fp;
  Serial.printf("\n[label] summary after %u trial(s), threshold score >= %u\n", static_cast<unsigned>(trialCount),
                cfg::kBandSuspicious);
  Serial.printf("  CAMERA    trials %2u: detected %2u, missed %2u", cams, totals.tp, totals.fn);
  if (cams) Serial.printf("  (mean max score %lu)", static_cast<unsigned long>(totals.scoreSum[1] / cams));
  Serial.println();
  Serial.printf("  NO_CAMERA trials %2u: clear %2u, false alarm %2u", clears, totals.tn, totals.fp);
  if (clears) Serial.printf("  (mean max score %lu)", static_cast<unsigned long>(totals.scoreSum[0] / clears));
  Serial.println();
  if (trialCount) Serial.printf("  accuracy %u%%\n", static_cast<unsigned>(100 * (totals.tp + totals.tn) / trialCount));
  if (cams < 5 || clears < 5) Serial.println("  (run at least 5 of each before drawing conclusions)");
}

void handleSerial(uint32_t nowMs) {
  while (Serial.available()) {
    switch (Serial.read()) {
      case '1': startTrial(Label::NoCamera, nowMs); break;
      case '2': startTrial(Label::Camera, nowMs); break;
      case 'c':
        if (trial.active) {
          Serial.println("[label] not during a trial");
          break;
        }
        detector.calibrate();
        wasCalibrating = true;
        Serial.println("[label] calibrating: hold still 1-2 cm over a plain surface...");
        break;
      case 's': printSummary(); break;
      case 'r':
        totals = Totals();
        trialCount = 0;
        Serial.println("[label] summary reset");
        break;
      case 'h': printHelp(); break;
      default: break;  // ignore newlines and unknown keys
    }
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== hwtest_label: labelled IR camera / no-camera trials ===");
  detector.begin();
  Serial.printf("IR x%u %s. Calibrating: hold still 1-2 cm over a plain surface...\n", static_cast<unsigned>(kModules),
                IRDetector::modeName());
  printHelp();
  printCsvHeader();
}

void loop() {
  const uint32_t now = millis();
  handleSerial(now);

  if (now - lastSampleMs < cfg::kIrSampleIntervalMs) return;
  lastSampleMs = now;
  detector.sample(now);

  const bool cal = calibrating(now);
  if (wasCalibrating && !cal && !trial.active) Serial.println("[label] calibration done. Press 1 or 2.");
  wasCalibrating = cal;

  if (!trial.active) return;
  if (trial.counting) {
    if (now - trial.startMs >= kCountdownMs && !cal) beginScan(now);
    return;
  }
  // The sample that applied clearHistory() is the first one recorded.
  recordSample(now);
  if (now - trial.lastReportMs >= 1000) {
    trial.lastReportMs = now;
    reportProgress(now);
  }
  if (now - trial.startMs >= kTrialMs) finishTrial();
}
