#include "capacity_policy.hpp"
#include <cassert>

using namespace vpn::point::capacity;

int main() {
  assert(classify("normal", 70, 91) == Pressure::moderate);
  assert(classify("high", 70, 91) == Pressure::high);
  assert(classify("normal", -1, 10) == Pressure::critical);
  assert(classify("normal", 70, 90) == Pressure::normal);
  assert(classify("critical", 70, 91) == Pressure::critical);
  assert(classify("normal", 90, 80) == Pressure::critical);
  assert(classify("?", 90, 90) == Pressure::critical);
  assert(classify("high", 90, 90) == Pressure::high);
  assert(classify("critical", 90, 90) == Pressure::critical);
  for (unsigned n = 0; n <= 256; ++n) {
    assert(constrained(n, Pressure::critical) == 0);
    assert(constrained(n, Pressure::high) == n / 2);
    assert(constrained(n, Pressure::moderate) == 3 * n / 4);
    assert(constrained(n, Pressure::normal) == n);
  }
  for (unsigned n=1; n<=300; ++n)
    assert(automatic(n) == (n >= 32 && n <= 256 && n % 16 == 0));
  assert(parse({256,true},"").limit == 64);
  assert(parse({256,true},"48 0 1\n").limit == 48);
  assert(parse({128, false}, "").limit == 32);
  assert(parse({2, false}, "").limit == 2);
  const Profile production{32, true};
  assert(production.is_monitor(32) && !production.is_monitor(31));
  assert(!(Profile{32, false}.is_monitor(32)));
  for (auto bad : {"0 0 1\n", "33 0 1\n", "01 1 2\n", "1 0 0\n", "1 2 1\n",
                   "2 1 -1\n", "1 0 1", "2 0 1\nextra", "1 1 18446744073709551616\n"}) {
    try {
      parse(production, bad);
      assert(false);
    } catch (const std::invalid_argument&) {}
  }
  for (bool reserved : {false, true}) {
    for (bool drain : {false, true}) {
      for (unsigned limit = 1; limit <= 32; ++limit) {
        Profile p{32, reserved};
        auto policy = parse(p, Policy{limit, drain, 42}.encode());
        assert(policy.limit == limit && policy.drain == drain && policy.revision == 42);
        for (unsigned clients = 0; clients <= 32; ++clients) {
          const unsigned goal = drain ? 0 : limit - reserved;
          auto free = policy.available(p, clients);
          auto excess = policy.draining(p, clients);
          assert(free <= 32 && excess <= 32 && !(free && excess));
          assert(clients + free == goal + excess);
        }
      }
    }
  }
}
