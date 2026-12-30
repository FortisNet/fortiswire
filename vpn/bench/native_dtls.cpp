// Fresh, mutually authenticated DTLS 1.3 over two loopback UDP sockets.
// Compare raw library records independently of gateway offload and routing.
#include "loopback.hpp"
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
using namespace vpn::lab;
using Clock=std::chrono::steady_clock;
struct Peer {
  std::unique_ptr<SSL_CTX,decltype(&SSL_CTX_free)> ctx{SSL_CTX_new(DTLS_method()),SSL_CTX_free};
  std::unique_ptr<SSL,decltype(&SSL_free)> ssl{nullptr,SSL_free};
  Peer(int fd,bool server){
    auto* c=ctx.get();
    require(c && SSL_CTX_set_min_proto_version(c,DTLS1_3_VERSION) &&
      SSL_CTX_set_max_proto_version(c,DTLS1_3_VERSION) &&
      SSL_CTX_set_ciphersuites(c,"TLS_AES_256_GCM_SHA384") &&
      SSL_CTX_set1_groups_list(c,"P-256") && SSL_CTX_set_num_tickets(c,0) &&
      SSL_CTX_load_verify_locations(c,"ca.pem",nullptr) &&
      SSL_CTX_use_certificate_file(c,server?"server.pem":"client.pem",SSL_FILETYPE_PEM) &&
      SSL_CTX_use_PrivateKey_file(c,server?"server.key":"client.key",SSL_FILETYPE_PEM),"credentials");
    SSL_CTX_set_verify(c,SSL_VERIFY_PEER|SSL_VERIFY_FAIL_IF_NO_PEER_CERT,nullptr);
    ssl.reset(SSL_new(c));
    sockaddr_in peer{};
    socklen_t len=sizeof peer;
    require(ssl && !fcntl(fd,F_SETFL,0) && !getpeername(fd,reinterpret_cast<sockaddr*>(&peer),&len),"UDP");
    auto* bio=BIO_new_dgram(fd,BIO_NOCLOSE);
    require(bio && BIO_ctrl_set_connected(bio,&peer)>0,"connected BIO");
    SSL_set_bio(ssl.get(),bio,bio);
    require(SSL_set1_host(ssl.get(),server?"client.test":"server.test")==1,"peer name");
  }
};
int main(){
  alarm(60);
  for(int i=0;i<12;i++){
    Link link;
    Peer client(link.a.fd(),false),server(link.b.fd(),true);
    auto start=Clock::now();
    std::thread worker([&]{require(SSL_accept(server.ssl.get())==1,"accept");});
    require(SSL_connect(client.ssl.get())==1,"connect");
    worker.join();
    auto ready=Clock::now();
    constexpr unsigned count=5000;
    std::array<unsigned char,1000> data{},out{};
    for(unsigned j=0;j<count;++j){
      std::memcpy(data.data(),&j,sizeof j);
      for(auto* tx:{&client,&server}){
        auto* rx=tx==&client?&server:&client;
        require(SSL_write(tx->ssl.get(),data.data(),data.size())==1000 &&
          SSL_read(rx->ssl.get(),out.data(),out.size())==1000 && data==out,"payload");
      }
    }
    auto end=Clock::now();
    std::printf("%s,%s,%.3f,%.3f\n",SSL_get_version(client.ssl.get()),SSL_get_cipher_name(client.ssl.get()),
      std::chrono::duration<double,std::milli>(ready-start).count(),
      2*count*1000*8e-6/std::chrono::duration<double>(end-ready).count());
  }
}
