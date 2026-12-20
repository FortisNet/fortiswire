#include "../agent/meter.hpp"
#include <cstdlib>
#include "../agent/health.hpp"
#include "../agent/dns.hpp"
using namespace std::chrono_literals;
int main() {
  static_assert(!vpn::agent::silent(1550ms, 3s));
  static_assert(vpn::agent::silent(1551ms, 2s));
  static_assert(!vpn::agent::silent(2s, 30ms));
  static_assert(vpn::agent::silent(4501ms, 30ms));
  const std::chrono::steady_clock::time_point t{};
  vpn::agent::Meter m({60,1500,3000},t);
  auto check=[](bool ok){if(!ok)std::abort();};
  check(m.admit(1400,true,t));
  check(!m.admit(101,false,t));
  check(m.admit(100,false,t));
  check(!m.admit(1,false,t+500us));
  check(m.admit(1,false,t+700us));
  check(!m.admit(1,true,t));
  check(!m.admit(1500,true,t+10s));
  check(m.admit(1499,true,t+10s));
  check(!m.admit(1,false,t+20s));
  check(m.up==2899 && m.down==101 && !m.remaining() && m.dropped==5);
  m.renew({120,3000,9999},t+21s);
  check(m.remaining()==9999 && m.up==2899 && m.down==101 && m.dropped==5);
  setenv("FORTISWIRE_AGENT_DNS","1.1.1.1",1);
  vpn::agent::DnsPolicy dns;
  for(unsigned char proto:{6,17}){
    std::array<unsigned char,28> pkt{};
    pkt[0]=0x45;pkt[9]=proto;pkt[23]=53;
    check(!dns.permits(pkt,true));
    std::fill_n(pkt.begin()+16,4,1);
    check(dns.permits(pkt,true));
    pkt[21]=53;
    check(!dns.permits(pkt,false));
    std::fill_n(pkt.begin()+12,4,1);
    check(dns.permits(pkt,false));
    pkt[6]=0x20;
    check(!dns.permits(pkt,true));
  }
}
