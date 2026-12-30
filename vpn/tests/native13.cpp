#include "session.hpp"
#include <cstdio>
using namespace vpn::lab;
using vpn::fortiswire::Profile;
int main(){
  alarm(15);
  for (auto profile:{Profile::internet,Profile::dual}) {
    Credentials client("client",device_suites(),BufferMode::compact,profile);
    Credentials server("server",device_suites(),BufferMode::compact,profile,"ca.pem",nullptr,0);
    Pair pair(client,server);
    require(pair.establish(),"DTLS 1.3 handshake");
    require(pair.client.negotiated_suite().starts_with("TLS_") &&
            pair.client.negotiated_suite()==pair.server.negotiated_suite(),"1.3 suite");
    if (vpn::lab::experimental::hardware_available())
      require(pair.client.data_suite()==vpn::lab::experimental::data_cipher,"expected managed records");
    require(pair.client.authorized_peer(PeerCertificate("server.pem")) &&
      pair.server.authorized_peer(PeerCertificate("client.pem")) &&
      !pair.server.authorized_peer(PeerCertificate("alternate.pem")) &&
      pair.server.authenticated_spki().size()==64,"pins and device binding");
    std::array<vpn::Byte,16384> scratch{};
    std::array<vpn::Byte,1400> payload{};
    for (unsigned i=0;i<128;++i){
      payload[0]=i;
      auto& sender=i%2?pair.client:pair.server;
      auto& receiver=i%2?pair.server:pair.client;
      require(sender.write(payload),"send");
      require((i%2?pair.link.b:pair.link.a).readable(500),"packet deadline");
      auto data=receiver.read(scratch);
      for(int j=0;data.empty() && j<5;++j) data=receiver.read(scratch);
      require(std::ranges::equal(data,payload),"authenticated record");
    }
    pair.client.retire();
    require(!pair.client.write(payload),"retired session accepted traffic");
    std::puts("DTLS 1.3 managed records and pins passed");
  }

  // Neither an unrelated profile nor a legacy DTLS endpoint may negotiate
  // its way down to a different data path.
  Credentials client("client",device_suites(),BufferMode::compact,Profile::internet);
  for (auto profile:{Profile::dual,Profile::point}) {
    Credentials wrong("server",device_suites(),BufferMode::compact,profile);
    Pair pair(client,wrong);
    require(!pair.establish(Time::now()+std::chrono::milliseconds(500)) &&
            !pair.server.ready() && !pair.client.ready(),"unexpected fallback");
  }
  std::puts("Mixed profiles and legacy peer refused");
}
