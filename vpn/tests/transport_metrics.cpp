#include "transport_metrics.hpp"
#include <cassert>
#include <iostream>
using namespace vpn::lab;

int main() {
  TransportMetrics metrics;
  for (auto n : {0u,1u,7u,8u,63u,64u,511u,512u,4095u,4096u,8191u}) metrics.depth(n);
  for (auto ms : {0,10,11,50,51,100,101,250,251,500,501,1000,1001}) metrics.replacement(ms);
  auto fields=metrics.snapshot();
  for (unsigned i=8;i<13;++i) assert(fields[i]==2);
  for (unsigned i=17;i<23;++i) assert(fields[i]==2);
  assert(fields[23]==1 && fields[24]==3826);
  for (auto n: fields) std::cout << ' ' << n;
  std::cout << '\n';
}
