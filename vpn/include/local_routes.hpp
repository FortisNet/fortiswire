#pragma once
#include "point_lease.hpp"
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

// Only for a validated, unfragmented IPv4 Route. Update the last address
// word in the IP header and TCP/UDP pseudo-header (RFC 1624, equation 3).
inline void map_host(std::span<Byte> p, bool source, unsigned slot) {
  const unsigned word = source ? 14 : 18;
  const unsigned before = read16(p, word), after = 512u + client_host(slot);
  auto adjust = [&](unsigned offset, bool udp) {
    unsigned old = read16(p, offset);
    if (udp && !old) return;
    unsigned sum = (65535u-old) + (65535u-before) + after;
    while (sum >> 16) sum = (sum & 65535u) + (sum >> 16);
    write16(p, offset, udp && sum == 65535u ? 65535u : 65535u-sum);
  };
  adjust(10, false);
  adjust(p[9] == 17 ? 26 : 36, p[9] == 17);
  write16(p, word, after);
}
}
