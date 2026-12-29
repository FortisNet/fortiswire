// Prints the exact rules Node OS loads. Built against its vpn-firewall.hpp.
#include "vpn-firewall.hpp"
#include <cstdio>
int main(int n, char** v) {
  using namespace vpn_firewall;
  std::fputs(Render(Read(v[1]), "vb0 web", "", Layout::Native, n > 2).c_str(), stdout);
}
