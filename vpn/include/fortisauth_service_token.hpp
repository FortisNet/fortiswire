#pragma once
// Optional OpenSSL 3 adapter. Strict, canonical FortisAuth service JWT v1.
// The verifier supplies both policy and key independently of the message.
#include <openssl/evp.h>
#include <charconv>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace fortis::auth {
struct ServiceToken {
  long long issued, expires;
  std::string data;
};
namespace jwt_detail {
inline std::string encode(std::string_view bytes) {
  std::string out(4*((bytes.size()+2)/3)+1, '\0');
  int n = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(out.data()),
                          reinterpret_cast<const unsigned char*>(bytes.data()), static_cast<int>(bytes.size()));
  out.resize(n);
  while (!out.empty() && out.back() == '=') out.pop_back();
  for (auto& c : out) {
    if (c == '+') c = '-';
    else if (c == '/') c = '_';
  }
  return out;
}
inline std::string decode(std::string_view field) {
  if (field.empty() || field.size() > 4096 || field.size()%4 == 1) return {};
  std::string input(field);
  for (auto& c : input) {
    if (c == '-') c = '+';
    else if (c == '_') c = '/';
  }
  while (input.size()%4) input += '=';
  std::string out(input.size(), '\0');
  int n = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(out.data()),
                          reinterpret_cast<const unsigned char*>(input.data()), static_cast<int>(input.size()));
  if (n < 0) return {};
  out.resize(n - (input.size()-field.size()));
  return encode(out) == field ? out : std::string{};
}
inline bool number(std::string_view& in, long long& value) {
  if (in.empty() || in.front() < '1' || in.front() > '9') return false;
  auto result = std::from_chars(in.data(), in.data()+in.size(), value);
  if (result.ec != std::errc{} || value >= 10000000000LL) return false;
  in.remove_prefix(result.ptr-in.data());
  return true;
}
} // namespace jwt_detail

[[nodiscard]] inline std::optional<ServiceToken> VerifyServiceToken(
    std::string_view wire, std::span<const unsigned char> key,
    std::string_view service, std::string_view audience, long long now) {
  using namespace jwt_detail;
  constexpr auto header = R"({"alg":"Ed25519","typ":"fortisauth-service-v1+jwt"})";
  auto valid = [](std::string_view name) {
    return !name.empty() && name.size() <= 128 &&
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-_") == name.npos;
  };
  if (!valid(service) || !valid(audience) || key.size()!=32 || wire.size()>4096 || now<=0) return {};
  const auto first = wire.find('.');
  const auto last = wire.rfind('.');
  if (first == last || wire.substr(0,first) != encode(header)) return {};
  auto sig = decode(wire.substr(last+1));
  if (sig.size()!=64) return {};
  std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)> pk(
      EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519,nullptr,key.data(),key.size()),EVP_PKEY_free);
  std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
  if (!pk || !ctx || EVP_DigestVerifyInit(ctx.get(),nullptr,nullptr,nullptr,pk.get())!=1 ||
      EVP_DigestVerify(ctx.get(),reinterpret_cast<const unsigned char*>(sig.data()),sig.size(),
      reinterpret_cast<const unsigned char*>(wire.data()),last)!=1) return {};
  const auto payload = decode(wire.substr(first+1,last-first-1));
  std::string_view in(payload);
  auto take = [&](std::string_view value) {
    if (!in.starts_with(value)) return false;
    in.remove_prefix(value.size());
    return true;
  };
  ServiceToken token{};
  if (!take(R"({"iss":"https://account.fortisnet.io","aud":")") || !take(audience) ||
      !take(R"(","service":")") || !take(service) || !take(R"(","iat":)") ||
      !number(in,token.issued) || !take(R"(,"exp":)") || !number(in,token.expires) ||
      token.issued > now || token.expires <= now || token.expires-token.issued > ((service=="product.session" && audience=="vpn") ? 3600 : 900) ||
      !take(R"(,"data":")") || !in.ends_with("\"}")) return {};
  in.remove_suffix(2);
  while (!in.empty()) {
    if (take("\\n")) { token.data += '\n'; continue; }
    if (in.front() < 32 || in.front() > 126 || in.front() == '"' || in.front() == '\\') return {};
    token.data += in.front();
    in.remove_prefix(1);
  }
  if (token.data.empty()) return {};
  return token;
}
} // namespace fortis::auth
