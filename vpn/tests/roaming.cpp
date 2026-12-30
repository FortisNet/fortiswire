// Real OpenSSL ClientHello exchange on loopback, without a TUN or a route.
#include "point_worker.hpp"
#include <openssl/hmac.h>
#include <openssl/rand.h>
using namespace vpn;
using namespace vpn::point;
#include "roaming.hpp"

int main() {
  alarm(10);
#ifdef FW_NATIVE_DTLS13
  constexpr auto profile=vpn::fortiswire::Profile::internet;
#else
  constexpr auto profile=vpn::fortiswire::Profile::supervised;
#endif
  Credentials keys("server", device_suites(),BufferMode::compact,profile);
  keys.configure_listener(RoamingCookie::configure);
  Credentials client("client", device_suites(),BufferMode::compact,profile);
  Socket listener, original, other;
  auto local = listener.bind_local();
  sockaddr_in source = address("127.0.0.2", "1");
  source.sin_port = 0;
  for (auto* path : {&original, &other}) {
    require(!bind(path->fd(), reinterpret_cast<sockaddr*>(&source), sizeof(source)), "test bind");
    path->connect_local(local);
  }
  Endpoint endpoint(client, original, false);
  RoamingCookie slot, sibling;
  require(endpoint.step() && listener.readable(500), "initial hello");
  require(!slot.listen(listener, keys, local), "unverified peer admitted");
  require(original.readable(500) && endpoint.step() && listener.readable(500), "cookie exchange");

  std::array<unsigned char, 1500> hello{};
  auto n = recv(listener.fd(), hello.data(), hello.size(), 0);
  require(n > 0, "verified hello missing");
  auto replay = [&](Socket& path) {
    require(send(path.fd(), hello.data(), n, 0) == n && listener.readable(500), "test send");
  };
  Socket moved;
  socklen_t len = sizeof(source);
  require(!getsockname(original.fd(), reinterpret_cast<sockaddr*>(&source), &len), "test source");
  source.sin_addr.s_addr = htonl(0x7f000003);
  require(!bind(moved.fd(), reinterpret_cast<sockaddr*>(&source), sizeof(source)), "second address");
  moved.connect_local(local);
  replay(moved);
  require(!slot.listen(listener, keys, local), "cookie accepted on another address");
  replay(other);
  replay(original);
  require(!slot.listen(listener, keys, local), "cookie accepted on another port");
  require(listener.readable(0), "listener processed more than one datagram");
  require(!sibling.listen(listener, keys, local), "cookie accepted on another slot");
  replay(original);
  auto accepted = slot.listen(listener, keys, local);
  require(accepted != nullptr, "valid cookie denied");
  Endpoint server(keys, listener, true, std::move(accepted));
  require(!server.ready(), "cookie substituted for device authentication");
#ifdef FW_NATIVE_DTLS13
  for (int i=0;i<300 && !(server.ready() && endpoint.ready());++i) {
    require(server.step() && endpoint.step(),"cookie promotion");
    usleep(1000);
  }
  require(server.ready() && endpoint.ready() && server.authorized_peer(PeerCertificate("client.pem")) &&
          endpoint.authorized_peer(PeerCertificate("server.pem")),"cookie to authenticated session");
  // Small control frames succeeded even when the accepted endpoint's
  // plaintext limit was only 206 bytes. Send through the listener path
  // in both directions, including a framed 1280-byte inner packet.
  require(server.capacity() == max_plain && endpoint.capacity() == max_plain,
          "roaming endpoint record capacity");
  std::array<unsigned char, 16384> scratch{};
  std::array<unsigned char, max_plain> packet{};
  for (size_t i = 0; i < packet.size(); ++i) packet[i] = static_cast<unsigned char>(i);
  for (size_t size : std::array<size_t, 5>{8, 207, 1280 + single_header, max_plain, 8}) {
    packet[0] = size == 8 ? 2 : 1;
    const auto data = Bytes(packet).first(size);
    for (auto* from : {&endpoint, &server}) {
      auto* to = from == &endpoint ? &server : &endpoint;
      require(from->write(data), "roaming record write");
      bool delivered = false;
      for (int tries = 0; tries < 100 && !delivered; ++tries) {
        delivered = std::ranges::equal(to->read(scratch), data);
        if (!delivered) usleep(1000);
      }
      require(delivered, "roaming record delivery");
    }
  }
#endif
  std::puts("DTLS cookies bound to address, port and slot, one datagram per dispatch");
}
