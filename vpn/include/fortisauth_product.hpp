#pragma once
#if __has_include("fortisauth_service_token.hpp")
#include "fortisauth_service_token.hpp"
#else
#include "service_token.hpp"
#endif
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace fortis::auth {
struct ProductGrant {
  std::string id;
  long long expires;
  unsigned device_limit;
};

// The caller supplies the product and the authenticated device digest.
// Never derive either from unverified token fields.
inline std::optional<ProductGrant> VerifyProduct(
    std::string_view jwt, std::span<const unsigned char> key,
    std::string_view product, std::string_view spki, long long now) {
  if (product.empty() || product.size()>32 || product.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-")!=product.npos ||
      spki.size()!=64 || spki.find_first_not_of("0123456789abcdef")!=spki.npos) return {};
  // Select a candidate profile only. VerifyServiceToken checks its exact
  // signed service, issuer, audience and lifetime in one signature check.
  if (jwt.size()>4096) return {};
  const auto first=jwt.find('.'), last=jwt.rfind('.');
  if (first==last) return {};
  const bool session = product=="vpn" && jwt_detail::decode(jwt.substr(first+1,last-first-1))
      .starts_with(R"({"iss":"https://account.fortisnet.io","aud":"vpn","service":"product.session",)");
  auto token = VerifyServiceToken(jwt, key, session ? "product.session" : "product.access", product, now);
  if (!token) return {};
  const auto& d = token->data;
  if (d.size()!=99 || d.compare(0,64,spki) || d[64]!=' ' || d[97]!=' ' ||
      d[98]<'1' || d[98]>'9' || d.substr(65,32).find_first_not_of("0123456789abcdef")!=d.npos) return {};
  return ProductGrant{d.substr(65,32),token->expires,unsigned(d[98]-'0')};
}
}
