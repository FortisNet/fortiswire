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
  // Only for an active owner with an admitted spare. Callers retain
  // the normal PointState retry logic during idle and admission.
  static constexpr std::chrono::milliseconds interval(bool rapid, unsigned window,
                                                       int jitter_ms, int loss_permille) {
    using namespace std::chrono_literals;
    if (!rapid) return 250ms;
    // An unknown or highly variable path needs a fresher request at
    // each gateway tick. Do not add traffic in response to packet loss.
    if (loss_permille <= 0 && (window < 4 || jitter_ms >= 80)) return 50ms;
    return 125ms;
  }

  bool update(Clock::time_point now, bool armed, uint64_t bytes) {
    if (armed && (!armed_ || bytes != bytes_)) until_ = now + std::chrono::seconds(8);
    armed_ = armed;
    bytes_ = bytes;
    return armed && now < until_;
  }
};
}  // namespace vpn::point
