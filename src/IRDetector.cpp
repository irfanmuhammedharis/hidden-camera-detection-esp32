#include "IRDetector.h"

#include <algorithm>

namespace {
constexpr uint32_t kRailStuckMs = 10000;  // at the clipping rail this long = blinded or shorted

constexpr int kAnalogPins[4] = {PIN_IR_ANALOG, PIN_IR_ANALOG_2, PIN_IR_ANALOG_3, PIN_IR_ANALOG_4};
constexpr int kEmitterPins[4] = {PIN_IR_EMITTER, PIN_IR_EMITTER_2, PIN_IR_EMITTER_3, PIN_IR_EMITTER_4};

// Only the rail that strong reflection drives the output to is clipping. The
// opposite rail is the module's idle level with nothing in range (AO pulled up
// to VCC on inverted modules) and is a valid "no reflection" reading.
bool clipped(float counts) {
  return IR_ANALOG_INVERTED ? counts <= cfg::kIrSaturationMarginCounts
                            : counts >= cfg::kAdcMaxCounts - cfg::kIrSaturationMarginCounts;
}
}  // namespace

const char *IRDetector::modeName() {
#if IR_SENSOR_MODE == IR_MODE_PASSIVE
  return "passive";
#elif IR_SENSOR_MODE == IR_MODE_ACTIVE_MODULATED
  return "active_modulated";
#else
  return "active_constant";
#endif
}

bool IRDetector::begin() {
  IrAnalyzerConfig c;
  c.digital = (IR_HAS_ANALOG == 0);

#if IR_HAS_ANALOG
  analogReadResolution(12);
#else
  pinMode(PIN_IR_DIGITAL, INPUT);  // module drives DO with its own pull-up
#endif
  for (size_t i = 0; i < kChannels; ++i) {
    Channel &ch = ch_[i];
    ch.pin = kAnalogPins[i];
    ch.emitter = kEmitterPins[i];
    ch.analyzer.setConfig(c);
#if IR_HAS_ANALOG
    analogSetPinAttenuation(ch.pin, ADC_11db);  // ~0.15-3.1 V usable range
    pinMode(ch.pin, INPUT);
#endif
#if IR_SENSOR_MODE == IR_MODE_ACTIVE_MODULATED
    if (ch.emitter < 0) {
      Serial.printf("[ir] module %u has no emitter pin; modulated mode needs one per module\n",
                    static_cast<unsigned>(i + 1));
      ch.health = HealthStatus::Failed;
      continue;
    }
#endif
    if (ch.emitter >= 0) {
      pinMode(ch.emitter, OUTPUT);
      digitalWrite(ch.emitter, LOW);
    }
    ch.health = HealthStatus::Ok;
    ch.analyzer.startCalibration();
  }
  return true;
}

int IRDetector::readAdc(int pin) {
#if IR_HAS_ANALOG
  // 4-sample average reduces ESP32 ADC quantisation noise by ~2x.
  int sum = 0;
  for (int i = 0; i < 4; ++i) sum += analogRead(pin);
  return sum / 4;
#else
  (void)pin;
  const bool active = digitalRead(PIN_IR_DIGITAL) == (IR_DIGITAL_ACTIVE_LOW ? LOW : HIGH);
  return active ? 1 : 0;
#endif
}

void IRDetector::updateHealth(Channel &c, int raw, uint32_t nowMs) {
#if IR_HAS_ANALOG
  const bool rail = clipped(static_cast<float>(raw));
  if (rail && !c.atRail) c.railSinceMs = nowMs;
  c.atRail = rail;
  c.health = (rail && nowMs - c.railSinceMs > kRailStuckMs) ? HealthStatus::Degraded : HealthStatus::Ok;
#else
  (void)raw;
  (void)nowMs;
  c.health = HealthStatus::Ok;
#endif
}

void IRDetector::sampleChannel(Channel &c, uint32_t nowMs) {
  float signal = 0;
  bool saturated = false;

#if !IR_HAS_ANALOG
  c.lastRaw = readAdc(c.pin);
  signal = static_cast<float>(c.lastRaw);
#else
  const float maxCounts = cfg::kAdcMaxCounts;
#if IR_SENSOR_MODE == IR_MODE_ACTIVE_MODULATED
  long on = 0, off = 0;
  for (uint8_t i = 0; i < cfg::kIrModulatedPairs; ++i) {
    digitalWrite(c.emitter, HIGH);
    delayMicroseconds(cfg::kIrEmitterSettleUs);
    const int vOn = readAdc(c.pin);
    digitalWrite(c.emitter, LOW);
    delayMicroseconds(cfg::kIrEmitterSettleUs);
    const int vOff = readAdc(c.pin);
    on += vOn;
    off += vOff;
    if (clipped(vOn) || clipped(vOff)) saturated = true;
  }
  const float meanOn = static_cast<float>(on) / cfg::kIrModulatedPairs;
  const float meanOff = static_cast<float>(off) / cfg::kIrModulatedPairs;
  c.lastRaw = static_cast<int>(meanOn);
  signal = IR_ANALOG_INVERTED ? (meanOff - meanOn) : (meanOn - meanOff);
#else
  c.lastRaw = readAdc(c.pin);
  saturated = clipped(c.lastRaw);
  signal = IR_ANALOG_INVERTED ? (maxCounts - c.lastRaw) : static_cast<float>(c.lastRaw);
#endif  // IR_SENSOR_MODE
#endif  // IR_HAS_ANALOG

  updateHealth(c, c.lastRaw, nowMs);
  c.analyzer.update(signal, saturated, nowMs);
}

void IRDetector::sample(uint32_t nowMs) {
  const bool cal = calibrateRequested_.exchange(false);
  const bool clr = clearRequested_.exchange(false);
  const float s = sensitivityRequested_.exchange(-1.0f);
  for (Channel &c : ch_) {
    if (c.health == HealthStatus::Failed) continue;
    if (cal) c.analyzer.startCalibration();
    if (clr) c.analyzer.clearHistory();
    if (s > 0) c.analyzer.setSensitivity(s);
    sampleChannel(c, nowMs);
  }
}

IrStatus IRDetector::channelStatus(size_t i, uint32_t nowMs) const {
  const Channel &c = ch_[i];
  IrStatus st;
  st.tMs = nowMs;
  st.health = c.health;
  st.raw = static_cast<int16_t>(c.lastRaw);
  c.analyzer.fillStatus(st, nowMs);
  st.channel = static_cast<uint8_t>(i);
  st.channelCount = static_cast<uint8_t>(kChannels);
  return st;
}

IrStatus IRDetector::status(uint32_t nowMs) const {
  IrStatus ch[kChannels];
  for (size_t i = 0; i < kChannels; ++i) ch[i] = channelStatus(i, nowMs);
  return combine(ch, kChannels);
}

IrStatus IRDetector::combine(const IrStatus *channels, size_t n) {
  IrStatus out = channels[0];
  bool allCalibrated = true, anyCalibrating = false, anyUsable = false, anyImpaired = false;
  uint32_t ev = 0;
  DataQuality q = DataQuality::Good;
  for (size_t i = 0; i < n; ++i) {
    const IrStatus &c = channels[i];
    const bool usable = c.health == HealthStatus::Ok || c.health == HealthStatus::Degraded;
    if (!usable) {
      anyImpaired = true;
      continue;
    }
    anyUsable = true;
    if (c.health != HealthStatus::Ok) anyImpaired = true;
    allCalibrated = allCalibrated && c.calibrated;
    anyCalibrating = anyCalibrating || c.calibrating;
    ev |= c.evidence;
    q = static_cast<DataQuality>(std::min(static_cast<uint8_t>(q), static_cast<uint8_t>(c.quality)));
    const bool outUsable = out.health == HealthStatus::Ok || out.health == HealthStatus::Degraded;
    if (!outUsable || c.score > out.score || (c.score == out.score && c.z > out.z)) out = c;
  }
  if (!anyUsable) {
    out.health = HealthStatus::Failed;
    return out;
  }
  // One impaired module degrades the head but the others keep scanning.
  out.health = anyImpaired ? HealthStatus::Degraded : HealthStatus::Ok;
  out.calibrated = allCalibrated;
  out.calibrating = anyCalibrating;
  out.evidence = ev;
  out.quality = q;
  out.channelCount = static_cast<uint8_t>(n);
  return out;
}
