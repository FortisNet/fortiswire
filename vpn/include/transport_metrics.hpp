#pragma once
#include <array>
#include <cstdint>
#include <ctime>

namespace vpn::lab {
// One dispatcher thread owns these cumulative counters. Keep the hot path
// allocation-free. A separate reporter serializes only bounded aggregates.
struct TransportMetrics {
  using Count = unsigned long long;
  Count sent{}, received{}, dropped{}, rejected{}, tx_bytes{}, rx_bytes{};
  Count duplicate{}, stale{};
  std::array<Count, 5> reorder{}; // 1-7, 8-63, 64-511, 512-4095, 4096+
  Count offloads{}, candidate_cpu_us{}, candidates{}, failures{};
  std::array<Count, 7> replaced{}; // <=10,50,100,250,500,1000 ms and overflow
  Count overlap_ms{};
  void depth(uint32_t age) {
    if (age) ++reorder[age<8 ? 0 : age<64 ? 1 : age<512 ? 2 : age<4096 ? 3 : 4];
  }
  void replacement(Count ms) {
    ++replaced[ms<=10 ? 0 : ms<=50 ? 1 : ms<=100 ? 2 : ms<=250 ? 3 : ms<=500 ? 4 : ms<=1000 ? 5 : 6];
    overlap_ms += ms;
  }
  std::array<Count,25> snapshot() const {
    return {sent,received,dropped,rejected,tx_bytes,rx_bytes,duplicate,stale,
            reorder[0],reorder[1],reorder[2],reorder[3],reorder[4],offloads,
            candidate_cpu_us,candidates,failures,replaced[0],replaced[1],replaced[2],
            replaced[3],replaced[4],replaced[5],replaced[6],overlap_ms};
  }
};
inline thread_local TransportMetrics transport_metrics;
// Time only candidate processing, never every data packet.
struct CandidateTimer {
  std::clock_t start = std::clock();
  ~CandidateTimer() {
    auto stop = std::clock();
    if (start >= 0 && stop >= start)
      transport_metrics.candidate_cpu_us += (stop-start)*1000000ULL/CLOCKS_PER_SEC;
  }
};
}
