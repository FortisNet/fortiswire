#pragma once
#include "fortisauth_service_token.hpp"
#include <array>
#include <cstdint>

namespace vpn::point {
// A ticket only authorizes admission on a mutually authenticated association.
// The independent lease snapshot continues to govern ongoing access.
class DeviceAdmission {
  long long until_ = 0;
  std::string ticket_;
 public:
  bool valid(long long now) const { return now > 0 && now < until_; }

  bool observe(std::string_view wire, std::span<const unsigned char> key,
               std::string_view audience, unsigned slot, std::string_view certificate,
               long long now, bool active) {
    if (key.empty()) return wire.empty();
    if (active) return until_ && (wire.empty() || wire == ticket_);
    if (until_) return valid(now) && wire == ticket_;
    if (wire.empty() || wire.size() > 768 || slot == 0 || slot > 32 ||
        certificate.size() != 64 || certificate.find_first_not_of("0123456789abcdef") != certificate.npos)
      return false;
    auto token = fortis::auth::VerifyServiceToken(wire,key,"vpn.admit",audience,now);
    if (!token || token->expires - token->issued > 60 ||
        token->data != std::to_string(slot) + " " + std::string(certificate)) return false;
    until_ = token->expires;
    ticket_ = wire;
    return true;
  }
};
} // namespace vpn::point
