#pragma once
#include "exit_route.hpp"
#include <openssl/pem.h>
#include <memory>
#include <arpa/inet.h>
#include <cstdlib>
#include <string>
#include <string_view>
#include <stdexcept>

namespace vpn::trial {
// This endpoint is intercepted only inside a decoded product tunnel. There
// is no public listener. Never sign data supplied as a product identifier.
inline std::array<Byte,4> endpoint{};
constexpr uint16_t port = 41972;
constexpr size_t payload = 136, packet_size = 28 + payload;
using Reply = std::array<Byte, single_header + packet_size>;
// No generic DNS or IPv6 forwarding during verification. Egress is limited
// to the two service addresses. The DNS question must be the entire payload.
constexpr std::array<Byte,4> resolver{1,1,1,1};
using Address = std::array<Byte,4>;
inline Address account{}, directory{};
inline std::string accountName, directoryName;
inline bool configured = false;

// Called once before starting workers. Isolated fleets must also supply
// the current production deny list. Never bypass the ordinary exit policy.
inline void configure(const char* env, const char* api, const char* catalog,
                      const char* live_api=nullptr, const char* live_catalog=nullptr) {
  configured=false;
  if (!env && !api && !catalog) return;
  const std::string tier=env?env:"";
  const bool production=tier=="production";
  const auto parse=[](const char* value){
    Address ip{};
    if (!value || inet_pton(AF_INET,value,ip.data())!=1 ||
        !point::public_v4(ip) || ip==resolver)
      throw std::runtime_error("invalid trial service address");
    return ip;
  };
  const auto a=parse(api), d=parse(catalog);
  if (a==d || (!production && tier!="tester" && tier!="review"))
    throw std::runtime_error("invalid trial endpoints");
  if (!production) {
    const auto x=parse(live_api), y=parse(live_catalog);
    if (x==y || a==x || a==y || d==x || d==y)
      throw std::runtime_error("trial fleet address overlap");
  }
  account=a; directory=d; endpoint=a;
  accountName=production?"\007account\011fortisnet\002io":"\016account-"+tier+"\011fortisnet\002io";
  directoryName=production?"\003vpn\011fortisnet\002io":"\012vpn-"+tier+"\011fortisnet\002io";
  configured=true;
}
inline bool permitted(Bytes p, bool outbound) {
  if (!configured || p.size()<28 || p[0]!=0x45 || (read16(p,6)&0x3fff) || read16(p,2)!=p.size()) return false;
  auto remote=p.begin()+(outbound?16:12);
  auto matches=[&](const auto& ip){return std::equal(ip.begin(),ip.end(),remote);};
  auto portNumber=read16(p,outbound?22:20);
  if (p[9]==6) return p.size()>=40 && portNumber==443 && (matches(account)||matches(directory));
  if (p[9]!=17 || read16(p,24)!=p.size()-20 || portNumber!=53 || !matches(resolver) || p.size()<45) return false;
  auto dns=p.subspan(28);
  if (read16(dns,4)!=1 || bool(dns[2]&128)==outbound) return false;
  if (outbound && ((read16(dns,2)&~0x0110) || read16(dns,6) || read16(dns,8) || read16(dns,10)>1)) return false;
  for (auto name:{std::string_view(accountName),std::string_view(directoryName)}) {
    const size_t n=12+name.size();
    if (dns.size()<n+5 || dns[n] || read16(dns,n+3)!=1) continue;
    if (outbound) {
      const auto rest=dns.subspan(n+5);
      if (!read16(dns,10)) { if (!rest.empty()) continue; }
      else if (rest.size()!=11 || rest[0] || read16(rest,1)!=41 ||
               read16(rest,5) || (read16(rest,7)&0x7fff) || read16(rest,9)) continue;
    }
    if (read16(dns,n+1)!=1 && read16(dns,n+1)!=28) continue;
    if (std::equal(name.begin(),name.end(),dns.begin()+12,[](char a,Byte b){
      return a==(b>='A'&&b<='Z'?b+32:b);
    })) return true;
  }
  return false;
}

inline Bytes acknowledge(Bytes p, Reply& out) {
  if(p.size()!=packet_size) return {};
  auto ip=std::span(out).subspan(single_header);
  std::copy(p.begin(),p.end(),ip.begin());
  std::swap_ranges(ip.begin()+12,ip.begin()+16,ip.begin()+16);
  write16(ip,20,port); write16(ip,22,read16(p,20)); write16(ip,26,0);
  std::memcpy(ip.data()+28,"FWOPENOK",8);
  Route reverse{endpoint,{}};
  std::copy_n(p.begin()+12,4,reverse.destination.begin());
  return encode_single_in_place(out,reverse);
}
struct Signer {
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key{nullptr,EVP_PKEY_free};

  void load(const char* path) {
    std::unique_ptr<BIO, decltype(&BIO_free)> file(BIO_new_file(path, "r"), BIO_free);
    if (file) key.reset(PEM_read_bio_PrivateKey(file.get(), nullptr,
      [](char*,int,int,void*) {return 0;}, nullptr));
    if (!file || !key || EVP_PKEY_base_id(key.get()) != EVP_PKEY_ED25519)
      throw std::runtime_error("trial receipt key unavailable");
  }

  static bool addressed(Bytes p) {
    return p.size() >= 28 && p[9]==17 && read16(p,22)==port &&
      std::equal(endpoint.begin(),endpoint.end(),p.begin()+16);
  }

  // Caller already validated the IPv4 route and association.
  Bytes answer(Bytes p, std::string_view grant, Reply& out) const {
    if (!key || !addressed(p) || p.size()!=packet_size || !read16(p,20) ||
        grant.size()!=32 || grant.find_first_not_of("0123456789abcdef")!=grant.npos ||
        std::memcmp(p.data()+28,"FWTRIAL1",8) ||
        !std::all_of(p.begin()+68,p.end(),[](Byte b){return b==0;})) return {};
    auto ip=std::span(out).subspan(single_header);
    std::copy_n(p.begin(),68,ip.begin());
    std::swap_ranges(ip.begin()+12,ip.begin()+16,ip.begin()+16);
    write16(ip,20,port);
    write16(ip,22,read16(p,20));
    write16(ip,26,0); // IPv4 allows UDP without a checksum. The tunnel authenticates it.
    // Swapping the two IPv4 addresses preserves the header checksum.
    auto body=ip.subspan(28);
    std::copy(grant.begin(),grant.end(),body.begin()+40);
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    size_t n=64;
    if (!ctx || EVP_DigestSignInit(ctx.get(),nullptr,nullptr,nullptr,key.get())!=1 ||
        EVP_DigestSign(ctx.get(),body.data()+72,&n,body.data(),72)!=1 || n!=64) return {};
    Route reverse{endpoint,{}};
    std::copy_n(p.begin()+12,4,reverse.destination.begin());
    return encode_single_in_place(out,reverse);
  }
};
inline Signer signer;
}
