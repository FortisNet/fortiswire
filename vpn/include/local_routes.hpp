#pragma once
#include "point_lease.hpp"
#include "capacity_policy.hpp"
#include <string_view>
namespace vpn::point {
// Called by the single dispatcher after admission, before requesting a TUN.
// An in-flight handoff reserves both the device and its destination.
struct LocalRoute {
  bool enabled = false, busy = false;
  std::string_view active, pending;
};
inline size_t choose_route(std::span<const LocalRoute> routes, std::string_view device) {
  size_t free = routes.size(), owner = routes.size();
  if (device.empty()) return routes.size();
  for (size_t i = 0; i < routes.size(); ++i) {
    const auto& r = routes[i];
    if (r.pending == device) return routes.size();
    if (r.active == device) {
      if (!r.enabled || r.busy || owner != routes.size()) return routes.size();
      owner = i;
    } else if (r.enabled && !r.busy && r.active.empty() && free == routes.size()) free = i;
  }
  return owner == routes.size() ? free : owner;
}

// The wire assignment stays on its original listener (1..32). Only the
// server sees this route. Slot 256 must never pass through a one-byte field.
// TEST-NET-2 supplies the second set of 128 point-to-point host routes.
constexpr Route local_route(unsigned slot) {
  if (!slot || slot > 256) throw std::invalid_argument("invalid local route");
  if (slot <= 128) return {{192,0,2,Byte(slot == 1 ? 1 : slot + 1)}, {192,0,2,2}};
  return {{198,51,100,Byte(slot - 128)}, {192,0,2,2}};
}

// Only for a validated, unfragmented IPv4 Route. Update both address
// words in the IP header and TCP/UDP pseudo-header (RFC 1624, equation 3).
inline void map_host(std::span<Byte> p, bool source, unsigned slot) {
  const unsigned word = source ? 12 : 16;
  const auto ip = local_route(slot).source;
  const unsigned high = unsigned(ip[0])*256 + ip[1], low = unsigned(ip[2])*256 + ip[3];
  const unsigned delta = 65535u-read16(p,word) + high + 65535u-read16(p,word+2) + low;
  auto adjust = [&](unsigned offset, bool udp) {
    unsigned old = read16(p, offset);
    if (udp && !old) return;
    unsigned sum = (65535u-old) + delta;
    while (sum >> 16) sum = (sum & 65535u) + (sum >> 16);
    write16(p, offset, udp && sum == 65535u ? 65535u : 65535u-sum);
  };
  adjust(10, false);
  adjust(p[9] == 17 ? 26 : 36, p[9] == 17);
  write16(p, word, high);
  write16(p, word+2, low);
}
}
