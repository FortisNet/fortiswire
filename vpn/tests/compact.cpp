// Experiment C1. The compact codec must reproduce every eligible packet
// exactly, refuse everything else, and never write past its bounds.
#include "../fortiswire/include/fortiswire/compact_record.hpp"
#include "exit_route.hpp"
#include "point_lease.hpp"
#include "fixture.hpp"
#include <cstdio>
using namespace vpn;
using namespace vpn::point;
using vpn::lab::require;
using vpn::lab::synthetic;
static uint64_t state = 0x2545f4914f6cdd1dull;
static uint64_t next() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state; }

int main() {
  const Route lease = lease_route(3);
  Pool pool;
  std::array<Byte, max_packet> wire{}, back{};
  uint64_t compacted = 0, ordinary = 0, rejected = 0;
  for (size_t round = 0; round < 1000000; ++round) {
    const bool up = next() & 1;
    const size_t size = 28 + next() % (inner_mtu - 27);
    const Route packet_route = up ? Route{lease.source, {1, 1, 1, 1}} : Route{{1, 1, 1, 1}, lease.source};
    synthetic(pool, 0, size, packet_route);
    auto& p = pool.writable(0);
    // Vary every retained field, keep the packet valid.
    p[1] = Byte(next());
    write16(p, 4, uint16_t(next()));
    write16(p, 6, next() & 1 ? 0x4000 : 0);
    p[8] = Byte(1 + next() % 255);
    write16(p, 20, uint16_t(next()));
    write16(p, 22, uint16_t(next()));
    write16(p, 26, next() % 4 ? uint16_t(next()) : 0);            // zero UDP checksum must survive
    for (size_t i = 28; i < size; ++i) p[i] = Byte(next());
    write16(p, 10, 0);
    write16(p, 10, checksum(Bytes(p).first(20)));
    // Damage some packets. A damaged packet is either refused by policy, or
    // not eligible, or still round-trips exactly. It is never altered.
    const unsigned damage = next() % 6;
    if (damage == 1) p[next() % std::min<size_t>(size, 28)] ^= Byte(1u << (next() % 8));
    if (damage == 2 && size >= 40) {  // a valid TCP packet: allowed, but never compact
      p[9] = 6;
      p[32] = 0x50;
      write16(p, 10, 0);
      write16(p, 10, checksum(Bytes(p).first(20)));
    }
    if (damage == 3) write16(p, 6, uint16_t(next()));
    const auto packet = Bytes(p).first(size);
    auto route = up ? lease : Route{lease.destination, lease.source};
    if (!exit_route(route, packet, up)) { ++rejected; continue; }
    const auto record = compact::encode(packet, route, up, wire);
    if (record.empty()) { ++ordinary; continue; }
    require(record.size() == size - compact::saved + single_header && record.size() <= max_plain, "compact size");
    const auto rebuilt = compact::decode(record, lease.source, up, back);
    require(rebuilt.size() == size && std::equal(rebuilt.begin(), rebuilt.end(), packet.begin()), "round trip");
    auto again = up ? lease : Route{lease.destination, lease.source};
    require(exit_route(again, rebuilt, up), "rebuilt packet fails policy");
    ++compacted;
  }
  require(compacted > 300000 && ordinary > 50000 && rejected > 50000, "all three outcomes must occur");

  // Ineligible on purpose: another tenant's address, TCP, a fragment, a
  // header checksum that does not match, a length that disagrees.
  synthetic(pool, 0, 128, Route{lease.source, {1, 1, 1, 1}});
  auto& p = pool.writable(0);
  const auto good = Bytes(p).first(128);
  require(!compact::encode(good, lease, true, wire).empty(), "eligible packet");
  require(compact::encode(good, lease_route(4), true, wire).empty(), "other lease");
  require(compact::encode(good, lease, false, wire).empty(), "wrong direction");
  require(compact::encode(good, lease, true, std::span(wire).first(115)).empty() &&
          !compact::encode(good, lease, true, std::span(wire).first(116)).empty(), "output bound");
  auto bad = p;
  bad[10] ^= 1;
  require(compact::encode(Bytes(bad).first(128), lease, true, wire).empty(), "wrong checksum repaired");
  bad = p;
  write16(bad, 24, 99);
  require(compact::encode(Bytes(bad).first(128), lease, true, wire).empty(), "wrong UDP length");

  // Malformed compact records. Nothing is written beyond `out`, and sizes
  // are checked before the first write.
  const auto record = compact::encode(good, lease, true, wire);
  std::array<Byte, 200> small{};
  small.fill(0xaa);
  require(compact::decode(record, lease.source, true, std::span(small).first(127)).empty() && small[0] == 0xaa,
          "decode wrote before checking the bound");
  require(compact::decode(record.first(15), lease.source, true, back).empty(), "short record");
  auto copy = wire;
  copy[0] = 1;
  require(compact::decode(Bytes(copy).first(record.size()), lease.source, true, back).empty(), "wrong marker");
  copy = wire;
  copy[1] = 2;
  require(compact::decode(Bytes(copy).first(record.size()), lease.source, true, back).empty(), "reserved flag");
  copy = wire;
  copy[5] = 0;
  require(compact::decode(Bytes(copy).first(record.size()), lease.source, true, back).empty(), "zero TTL");
  std::array<Byte, max_packet + 64> huge{};
  huge[0] = compact::marker;
  huge[5] = 64;
  require(compact::decode(Bytes(huge).first(inner_mtu - 28 + compact::header + 1), lease.source, true, huge).empty(),
          "reconstruction above the inner limit");
  // A compact record that names a private peer rebuilds, then fails policy.
  copy = wire;
  copy[6] = 10;
  const auto hostile = compact::decode(Bytes(copy).first(record.size()), lease.source, true, back);
  auto route = lease;
  require(!hostile.empty() && !exit_route(route, hostile, true), "policy must run after reconstruction");
  // An ordinary receiver refuses a compact record as it refuses any unknown record.
  require(decode(record, lease).count == 0 && single_member(record).empty(), "legacy decoder accepted a compact record");

  // Test vector: 32-byte UDP packet, DF set, lease 3 (192.0.2.4) to 1.1.1.1.
  std::array<Byte, 32> v{0x45, 0x00, 0x00, 0x20, 0x12, 0x34, 0x40, 0x00, 0x40, 0x11, 0, 0, 192, 0, 2, 4, 1, 1, 1, 1,
                         0xc0, 0x01, 0x00, 0x35, 0x00, 0x0c, 0xbe, 0xef, 'F', 'W', 'C', '1'};
  write16(v, 10, checksum(Bytes(v).first(20)));
  const auto vector = compact::encode(v, lease, true, wire);
  const Byte expected[] = {0x03, 0x01, 0x00, 0x12, 0x34, 0x40, 1, 1, 1, 1, 0xc0, 0x01, 0x00, 0x35, 0xbe, 0xef,
                           'F', 'W', 'C', '1'};
  require(vector.size() == sizeof expected && std::equal(vector.begin(), vector.end(), expected), "test vector");
  std::printf("compact codec: %llu round trips, %llu sent as ordinary records, %llu refused by policy\n",
              (unsigned long long)compacted, (unsigned long long)ordinary, (unsigned long long)rejected);
}
