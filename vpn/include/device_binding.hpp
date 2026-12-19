#pragma once
#include <openssl/x509.h>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>
#ifdef FW_SQISIGN_DEVICE
#include <fortisauth/device.hpp>
#endif

namespace vpn::lab {
class BindingCache {
  using Clock = std::chrono::steady_clock;
  struct Entry {
    std::array<unsigned char,32> key{};
    Clock::time_point expires{};
  };
  std::array<Entry,128> entries_{};
  size_t next_{};
 public:
  // One dispatcher owns the cache. It stores no admission decision or JWT.
  template<class Verify>
  bool check(const std::array<unsigned char,32>& digest, Clock::time_point now, Verify verify) {
    for (const auto& entry:entries_) if (now<entry.expires && digest==entry.key) return true;
    if (!verify()) return false;
    entries_[next_]={digest,now+std::chrono::minutes(5)};
    next_=(next_+1)%entries_.size();
    return true;
  }
};

inline std::array<unsigned char,32> device_digest(const X509* peer, std::span<const unsigned char,91> der) {
  std::unique_ptr<ASN1_OBJECT,decltype(&ASN1_OBJECT_free)> oid(
      OBJ_txt2obj("2.25.230453399895180247224528693288108241981",1),ASN1_OBJECT_free);
  if (!oid) throw std::runtime_error("binding OID");
  const auto pos=X509_get_ext_by_OBJ(peer,oid.get(),-1);
  std::array<unsigned char,32> digest{};
  unsigned len{};
  if (pos<0) {
    const char* strict=std::getenv("FW_REQUIRE_HYBRID");
    if ((strict && std::string_view(strict)=="1") ||
        !EVP_Digest(der.data(),der.size(),digest.data(),&len,EVP_sha256(),nullptr) || len!=32)
      throw std::runtime_error("device binding required");
    return digest;
  }
#ifdef FW_SQISIGN_DEVICE
  auto* data=X509_EXTENSION_get_data(X509_get_ext(peer,pos));
  if (X509_get_ext_by_OBJ(peer,oid.get(),pos)>=0 || !data ||
      ASN1_STRING_length(data)!=int(fortis::auth::device_binding_size))
    throw std::runtime_error("device binding format");
  std::array<unsigned char,91+fortis::auth::device_binding_size> bytes;
  std::memcpy(bytes.data(),der.data(),91);
  std::memcpy(bytes.data()+91,ASN1_STRING_get0_data(data),bytes.size()-91);
  static thread_local BindingCache cache;
  if (!EVP_Digest(bytes.data(),bytes.size(),digest.data(),&len,EVP_sha256(),nullptr) || len!=32 ||
      !cache.check(digest,std::chrono::steady_clock::now(),[&] {
        return fortis::auth::VerifyDevice(der,std::span(bytes).subspan(91));
      })) throw std::runtime_error("device binding signature");
  return digest;
#else
  throw std::runtime_error("hybrid device verifier unavailable");
#endif
}
}
