#pragma once
// Outer source policy of the Linux gateway supervisor. Included after
// point_worker.hpp. Nothing here authenticates a device: a source that is
// allowed here only earns a handshake, and the certificate pin, the grants
// and the registry decide the rest.
#include "point_worker.hpp"
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>

namespace vpn::point {
// The configured address constrains admission. Only a verified certificate
// and a reciprocal protected acknowledgement can cause the route to go up.
inline void listen_on(Socket& udp, const sockaddr_in& local) {
  require(bind(udp.fd(), reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == 0, "listen");
}

// A slot may have several operator-approved uplinks. Only a fresh
// authenticated association can replace its current transport.
class PeerSources {
  std::array<in_addr_t, 4> sources_{};
  size_t count_ = 0;

 public:
  bool roaming = false;
  bool allows(in_addr peer) const {
    for (size_t i = 0; i < count_; ++i)
      if (sources_[i] == peer.s_addr) return true;
    return false;
  }

  static PeerSources parse(std::string_view list, in_addr local) {
    PeerSources result;
    if (list == "roam") {
      result.roaming = true;
      return result;
    }
    for (;;) {
      auto end = list.find(',');
      require(result.count_ < result.sources_.size(), "too many gateway sources");
      auto ip = address(std::string(list.substr(0, end)).c_str(), "1").sin_addr;
      require(ip.s_addr != local.s_addr && !result.allows(ip), "distinct endpoints");
      result.sources_[result.count_++] = ip.s_addr;
      if (end == list.npos) return result;
      list.remove_prefix(end + 1);
    }
  }
};

// A lab gateway takes exactly one literal peer per device. Lists and the
// roaming token are for managed gateways only.
inline bool single_lab_source(const char* argument) {
  return !std::strchr(argument, ',') && std::strcmp(argument, "roam");
}

// The whole decision select_peer takes from the first waiting datagram: its
// source, its real length and its first byte (22 is a DTLS handshake record).
inline bool first_flight(const PeerSources& allowed, const sockaddr_in& peer, ssize_t bytes, unsigned char first) {
  return allowed.allows(peer.sin_addr) && peer.sin_port && bytes >= 25 && bytes <= 1500 && first == 22;
}

inline bool select_peer(Socket& udp, const PeerSources& allowed) {
  sockaddr_in peer{};
  socklen_t size = sizeof(peer);
  unsigned char first{};
  auto bytes = recvfrom(udp.fd(), &first, 1, MSG_PEEK | MSG_TRUNC, reinterpret_cast<sockaddr*>(&peer), &size);
  if (bytes < 0 && (errno == EAGAIN || errno == EINTR)) return false;
  require(bytes >= 0, "receive");
  if (!first_flight(allowed, peer, bytes, first)) {
    recv(udp.fd(), &first, 1, 0);
    return false;
  }
  require(connect(udp.fd(), reinterpret_cast<sockaddr*>(&peer), size) == 0, "connect");
  return true;
}

// Each device has a dedicated port, pin and address reservation. Clients
// behind the same NAT can use independent leases. Bind all ports before
// starting any supervisor, so a bad configuration cannot partially start.
struct Device {
  std::optional<Socket> udp{std::in_place};
  sockaddr_in local{};
  PeerSources allowed;
  std::optional<PeerCertificate> pin;
  bool internet = false;
};

inline void reusable(Socket& socket) {
  int yes = 1;
  require(!setsockopt(socket.fd(), SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)), "gateway bind");
}
}  // namespace vpn::point
