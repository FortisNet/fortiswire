// Verify the production extension separately from London and loopback test profiles.
#include "session.hpp"
#include <cstdio>

using namespace vpn::lab;
using namespace vpn::lab::experimental;
using vpn::fortiswire::Profile;

int main() {
  int alert = 0;
  constexpr vpn::Byte lab[] = {'F','W','L',1};
  require(extension != 0xff71 && !experimental::parse(nullptr, extension, 0, lab, sizeof lab,
          nullptr, 0, &alert, nullptr) && alert == SSL_AD_ILLEGAL_PARAMETER, "lab extension accepted");
  for (auto profile : {Profile::internet, Profile::dual, Profile::pool}) {
    Credentials client("client", device_suites(), BufferMode::compact, profile);
    Credentials legacy("server", device_suites(), BufferMode::compact, profile);
    Pair fallback(client, legacy);
    require(fallback.establish() && fallback.client.uses_datagram_bio() &&
            fallback.server.uses_datagram_bio(), "gateway without driver must use DTLS");
    // Simulate the capability only for extension negotiation, with no kernel
    // access. Real key handoff and packet tests run in the disposable VM.
    Credentials gateway("server", device_suites(), BufferMode::compact, profile, "ca.pem", nullptr, 0);
    Pair negotiated(client, gateway);
    require(negotiated.establish(), "managed handshake");
    const bool expected = profile != Profile::pool && hardware_available();
    require((negotiated.client.data_suite() == data_cipher) == expected &&
            (negotiated.server.data_suite() == data_cipher) == expected, "unexpected record selection");
    require(negotiated.server.authorized_peer(PeerCertificate("client.pem")) &&
            !negotiated.server.authorized_peer(PeerCertificate("alternate.pem")), "peer pin");
    if (expected) {
      require(!negotiated.server.bind_gateway(0), "non-device accepted");
      constexpr vpn::Byte control[]{2, 1};
      require(!negotiated.server.write(control), "failed installation reused exported keys");
    }
  }
  std::puts("Managed AEGIS negotiation, DTLS fallback, profile separation and failed handoff passed");
}
