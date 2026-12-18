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

// The caller supplies the product and the SHA-256 of the authenticated SPKI.
// Never derive either from unverified token fields.
inline std::optional<ProductGrant> VerifyProduct(
    std::string_view jwt, std::span<const unsigned char> key,
    std::string_view product, std::string_view spki, long long now) {
  if (product.empty() || product.size()>32 || product.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-")!=product.npos ||
      spki.size()!=64 || spki.find_first_not_of("0123456789abcdef")!=spki.npos) return {};
  auto token = VerifyServiceToken(jwt, key, "product.access", product, now);
  if (!token) return {};
  const auto& d = token->data;
  if (d.size()!=99 || d.compare(0,64,spki) || d[64]!=' ' || d[97]!=' ' ||
      d[98]<'1' || d[98]>'9' || d.substr(65,32).find_first_not_of("0123456789abcdef")!=d.npos) return {};
  return ProductGrant{d.substr(65,32),token->expires,unsigned(d[98]-'0')};
}
}
