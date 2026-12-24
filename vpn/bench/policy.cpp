// Experiment A microbenchmark. Time per packet of the policy work alone:
// the existing two validation passes, one pass with a checked view, and two
// flow-cache candidates. A cache may only skip work that is invariant for a
// flow. Lengths, checksum, fragmentation and transport shape must still be
// checked on every packet, so the only invariant here is the classification
// of the public address.
#include "exit_route.hpp"
#include "point_lease.hpp"
#include <vector>
#include <cstdlib>
#include "fixture.hpp"
#include <chrono>
#include <cstdio>
using namespace vpn;
using namespace vpn::point;
using vpn::lab::synthetic;

template <class T> static void keep(T const& value) { asm volatile("" : : "r,m"(value) : "memory"); }
static uint64_t ns() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
}

struct Flow { std::array<Byte, 13> key{}; bool used = false; };
static uint32_t hash(Bytes p) {
  uint32_t h = 2166136261u;
  for (size_t i : {9u, 12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u}) h = (h ^ p[i]) * 16777619u;
  return h;
}

int main(int argc, char** argv) {
  const size_t size = argc > 1 ? size_t(std::atoi(argv[1])) : 1420, flows = argc > 2 ? size_t(std::atoi(argv[2])) : 1;
  const size_t rounds = 4000000;
  const Route lease = lease_route(1);
  // One buffer per flow so the cache candidates see realistic key changes.
  std::vector<std::array<Byte, 16 + max_packet>> frames(flows);
  Pool pool;
  for (size_t f = 0; f < flows; ++f) {
    synthetic(pool, 0, size, Route{lease.source, {1, 1, Byte(1 + f / 250), Byte(1 + f % 250)}});
    std::copy_n(pool.writable(0).begin(), size, frames[f].begin() + single_header);
  }
  std::array<Flow, 256> table{};
  std::array<Byte, 4> last{};
  bool have_last = false;
  auto run = [&](int mode) {
    uint64_t accepted = 0;
    const auto start = ns();
    for (size_t i = 0; i < rounds; ++i) {
      auto& frame = frames[i % flows];
      auto record = std::span(frame).first(single_header + size);
      auto packet = record.subspan(single_header);
      keep(packet.data());
      Bytes out;
      if (mode == 0) {  // existing: validate, then validate again in the encoder
        auto route = lease;
        if (exit_route(route, packet, true)) out = encode_single_in_place(record, route);
      } else if (mode == 1) {  // single pass
        out = encode_single_checked(record, exit_checked(lease, packet, true));
      } else if (mode == 2) {  // last-flow memo of the address class, then single pass
        auto route = lease;
        const auto remote = Bytes(packet).subspan(16, 4);
        bool ok = have_last && std::equal(remote.begin(), remote.end(), last.begin());
        if (!ok && packet.size() >= 28 && public_v4(remote)) {
          std::copy(remote.begin(), remote.end(), last.begin());
          have_last = ok = true;
        }
        if (ok) {
          std::copy(remote.begin(), remote.end(), route.destination.begin());
          out = encode_single_checked(record, check(route, packet));
        }
      } else if (mode == 4) {  // receive, existing: framing, validate, decode and validate again
        Bytes data = record;
        auto inbound = lease;
        if (!(data.size() < 6 || data[1] != 1 || read16(data, 4) != data.size() - 6 ||
              !exit_route(inbound, data.subspan(6), true))) {
          const auto decoded = decode(data, inbound);
          if (decoded.count && decoded.count <= balanced.limit && !read16(data, 2) &&
              decoded.members[0].size() <= inner_mtu) out = decoded.members[0];
        }
      } else if (mode == 5) {  // receive, single pass
        const auto member = single_member(record);
        out = member.empty() ? Bytes{} : exit_checked(lease, member, true).packet();
      } else {  // 256-entry table keyed by protocol, addresses and ports, full key compare
        auto route = lease;
        const auto remote = Bytes(packet).subspan(16, 4);
        auto& slot = table[hash(packet) & 255];
        std::array<Byte, 13> key{packet[9]};
        std::copy_n(packet.begin() + 12, 12, key.begin() + 1);
        bool ok = slot.used && slot.key == key;
        if (!ok && public_v4(remote)) {
          slot.key = key;
          slot.used = ok = true;
        }
        if (ok) {
          std::copy(remote.begin(), remote.end(), route.destination.begin());
          out = encode_single_checked(record, check(route, packet));
        }
      }
      keep(out.data());
      accepted += !out.empty();
    }
    const auto elapsed = ns() - start;
    if (accepted != rounds) std::abort();
    return double(elapsed) / rounds;
  };
  // Frames now hold valid records, as the send modes left them.
  for (int block = 0; block < 10; ++block) {
    const double send_two = run(0), send_one = run(1), memo = run(2), table_cost = run(3);
    std::printf("%zu,%zu,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n", size, flows, block, send_two, send_one, memo, table_cost,
                run(4), run(5));
  }
}
