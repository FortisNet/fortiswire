#include "../agent/meter.hpp"
#include <cstdlib>
using namespace std::chrono_literals;
int main() {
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
}
