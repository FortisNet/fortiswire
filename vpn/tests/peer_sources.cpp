// The gateway's outer source allowlist, without a gateway. The parsing and
// the first-datagram decision run everywhere. The socket checks need Linux,
// which reports the real length of a datagram that was only peeked at.
#include "peer_sources.hpp"
#include <cstdio>
#include <string>
using namespace vpn;
using namespace vpn::point;

namespace {
unsigned checks = 0;
in_addr ip(const char* text) {
  in_addr result{};
  require(inet_pton(AF_INET, text, &result) == 1, "test address");
  return result;
}
const in_addr local = ip("203.0.114.10");

// The reason the configuration was refused, or nothing when it was accepted.
std::string refusal(std::string_view list) {
  ++checks;
  try {
    (void)PeerSources::parse(list, local);
  } catch (const std::runtime_error& error) {
    return error.what();
  }
  return {};
}
void accepted(std::string_view list, std::initializer_list<const char*> members) {
  ++checks;
  const auto sources = PeerSources::parse(list, local);
  require(!sources.roaming, "literal list became roaming");
  for (auto* member : members) require(sources.allows(ip(member)), "listed source refused");
}
void refused(std::string_view list, std::string_view reason) {
  const auto actual = refusal(list);
  if (actual != reason)
    std::fprintf(stderr, "source list \"%.*s\": expected \"%.*s\", got \"%s\"\n", int(list.size()), list.data(),
                 int(reason.size()), reason.data(), actual.c_str());
  require(actual == reason, "configuration accepted or refused for another reason");
}

void counts() {
  accepted("198.51.100.7", {"198.51.100.7"});
  accepted("198.51.100.7,198.51.100.8", {"198.51.100.7", "198.51.100.8"});
  accepted("198.51.100.7,198.51.100.8,8.8.8.8,9.9.9.9",
           {"198.51.100.7", "198.51.100.8", "8.8.8.8", "9.9.9.9"});
  refused("", "literal IPv4 required");
  refused("198.51.100.7,198.51.100.8,8.8.8.8,9.9.9.9,4.4.4.4", "too many gateway sources");
  // The limit is checked before the fifth entry is read at all.
  refused("198.51.100.7,198.51.100.8,8.8.8.8,9.9.9.9,nonsense", "too many gateway sources");
  const auto four = PeerSources::parse("198.51.100.7,198.51.100.8,8.8.8.8,9.9.9.9", local);
  for (auto* outside : {"198.51.100.6", "198.51.100.9", "8.8.4.4", "203.0.114.10", "0.0.0.0", "127.0.0.1"})
    require(!four.allows(ip(outside)), "unlisted source allowed");
  require(!PeerSources{}.allows(ip("198.51.100.7")) && !PeerSources{}.allows(ip("0.0.0.0")),
          "an empty allowlist allows a source");
  checks += 2;
}

void malformed() {
  for (auto* list : {"198.51.100", "198.51.100.7.1", "198.51.100.256", "198.51.100.-1", "198.51.100.7 ",
                     " 198.51.100.7", "198.51.100.7/32", "198.51.100.7:41202", "0x08.8.8.8",
                     "198.51.100.7,", ",198.51.100.7", "198.51.100.7,,198.51.100.8", ",", "198.51.100.7;8.8.8.8",
                     "198.51.100.7, 8.8.8.8", "gateway.example", "*", "any", "ROAM", "Roam", "roam ", " roam",
                     "::1", "2606:4700:4700::1111", "::ffff:198.51.100.7", "fe80::1"})
    refused(list, "literal IPv4 required");
#ifdef __linux__
  // The gateway is Linux only. Its C library refuses a leading zero, so no
  // entry can be read as octal. Apple's accepts the same text as decimal.
  refused("08.8.8.8", "literal IPv4 required");
  refused("198.51.100.007", "literal IPv4 required");
#endif
}

void duplicates() {
  refused("198.51.100.7,198.51.100.7", "distinct endpoints");
  refused("198.51.100.7,8.8.8.8,198.51.100.7", "distinct endpoints");
  refused("8.8.8.8,9.9.9.9,198.51.100.7,8.8.8.8", "distinct endpoints");
  // The gateway's own address is never a client.
  refused("203.0.114.10", "distinct endpoints");
  refused("198.51.100.7,203.0.114.10", "distinct endpoints");
}

void special_ranges() {
  // Refused by address(): the unspecified network, multicast, the reserved
  // top of the space, broadcast and the inner lease network.
  for (auto* list : {"0.0.0.0", "0.1.2.3", "224.0.0.1", "239.255.255.250", "240.0.0.1", "255.255.255.255",
                     "192.0.2.1", "192.0.2.2", "192.0.2.255"})
    refused(list, "invalid outer address");
  refused("198.51.100.7,224.0.0.1", "invalid outer address");
  // Accepted as the code stands. An operator may list a private uplink for a
  // gateway inside a private network, and nothing here singles out loopback,
  // link-local or carrier-grade NAT sources either.
  for (auto* list : {"10.0.0.1", "172.16.0.1", "192.168.1.1", "100.64.0.1", "169.254.169.254", "127.0.0.1",
                     "127.0.0.2", "1.0.0.0", "223.255.255.255", "192.0.1.255", "192.0.3.0", "198.18.0.1"})
    accepted(list, {list});
}

void roaming() {
  ++checks;
  const auto roam = PeerSources::parse("roam", local);
  require(roam.roaming, "roaming token");
  // The token carries no address: the cookie listener decides, not this list.
  for (auto* any : {"198.51.100.7", "203.0.114.10", "0.0.0.0", "127.0.0.1", "255.255.255.255"})
    require(!roam.allows(ip(any)), "roaming slot allowed a literal source");
  // The token cannot be mixed with literals in either order, or repeated.
  for (auto* list : {"roam,198.51.100.7", "198.51.100.7,roam", "roam,roam", "198.51.100.7,roam,8.8.8.8", "roam,"})
    refused(list, "literal IPv4 required");
  require(single_lab_source("198.51.100.7") && !single_lab_source("roam") &&
          !single_lab_source("198.51.100.7,198.51.100.8") && !single_lab_source(","),
          "a lab gateway takes one literal peer");
  // The helper only looks at the form. The parser still refuses the rest.
  require(single_lab_source("") && single_lab_source("Roam") && !refusal("").empty() && !refusal("Roam").empty(),
          "lab form check is not the address check");
  ++checks;
}

void two_slots() {
  // Every slot is parsed on its own, so two slots may approve the same
  // source: two devices behind one address, each on its own port and pin.
  const auto first = PeerSources::parse("198.51.100.7,8.8.8.8", local);
  const auto second = PeerSources::parse("198.51.100.7", local);
  require(first.allows(ip("198.51.100.7")) && second.allows(ip("198.51.100.7")) &&
          first.allows(ip("8.8.8.8")) && !second.allows(ip("8.8.8.8")), "allowlists are per slot");
  ++checks;
}

sockaddr_in from(const char* host, uint16_t port) {
  sockaddr_in peer{};
  peer.sin_family = AF_INET;
  peer.sin_port = htons(port);
  peer.sin_addr = ip(host);
  return peer;
}

void first_datagram() {
  const auto sources = PeerSources::parse("198.51.100.7,198.51.100.8", local);
  const auto listed = from("198.51.100.7", 40000), second = from("198.51.100.8", 40000);
  require(first_flight(sources, listed, 25, 22) && first_flight(sources, listed, 1500, 22) &&
          first_flight(sources, second, 200, 22), "a handshake from a listed source");
  require(!first_flight(sources, from("198.51.100.9", 40000), 200, 22) &&
          !first_flight(sources, from("203.0.114.10", 40000), 200, 22), "unlisted source");
  require(!first_flight(sources, from("198.51.100.7", 0), 200, 22), "source port zero");
  require(!first_flight(sources, listed, 24, 22) && !first_flight(sources, listed, 1501, 22) &&
          !first_flight(sources, listed, 0, 22) && !first_flight(sources, listed, 65507, 22), "length bounds");
  // Only a handshake record opens a transport. 20 is a cipher change, 21 an
  // alert, 23 application data, 0xa7 the first byte of a direct record.
  for (unsigned type = 0; type < 256; ++type)
    require(first_flight(sources, listed, 200, static_cast<unsigned char>(type)) == (type == 22), "record type");
  const auto roam = PeerSources::parse("roam", local);
  require(!first_flight(roam, listed, 200, 22), "a roaming slot has no literal sources");
  checks += 5;
}

#ifdef __linux__
struct Sender {
  Socket socket;
  Sender(const char* host, const sockaddr_in& gateway) {
    auto source = from(host, 0);
    require(!bind(socket.fd(), reinterpret_cast<sockaddr*>(&source), sizeof source), "test source");
    socket.connect_local(gateway);
  }
  void send(unsigned char type, size_t length) const {
    std::array<unsigned char, 2000> datagram{};
    datagram[0] = type;
    require(::send(socket.fd(), datagram.data(), length, 0) == ssize_t(length), "test datagram");
  }
};
bool connected(const Socket& socket, sockaddr_in* peer = nullptr) {
  sockaddr_in address{};
  socklen_t length = sizeof address;
  const bool yes = !getpeername(socket.fd(), reinterpret_cast<sockaddr*>(&address), &length);
  if (yes && peer) *peer = address;
  return yes;
}

// The same decision on real loopback sockets. 127.0.0.1 is the gateway and
// 127.0.0.2 to .4 are three client addresses.
void on_sockets() {
  Socket listener;
  const auto gateway = listener.bind_local();
  const auto sources = PeerSources::parse("127.0.0.2,127.0.0.3", gateway.sin_addr);
  require(!select_peer(listener, sources) && !connected(listener), "an empty socket selected a peer");
  Sender wifi("127.0.0.2", gateway), cellular("127.0.0.3", gateway), stranger("127.0.0.4", gateway);
  auto refuse = [&](const Sender& sender, unsigned char type, size_t length, const char* why) {
    sender.send(type, length);
    require(listener.readable(500) && !select_peer(listener, sources) && !connected(listener), why);
    // The refused datagram is consumed, so it cannot stall the listener.
    require(!listener.readable(0), "refused datagram left in the queue");
    ++checks;
  };
  refuse(stranger, 22, 200, "unlisted source selected");
  refuse(wifi, 23, 200, "application data selected a peer");
  refuse(wifi, 22, 24, "short datagram selected a peer");
  refuse(wifi, 22, 1501, "oversized datagram selected a peer");
  refuse(cellular, 0xa7, 200, "direct record selected a peer");
  // A refused datagram from one source does not hide a good one behind it.
  stranger.send(22, 200);
  cellular.send(22, 200);
  require(listener.readable(500) && !select_peer(listener, sources) && !connected(listener),
          "unlisted source ahead in the queue");
  sockaddr_in peer{}, sent{};
  socklen_t length = sizeof sent;
  require(!getsockname(cellular.socket.fd(), reinterpret_cast<sockaddr*>(&sent), &length), "test source");
  require(listener.readable(500) && select_peer(listener, sources) && connected(listener, &peer) &&
          peer.sin_addr.s_addr == sent.sin_addr.s_addr && peer.sin_port == sent.sin_port,
          "the listed second source was not selected");
  // Selection left the handshake record in place for the DTLS endpoint. It
  // proved nothing about the device: that is the handshake's job.
  unsigned char first{};
  require(recv(listener.fd(), &first, 1, 0) == 1 && first == 22, "first flight consumed");
  // The transport now belongs to that address and port. The other approved
  // source, an unlisted one and another port of the same address reach
  // nothing on it: a move needs a new handshake on a new listener.
  Sender same_address("127.0.0.3", gateway);
  wifi.send(22, 200);
  stranger.send(22, 200);
  same_address.send(22, 200);
  require(!listener.readable(200), "a connected transport took another source");
  cellular.send(23, 200);
  require(listener.readable(500) && recv(listener.fd(), &first, 1, 0) == 1 && first == 23,
          "the selected peer lost its transport");
  checks += 4;
}
#endif
}  // namespace

int main() {
  counts();
  malformed();
  duplicates();
  special_ranges();
  roaming();
  two_slots();
  first_datagram();
#ifdef __linux__
  on_sockets();
#endif
  std::printf("source allowlist: %u checks of counts, forms, special ranges, roaming and the first datagram passed\n",
              checks);
}
