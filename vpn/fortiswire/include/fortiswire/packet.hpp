#pragma once
#include <algorithm>
#include <cstddef>
#include <array>
#include <cstdint>
#include <span>

namespace vpn {
using Byte = unsigned char;
using Bytes = std::span<const Byte>;
constexpr size_t max_batch = 32, max_packet = 1500;
using Buffer = std::array<Byte, max_packet>;
struct Packet {
  uint16_t slot, length;
};

class Pool {
  std::array<Buffer, max_batch> slots_{};

 public:
  Buffer& writable(size_t i) { return slots_.at(i); }
  Bytes view(Packet p) const {
    if (p.slot >= max_batch || p.length > max_packet) return {};
    return {slots_[p.slot].data(), p.length};
  }
};

struct Drain {
  size_t limit = 4;
  void observe(size_t ready) {
    if (ready >= limit) limit = std::min(max_batch, limit * 2);
    else if (ready <= limit / 4) limit = std::max(size_t{1}, limit / 2);
  }
};

// Records taken from one socket wakeup. The scalar default of one never
// issues a read that can find the socket empty. A larger maximum is opt-in.
// The budget grows only on evidence of a backlog: the previous turn used its
// whole budget and this wakeup did not have to wait. It falls back to the
// observed depth as soon as a read finds nothing. No turn waits for a record.
struct ReceiveDrain {
  static constexpr size_t ceiling = 8;
  size_t maximum = 1, limit = 1;
  bool exhausted = false;
  explicit constexpr ReceiveDrain(size_t burst = 1)
      : maximum(std::clamp<size_t>(burst, 1, ceiling)) {}
  size_t budget(bool immediate) {
    if (exhausted && immediate) limit = std::min(maximum, limit * 2);
    exhausted = false;
    return limit;
  }
  void observe(size_t taken, bool drained) {
    if (drained) limit = std::max<size_t>(1, std::min(taken, limit));
    else exhausted = taken >= limit;
  }
};

}  // namespace vpn
