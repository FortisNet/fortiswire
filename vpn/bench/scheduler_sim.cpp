// Experiment B simulator. One link of fixed rate drains one scheduler.
// Arrivals are synthetic and deterministic for a seed. This is a model: it
// has no FortisWire code in the path and says nothing about where a real
// gateway queues packets. It answers one question: if FortisWire owned the
// queue in front of a bottleneck, how would each scheduler treat competing
// flows, and what would each cost per packet?
//
// Output rows:
//   SIM,scenario,scheduler,seed,goodput_mbit,jain_bulk,sparse_p50_us,sparse_p99_us,sparse_max_us,
//       max_gap_ms,refused,delivered,queue_peak_bytes
//   COST,scheduler,flows,ns_per_packet
#include "../fortiswire/include/fortiswire/flow_scheduler.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
using namespace vpn::sched;

struct Rng {
  uint64_t s;
  uint64_t next() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
  double unit() { return double(next() >> 11) / double(1ull << 53); }
};

struct Source {
  uint32_t length;      // bytes per packet
  double rate;          // packets per second offered; 0 means always backlogged
  bool sparse;          // latency is measured for these
  double next_arrival = 0;
};

struct Result {
  double goodput = 0, jain = 0, p50 = 0, p99 = 0, worst = 0, gap = 0;
  uint64_t refused = 0, delivered = 0, peak = 0;
};

template <class S> static Result simulate(S s, std::vector<Source> sources, double link_bytes_per_s, double seconds,
                                          uint64_t seed) {
  Rng rng{seed * 0x9e3779b97f4a7c15ull + 1};
  std::vector<uint64_t> bytes(sources.size(), 0);
  std::vector<double> last(sources.size(), 0), gap(sources.size(), 0), delays;
  std::vector<double> arrival;  // by handle
  for (auto& src : sources) src.next_arrival = src.rate ? rng.unit() / src.rate : 0;
  double now = 0;
  Result r;
  while (now < seconds) {
    // Admit everything that has arrived by now. Backlogged sources refill.
    for (uint32_t f = 0; f < sources.size(); ++f) {
      auto& src = sources[f];
      if (!src.rate) {
        while (true) {
          arrival.push_back(now);
          if (!s.enqueue(f, src.length, arrival.size() - 1)) { arrival.pop_back(); break; }
        }
        continue;
      }
      while (src.next_arrival <= now) {
        arrival.push_back(src.next_arrival);
        if (!s.enqueue(f, src.length, arrival.size() - 1)) ++r.refused;
        // Jittered interval, mean 1 / rate.
        src.next_arrival += (0.5 + rng.unit()) / src.rate;
      }
    }
    r.peak = std::max<uint64_t>(r.peak, s.totals().bytes);
    const auto item = s.dequeue();
    if (!item) {
      // Idle link: jump to the next arrival.
      double soonest = seconds;
      for (auto& src : sources) if (src.rate) soonest = std::min(soonest, src.next_arrival);
      now = std::max(now, soonest);
      continue;
    }
    now += item->length / link_bytes_per_s;  // transmission time
    bytes[item->flow] += item->length;
    ++r.delivered;
    gap[item->flow] = std::max(gap[item->flow], now - last[item->flow]);
    last[item->flow] = now;
    if (sources[item->flow].sparse) delays.push_back(now - arrival[item->handle]);
  }
  double sum = 0, squares = 0, total = 0;
  size_t bulk = 0;
  for (uint32_t f = 0; f < sources.size(); ++f) {
    total += double(bytes[f]);
    if (sources[f].rate) continue;
    ++bulk;
    sum += double(bytes[f]);
    squares += double(bytes[f]) * double(bytes[f]);
    r.gap = std::max(r.gap, gap[f]);
  }
  r.jain = bulk && squares > 0 ? sum * sum / (double(bulk) * squares) : 1;
  r.goodput = total * 8 / seconds / 1e6;
  std::sort(delays.begin(), delays.end());
  if (!delays.empty()) {
    r.p50 = delays[delays.size() / 2];
    r.p99 = delays[std::min(delays.size() - 1, delays.size() * 99 / 100)];
    r.worst = delays.back();
  }
  return r;
}

static std::vector<Source> scenario(const std::string& name) {
  std::vector<Source> v;
  auto add = [&](int count, uint32_t length, double rate, bool sparse) {
    for (int i = 0; i < count; ++i) v.push_back({length, rate, sparse});
  };
  if (name == "mixed") {            // bulk of two sizes beside interactive flows
    add(4, 1420, 0, false);
    add(4, 64, 0, false);
    add(4, 120, 50, true);          // request/response, 50 packets a second each
  } else if (name == "voice") {     // one download beside two voice streams
    add(1, 1420, 0, false);
    add(2, 200, 50, true);          // 20 ms frames
  } else if (name == "many") {      // one customer opens many bulk flows
    add(40, 1420, 0, false);
    add(4, 120, 50, true);
  } else if (name == "light") {     // no saturation: the queue should stay empty
    add(4, 1420, 100, false);
    add(4, 120, 50, true);
  }
  return v;
}

template <class S> static double cost(S s, uint32_t flows) {
  Rng rng{12345};
  for (uint32_t f = 0; f < flows; ++f) for (int i = 0; i < 4; ++i) s.enqueue(f, 64 + rng.next() % 1300, 0);
  const size_t rounds = 4000000;
  const auto start = std::chrono::steady_clock::now();
  uint64_t check = 0;
  for (size_t i = 0; i < rounds; ++i) {
    const auto item = s.dequeue();
    check += item->length;
    s.enqueue(item->flow, 64 + uint32_t(check % 1300), i);
  }
  const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
  if (!check) std::abort();
  return double(ns) / double(rounds);
}

int main(int argc, char** argv) {
  const uint64_t seeds = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 10;
  const double link = 20e6 / 8;  // 20 Mbit/s bottleneck, bytes per second
  // Fair schedulers: 64 sub-queues of 64 packets. The FIFO is one queue of
  // 256 packets, comparable to a device transmit queue. The byte limit is
  // set high enough that these packet limits are what binds. A shared byte
  // limit alone would let backlogged flows shut sparse ones out at arrival.
  const Limits limits{64, 64, 8u << 20}, fifo_limits{1, 256, 8u << 20};
  for (std::string name : {"mixed", "voice", "many", "light"}) {
    for (uint64_t seed = 1; seed <= seeds; ++seed) {
      const auto sources = scenario(name);
      auto row = [&](const char* label, Result r) {
        std::printf("SIM,%s,%s,%llu,%.3f,%.4f,%.1f,%.1f,%.1f,%.2f,%llu,%llu,%llu\n", name.c_str(), label,
                    (unsigned long long)seed, r.goodput, r.jain, r.p50 * 1e6, r.p99 * 1e6, r.worst * 1e6, r.gap * 1e3,
                    (unsigned long long)r.refused, (unsigned long long)r.delivered, (unsigned long long)r.peak);
      };
      row("fifo", simulate(Fifo(fifo_limits), sources, link, 20, seed));
      row("drr-300", simulate(Drr(limits, 300), sources, link, 20, seed));
      row("drr-1500", simulate(Drr(limits, 1500), sources, link, 20, seed));
      row("scrr-basic", simulate(ScrrBasic(limits), sources, link, 20, seed));
    }
  }
  for (uint32_t flows : {4u, 64u, 1024u}) {
    const Limits big{flows, 8, 1ull << 30};
    for (int repeat = 0; repeat < 5; ++repeat) {
      std::printf("COST,fifo,%u,%.2f\n", flows, cost(Fifo(big), flows));
      std::printf("COST,drr-300,%u,%.2f\n", flows, cost(Drr(big, 300), flows));
      std::printf("COST,drr-1500,%u,%.2f\n", flows, cost(Drr(big, 1500), flows));
      std::printf("COST,scrr-basic,%u,%.2f\n", flows, cost(ScrrBasic(big), flows));
    }
  }
}
