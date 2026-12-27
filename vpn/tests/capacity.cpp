#include "capacity_policy.hpp"
#include <cassert>

using namespace vpn::point::capacity;

int main() {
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
