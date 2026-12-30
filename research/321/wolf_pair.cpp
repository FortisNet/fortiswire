// Standalone Linux interoperability probe. Only connected loopback UDP sockets.
// Use a disposable CA with client.test and server.test leaf certificates.
#include <wolfssl/options.h>
#include <wolfssl/ssl.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <array>
#include <thread>

using Clock = std::chrono::steady_clock;
void check(bool ok, const char* step) {
  if (!ok) { std::fprintf(stderr, "failed %s\n", step); std::exit(1); }
}
struct Peer {
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in address{};
  WOLFSSL_CTX* ctx;
  WOLFSSL* ssl;
  Peer(bool server, bool modern) {
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t n = sizeof address;
    check(!bind(fd, (sockaddr*)&address,n) && !getsockname(fd,(sockaddr*)&address,&n), "bind");
    ctx = wolfSSL_CTX_new(server ?
      (modern ? wolfDTLSv1_3_server_method() : wolfDTLSv1_2_server_method()) :
      (modern ? wolfDTLSv1_3_client_method() : wolfDTLSv1_2_client_method()));
    check(ctx && wolfSSL_CTX_load_verify_locations(ctx,"ca.pem",nullptr)==1 &&
      wolfSSL_CTX_use_certificate_file(ctx,server?"server.pem":"client.pem",SSL_FILETYPE_PEM)==1 &&
      wolfSSL_CTX_use_PrivateKey_file(ctx,server?"server.key":"client.key",SSL_FILETYPE_PEM)==1,"identity");
    wolfSSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,nullptr);
    ssl=wolfSSL_new(ctx);
    check(ssl && wolfSSL_set_fd(ssl,fd)==1 &&
      wolfSSL_check_domain_name(ssl,server?"client.test":"server.test")==1,"peer");
  }
  void link(Peer& other) {
    check(!connect(fd,(sockaddr*)&other.address,sizeof address) &&
      wolfSSL_dtls_set_peer(ssl,&other.address,sizeof address)==1,"connect");
  }
  ~Peer(){wolfSSL_free(ssl); wolfSSL_CTX_free(ctx); close(fd);}
};
void run(bool modern) {
  Peer client(false,modern), gateway(true,modern);
  client.link(gateway); gateway.link(client);
  auto start=Clock::now();
  std::thread server([&]{check(wolfSSL_accept(gateway.ssl)==1,"accept");});
  check(wolfSSL_connect(client.ssl)==1,"handshake");
  server.join();
  auto ready=Clock::now();
  auto version=wolfSSL_get_version(client.ssl);
  check(!std::strcmp(version,modern?"DTLSv1.3":"DTLSv1.2") &&
        !std::strcmp(version,wolfSSL_get_version(gateway.ssl)),"version");
  constexpr unsigned count=5000;
  std::array<unsigned char,1000> data{}, out{};
  for(unsigned i=0;i<count;++i){
    std::memcpy(data.data(),&i,sizeof i);
    for(auto* tx : {&client,&gateway}) {
      auto* rx=tx==&client?&gateway:&client;
      check(wolfSSL_write(tx->ssl,data.data(),data.size())==1000 &&
        wolfSSL_read(rx->ssl,out.data(),out.size())==1000 && data==out,"echo");
    }
  }
  auto end=Clock::now();
  std::printf("%s,%s,%.3f,%.3f\n",version,wolfSSL_get_cipher(client.ssl),
    std::chrono::duration<double,std::milli>(ready-start).count(),
    2*count*1000*8e-6/std::chrono::duration<double>(end-ready).count());
  std::fflush(stdout);
}
int main(){
  alarm(30);
  check(wolfSSL_Init()==1,"init");
  for(int i=0;i<6;++i){run(i%2);run(!(i%2));}
  wolfSSL_Cleanup();
}
