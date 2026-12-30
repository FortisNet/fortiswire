#pragma once
#include "fortisauth_service_token.hpp"
#include <openssl/ssl.h>
#include <cstring>
#include <ctime>
#include <stdexcept>

namespace vpn::lab::adaptive {
// Private extension covered by DTLS Finished. Both peers must opt in.
inline int index() {
  static const int id = SSL_get_ex_new_index(0,nullptr,nullptr,nullptr,nullptr);
  return id;
}
inline bool selected(SSL* ssl) {
  return index() >= 0 && SSL_get_ex_data(ssl,index()) != nullptr;
}
inline constexpr unsigned char version[] = {'F','W','R',1};
inline int add(SSL* ssl,unsigned,unsigned,const unsigned char** out,size_t* n,X509*,size_t,int*,void*) {
  if (SSL_is_server(ssl) && !selected(ssl)) return 0;
  *out=version; *n=sizeof version;
  return 1;
}
inline int parse(SSL* ssl,unsigned,unsigned,const unsigned char* in,size_t n,X509*,size_t,int* alert,void*) {
  if (n!=sizeof version || std::memcmp(in,version,n)) { *alert=SSL_AD_ILLEGAL_PARAMETER; return 0; }
  return SSL_set_ex_data(ssl,index(),ssl);
}
inline void configure(SSL_CTX* ctx) {
  if (index()<0 || SSL_CTX_add_custom_ext(ctx,0xff73,SSL_EXT_CLIENT_HELLO | SSL_EXT_TLS1_2_SERVER_HELLO | SSL_EXT_TLS1_3_ENCRYPTED_EXTENSIONS,
          add,nullptr,nullptr,parse,nullptr)!=1) throw std::runtime_error("session extension");
}
// Client scheduling hint only. The gateway verifies the entire signed proof.
inline long long expiry(std::string_view jwt) {
  const auto first=jwt.find('.'), last=jwt.rfind('.');
  if (first==last || jwt.size()>768) return 0;
  const auto json=fortis::auth::jwt_detail::decode(jwt.substr(first+1,last-first-1));
  if (!json.starts_with(R"({"iss":"https://account.fortisnet.io","aud":"vpn","service":"product.session","iat":)")) return 0;
  auto at=json.find(",\"exp\":");
  if (at==json.npos) return 0;
  auto field=std::string_view(json).substr(at+7);
  long long end{};
  return fortis::auth::jwt_detail::number(field,end) && field.starts_with(",\"data\":") ? end : 0;
}
}
