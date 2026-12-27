#include "trial_receipt.hpp"
#include "local_routes.hpp"
// Run with disposable credentials and the account publisher's public test ticket.
#include "point_worker.hpp"
#include "device_admission.hpp"
#include "fixture.hpp"
#include <iostream>
#include <thread>
#include <sys/wait.h>
#include <cstdlib>
#include <vector>
#include <ctime>

using namespace vpn;
using namespace vpn::point;
using Scratch = std::array<unsigned char, 16384>;
#ifdef FW_MIXED_LAB
#include "registry_fixture.hpp"
// The account lab loads a second client identity and synchronizes the
// two live associations after their first encrypted round trip.
void mixed_round_trip(const DeviceAdmission&, unsigned);
#else
namespace registry {
std::vector<unsigned char> admission_key, access_key;
std::string audience = "192.0.2.1";
std::array<std::string, max_devices> loaded;
}
#endif
#include "gateway_association.hpp"

struct SocketPair {
  int fd[2]{};
  explicit SocketPair(int type) {
    require(!socketpair(AF_UNIX,type,0,fd) && !fcntl(fd[1],F_SETFL,O_NONBLOCK),"socket pair");
  }
  ~SocketPair() { close(fd[0]); close(fd[1]); }
};

static unsigned test_slot = 1;
void attempt(const std::string& ticket, bool expected, bool product = false, unsigned local = 0, Bytes activation={}) {
  Link link;
  SocketPair ctl(SOCK_STREAM), tun(SOCK_DGRAM), sink(SOCK_DGRAM);
  Credentials keys("server",device_suites(),BufferMode::compact,fortiswire::Profile::internet);
  if (product) keys.configure_listener(adaptive::configure);
  std::string prefix;
#ifdef FW_MIXED_LAB
  if (local==4) prefix="paid/";
#endif
  PeerCertificate pin((prefix+"client.pem").c_str());
  Association remote(std::move(link.b),keys,test_slot);
  remote.product = product;
  Supervisor client{ctl.fd[1],ctl.fd[1],prefix,true};
  client.admission = ticket;
  std::thread worker;
  pid_t child = -1;
  const auto* executable = std::getenv("FORTIS_TEST_LINK");
  if (executable && expected && !ticket.empty()) {
    auto port = [](int fd) {
      sockaddr_in local{};
      socklen_t len = sizeof(local);
      require(!getsockname(fd,reinterpret_cast<sockaddr*>(&local),&len),"address");
      return std::to_string(ntohs(local.sin_port));
    };
    const auto local = port(link.a.fd()), peer = port(remote.socket.fd());
    const auto adapter = std::to_string(tun.fd[1]);
    { Socket release(std::move(link.a)); }
    child = fork();
    require(child >= 0,"fork");
    if (!child) {
      close(ctl.fd[0]);
      if (dup2(ctl.fd[1],0)<0 || dup2(ctl.fd[1],1)<0) _exit(2);
      execl(executable, "fortis-link", "ticket-client", "127.0.0.1", local.c_str(),
            "127.0.0.1", peer.c_str(), adapter.c_str(), nullptr);
      _exit(2);
    }
    close(ctl.fd[1]);
    ctl.fd[1] = -1;
    auto frame = ticket + "\n";
    require(write(ctl.fd[0],frame.data(),frame.size()) == ssize_t(frame.size()),"ticket");
  } else worker = std::thread([&] {
    try { transfer(false,link.a,tun.fd[1],true,0,nullptr,true,client); }
    catch (const std::exception&) {}
  });
  bool accepted=false, rejected=false, received=false;
  const bool check_receipt = expected && product;
  if (check_receipt && !trial::signer.key)
    trial::signer.key.reset(EVP_PKEY_Q_keygen(nullptr,nullptr,"ED25519"));
  Scratch scratch{};
  auto until=Time::now()+5s;
  Pool pool;
  synthetic(pool,0,128,Route{{192,0,2,client_host(test_slot)},{1,1,1,1}});
  const auto& packet=pool.writable(0);
  try {
    while (Time::now()<until && !received) {
      pollfd f[]{{remote.socket.fd(),POLLIN,0},{ctl.fd[0],POLLIN,0},{sink.fd[0],POLLIN,0}};
      require(poll(f,3,10)>=0,"poll");
      pollfd reply{tun.fd[0],POLLIN,0};
      if (check_receipt && poll(&reply,1,0)==1) {
        require(read(tun.fd[0],scratch.data(),scratch.size())==ssize_t(trial::packet_size),"receipt size");
        Route back{trial::endpoint,lease_route(test_slot).source};
        if (!activation.empty() && !std::memcmp(scratch.data()+28,"FWOPENOK",8)) {
          require(!remote.admission.restricted && back.permits(Bytes(scratch).first(trial::packet_size)), "activation ack");
          require(write(tun.fd[0],packet.data(),128)==128,"activated send");
          continue;
        }
        require(back.permits(Bytes(scratch).first(trial::packet_size)) &&
          !std::memcmp(scratch.data()+28,pool.writable(2).data()+28,40) &&
          !std::memcmp(scratch.data()+68,remote.admission.product_id.data(),32),"receipt binding");
        std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
        require(ctx && EVP_DigestVerifyInit(ctx.get(),nullptr,nullptr,nullptr,trial::signer.key.get())==1 &&
          EVP_DigestVerify(ctx.get(),scratch.data()+100,64,scratch.data()+28,72)==1,"receipt signature");
        if (!activation.empty()) {
          require(remote.admission.restricted,"setup only");
          require(write(tun.fd[0],packet.data(),128)==128,"unauthorized packet");
          auto& probe=pool.writable(2);
          std::copy(activation.begin(),activation.end(),probe.begin()+28);
          remote.next_receipt={};
          require(write(tun.fd[0],probe.data(),trial::packet_size)==ssize_t(trial::packet_size),"activation");
        } else require(write(tun.fd[0],packet.data(),128)==128,"send after receipt");
      }
      if (f[0].revents || remote.wake<=Time::now()) {
        if (remote.advance(f[0].revents,pin,scratch,accepted ? sink.fd[1] : -1,true)) {
          require(remote.ep.extended()==(product && adaptive::expiry(ticket)>0),"JWT session negotiation");
          accepted=true;
          if (local) remote.local_slot = local;
          remote.control(Time::now());
        }
      }
      if (f[1].revents) {
        char signal{};
        require(read(ctl.fd[0],&signal,1)==1,"notification");
        if (signal=='P') {
          char slot{};
          require(read(ctl.fd[0],&slot,1)==1 && unsigned(slot)==test_slot,"assigned slot");
          require(write(ctl.fd[0],"G",1)==1,"grant");
        }
        if (signal=='R' && check_receipt) {
          synthetic(pool,2,trial::packet_size,Route{lease_route(test_slot).source,trial::endpoint});
          auto& probe=pool.writable(2);
          write16(probe,22,trial::port);
          std::memcpy(probe.data()+28,"FWTRIAL1",8);
          std::fill(probe.begin()+68,probe.begin()+trial::packet_size,0);
          require(write(tun.fd[0],probe.data(),trial::packet_size)==ssize_t(trial::packet_size),"probe");
        } else if (signal=='R') require(write(tun.fd[0],packet.data(),128)==128,"send");
      }
      if (f[2].revents) {
        require(!remote.admission.restricted,"unauthorized delivery");
        if (!local) {
          received=read(sink.fd[0],scratch.data(),scratch.size())==128 &&
                   !std::memcmp(scratch.data(),packet.data(),128);
          continue;
        }
        require(read(sink.fd[0],scratch.data(),scratch.size())==128,"local delivery");
        Route route{{192,0,2,client_host(local)},{1,1,1,1}};
        require(route.permits(Bytes(scratch).first(128)), "translated source");
        std::swap(route.source,route.destination);
        synthetic(pool,1,128,route);
        require(write(sink.fd[0],pool.writable(1).data(),128)==128,"reply");
        remote.transmit(sink.fd[1],scratch,true,false,1);
        pollfd back{tun.fd[0],POLLIN,0};
        require(poll(&back,1,1000)==1 && read(tun.fd[0],scratch.data(),scratch.size())==128,"return delivery");
        route.destination=lease_route(test_slot).source;
        received=route.permits(Bytes(scratch).first(128));
#ifdef FW_MIXED_LAB
        if (received) mixed_round_trip(remote.admission,local);
#endif
      }
    }
  } catch (const std::runtime_error& e) {
    rejected=std::string_view(e.what())=="device admission";
  }
  const bool stopped = write(ctl.fd[0],"X",1) == 1;
  if (child > 0) {
    int status = 0;
    require(waitpid(child,&status,0)==child && WIFEXITED(status) && !WEXITSTATUS(status),"link");
  } else worker.join();
  require(expected ? stopped && accepted && received : rejected && !accepted && !received,"admission result");
}

int main(int argc, char** argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--monitor") {
    test_slot = 32;
    registry::audience = "192.0.2.91";
  }
  const auto audience = registry::audience;
  std::signal(SIGPIPE, SIG_IGN);
  alarm(45);
  std::string pk, ticket;
  require(bool(std::cin>>pk>>ticket) && pk.size()==64,"fixture");
  for (size_t i=0;i<pk.size();i+=2) registry::admission_key.push_back(std::stoul(pk.substr(i,2),nullptr,16));
  PeerCertificate client("client.pem");
  unsigned char digest[32];
  unsigned length=0;
  require(X509_digest(client.certificate(),EVP_sha256(),digest,&length) && length==32,"certificate");
  for (auto b:digest) {
    constexpr auto hex="0123456789abcdef";
    registry::loaded[test_slot-1]+=hex[b>>4];
    registry::loaded[test_slot-1]+=hex[b&15];
  }
  attempt("",false);
  auto wrong=ticket;
  wrong.back()^=1;
  attempt(wrong,false);
  registry::audience="192.0.2.2";
  attempt(ticket,false);
  registry::audience=audience;
  auto& certificate=registry::loaded[test_slot-1];
  const auto first=certificate.front();
  certificate.front()=first=='0'?'1':'0';
  attempt(ticket,false);
  certificate.front()=first;
  DeviceAdmission gate;
  const auto now=std::time(nullptr);
  auto observe=[&](unsigned slot,long long when) {
    return gate.observe(ticket,registry::admission_key,registry::audience,slot,certificate,when,false);
  };
  require(!observe(2,now) && !observe(test_slot,now+60),"slot and expiry");
  require(observe(test_slot,now) && observe(test_slot,now) && !observe(test_slot,now+60) && !gate.valid(now+60),
          "retransmission and pending expiry");
  attempt(ticket,true);
  if (argc==2 && std::string_view(argv[1])=="--dual") {
    std::string root, pair;
    require(bool(std::cin>>root>>pair) && root.size()==64, "access fixture");
    for (size_t i=0;i<root.size();i+=2) registry::access_key.push_back(std::stoul(root.substr(i,2),nullptr,16));
    attempt(ticket,false);
    registry::access_key[0]^=1;
    attempt(pair,false);
    registry::access_key[0]^=1;
    DeviceAdmission dual;
    require(dual.observe(pair,registry::admission_key,audience,test_slot,certificate,now,false,
                         registry::access_key), "dual verification");
    require(dual.authorized(now,127,false) && !dual.authorized(now,129,false) &&
            dual.authorized(now,129,true) && !dual.authorized(now+901,129,true),
            "independent grant, revocation and expiry");
    attempt(pair,true);
    std::string spki, product, excess, other;
    require(bool(std::cin>>spki>>product>>excess>>other),"product fixtures");
    const auto bound_end = vpn::lab::adaptive::expiry(product);
    if (bound_end) require(bound_end>=now+3500 && bound_end<=now+3600,"extended proof");
    DeviceAdmission direct;
    const auto &key = registry::access_key;
    require(!direct.product(excess,key,spki,now,false) &&
            !direct.product(other,key,spki,now,false) &&
            !direct.product(product,key,std::string(64,'0'),now,false) &&
            !direct.product(product,key,spki,bound_end?bound_end:now+901,false) &&
            !direct.product(product+"x",key,spki,now,false) &&
            direct.product(product,key,spki,now,false) &&
            direct.product_id==std::string(32,'a') &&
            !direct.product(other,key,spki,now,true), "product binding and expiry");
    std::string setup, activation;
    require(bool(std::cin>>setup>>activation),"setup fixtures");
    DeviceAdmission trialGrant;
    require(trialGrant.product(setup,key,spki,now,false) && trialGrant.restricted,"setup audience");
    std::array<Byte,40> test{};
    test[0]=0x45; test[9]=6; write16(test,2,test.size()); write16(test,22,443);
    require(!trial::permitted(test,true),"ordinary HTTPS blocked");
    trial::configure("production","1.1.1.4","1.1.1.5");
    require(trial::endpoint==trial::account,"probe follows configuration");
    require(trial::account==std::array<Byte,4>{1,1,1,4} &&
            trial::directory==std::array<Byte,4>{1,1,1,5},"configured HTTPS endpoints");
    std::copy(trial::directory.begin(),trial::directory.end(),test.begin()+16);
    require(trial::permitted(test,true),"directory HTTPS");
    std::copy(trial::account.begin(),trial::account.end(),test.begin()+16);
    require(trial::permitted(test,true),"account HTTPS");
    test[6]=0x20;
    require(!trial::permitted(test,true),"no fragments");
    auto bytes=fortis::auth::jwt_detail::decode(activation);
    require(bytes.size()==136,"activation length");
    auto body=Bytes(reinterpret_cast<const Byte*>(bytes.data()),bytes.size());
    bytes[40]^=1;
    require(!trialGrant.activate(body,key,now) && trialGrant.restricted,"tampered activation");
    bytes[40]^=1;
    require(!trialGrant.activate(body,key,now+901) && trialGrant.restricted,"expired setup");
    require(trialGrant.activate(body,key,now) && !trialGrant.restricted,"signed activation");
    attempt(product,false);
    attempt(pair,false,true);
    attempt(product,true,true);
    const auto saved = test_slot;
    test_slot = 29;
    attempt(product,true,true,31);
    attempt(setup,true,true,31,body);
    test_slot = saved;
    bool refused=false;
    try {trial::configure("production","192.0.2.9","192.0.2.9");}
    catch (const std::runtime_error&) {refused=true;}
    require(refused,"duplicate services refused");
    refused=false;
    try {trial::configure("tester","1.1.1.4","1.1.1.7","1.1.1.4","1.1.1.5");}
    catch (const std::runtime_error&) {refused=true;}
    require(refused,"production endpoint refused");
    trial::configure("tester","1.1.1.6","1.1.1.7","1.1.1.4","1.1.1.5");
    test[6]=0;
    require(!trial::permitted(test,true),"production HTTPS blocked");
    std::copy(trial::account.begin(),trial::account.end(),test.begin()+16);
    require(trial::permitted(test,true),"isolated account HTTPS");
    std::swap_ranges(test.begin()+12,test.begin()+16,test.begin()+16);
    write16(test,20,443);
    require(trial::permitted(test,false),"isolated HTTPS reply");
    const auto& name=trial::directoryName;
    std::vector<Byte> dns(40+name.size()+5);
    dns[0]=0x45; dns[9]=17;
    std::copy(trial::resolver.begin(),trial::resolver.end(),dns.begin()+16);
    write16(dns,2,dns.size()); write16(dns,22,53); write16(dns,24,dns.size()-20);
    write16(dns,32,1);
    std::copy(name.begin(),name.end(),dns.begin()+40);
    write16(dns,dns.size()-4,1); write16(dns,dns.size()-2,1);
    require(trial::permitted(dns,true),"isolated directory DNS");
    dns[41]='z';
    require(!trial::permitted(dns,true),"unrelated DNS forbidden");
    dns[41]='V'; dns.resize(dns.size()+11);
    write16(dns,2,dns.size()); write16(dns,24,dns.size()-20);
    write16(dns,38,1); write16(dns,dns.size()-10,41);
    require(trial::permitted(dns,true),"empty EDNS");
    dns.back()=1;
    require(!trial::permitted(dns,true),"DNS extra data rejected");
    trial::configure(nullptr,nullptr,nullptr);
    require(!trial::permitted(test,false),"no implicit service endpoints");
    registry::access_key.clear();
    attempt(pair,false);
  }
  registry::admission_key.clear();
  attempt(ticket,false);
  attempt("",true);
  std::cout<<"Device admission and encrypted IPv4 passed\n";
}
