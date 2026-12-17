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

  // Android owners and spares share the device's monotonic clock. Bring
  // ordinary idle sends forward to the same tick, never delay a retry.
  static constexpr Clock::time_point idle_deadline(Clock::time_point now, bool rapid,
                                                   std::chrono::milliseconds interval) {
    using namespace std::chrono_literals;
    if (!rapid || interval != 1s) return now + interval;
    return std::chrono::floor<std::chrono::seconds>(now) + 1s;
  }

  // Only after an advancing ACK of a timestamped control. A stable
  // gateway samples once per second. Resume at 720, 800, 880, 960 ms
  // and continue every 125 ms if its next reply fails to arrive.
  // A 50 ms uplink, 44 ms reply and 124 ms timer phase can put a
  // healthy advancing ACK 218 ms behind its send during qualification.
  static constexpr bool skip_early(bool rapid, bool steady, int jitter_ms,
                                   Clock::duration ack_lag) {
    using namespace std::chrono_literals;
    return rapid && steady && jitter_ms >= 0 && jitter_ms <= 10 &&
           ack_lag >= 0ms && ack_lag <= 220ms;
  }
  static constexpr auto resume_delay = std::chrono::milliseconds(720);
  static constexpr auto sample_gap = std::chrono::milliseconds(80);
  static constexpr unsigned sample_gaps = 3;

  bool update(Clock::time_point now, bool armed, uint64_t bytes) {
    if (armed && (!armed_ || bytes != bytes_)) until_ = now + std::chrono::seconds(8);
    armed_ = armed;
    bytes_ = bytes;
    return armed && now < until_;
  }
};
}  // namespace vpn::point
