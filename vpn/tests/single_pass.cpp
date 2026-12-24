// Experiment A. The single-pass path must make the same decision and produce
// the same bytes as the existing two-pass path for every input, valid or not.
#include "exit_route.hpp"
#include "point_lease.hpp"
#include "fixture.hpp"
#include <cstdio>
using namespace vpn;
using namespace vpn::point;
using vpn::lab::require;
using vpn::lab::synthetic;

static uint64_t state = 0x9e3779b97f4a7c15ull;
static uint64_t next() {
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return state;
}

// The receive checks exactly as the point worker and gateway apply them.
static Bytes legacy_receive(Bytes data, Route inbound, bool to_internet) {
  if (data.size() < 6 || data[1] != 1 || read16(data, 4) != data.size() - 6 ||
      !exit_route(inbound, data.subspan(6), to_internet)) return {};
  auto decoded = decode(data, inbound);
  if (!decoded.count || decoded.count > balanced.limit || read16(data, 2)) return {};
  if (decoded.members[0].size() > inner_mtu) return {};
  return decoded.members[0];
}
static Bytes single_receive(Bytes data, const Route& inbound, bool to_internet) {
  const auto member = single_member(data);
  const auto view = member.empty() ? Checked() : exit_checked(inbound, member, to_internet);
  return view ? view.packet() : Bytes{};
}

int main() {
  const Route lease = lease_route(1);
  uint64_t accepted = 0, refused = 0;
  alignas(16) std::array<Byte, 16 + max_packet + 64> a{}, b{};
  Pool pool;
  for (size_t round = 0; round < 2000000; ++round) {
    const bool to_internet = next() & 1, tcp = next() & 2;
    size_t size = 28 + next() % (inner_mtu - 27);
    if (tcp && size < 40) size = 40;
    // Start from a packet that is valid in this direction, then damage it.
    const Route packet_route = to_internet ? Route{lease.source, {1, 1, 1, 1}} : Route{{1, 1, 1, 1}, lease.source};
    synthetic(pool, 0, size, packet_route);
    auto& base = pool.writable(0);
    if (tcp) {
      base[9] = 6;
      base[32] = 0x50;
      write16(base, 10, 0);
      write16(base, 10, checksum(Bytes(base).first(20)));
    }
    const size_t frame = single_header + size;
    std::copy_n(base.begin(), size, a.begin() + single_header);
    size_t length = size;
    switch (next() % 8) {
      case 0: break;                                             // valid
      case 1: a[single_header + next() % size] ^= Byte(1u << (next() % 8)); break;  // one bit anywhere
      case 2: a[single_header + next() % 28] = Byte(next()); break;                 // header byte
      case 3: length = 1 + next() % (max_packet + 40); break;                       // wrong length
      case 4: a[single_header + 12 + next() % 8] = Byte(next()); break;             // address
      case 5: write16(a, single_header + 6, uint16_t(next())); break;               // fragment bits
      case 6: a[single_header + 9] = Byte(next()); break;                           // protocol
      case 7: write16(a, single_header + 10, uint16_t(next())); break;              // checksum
    }
    std::copy(a.begin(), a.end(), b.begin());
    const Route route = to_internet ? lease : Route{lease.destination, lease.source};

    // Send side: validate, then encode in place.
    auto old_route = route;
    const auto pa = std::span(a).subspan(single_header, length), pb = std::span(b).subspan(single_header, length);
    const bool ok = exit_route(old_route, pa, to_internet);
    const auto old_record = ok ? encode_single_in_place(std::span(a).first(single_header + length), old_route) : Bytes{};
    const auto view = exit_checked(route, pb, to_internet);
    const auto new_record = encode_single_checked(std::span(b).first(single_header + length), view);
    require(old_record.empty() == new_record.empty(), "send decision differs");
    require(old_record.empty() || (old_record.size() == new_record.size() &&
            std::equal(old_record.begin(), old_record.end(), new_record.begin())), "send bytes differ");
    require(!view || (view.route().source == old_route.source && view.route().destination == old_route.destination),
            "route differs");

    // Receive side: the peer's record, with its framing damaged in some rounds.
    if (!old_record.empty()) {
      size_t record_length = frame;
      switch (next() % 8) {
        case 0: a[0] = b[0] = Byte(next()); break;
        case 1: a[1] = b[1] = Byte(next() % 4); break;
        case 2: a[2 + next() % 2] = Byte(next()); std::copy_n(a.begin(), 6, b.begin()); break;
        case 3: a[4 + next() % 2] = Byte(next()); std::copy_n(a.begin(), 6, b.begin()); break;
        case 4: record_length = 1 + next() % (max_packet + 40); break;
        default: break;
      }
      // What the sender emitted is what the receiver sees in the opposite role.
      const Route inbound = to_internet ? lease : Route{lease.destination, lease.source};
      const auto old_out = legacy_receive(std::span(a).first(record_length), inbound, to_internet);
      const auto new_out = single_receive(std::span(b).first(record_length), inbound, to_internet);
      require(old_out.empty() == new_out.empty(), "receive decision differs");
      require(old_out.empty() || (old_out.size() == new_out.size() &&
              std::equal(old_out.begin(), old_out.end(), new_out.begin())), "receive bytes differ");
      ++(old_out.empty() ? refused : accepted);
    } else ++refused;
  }
  require(accepted > 100000 && refused > 100000, "both outcomes must be exercised");

  // A view is proof for one buffer only, and an empty view proves nothing.
  synthetic(pool, 0, 128, Route{lease.source, {1, 1, 1, 1}});
  std::copy_n(pool.writable(0).begin(), 128, a.begin() + single_header);
  std::copy(a.begin(), a.end(), b.begin());
  const auto view = exit_checked(lease, std::span(a).subspan(single_header, 128), true);
  require(bool(view) && encode_single_checked(std::span(b).first(single_header + 128), view).empty(),
          "view accepted for another buffer");
  require(encode_single_checked(std::span(a).first(single_header + 127), view).empty() &&
          encode_single_checked(std::span(a).first(single_header + 128), Checked()).empty() &&
          !encode_single_checked(std::span(a).first(single_header + 128), view).empty(), "view misuse");
  // A denied destination yields no view, so nothing can be encoded from it.
  synthetic(pool, 0, 128, Route{lease.source, {10, 0, 0, 1}});
  std::copy_n(pool.writable(0).begin(), 128, a.begin() + single_header);
  require(!exit_checked(lease, std::span(a).subspan(single_header, 128), true), "private destination");
  std::printf("single-pass and two-pass policy agree on %llu accepted and %llu refused cases\n",
              (unsigned long long)accepted, (unsigned long long)refused);
}
