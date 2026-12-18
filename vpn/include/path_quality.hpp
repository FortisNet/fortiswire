#pragma once
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <chrono>
#include <cstdint>

namespace vpn::point {
// One instance per authenticated association. Control sequences never wrap.
// Late arrivals repair holes in the last 32 controls without changing the clock.
class PathQuality {
  using Clock = std::chrono::steady_clock;
  Clock::time_point last_{};
  uint32_t seen_ = 0;
  unsigned highest_ = 0, width_ = 0;
  int jitter_ = -1;
  unsigned steady_ = 0;

 public:
  void observe(unsigned sequence, Clock::time_point now) {
    if (!sequence) return;
    if (sequence <= highest_) {
      const auto offset = highest_ - sequence;
      if (offset < width_) seen_ |= uint32_t{1} << offset;
      return;
    }
    const auto step = sequence - highest_;
    if (highest_ && step == 1) {
      const auto interval = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_).count();
      const int deviation = std::abs(int(std::clamp<int64_t>(interval, 0, 6000)) - 1000);
      steady_ = deviation <= 40 ? std::min(steady_ + 1, 5u) : 0;
      jitter_ = jitter_ < 0 ? deviation : (7 * jitter_ + deviation + 4) / 8;
    } else {
      steady_ = 0;
    }
    width_ = highest_ ? std::min(32u, width_ + step) : 1;
    seen_ = (step >= 32 ? 0 : seen_ << step) | 1u;
    highest_ = sequence;
    last_ = now;
  }
  int lossPermille() const {
    return width_ < 2 ? -1 : int(((width_ - std::popcount(seen_)) * 1000 + width_ / 2) / width_);
  }
  unsigned windowSize() const { return width_; }
  bool steady() const { return steady_ == 5 && lossPermille() == 0; }
  int jitterMs() const { return jitter_; }
};
}  // namespace vpn::point
