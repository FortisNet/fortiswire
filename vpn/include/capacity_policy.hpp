#pragma once
#include "memory_gate.hpp"
#include <algorithm>
#include <cstdint>
#include <sstream>
#include <stdexcept>
#include <string>

// Keep policy arithmetic independent of the filesystem and packet workers.
// Counts include the monitor in the configured limit, never in client usage.
namespace vpn::point::capacity {
constexpr unsigned floor = 32, initial = 64, ceiling = 256, step = 16;
constexpr bool automatic(unsigned n) {
  return n >= floor && n <= ceiling && n % step == 0;
}
constexpr unsigned monitor = 32;  // one-based dual-authority canary

struct Profile {
  unsigned provisioned;
  bool reserved;
  bool is_monitor(unsigned slot) const { return reserved && slot == monitor; }
  std::string encode() const {
    return std::to_string(provisioned) + " " + std::to_string(reserved) + "\n";
  }
};
struct Policy {
  unsigned limit;
  bool drain{};
  uint64_t revision{};
  std::string encode() const {
    return std::to_string(limit) + " " + std::to_string(drain) + " " + std::to_string(revision) + "\n";
  }
  unsigned target(Profile p) const { return drain ? 0 : limit - p.reserved; }
  unsigned available(Profile p, unsigned clients) const {
    const auto goal = target(p);
    return clients < goal ? goal - clients : 0;
  }
  unsigned draining(Profile p, unsigned clients) const {
    const auto goal = target(p);
    return clients > goal ? clients - goal : 0;
  }
};

inline Policy parse(Profile p, const std::string& raw) {
  Policy value{std::min(p.provisioned, p.reserved ? initial : floor)};
  if (!raw.empty()) {
    std::istringstream in(raw);
    if (!(in >> value.limit >> value.drain >> value.revision) || !value.limit ||
        value.limit > p.provisioned || !value.revision || value.encode() != raw)
      throw std::invalid_argument("invalid capacity.v1, inspect before recovery");
  }
  return value;
}
}  // namespace vpn::point::capacity
