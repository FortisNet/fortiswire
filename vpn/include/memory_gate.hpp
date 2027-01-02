#pragma once
#include <chrono>
#include <fstream>
#include <string>
#include <string_view>

// Keep the operator's limit and drain flag durable. Memory pressure is a
// short-lived ceiling, sampled on admission and grant receipt only.
namespace vpn::point::capacity {
enum class Pressure { normal, moderate, high, critical };

inline Pressure classify(std::string_view value, long long stamp, long long now) {
  // A delayed sample must never increase headroom. Keep the last
  // restriction until the recorder reports actual recovery.
  if (stamp < 0 || stamp > now) return Pressure::critical;
  if (now - stamp > 20 && value == "normal") return Pressure::moderate;
  if (value == "normal") return Pressure::normal;
  if (value == "high") return Pressure::high;
  if (value == "critical") return Pressure::critical;
  return value == "moderate" ? Pressure::moderate : Pressure::critical;
}

inline Pressure current_pressure() {
  using namespace std::chrono;
  std::ifstream record("/run/fortis-memory/level");
  if (!record) return Pressure::normal;  // standalone gateways have no recorder
  std::string value;
  long long stamp{};
  if (!(record >> value >> stamp)) return Pressure::critical;
  return classify(value, stamp, duration_cast<seconds>(steady_clock::now().time_since_epoch()).count());
}

constexpr unsigned constrained(unsigned slots, Pressure pressure) {
  switch (pressure) {
    case Pressure::critical: return 0;
    case Pressure::high: return slots / 2;
    case Pressure::moderate: return slots * 3 / 4;
    case Pressure::normal: return slots;
  }
  return 0;
}
}  // namespace vpn::point::capacity
