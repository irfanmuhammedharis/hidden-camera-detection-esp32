// Small, allocation-free signal processing helpers. Header-only and platform
// independent so they can be unit tested on the host.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace sig {

inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

inline uint8_t toScore(float unit) { return static_cast<uint8_t>(std::lround(clamp01(unit) * 100.0f)); }

// Fixed-capacity ring buffer that overwrites the oldest element.
template <typename T, size_t N>
class RingBuffer {
 public:
  static_assert(N > 0, "capacity must be positive");

  void push(const T &v) {
    data_[head_] = v;
    head_ = (head_ + 1) % N;
    if (count_ < N) ++count_;
  }
  // index 0 = oldest retained element
  const T &operator[](size_t i) const { return data_[(head_ + N - count_ + i) % N]; }
  T &operator[](size_t i) { return data_[(head_ + N - count_ + i) % N]; }
  const T &newest() const { return data_[(head_ + N - 1) % N]; }
  size_t size() const { return count_; }
  bool full() const { return count_ == N; }
  bool empty() const { return count_ == 0; }
  void clear() { head_ = count_ = 0; }
  static constexpr size_t capacity() { return N; }

 private:
  T data_[N] = {};
  size_t head_ = 0;
  size_t count_ = 0;
};

// Sliding median over the last N samples (N small; insertion sort on a copy).
template <size_t N>
class MedianFilter {
 public:
  static_assert(N % 2 == 1, "use an odd window");

  float update(float v) {
    buf_.push(v);
    return value();
  }
  float value() const {
    const size_t n = buf_.size();
    if (n == 0) return 0.0f;
    float tmp[N];
    for (size_t i = 0; i < n; ++i) tmp[i] = buf_[i];
    for (size_t i = 1; i < n; ++i) {
      float key = tmp[i];
      size_t j = i;
      while (j > 0 && tmp[j - 1] > key) {
        tmp[j] = tmp[j - 1];
        --j;
      }
      tmp[j] = key;
    }
    return (n % 2) ? tmp[n / 2] : 0.5f * (tmp[n / 2 - 1] + tmp[n / 2]);
  }
  size_t size() const { return buf_.size(); }
  void reset() { buf_.clear(); }

 private:
  RingBuffer<float, N> buf_;
};

// Exponential moving average.
class Ema {
 public:
  explicit Ema(float alpha = 0.1f) : alpha_(alpha) {}
  float update(float v) {
    value_ = init_ ? value_ + alpha_ * (v - value_) : v;
    init_ = true;
    return value_;
  }
  void set(float v) {
    value_ = v;
    init_ = true;
  }
  float value() const { return value_; }
  bool initialized() const { return init_; }
  void reset() { init_ = false; }
  void setAlpha(float a) { alpha_ = a; }

 private:
  float alpha_;
  float value_ = 0.0f;
  bool init_ = false;
};

// Welford running mean / variance. Numerically stable, O(1) memory.
class RunningStats {
 public:
  void add(double x) {
    ++n_;
    const double d = x - mean_;
    mean_ += d / static_cast<double>(n_);
    m2_ += d * (x - mean_);
    if (n_ == 1 || x < min_) min_ = x;
    if (n_ == 1 || x > max_) max_ = x;
  }
  uint32_t count() const { return n_; }
  double mean() const { return n_ ? mean_ : 0.0; }
  double variance() const { return n_ > 1 ? m2_ / static_cast<double>(n_ - 1) : 0.0; }
  double stddev() const { return std::sqrt(variance()); }
  double min() const { return n_ ? min_ : 0.0; }
  double max() const { return n_ ? max_ : 0.0; }
  // coefficient of variation; 0 when mean is ~0
  double cov() const { return std::fabs(mean_) > 1e-9 ? stddev() / std::fabs(mean_) : 0.0; }
  void reset() { *this = RunningStats(); }

 private:
  uint32_t n_ = 0;
  double mean_ = 0.0;
  double m2_ = 0.0;
  double min_ = 0.0;
  double max_ = 0.0;
};

// Counts rising-edge "events" that occurred within the last windowMs.
template <size_t N>
class EventWindow {
 public:
  void add(uint32_t tMs) { times_.push(tMs); }
  uint8_t count(uint32_t nowMs, uint32_t windowMs) const {
    uint8_t c = 0;
    for (size_t i = 0; i < times_.size(); ++i)
      if (nowMs - times_[i] <= windowMs) ++c;
    return c;
  }
  void clear() { times_.clear(); }

 private:
  RingBuffer<uint32_t, N> times_;
};

}  // namespace sig
