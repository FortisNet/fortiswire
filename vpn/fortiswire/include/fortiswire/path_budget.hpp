#pragma once
// Outer datagram size for one inner packet per record, and the largest inner
// packet a path can carry. Arithmetic only: nothing here probes a path,
// changes a limit or alters the wire format. Link framing is excluded.
#include "record.hpp"

namespace vpn {
enum class OuterFamily : unsigned char { ipv4, ipv6 };
// Record protection as negotiated for the association.
enum class Protection : unsigned char { aegis128l, dtls_aes128gcm, dtls_chacha20 };

struct PathBudget {
  static constexpr size_t udp_header = 8, minimum_ipv6_mtu = 1280;
  static constexpr size_t ip_header(OuterFamily family) { return family == OuterFamily::ipv4 ? 20 : 40; }
  // Bytes added around the application record by the record layer.
  static constexpr size_t protection(Protection p) {
    switch (p) {
      case Protection::aegis128l: return 5 + 16;            // marker and sequence, tag
      case Protection::dtls_aes128gcm: return 13 + 8 + 16;  // DTLS 1.2 header, explicit nonce, tag
      case Protection::dtls_chacha20: return 13 + 16;       // DTLS 1.2 header, tag
    }
    return 0;
  }
  // Everything between the outer IP header and the inner packet, inclusive.
  // The single-member header is the same for IPv4 and IPv6 inner packets.
  static constexpr size_t overhead(OuterFamily family, Protection p) {
    return ip_header(family) + udp_header + protection(p) + single_header;
  }
  static constexpr size_t outer_datagram(size_t inner, OuterFamily family, Protection p) {
    return inner + overhead(family, p);
  }
  // Zero when the path cannot carry even a minimal inner packet.
  static constexpr size_t largest_inner(size_t path_mtu, OuterFamily family, Protection p) {
    const auto extra = overhead(family, p);
    if (path_mtu <= extra + 28) return 0;
    return std::min(inner_mtu, path_mtu - extra);
  }
  // An inner IPv6 network needs 1,280 bytes. The outer path must be larger.
  static constexpr bool carries_ipv6(size_t path_mtu, OuterFamily family, Protection p) {
    return largest_inner(path_mtu, family, p) >= minimum_ipv6_mtu;
  }
};

// The current managed profile: one IPv4 packet in AEGIS over outer IPv4.
static_assert(PathBudget::overhead(OuterFamily::ipv4, Protection::aegis128l) == 55);
static_assert(PathBudget::outer_datagram(inner_mtu, OuterFamily::ipv4, Protection::aegis128l) == 1475);
static_assert(single_header + inner_mtu <= max_plain);
}  // namespace vpn
