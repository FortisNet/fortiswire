// Experiment B. Properties every scheduler variant must keep, and a few that
// separate them. Deterministic: no clock, no threads.
#include "../fortiswire/include/fortiswire/flow_scheduler.hpp"
#include <cstdio>
#include <stdexcept>
using namespace vpn::sched;
static void require(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
static uint64_t state = 88172645463325252ull;
static uint64_t next() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state; }

template <class S> static void common(S s, const char* name, bool fair) {
  // Work conserving, nothing invented or lost, FIFO inside each flow.
  std::vector<uint64_t> sent(8, 0), last(8, 0);
  uint64_t in = 0, out = 0, id = 0;
  for (int step = 0; step < 200000; ++step) {
    if (next() % 3) {
      const uint32_t flow = next() % 8, length = 40 + next() % 1381;
      if (s.enqueue(flow, length, ++id)) ++in;
    } else {
      const auto before = s.totals().packets;
      const auto item = s.dequeue();
      require(bool(item) == (before > 0), "not work conserving");
      if (item) {
        ++out;
        require(item->handle > last[item->flow], "order inside a flow");
        last[item->flow] = item->handle;
      }
    }
  }
  while (s.dequeue()) ++out;
  require(in == out && !s.totals().packets && !s.totals().bytes, "packets lost or invented");
  require(!s.dequeue() && s.totals().refused > 0, "empty dequeue or unbounded queue");
  require(!s.enqueue(0, 0, 1) && !(fair && s.enqueue(1000, 100, 1)), "invalid arrival accepted");

  if (fair) {
    // Byte fairness with unequal packet sizes: flow 0 sends 1,420-byte
    // packets, flow 1 sends 64-byte packets, both always backlogged.
    uint64_t bytes[2] = {0, 0};
    for (int step = 0; step < 400000; ++step) {
      while (s.enqueue(0, 1420, ++id)) {}
      while (s.enqueue(1, 64, ++id)) {}
      const auto item = s.dequeue();
      bytes[item->flow] += item->length;
    }
    const double ratio = double(bytes[0]) / double(bytes[1]);
    require(ratio > 0.98 && ratio < 1.02, "byte share with unequal packet sizes");
    while (s.dequeue()) {}

    // A flow that was idle gets no credit for the time it was away.
    for (int step = 0; step < 50000; ++step) {
      while (s.enqueue(0, 1000, ++id)) {}
      s.dequeue();
    }
    uint64_t returning = 0, steady = 0;
    for (int step = 0; step < 2000; ++step) {
      while (s.enqueue(0, 1000, ++id)) {}
      while (s.enqueue(1, 1000, ++id)) {}
      const auto item = s.dequeue();
      (item->flow ? returning : steady) += item->length;
    }
    require(returning <= steady + 3000, "returning flow was given a burst");
  }
  std::printf("%s passed\n", name);
}

int main() {
  const Limits limits{16, 32, 64 * 1024};
  common(Fifo(limits), "fifo", false);
  common(Drr(limits, 300), "drr quantum 300", true);
  common(Drr(limits, 1500), "drr quantum 1500", true);
  common(ScrrBasic(limits), "scrr-basic", true);

  // SCRR-basic trace against a hand run of Algorithms 1 and 2.
  // Flows A and B arrive idle at clock 0. A queues 100, 100, 100. B queues 300.
  ScrrBasic s(limits);
  for (int i = 0; i < 3; ++i) require(s.enqueue(0, 100, i), "A");
  require(s.enqueue(1, 300, 9), "B");
  // A's first packet has virtual time 0 and next 100 > clock 0, so move on.
  // B's packet has virtual time 0. The first round ends with clock still 0.
  // After B's visit the round counter is exhausted on A's next visit: the
  // clock becomes the largest virtual time dequeued, and A then sends until
  // its head is ahead of the clock.
  const uint32_t expected[] = {0, 1, 0, 0};
  for (uint32_t flow : expected) require(s.dequeue()->flow == flow, "scrr-basic order");
  require(!s.dequeue() && s.virtual_clock() == 300, "scrr-basic clock after the queue empties");

  // The classifier is stable for a flow and bounded.
  unsigned char packet[40] = {0x45};
  packet[9] = 17;
  for (int i = 12; i < 24; ++i) packet[i] = static_cast<unsigned char>(i);
  const auto flow = flow_of(packet, 7, 64);
  require(flow < 64 && flow == flow_of(packet, 7, 64) && flow_of(packet, 7, 0) == 0, "classifier");
  std::puts("scheduler properties passed");
}
