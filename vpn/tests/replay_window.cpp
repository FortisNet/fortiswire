// Differential test against a full session history, independent of the ring.
#include "replay_window.hpp"
#include <cassert>
#include <random>
#include <vector>
#include <cstdio>
using u32 = uint32_t;
using u64 = uint64_t;
#define BIT_ULL(i) (1ULL << (i))
#define FW_RECORD_RECEIVER
#include "../../kernel/crypto.h"
using namespace vpn::lab;
int main() {
  constexpr unsigned width = replay_width;
  ReplayWindow<width> receiver;
  fw_window kernel{};
  std::vector<bool> known(1 << 20);
  uint32_t end = 0;
  auto record = [&](uint32_t seq, bool valid) {
    const auto expected = seq + width < end ? ReplayDecision::stale :
      known.at(seq) ? ReplayDecision::duplicate : ReplayDecision::accept;
    assert(receiver.check(seq) == expected);
    assert(fw_seen(&kernel,seq) == (expected != ReplayDecision::accept));
    if (valid && expected == ReplayDecision::accept) {
      receiver.commit(seq);
      fw_commit(&kernel,seq);
      known[seq] = true;
      end = std::max(end,seq+1);
    }
    assert(kernel.end == end && receiver.spent() == end);
  };
  record(width, true);
  record(1,true);
  record(0,true);
  record(1,true);
  record(1048575,false);
  record(width+1,true);
  std::mt19937 rng(321);
  for (unsigned i=0; i<1000000; ++i) {
    auto distance = rng() % (width*2);
    record(i%4 == 0 ? i : end > distance ? end-1-distance : 0, rng()%8 != 0);
  }
  record(1048575,true);
  record(1048575,true);
  std::printf("width=%u bytes=%zu kernel=%zu differential pass\n",width,sizeof receiver,sizeof kernel);
}
