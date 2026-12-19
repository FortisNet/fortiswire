#pragma once
#include <openssl/evp.h>
#include <openssl/x509.h>
#include <array>
#include <charconv>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace fortis::auth {
struct Authority {
  long long revision{}, issued{}, expires{};
  std::string grant, admission;
  bool current(long long now) const { return issued <= now && now < expires; }
};

// Authenticate even expired history for the persisted revision floor.
// Call current() before activation. The verification root is external.
[[nodiscard]] inline std::optional<Authority> AuthenticateAuthority(
    std::string_view wire, std::string_view root) {
  constexpr std::string_view domain = "FortisAuth-Authority-v1 https://account.fortisnet.io vpn ";
  if (wire.size()>512 || !wire.starts_with(domain) || !wire.ends_with('\n')) return {};
  auto hex = [](std::string_view text, auto& bytes) {
    if (text.size()!=bytes.size()*2 || text.find_first_not_of("0123456789abcdef")!=text.npos) return false;
    for (auto& b: bytes) {
      if (std::from_chars(text.data(),text.data()+2,b,16).ec!=std::errc{}) return false;
      text.remove_prefix(2);
    }
    return true;
  };
  auto end = wire.find('\n')+1;
  std::array<unsigned char,32> key{}, scratch{};
  std::array<unsigned char,64> signature{};
  if (!hex(root,key) || !hex(wire.substr(end,wire.size()-end-1),signature)) return {};
  std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)> pk(
    EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519,nullptr,key.data(),key.size()),EVP_PKEY_free);
  std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
  if (!pk || !ctx || EVP_DigestVerifyInit(ctx.get(),nullptr,nullptr,nullptr,pk.get())!=1 ||
      EVP_DigestVerify(ctx.get(),signature.data(),signature.size(),
        reinterpret_cast<const unsigned char*>(wire.data()),end)!=1) return {};
  auto fields=wire.substr(domain.size(),end-domain.size()-1);
  Authority a;
  for (auto value : {&a.revision,&a.issued,&a.expires}) {
    if (fields.empty() || fields.front()=='0') return {};
    auto last=fields.data()+fields.size();
    auto result=std::from_chars(fields.data(),last,*value);
    if (result.ec!=std::errc{} || *value<=0 || result.ptr==last || *result.ptr!=' ') return {};
    fields.remove_prefix(result.ptr-fields.data()+1);
  }
  if (a.expires<=a.issued || a.expires-a.issued>90*86400 || fields.size()!=129 || fields[64]!=' ') return {};
  a.grant=fields.substr(0,64);
  a.admission=fields.substr(65);
  if (!hex(a.grant,scratch) || !hex(a.admission,scratch) || a.grant==a.admission ||
      a.grant==root || a.admission==root) return {};
  return a;
}
}

namespace fortis::auth {
// Optional second offline signature. The separately provisioned root file
// decides the required policy. The bundle cannot choose its own algorithm.
inline std::optional<Authority> VerifyAuthorityBundle(std::string_view wire,std::string_view roots) {
  if (roots.size()==64) return AuthenticateAuthority(wire,roots);
  constexpr std::string_view tag="FortisAuth-Authority-v2 ML-DSA-87 ";
  constexpr size_t tail=tag.size()+4627*2+1;
  if (roots.size()!=65+2614*2 || roots[64]!='\n' || wire.size()<=tail ||
      wire.size()>tail+512 || !wire.ends_with('\n') || !wire.substr(wire.size()-tail).starts_with(tag)) return {};
  auto v1=wire.substr(0,wire.size()-tail);
  auto verified=AuthenticateAuthority(v1,roots.substr(0,64));
  if (!verified) return {};
  auto decode=[](std::string_view text,auto& out) {
    if (text.size()!=out.size()*2 || text.find_first_not_of("0123456789abcdef")!=text.npos) return false;
    for (auto& b:out) {
      if (std::from_chars(text.data(),text.data()+2,b,16).ec!=std::errc{}) return false;
      text.remove_prefix(2);
    }
    return true;
  };
  std::array<unsigned char,2614> der{};
  std::array<unsigned char,4627> signature{};
  if (!decode(roots.substr(65),der) || !decode(wire.substr(v1.size()+tag.size(),9254),signature)) return {};
  const unsigned char* cursor=der.data();
  std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)> key(
    d2i_PUBKEY(nullptr,&cursor,der.size()),EVP_PKEY_free);
  std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
  if (!key || cursor!=der.data()+der.size() || !EVP_PKEY_is_a(key.get(),"ML-DSA-87") || !ctx ||
      EVP_DigestVerifyInit(ctx.get(),nullptr,nullptr,nullptr,key.get())!=1 ||
      EVP_DigestVerify(ctx.get(),signature.data(),signature.size(),
        reinterpret_cast<const unsigned char*>(wire.data()),v1.size()+tag.size())!=1) return {};
  return verified;
}
}
