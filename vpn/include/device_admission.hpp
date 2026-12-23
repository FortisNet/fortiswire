#pragma once
#include "fortisauth_service_token.hpp"
#include "fortisauth_product.hpp"
#include <array>
#include <cstdint>

namespace vpn::point {
// A ticket only authorizes admission on a mutually authenticated association.
// The independent lease snapshot continues to govern ongoing access.
class DeviceAdmission {
  long long until_ = 0;
  std::string ticket_;
  unsigned long long revision_ = 0;
  long long access_end_ = 0;

  // Reconstruct exactly the canonical inner JWT. The outer signature covers
  // the inner signature, so a proof cannot be moved between admissions.
  bool access(const fortis::auth::ServiceToken& token, std::string_view identity,
              std::span<const unsigned char> key, long long now) {
    using fortis::auth::jwt_detail::encode;
    std::string_view fields(token.data);
    if (!fields.starts_with(identity)) return false;
    fields.remove_prefix(identity.size());
    if (fields.size() < 4 || fields[0]!=' ' || fields[1]<'1' || fields[1]>'3' || fields[2]!=' ') return false;
    fields.remove_prefix(3);
    unsigned long long revision{};
    auto [end, error] = std::from_chars(fields.data(), fields.data()+fields.size(), revision);
    if (error != std::errc{} || !revision || fields.front()=='0' ||
        end == fields.data()+fields.size() || *end!=' ') return false;
    const auto data = token.data.substr(0, end-token.data.data());
    fields.remove_prefix(end-fields.data()+1);
    long long exp{};
    if (!fortis::auth::jwt_detail::number(fields, exp) || exp < token.expires ||
        fields.size()!=87 || fields.front()!=' ') return false;
    const auto payload = std::string(R"({"iss":"https://account.fortisnet.io","aud":"vpn.fortisnet.io","service":"vpn.access","iat":)") +
      std::to_string(token.issued) + R"(,"exp":)" + std::to_string(exp) + R"(,"data":")" + data + R"("})";
    const auto wire = encode(R"({"alg":"Ed25519","typ":"fortisauth-service-v1+jwt"})") +
      "." + encode(payload) + "." + std::string(fields.substr(1));
    if (!fortis::auth::VerifyServiceToken(wire,key,"vpn.access","vpn.fortisnet.io",now)) return false;
    revision_ = revision;
    access_end_ = exp;
    return true;
  }
 public:
  bool valid(long long now) const { return now > 0 && now < until_; }

  // Before the next checkpoint a newly signed grant stands on its own.
  // A newer checkpoint can withdraw it but cannot extend its signed lifetime.
  bool authorized(long long now, unsigned long long checkpoint, bool listed) const {
    return revision_ && now > 0 && now < access_end_ && (revision_ > checkpoint || listed);
  }

  std::string product_id;
  bool restricted = false;
  bool activate(std::span<const unsigned char> body, std::span<const unsigned char> key, long long now) {
    if (!valid(now) || key.size()!=32 || product_id.size()!=32 || body.size()!=136 ||
        std::string_view(reinterpret_cast<const char*>(body.data()),40)!="FWOPEN01"+product_id) return false;
    std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)> pub(
      EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519,nullptr,key.data(),key.size()),EVP_PKEY_free);
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    if (!pub || !ctx || EVP_DigestVerifyInit(ctx.get(),nullptr,nullptr,nullptr,pub.get())!=1 ||
        EVP_DigestVerify(ctx.get(),body.data()+40,64,body.data(),40)!=1) return false;
    restricted=false; // The original deadline and revocation identity still apply.
    return true;
  }
  bool product(std::string_view wire, std::span<const unsigned char> key,
               std::string_view spki, long long now, bool active) {
    if (active) return valid(now) && (wire.empty() || wire==ticket_);
    if (until_) return valid(now) && wire==ticket_;
    if (wire.empty() || wire.size()>768) return false;
    auto grant = fortis::auth::VerifyProduct(wire,key,"vpn",spki,now);
    if (!grant) {
      grant = fortis::auth::VerifyProduct(wire,key,"vpn-setup",spki,now);
      restricted=true;
    } else restricted=false;
    if (!grant || grant->device_limit>3) return false;
    product_id = grant->id;
    until_ = grant->expires;
    ticket_ = wire;
    return true;
  }

  bool observe(std::string_view wire, std::span<const unsigned char> key,
               std::string_view audience, unsigned slot, std::string_view certificate,
               long long now, bool active, std::span<const unsigned char> access_key = {}) {
    if (key.empty()) return wire.empty() && access_key.empty();
    if (active) return until_ && (wire.empty() || wire == ticket_);
    if (until_) return valid(now) && wire == ticket_;
    if (wire.empty() || wire.size() > 768 || slot == 0 || slot > 32 ||
        certificate.size() != 64 || certificate.find_first_not_of("0123456789abcdef") != certificate.npos)
      return false;
    auto token = fortis::auth::VerifyServiceToken(wire,key,"vpn.admit",audience,now);
    if (!token || token->expires - token->issued > 60) return false;
    const auto identity = std::to_string(slot) + " " + std::string(certificate);
    if (access_key.empty() || slot==32) {
      if (token->data != identity) return false;
    } else if (!access(*token, identity, access_key, now)) return false;
    until_ = token->expires;
    ticket_ = wire;
    return true;
  }
};
} // namespace vpn::point
