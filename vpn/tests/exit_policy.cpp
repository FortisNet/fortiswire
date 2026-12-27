// What an exit gateway forwards for a client, decided on packets alone: no
// socket, key or adapter. Every check states what the code does today.
#include "trial_receipt.hpp"
#include "point_lease.hpp"
#include "loopback.hpp"
#include <cstdio>
#include <string>
#include <vector>
using namespace vpn;
using namespace vpn::point;
using vpn::lab::require;

namespace {
unsigned checks = 0;
void expect(bool ok, const char* what) {
  ++checks;
  require(ok, what);
}
using Address4 = std::array<Byte, 4>;
using Packet4 = std::vector<Byte>;
constexpr Address4 public_host{1, 1, 1, 1};

Packet4 ipv4(Address4 source, Address4 destination, Byte protocol = 17, size_t size = 64) {
  Packet4 p(size, Byte(0x5a));
  p[0] = 0x45;
  p[1] = 0;
  write16(p, 2, uint16_t(size));
  write16(p, 4, 7);
  write16(p, 6, 0x4000);
  p[8] = 64;
  p[9] = protocol;
  std::copy(source.begin(), source.end(), p.begin() + 12);
  std::copy(destination.begin(), destination.end(), p.begin() + 16);
  write16(p, 20, 40000);
  write16(p, 22, 443);
  if (protocol == 17) {
    write16(p, 24, uint16_t(size - 20));
    write16(p, 26, 0);
  } else if (protocol == 6 && size >= 40) {
    p[32] = 0x50;
  }
  write16(p, 10, 0);
  write16(p, 10, checksum(Bytes(p).first(20)));
  return p;
}
void seal(Packet4& p) {
  write16(p, 10, 0);
  write16(p, 10, checksum(Bytes(p).first(20)));
}
// The gateway's decision for one packet from the client of `slot`.
bool from_client(const Packet4& p, unsigned slot = 1) {
  auto route = lease_route(slot);
  return exit_route(route, p, true);
}
// The gateway's decision for one packet from the internet to that client.
bool to_client(const Packet4& p, unsigned slot = 1) {
  const auto leased = lease_route(slot);
  Route route{leased.destination, leased.source};
  return exit_route(route, p, false);
}
// The same packet as an exit record, as the gateway receives it.
std::vector<Byte> record_of(Bytes packet) {
  std::vector<Byte> record(single_header + packet.size());
  record[0] = 1;
  record[1] = 1;
  write16(record, 4, uint16_t(packet.size()));
  std::copy(packet.begin(), packet.end(), record.begin() + single_header);
  return record;
}

void ipv4_sources() {
  const auto lease = lease_route(1).source;
  expect(from_client(ipv4(lease, public_host)) && from_client(ipv4(lease, public_host, 6)), "leased source");
  expect(to_client(ipv4(public_host, lease)) && to_client(ipv4(public_host, lease, 6)), "reply to the lease");
  // A source the session does not hold: another slot, the gateway, the
  // network and broadcast addresses, a public address, nothing at all.
  for (Address4 spoofed : std::array<Address4, 9>{{{192, 0, 2, 3}, {192, 0, 2, 33}, {192, 0, 2, 2}, {192, 0, 2, 0},
       {192, 0, 2, 255}, {8, 8, 8, 8}, {1, 1, 1, 1}, {0, 0, 0, 0}, {10, 0, 0, 1}}}) {
    expect(!from_client(ipv4(spoofed, public_host)) && !from_client(ipv4(spoofed, public_host, 6)),
           "spoofed inner source forwarded");
    expect(!to_client(ipv4(public_host, spoofed)), "reply delivered to an address the session does not hold");
  }
  // Each slot holds exactly its own address.
  for (unsigned slot = 1; slot <= max_devices; ++slot)
    for (unsigned other = 1; other <= max_devices; ++other) {
      const auto p = ipv4(lease_route(other).source, public_host);
      require(from_client(p, slot) == (slot == other), "cross-slot source");
    }
  ++checks;
}

void ipv4_destinations() {
  const auto lease = lease_route(1).source;
  struct Case { Address4 ip; bool forwarded; };
  // Private, shared, loopback, link-local with the metadata address, test,
  // benchmark, relay, multicast, reserved and broadcast destinations, with
  // the public addresses on each side of every range.
  const Case cases[] = {
      {{0, 0, 0, 0}, false},       {{0, 255, 255, 255}, false}, {{1, 0, 0, 0}, true},
      {{9, 255, 255, 255}, true},  {{10, 0, 0, 0}, false},      {{10, 255, 255, 255}, false},
      {{11, 0, 0, 0}, true},       {{100, 63, 255, 255}, true}, {{100, 64, 0, 0}, false},
      {{100, 127, 255, 255}, false}, {{100, 128, 0, 0}, true},  {{126, 255, 255, 255}, true},
      {{127, 0, 0, 1}, false},     {{127, 255, 255, 255}, false}, {{128, 0, 0, 0}, true},
      {{169, 253, 255, 255}, true}, {{169, 254, 0, 0}, false},  {{169, 254, 169, 254}, false},
      {{169, 254, 255, 255}, false}, {{169, 255, 0, 0}, true},  {{172, 15, 255, 255}, true},
      {{172, 16, 0, 0}, false},    {{172, 31, 255, 255}, false}, {{172, 32, 0, 0}, true},
      {{192, 0, 0, 0}, false},     {{192, 0, 0, 255}, false},   {{192, 0, 1, 0}, true},
      {{192, 0, 2, 0}, false},     {{192, 0, 2, 2}, false},     {{192, 0, 2, 255}, false},
      {{192, 0, 3, 0}, true},      {{192, 88, 98, 255}, true},  {{192, 88, 99, 0}, false},
      {{192, 88, 99, 255}, false}, {{192, 88, 100, 0}, true},   {{192, 167, 255, 255}, true},
      {{192, 168, 0, 0}, false},   {{192, 168, 255, 255}, false}, {{192, 169, 0, 0}, true},
      {{198, 17, 255, 255}, true}, {{198, 18, 0, 0}, false},    {{198, 19, 255, 255}, false},
      {{198, 20, 0, 0}, true},     {{198, 51, 99, 255}, true},  {{198, 51, 100, 0}, false},
      {{198, 51, 100, 255}, false}, {{198, 51, 101, 0}, true},  {{203, 0, 112, 255}, true},
      {{203, 0, 113, 0}, false},   {{203, 0, 113, 255}, false}, {{203, 0, 114, 0}, true},
      {{223, 255, 255, 255}, true}, {{224, 0, 0, 0}, false},    {{224, 0, 0, 251}, false},
      {{239, 255, 255, 255}, false}, {{240, 0, 0, 0}, false},   {{255, 255, 255, 255}, false},
  };
  for (const auto& c : cases) {
    for (Byte protocol : {Byte(17), Byte(6)}) {
      expect(from_client(ipv4(lease, c.ip, protocol)) == c.forwarded, "destination class");
      // The same classes are refused as the source of a packet for the client.
      expect(to_client(ipv4(c.ip, lease, protocol)) == c.forwarded, "source class toward the client");
    }
    require(public_v4(c.ip) == c.forwarded, "address class");
  }
  // Every destination in the refused ranges, not only their edges.
  for (unsigned a : {0u, 10u, 127u})
    for (unsigned b = 0; b < 256; ++b) require(!public_v4(Address4{Byte(a), Byte(b), 7, 9}), "refused /8");
  for (unsigned a = 224; a < 256; ++a)
    for (unsigned b = 0; b < 256; b += 5) require(!public_v4(Address4{Byte(a), Byte(b), 7, 9}), "multicast and reserved");
  for (unsigned c = 0; c < 256; ++c)
    for (unsigned d = 0; d < 256; d += 3) {
      require(!public_v4(Address4{169, 254, Byte(c), Byte(d)}) && !public_v4(Address4{192, 168, Byte(c), Byte(d)}) &&
              !public_v4(Address4{172, Byte(16 + c % 16), Byte(c), Byte(d)}) &&
              !public_v4(Address4{100, Byte(64 + c % 64), Byte(c), Byte(d)}) &&
              !public_v4(Address4{198, Byte(18 + c % 2), Byte(c), Byte(d)}), "refused range interior");
    }
  expect(!public_v4(Bytes{}) && !public_v4(Bytes(cases[2].ip).first(3)), "address length");
}

void ipv4_shape() {
  const auto lease = lease_route(1).source;
  const auto good = ipv4(lease, public_host);
  expect(from_client(good), "baseline packet");
  auto changed = [&](auto edit, Byte protocol = 17, size_t size = 64) {
    auto p = ipv4(lease, public_host, protocol, size);
    edit(p);
    seal(p);
    return from_client(p);
  };
  // Fragments: more-fragments, any offset, and the reserved bit. Only an
  // unfragmented packet, with or without Don't Fragment, is forwarded.
  for (unsigned field : {0x2000u, 0x0001u, 0x1fffu, 0x2001u, 0x6000u, 0x4001u, 0x8000u, 0xc000u, 0x00b9u})
    expect(!changed([&](Packet4& p) { write16(p, 6, uint16_t(field)); }), "fragment forwarded");
  expect(changed([](Packet4& p) { write16(p, 6, 0); }) && changed([](Packet4& p) { write16(p, 6, 0x4000); }),
         "unfragmented packet refused");
  // IPv4 options, a wrong version and a header that claims another length.
  for (unsigned first : {0x46u, 0x4fu, 0x44u, 0x40u, 0x55u, 0x65u, 0x60u, 0x05u})
    expect(!changed([&](Packet4& p) { p[0] = Byte(first); }), "version or options forwarded");
  expect(!changed([](Packet4& p) { write16(p, 2, 63); }) && !changed([](Packet4& p) { write16(p, 2, 65); }) &&
         !changed([](Packet4& p) { write16(p, 2, 0); }), "total length mismatch forwarded");
  expect(!changed([](Packet4& p) { p[8] = 0; }), "expired hop limit forwarded");
  {
    auto p = good;
    p[10] ^= 1;
    expect(!from_client(p), "bad header checksum forwarded");
  }
  // Only TCP and UDP. ICMP, tunnels in the tunnel and IPsec are refused.
  for (unsigned protocol = 0; protocol < 256; ++protocol)
    require(changed([&](Packet4& p) { p[9] = Byte(protocol); if (protocol == 6) p[32] = 0x50; }) ==
            (protocol == 6 || protocol == 17), "inner protocol");
  ++checks;
  expect(!changed([](Packet4& p) { write16(p, 24, 43); }) && !changed([](Packet4& p) { write16(p, 24, 45); }) &&
         !changed([](Packet4& p) { write16(p, 24, 0); }), "UDP length mismatch forwarded");
  expect(!changed([](Packet4& p) { p[32] = 0x40; }, 6) && !changed([](Packet4& p) { p[32] = 0xc0; }, 6) &&
         changed([](Packet4& p) { p[32] = 0xb0; }, 6), "TCP header length");
  // Truncated and oversized packets.
  for (size_t size = 0; size < 28; ++size) require(!from_client(Packet4(good.begin(), good.begin() + size)), "truncated");
  for (size_t size = 28; size < 40; ++size) require(!from_client(ipv4(lease, public_host, 6, size)), "short TCP");
  ++checks;
  expect(from_client(ipv4(lease, public_host, 17, 28)) && from_client(ipv4(lease, public_host, 17, inner_mtu)) &&
         from_client(ipv4(lease, public_host, 6, 40)) && from_client(ipv4(lease, public_host, 6, inner_mtu)),
         "smallest and largest packets");
  for (size_t size : {inner_mtu + 1, inner_mtu + 9, size_t(1500)})
    expect(!from_client(ipv4(lease, public_host, 17, size)) && !to_client(ipv4(public_host, lease, 17, size)),
           "oversized packet forwarded");
}

using Packet6 = std::vector<Byte>;
Packet6 ipv6(const char* source, const char* destination, Byte next = 17, size_t payload = 8) {
  Packet6 p(40 + payload);
  p[0] = 0x60;
  write16(p, 4, uint16_t(payload));
  p[6] = next;
  p[7] = 64;
  require(inet_pton(AF_INET6, source, p.data() + 8) == 1 && inet_pton(AF_INET6, destination, p.data() + 24) == 1,
          "test IPv6 address");
  if (next == 17 && payload >= 8) {
    write16(p, 40, 40000);
    write16(p, 42, 443);
    write16(p, 44, uint16_t(payload));
    write16(p, 46, 1);
  } else if (next == 6 && payload >= 20) {
    p[52] = 0x50;
  } else if (next == 58 && payload >= 8) {
    p[40] = 128;
  }
  return p;
}
constexpr char lease6[] = "fd46:5700:1::1", public6[] = "2606:4700:4700::1111";

// A session without an IPv6 lease runs the IPv4 rules above on every record.
// No IPv6 packet of any shape passes them, alone or inside a shared record.
void ipv6_without_lease() {
  unsigned refused = 0;
  for (unsigned next = 0; next < 256; ++next)
    for (size_t payload : {size_t(8), size_t(20), size_t(24), size_t(88), size_t(1240), inner_mtu - 40})
      for (auto* source : {lease6, public6, "fe80::1", "::"}) {
        const auto p = ipv6(source, public6, Byte(next), payload);
        for (unsigned slot : {1u, 2u, 32u}) {
          auto route = lease_route(slot);
          auto record = record_of(p);
          require(!exit_route(route, p, true) && !exit_checked(lease_route(slot), p, true) &&
                  !lease_route(slot).permits(p) && !decode(record, lease_route(slot)).count &&
                  encode_single_in_place(record, lease_route(slot)).empty(),
                  "IPv6 forwarded without an IPv6 lease");
          ++refused;
        }
      }
  // Whatever follows the version nibble, including bytes chosen to look
  // like the IPv4 lease addresses at the IPv4 offsets.
  auto disguised = ipv4(lease_route(1).source, public_host);
  for (unsigned first = 0x60; first < 0x70; ++first) {
    disguised[0] = Byte(first);
    seal(disguised);
    require(!from_client(disguised), "IPv6 version with IPv4 addresses forwarded");
    ++refused;
  }
  checks += refused;
  // The same holds for the reply direction and for the shared-record form.
  const auto p = ipv6(public6, lease6);
  auto reverse = Route{lease_route(1).destination, lease_route(1).source};
  expect(!exit_route(reverse, p, false), "IPv6 delivered to a client without an IPv6 lease");
  std::vector<Byte> shared{1, 2, 0, 0};
  const auto good = ipv4(lease_route(1).source, public_host);
  for (const auto* member : {&good, &p}) {
    shared.push_back(Byte(member->size() >> 8));
    shared.push_back(Byte(member->size()));
    shared.insert(shared.end(), member->begin(), member->end());
  }
  std::array<Bytes, aggregate_limit> members;
  expect(!exit_members(shared, lease_route(1), true, members), "IPv6 member of a shared record forwarded");
}

void ipv6_with_lease() {
  expect(exit_v6(ipv6(lease6, public6), 1, true) && exit_v6(ipv6(lease6, public6, 6, 20), 1, true) &&
         exit_v6(ipv6(lease6, public6, 58), 1, true) && exit_v6(ipv6(public6, lease6), 1, false), "leased IPv6");
  // Only the session's own lease is a source. Another slot's lease, the
  // gateway's end of the link, a public address, link-local and unspecified.
  for (auto* source : {"fd46:5700:2::1", "fd46:5700:20::1", "fd46:5700:1::2", "fd46:5700:1::", "fd46:5700:1:1::1",
                       "fd46:5701:1::1", "fd00::1", public6, "2001:4860:4860::8888", "fe80::1", "::", "::1",
                       "::ffff:192.0.2.1", "ff02::1"}) {
    expect(!exit_v6(ipv6(source, public6), 1, true), "IPv6 from a source that is not the lease");
    expect(!exit_v6(ipv6(public6, source), 1, false), "IPv6 delivered to an address that is not the lease");
  }
  for (unsigned slot = 1; slot <= 32; ++slot) {
    const auto source = "fd46:5700:" + (std::string("0123456789abcdef").substr(slot >> 4, 1) +
                                        std::string("0123456789abcdef").substr(slot & 15, 1)) + "::1";
    for (unsigned other = 0; other <= 34; ++other)
      require(exit_v6(ipv6(source.c_str(), public6), other, true) == (slot == other), "IPv6 lease per slot");
  }
  ++checks;
  // Destinations. Only global unicast outside the special blocks.
  struct Case { const char* ip; bool forwarded; };
  const Case cases[] = {
      {"::", false}, {"::1", false}, {"::ffff:1.1.1.1", false}, {"::1.1.1.1", false}, {"64:ff9b::101:101", false},
      {"64:ff9b:1::1", false}, {"100::1", false}, {"fe80::1", false}, {"febf::1", false}, {"fec0::1", false},
      {"fc00::1", false}, {"fd00::1", false}, {"fd46:5700:1::1", false}, {"fd46:5700:2::1", false},
      {"fd46:5700:1::2", false}, {"ff01::1", false}, {"ff02::1", false}, {"ff02::fb", false}, {"ff05::2", false},
      {"ff0e::1", false}, {"2001::1", false}, {"2001:0:1::1", false}, {"2001:2::1", false}, {"2001:10::1", false},
      {"2001:20::1", false}, {"2001:1ff::1", false}, {"2001:200::1", true}, {"2001:db8::1", false},
      {"2001:db8:ffff::1", false}, {"2001:db7::1", true}, {"2001:db9::1", true}, {"2002::1", false},
      {"2002:c000:201::1", false}, {"2003::1", true}, {"3fff::1", false}, {"3fff:fff::1", false},
      {"3fff:1000::1", true}, {"1fff::1", false}, {"4000::1", false}, {"2000::1", true}, {"3ffe::1", true},
      {"2606:4700:4700::1111", true}, {"2a00:1450::1", true}, {"5f00::1", false}, {"8000::1", false},
  };
  for (const auto& c : cases) {
    expect(exit_v6(ipv6(lease6, c.ip), 1, true) == c.forwarded, "IPv6 destination class");
    expect(exit_v6(ipv6(c.ip, lease6), 1, false) == c.forwarded, "IPv6 source class toward the client");
  }
  // Next headers: UDP, TCP and echo only. Hop-by-hop 0, routing 43,
  // fragment 44, ESP 50, AH 51, no-next 59, destination options 60,
  // mobility 135, HIP 139, shim6 140 and everything else are refused.
  for (unsigned next = 0; next < 256; ++next)
    for (size_t payload : {size_t(8), size_t(20), size_t(64)}) {
      const bool known = next == 17 || (next == 6 && payload >= 20) || next == 58;
      require(exit_v6(ipv6(lease6, public6, Byte(next), payload), 1, true) == known, "IPv6 next header");
    }
  ++checks;
  // A fragment header in front of an allowed protocol is still a fragment.
  {
    auto p = ipv6(lease6, public6, 44, 16);
    p[40] = 17;
    expect(!exit_v6(p, 1, true), "IPv6 fragment forwarded");
    p[6] = 0;
    expect(!exit_v6(p, 1, true), "IPv6 hop-by-hop header forwarded");
  }
  // ICMPv6: echo request and reply with code zero. Neighbour and router
  // discovery, redirects, multicast listener messages and errors are refused.
  for (unsigned type = 0; type < 256; ++type)
    for (unsigned code : {0u, 1u, 255u}) {
      auto p = ipv6(lease6, public6, 58);
      p[40] = Byte(type);
      p[41] = Byte(code);
      require(exit_v6(p, 1, true) == ((type == 128 || type == 129) && !code), "ICMPv6 type");
    }
  ++checks;
  auto edited = [](auto edit, Byte next = 17, size_t payload = 8) {
    auto p = ipv6(lease6, public6, next, payload);
    edit(p);
    return exit_v6(p, 1, true);
  };
  expect(!edited([](Packet6& p) { p[7] = 0; }), "IPv6 hop limit zero forwarded");
  expect(!edited([](Packet6& p) { p[0] = 0x40; }) && !edited([](Packet6& p) { p[0] = 0x70; }), "IP version");
  expect(!edited([](Packet6& p) { write16(p, 4, 7); }) && !edited([](Packet6& p) { write16(p, 4, 9); }) &&
         !edited([](Packet6& p) { write16(p, 4, 0); }), "IPv6 payload length mismatch (jumbogram form included)");
  expect(!edited([](Packet6& p) { write16(p, 44, 7); }) && !edited([](Packet6& p) { write16(p, 44, 9); }) &&
         !edited([](Packet6& p) { write16(p, 46, 0); }), "IPv6 UDP length or zero checksum");
  expect(!edited([](Packet6& p) { p[52] = 0x40; }, 6, 20) && !edited([](Packet6& p) { p[52] = 0x60; }, 6, 20) &&
         edited([](Packet6& p) { p[52] = 0x60; }, 6, 24), "IPv6 TCP header length");
  const auto whole = ipv6(lease6, public6);
  for (size_t size = 0; size < whole.size(); ++size)
    require(!exit_v6(Bytes(whole).first(size), 1, true), "truncated IPv6");
  ++checks;
  expect(exit_v6(ipv6(lease6, public6, 17, inner_mtu - 40), 1, true) &&
         !exit_v6(ipv6(lease6, public6, 17, inner_mtu - 39), 1, true), "IPv6 size limit");
}

// The restricted policy of a session that has not finished activation.
Packet4 dns_query(const std::string& name, uint16_t type = 1, bool edns = false) {
  const Address4 client = lease_route(29).source;
  Packet4 p = ipv4(client, trial::resolver, 17, 28 + 12 + name.size() + 5 + (edns ? 11 : 0));
  std::fill(p.begin() + 28, p.end(), Byte(0));
  write16(p, 20, 53001);
  write16(p, 22, 53);
  write16(p, 28, 0x1234);
  write16(p, 30, 0x0100);
  write16(p, 32, 1);
  std::copy(name.begin(), name.end(), p.begin() + 40);
  const size_t end = 40 + name.size();
  write16(p, end + 1, type);
  write16(p, end + 3, 1);
  if (edns) {
    write16(p, 38, 1);
    write16(p, end + 6, 41);
    write16(p, end + 8, 1232);
  }
  return p;
}
void resize(Packet4& p, size_t size) {
  p.resize(size);
  write16(p, 2, uint16_t(size));
  write16(p, 24, uint16_t(size - 20));
  seal(p);
}

void restricted() {
  const Address4 client = lease_route(29).source;
  trial::configure(nullptr, nullptr, nullptr);
  expect(!trial::permitted(ipv4(client, {1, 1, 1, 4}, 6), true) &&
         !trial::permitted(dns_query("\007account\011fortisnet\002io"), true),
         "restricted traffic without configured services");
  // Service addresses must be public and distinct from the resolver.
  for (auto* bad : {"10.0.0.1", "127.0.0.1", "169.254.169.254", "192.168.1.1", "100.64.0.1", "224.0.0.1",
                    "0.0.0.0", "255.255.255.255", "192.0.2.9", "1.1.1.1", "nonsense", "1.1.1", "::1"}) {
    for (bool first : {false, true}) {
      bool refused = false;
      try { trial::configure("production", first ? bad : "1.1.1.4", first ? "1.1.1.5" : bad); }
      catch (const std::runtime_error&) { refused = true; }
      expect(refused && !trial::configured, "unusable service address accepted");
    }
  }
  trial::configure("production", "1.1.1.4", "1.1.1.5");
  const Address4 account{1, 1, 1, 4}, directory{1, 1, 1, 5};
  const std::string names[] = {trial::accountName, trial::directoryName};
  // HTTPS to the two pinned services and nothing else over TCP.
  for (auto service : {account, directory}) {
    auto p = ipv4(client, service, 6);
    expect(trial::permitted(p, true), "pinned HTTPS refused");
    auto reply = ipv4(service, client, 6);
    write16(reply, 20, 443);
    write16(reply, 22, 40000);
    seal(reply);
    expect(trial::permitted(reply, false) && !trial::permitted(reply, true) && !trial::permitted(p, false),
           "pinned HTTPS reply or direction");
    for (unsigned port : {80u, 53u, 853u, 8443u, 0u, 444u, 442u}) {
      write16(p, 22, uint16_t(port));
      expect(!trial::permitted(p, true), "another TCP port on a pinned service");
    }
    auto quic = ipv4(client, service, 17);
    expect(!trial::permitted(quic, true), "UDP 443 to a pinned service");
    write16(quic, 22, 53);
    expect(!trial::permitted(quic, true), "DNS sent to a pinned service");
  }
  for (Address4 other : std::array<Address4, 9>{{{1, 1, 1, 6}, {1, 1, 1, 3}, {8, 8, 8, 8}, {10, 0, 0, 1}, {127, 0, 0, 1},
       {169, 254, 169, 254}, {192, 168, 1, 1}, {224, 0, 0, 1}, {192, 0, 2, 2}}})
    expect(!trial::permitted(ipv4(client, other, 6), true), "HTTPS to an address that is not pinned");
  // DNS over TCP is refused outright, to the allowed resolver included, and
  // so are DNS over TLS and HTTPS to the resolver: only UDP 53 reaches it.
  for (unsigned port : {53u, 853u, 443u}) {
    auto p = ipv4(client, trial::resolver, 6);
    write16(p, 22, uint16_t(port));
    expect(!trial::permitted(p, true), "TCP to the resolver");
    std::swap_ranges(p.begin() + 12, p.begin() + 16, p.begin() + 16);
    write16(p, 20, uint16_t(port));
    seal(p);
    expect(!trial::permitted(p, false), "TCP from the resolver");
  }
  for (const auto& name : names)
    for (unsigned type : {1u, 28u}) {
      const auto query = dns_query(name, uint16_t(type));
      expect(trial::permitted(query, true) && trial::permitted(dns_query(name, uint16_t(type), true), true),
             "service lookup refused");
      // A resolver other than the allowed one: public, private, link-local,
      // the gateway, the pinned services and the alternate of the same operator.
      for (Address4 other : std::array<Address4, 10>{{{1, 0, 0, 1}, {8, 8, 8, 8}, {9, 9, 9, 9}, {1, 1, 1, 4}, {1, 1, 1, 5},
           {192, 0, 2, 2}, {10, 0, 0, 53}, {169, 254, 169, 254}, {127, 0, 0, 53}, {224, 0, 0, 251}}}) {
        auto p = query;
        std::copy(other.begin(), other.end(), p.begin() + 16);
        seal(p);
        expect(!trial::permitted(p, true), "lookup through another resolver");
      }
      for (unsigned port : {5353u, 853u, 54u, 52u, 0u}) {
        auto p = query;
        // Bounds-check both bytes when editing the fixture's UDP destination.
        p.at(22) = Byte(port >> 8);
        p.at(23) = Byte(port);
        expect(!trial::permitted(p, true), "lookup on another port");
      }
      auto edit = [&](auto change, bool edns = false) {
        auto p = dns_query(name, uint16_t(type), edns);
        change(p);
        return trial::permitted(p, true);
      };
      const size_t end = 40 + name.size();
      // One question only.
      expect(!edit([](Packet4& p) { write16(p, 32, 2); }) && !edit([](Packet4& p) { write16(p, 32, 0); }) &&
             !edit([](Packet4& p) { write16(p, 32, 257); }), "question count");
      {
        // A second question really present after the first.
        auto p = query;
        const std::vector<Byte> question(p.begin() + 40, p.end());
        p.insert(p.end(), question.begin(), question.end());
        resize(p, p.size());
        expect(!trial::permitted(p, true), "trailing second question with a count of one");
        write16(p, 32, 2);
        expect(!trial::permitted(p, true), "two questions");
      }
      // Address lookups only: no TXT, MX, NS, CNAME, SOA, PTR, SRV, SVCB,
      // HTTPS, ANY or zone transfer, and only the Internet class.
      for (unsigned other = 0; other < 300; ++other)
        require(edit([&](Packet4& p) { write16(p, end + 1, uint16_t(other)); }) == (other == 1 || other == 28),
                "question type");
      ++checks;
      for (unsigned qclass : {0u, 2u, 3u, 4u, 254u, 255u, 0x8001u})
        expect(!edit([&](Packet4& p) { write16(p, end + 3, uint16_t(qclass)); }), "question class");
      // Header: a query, standard opcode, no truncation, no records.
      for (unsigned flags : {0x8100u, 0x8000u, 0x0900u, 0x2800u, 0x7800u, 0x0300u, 0x0500u, 0x0180u, 0x0140u, 0x0120u,
                             0x0101u, 0x010fu})
        expect(!edit([&](Packet4& p) { write16(p, 30, uint16_t(flags)); }), "query flags");
      for (unsigned flags : {0x0000u, 0x0100u, 0x0010u, 0x0110u})
        expect(edit([&](Packet4& p) { write16(p, 30, uint16_t(flags)); }), "recursion and checking bits");
      expect(!edit([](Packet4& p) { write16(p, 34, 1); }) && !edit([](Packet4& p) { write16(p, 36, 1); }) &&
             !edit([](Packet4& p) { write16(p, 38, 1); }) && !edit([](Packet4& p) { write16(p, 38, 2); }, true),
             "record counts");
      // Another name: longer, shorter, a sibling, a parent, a compression
      // pointer to itself, a pointer loop and a pointer past the message.
      expect(!edit([](Packet4& p) { p[41] = 'z'; }) && !edit([&](Packet4& p) { p[end - 1] = 'x'; }) &&
             !edit([&](Packet4& p) { p[end] = 1; }) && !edit([](Packet4& p) { p[40] = 0; }),
             "another name");
      expect(!edit([](Packet4& p) { p[40] = 0xc0; p[41] = 12; }) && !edit([](Packet4& p) { p[40] = 0xc0; p[41] = 0; }) &&
             !edit([](Packet4& p) { p[40] = 0xff; p[41] = 0xff; }) &&
             !edit([&](Packet4& p) { p[end - 3] = 0xc0; p[end - 2] = 12; }), "compressed name");
      // Letter case is not significant, as the resolver treats it.
      expect(edit([](Packet4& p) { for (size_t i = 41; i < 44; ++i) p[i] = Byte(p[i] - 32); }), "mixed-case name");
      // Truncated at every length, with the lengths left as sent and with
      // every length field corrected to match.
      for (size_t size = 0; size < query.size(); ++size) {
        require(!trial::permitted(Bytes(query).first(size), true), "truncated lookup");
        if (size < 28) continue;
        auto p = query;
        resize(p, size);
        require(!trial::permitted(p, true), "truncated lookup with consistent lengths");
      }
      ++checks;
      // Oversized: anything after the question, or after the one empty
      // option record, up to the largest packet.
      for (size_t extra : {size_t(1), size_t(4), size_t(11), size_t(12), size_t(500), inner_mtu - query.size()}) {
        auto p = query;
        resize(p, query.size() + extra);
        expect(!trial::permitted(p, true), "oversized lookup");
        auto with_option = dns_query(name, uint16_t(type), true);
        resize(with_option, with_option.size() + extra);
        expect(!trial::permitted(with_option, true), "oversized lookup after the option record");
      }
      // The option record must be empty: no options, no extended code or version.
      expect(!edit([&](Packet4& p) { write16(p, end + 14, 4); }, true) &&
             !edit([&](Packet4& p) { p[end + 5] = 1; }, true) && !edit([&](Packet4& p) { write16(p, end + 6, 1); }, true) &&
             !edit([&](Packet4& p) { p[end + 10] = 1; }, true) && !edit([&](Packet4& p) { p[end + 11] = 1; }, true) &&
             !edit([&](Packet4& p) { write16(p, end + 12, 1); }, true) &&
             edit([&](Packet4& p) { write16(p, end + 12, 0x8000); }, true) &&
             edit([&](Packet4& p) { write16(p, end + 8, 4096); }, true), "option record");
      // IP level: fragments, options, lengths.
      expect(!edit([](Packet4& p) { write16(p, 6, 0x2000); }) && !edit([](Packet4& p) { write16(p, 6, 1); }) &&
             !edit([](Packet4& p) { p[0] = 0x46; }) && !edit([](Packet4& p) { write16(p, 2, uint16_t(p.size() - 1)); }) &&
             !edit([](Packet4& p) { write16(p, 24, uint16_t(p.size() - 21)); }), "fragmented or inconsistent lookup");
      // Answers: from the resolver's port 53 only, for the same question.
      auto answer = query;
      std::swap_ranges(answer.begin() + 12, answer.begin() + 16, answer.begin() + 16);
      write16(answer, 20, 53);
      write16(answer, 22, 53001);
      write16(answer, 30, 0x8180);
      seal(answer);
      expect(trial::permitted(answer, false) && !trial::permitted(answer, true) && !trial::permitted(query, false),
             "answer direction");
      auto from_other = answer;
      from_other[15] = 2;
      seal(from_other);
      auto other_port = answer;
      write16(other_port, 20, 5353);
      auto other_name = answer;
      other_name[41] = 'z';
      auto other_type = answer;
      write16(other_type, end + 1, 16);
      auto two = answer;
      write16(two, 32, 2);
      expect(!trial::permitted(from_other, false) && !trial::permitted(other_port, false) &&
             !trial::permitted(other_name, false) && !trial::permitted(other_type, false) &&
             !trial::permitted(two, false), "answer from elsewhere or for another question");
    }
  // Nothing else: ICMP, other transports, IPv6, and the wrong service names.
  for (unsigned protocol = 0; protocol < 256; ++protocol) {
    if (protocol == 6 || protocol == 17) continue;
    auto p = ipv4(client, account, 6);
    p[9] = Byte(protocol);
    seal(p);
    require(!trial::permitted(p, true) && !trial::permitted(p, false), "restricted protocol");
  }
  ++checks;
  expect(!trial::permitted(ipv6(lease6, public6), true) && !trial::permitted(ipv6(public6, lease6), false) &&
         !trial::permitted(ipv6(lease6, public6, 6, 20), true), "IPv6 in a restricted session");
  for (auto* name : {"\003www\011fortisnet\002io", "\011fortisnet\002io", "\007account\011fortisnet\003com",
                     "\016account-tester\011fortisnet\002io", "\007example\003com"})
    expect(!trial::permitted(dns_query(name), true), "lookup of another name");
  // A test fleet pins its own names and must not reach production services.
  trial::configure("tester", "1.1.1.6", "1.1.1.7", "1.1.1.4", "1.1.1.5");
  expect(!trial::permitted(dns_query(names[0]), true) && !trial::permitted(dns_query(names[1]), true) &&
         trial::permitted(dns_query(trial::accountName), true) && !trial::permitted(ipv4(client, account, 6), true) &&
         trial::permitted(ipv4(client, {1, 1, 1, 6}, 6), true), "fleet isolation");
  trial::configure(nullptr, nullptr, nullptr);
  expect(!trial::permitted(ipv4(client, {1, 1, 1, 6}, 6), true), "services kept after configuration was removed");
}
}  // namespace

int main() {
  ipv4_sources();
  ipv4_destinations();
  ipv4_shape();
  ipv6_without_lease();
  ipv6_with_lease();
  restricted();
  std::printf("exit policy: %u checks of sources, destination classes, fragments, IPv6 leases and restricted lookups passed\n",
              checks);
}
