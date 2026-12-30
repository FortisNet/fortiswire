#pragma once
#include <array>
#include <cstdint>

namespace vpn::lab {
// Sequence numbers never wrap within one FortisWire association. A window
// crossing a word boundary can cover one more word than width / 64. The
// spare word ensures that a late record cannot evict another live block.
enum class ReplayDecision { accept, duplicate, stale };
template<unsigned Width> class ReplayWindow {
  static_assert(Width >= 64 && Width <= 8192 && Width % 64 == 0);
  static constexpr unsigned slots = Width / 64 + 1;
  std::array<uint64_t, slots> bits_{};
  std::array<uint32_t, slots> blocks_{};
  uint32_t end_ = 0;

 public:
  uint32_t spent() const { return end_; }
  ReplayDecision check(uint32_t seq) const {
    if (end_ > Width && seq < end_ - Width) return ReplayDecision::stale;
    const auto block = seq / 64, i = block % slots;
    if (blocks_[i] == block && (bits_[i] & (uint64_t{1} << (seq % 64))))
      return ReplayDecision::duplicate;
    return ReplayDecision::accept;
  }
  // Only the single receive owner calls this, after authentication.
  void commit(uint32_t seq) {
    const auto block = seq / 64, i = block % slots;
    if (blocks_[i] != block) {
      blocks_[i] = block;
      bits_[i] = 0;
    }
    bits_[i] |= uint64_t{1} << (seq % 64);
    if (seq >= end_) end_ = seq + 1;
  }
};
#ifdef FW_REPLAY_CANDIDATE
inline constexpr unsigned replay_width = FW_REPLAY_CANDIDATE;
#else
inline constexpr unsigned replay_width = 8192;
#endif
}
