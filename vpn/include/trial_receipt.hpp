#pragma once
#include "record.hpp"
#include <openssl/pem.h>
#include <memory>
#include <string_view>
#include <stdexcept>

namespace vpn::trial {
// This endpoint is intercepted only inside a decoded product tunnel. There
// is no public listener. Never sign data supplied as a product identifier.
constexpr std::array<Byte,4> endpoint{159,65,209,165};
constexpr uint16_t port = 41972;
constexpr size_t payload = 136, packet_size = 28 + payload;
using Reply = std::array<Byte, single_header + packet_size>;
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
