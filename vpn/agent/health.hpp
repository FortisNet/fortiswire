#pragma once
#include <chrono>

namespace vpn::agent {
// The data path corroborates a lost heartbeat for a bounded interval.
// Never extend an authorization deadline or mask a local socket error.
inline constexpr bool silent(std::chrono::steady_clock::duration ack_age,
                             std::chrono::steady_clock::duration data_age) {
  using namespace std::chrono_literals;
  return ack_age > 1550ms && (data_age > 700ms || ack_age > 4500ms);
}
}  // namespace vpn::agent
