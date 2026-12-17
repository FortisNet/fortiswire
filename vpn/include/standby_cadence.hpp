#pragma once
#include <chrono>
#include <cstdint>

namespace vpn::point {
// Local to a single worker. Only inner traffic changes the idle deadline.
// An authenticated control or an idle standby must not keep fast mode alive.
class StandbyCadence {
  using Clock = std::chrono::steady_clock;
  Clock::time_point until_{};
  uint64_t bytes_ = 0;
  bool armed_ = false;

 public:
  bool update(Clock::time_point now, bool armed, uint64_t bytes) {
    if (armed && (!armed_ || bytes != bytes_)) until_ = now + std::chrono::seconds(8);
    armed_ = armed;
    bytes_ = bytes;
    return armed && now < until_;
  }
};
}  // namespace vpn::point
