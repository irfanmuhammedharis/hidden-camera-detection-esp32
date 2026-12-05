// Bounded FIFO for detection events awaiting upload. When full, the oldest
// event is dropped (and counted) so the newest evidence is always kept.
// Platform independent; persistence is handled by FirebaseManager.
#pragma once

#include <cstddef>
#include <cstdint>

template <typename T, size_t N>
class EventQueue {
 public:
  bool push(const T &v) {
    bool overflow = false;
    if (count_ == N) {
      head_ = (head_ + 1) % N;
      --count_;
      ++dropped_;
      overflow = true;
    }
    items_[(head_ + count_) % N] = v;
    ++count_;
    return !overflow;
  }
  const T *front() const { return count_ ? &items_[head_] : nullptr; }
  void pop() {
    if (!count_) return;
    head_ = (head_ + 1) % N;
    --count_;
  }
  size_t size() const { return count_; }
  bool empty() const { return count_ == 0; }
  uint32_t dropped() const { return dropped_; }
  static constexpr size_t capacity() { return N; }

  // Raw access for persistence (copy out in FIFO order).
  size_t copyOut(T *out, size_t max) const {
    size_t n = count_ < max ? count_ : max;
    for (size_t i = 0; i < n; ++i) out[i] = items_[(head_ + i) % N];
    return n;
  }
  void clear() { head_ = count_ = 0; }

 private:
  T items_[N] = {};
  size_t head_ = 0;
  size_t count_ = 0;
  uint32_t dropped_ = 0;
};
