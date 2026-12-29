// Which connections the TCP accelerator accepts, without privileges. The
// transparent path itself needs the firewall and runs in the two-guest lab
// (docs/benchmarks/tcp-accelerator).
#include "accelerator.hpp"
#include <cstdio>
using namespace vpn;
using namespace vpn::accelerator;

static in_addr address(const char* text) {
  in_addr a{};
  require(inet_pton(AF_INET, text, &a) == 1, "address");
  return a;
}
static bool target(const char* text, uint16_t port) {
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_addr = address(text);
  to.sin_port = htons(port);
  return public_target(to);
}
int main() {
  // Every tunnel address leads back to its own slot, and nothing else does.
  unsigned found = 0;
  for (unsigned slot = 1; slot <= 256; ++slot) {
    in_addr a{};
    const auto ip = point::local_route(slot).source;
    std::memcpy(&a, ip.data(), 4);
    require(slot_of(a) == slot, "slot of a tunnel address");
  }
  for (uint32_t last = 0; last < 256; ++last)
    for (uint32_t net : {0xc0000200u, 0xc6336400u, 0xc0000300u, 0x7f000000u, 0x0a000000u})
      found += slot_of(in_addr{htonl(net | last)}) != 0;
  require(found == 256, "only tunnel addresses have a slot");
  require(!slot_of(address("192.0.2.2")), "the gateway's own tunnel address");
  require(target("1.1.1.1", 443) && target("93.184.215.14", 80), "public web targets");
  for (const char* denied : {"10.0.0.1", "127.0.0.1", "169.254.169.254", "172.16.0.1", "192.168.1.1", "100.64.0.1",
                             "192.0.2.1", "198.51.100.7", "0.0.0.0", "224.0.0.1", "255.255.255.255"})
    require(!target(denied, 443), "private target");
  require(!target("1.1.1.1", 22) && !target("1.1.1.1", 53) && !target("1.1.1.1", 8443), "other ports");
  std::puts("accelerator: 256 tunnel addresses, public web targets only");
}
