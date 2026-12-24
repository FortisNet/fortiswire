// Experiment C0 and C1. Byte model from the real codec, and its CPU cost.
// Workloads are synthetic size distributions, stated below. Outer overhead is
// the current managed profile over IPv4: 20 IP + 8 UDP + 5 prefix + 16 tag
// around the record. Link framing is excluded.
#include "../fortiswire/include/fortiswire/compact_record.hpp"
#include "exit_route.hpp"
#include "point_lease.hpp"
#include "fixture.hpp"
#include <chrono>
#include <cstdio>
#include <vector>
using namespace vpn;
using namespace vpn::point;
using vpn::lab::synthetic;

struct Kind { size_t inner; bool udp; double share; };  // share of packets
struct Workload { const char* name; std::vector<Kind> kinds; };

int main() {
  const Route lease = lease_route(1);
  const size_t outer = 20 + 8 + 5 + 16;
  const std::vector<Workload> workloads{
      {"dns-like: 70 B query, 150 B answer", {{70, true, .5}, {150, true, .5}}},
      {"voice: 20 ms frames, 160 B payload", {{188, true, 1}}},
      {"game or telemetry: 64 B datagrams", {{64, true, 1}}},
      {"quic download: two 1,350 B data per 70 B ack", {{1350, true, 2. / 3}, {70, true, 1. / 3}}},
      {"tcp download: two 1,420 B data per 52 B ack", {{1420, false, 2. / 3}, {52, false, 1. / 3}}},
      {"mixed: 40% tcp bulk, 30% quic bulk, 15% voice, 15% dns by packets",
       {{1420, false, .4 * 2 / 3}, {52, false, .4 / 3}, {1350, true, .3 * 2 / 3}, {70, true, .3 / 3},
        {188, true, .15}, {70, true, .075}, {150, true, .075}}},
  };
  Pool pool;
  std::array<Byte, max_packet> wire{};
  std::printf("workload,full_bytes_per_packet,compact_bytes_per_packet,saving_percent,eligible_percent_of_packets\n");
  for (const auto& w : workloads) {
    double full = 0, compact_bytes = 0, eligible = 0;
    for (const auto& k : w.kinds) {
      synthetic(pool, 0, k.inner, Route{lease.source, {1, 1, 1, 1}});
      auto& p = pool.writable(0);
      if (!k.udp) {
        p[9] = 6;
        p[32] = 0x50;
        write16(p, 10, 0);
        write16(p, 10, checksum(Bytes(p).first(20)));
      }
      auto route = lease;
      const auto packet = Bytes(p).first(k.inner);
      if (!exit_route(route, packet, true)) return 1;
      const size_t ordinary = outer + single_header + k.inner;
      const auto record = compact::encode(packet, route, true, wire);
      full += k.share * double(ordinary);
      compact_bytes += k.share * double(record.empty() ? ordinary : outer + record.size());
      eligible += record.empty() ? 0 : k.share;
    }
    std::printf("\"%s\",%.1f,%.1f,%.2f,%.0f\n", w.name, full, compact_bytes, 100 * (1 - compact_bytes / full), 100 * eligible);
  }
  // CPU: encode and decode one packet, against the ordinary in-place framing.
  for (size_t size : {64u, 188u, 1350u}) {
    synthetic(pool, 0, size, Route{lease.source, {1, 1, 1, 1}});
    alignas(16) std::array<Byte, 16 + max_packet> frame{};
    std::copy_n(pool.writable(0).begin(), size, frame.begin() + single_header);
    std::array<Byte, max_packet> back{};
    const size_t rounds = 4000000;
    for (int block = 0; block < 5; ++block) {
      uint64_t sink = 0;
      auto t0 = std::chrono::steady_clock::now();
      for (size_t i = 0; i < rounds; ++i) {
        auto record = std::span(frame).first(single_header + size);
        asm volatile("" : : "r"(record.data()) : "memory");
        auto route = lease;
        if (exit_route(route, record.subspan(single_header), true)) sink += encode_single_in_place(record, route).size();
        const auto member = single_member(record);
        sink += exit_checked(lease, member, true).packet().size();
      }
      auto t1 = std::chrono::steady_clock::now();
      for (size_t i = 0; i < rounds; ++i) {
        const auto packet = Bytes(frame).subspan(single_header, size);
        asm volatile("" : : "r"(packet.data()) : "memory");
        auto route = lease;
        if (!exit_route(route, packet, true)) return 1;
        const auto record = compact::encode(packet, route, true, wire);
        const auto rebuilt = compact::decode(record, lease.source, true, back);
        auto again = lease;
        sink += exit_route(again, rebuilt, true) ? rebuilt.size() : 0;
      }
      auto t2 = std::chrono::steady_clock::now();
      auto ns = [&](auto a, auto b) { return double(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count()) / rounds; };
      std::printf("CPU,%zu,%d,%.2f,%.2f,%llu\n", size, block, ns(t0, t1), ns(t1, t2), (unsigned long long)(sink & 1));
    }
  }
}
