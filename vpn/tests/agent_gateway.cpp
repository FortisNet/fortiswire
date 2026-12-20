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
namespace registry {
std::vector<unsigned char> admission_key, access_key;
std::string audience = "192.0.2.1";
std::array<std::string, max_devices> loaded;
}
#include "gateway_association.hpp"
// Loopback-only test peer. It echoes UDP packets entirely within the fixture.
int main()try{
  alarm(1200);
  std::string key;
  require(bool(std::cin>>key) && key.size()==64,"key");
  for(size_t i=0;i<64;i+=2)registry::access_key.push_back(std::stoul(key.substr(i,2),nullptr,16));
  Credentials keys("server",device_suites(),BufferMode::compact,fortiswire::Profile::internet);
  keys.configure_listener(adaptive::configure);
  PeerCertificate pin("client.pem");
  Socket sock;
  sockaddr_in addr{};
  if(auto port=std::getenv("TEST_REBIND")){
    addr.sin_family=AF_INET;
    addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    addr.sin_port=htons(integer(port,65535));
    require(!bind(sock.fd(),reinterpret_cast<const sockaddr*>(&addr),sizeof(addr)),"restart");
  }else addr=sock.bind_local();
  std::cout<<ntohs(addr.sin_port)<<std::endl;
  sockaddr_in peer{};
  socklen_t length=sizeof(peer);
  Byte b;
  require(sock.readable(15000) &&
     recvfrom(sock.fd(),&b,1,MSG_PEEK,reinterpret_cast<sockaddr*>(&peer),&length)==1 &&
     !connect(sock.fd(),reinterpret_cast<sockaddr*>(&peer),length),"peer");
  Association remote(std::move(sock),keys,1);
  remote.product=true;
  int sink[2];
  require(!socketpair(AF_UNIX,SOCK_DGRAM|SOCK_NONBLOCK,0,sink),"adapter");
  Scratch buf{};
  bool ready=false;
  for(;;){
    pollfd f[]={{remote.socket.fd(),POLLIN,0},{sink[0],POLLIN,0}};
    require(poll(f,2,10)>=0,"poll");
    if(f[0].revents || remote.wake<=Time::now()){
      if(remote.advance(f[0].revents,pin,buf,ready?sink[1]:-1,true)){
        ready=true;
        remote.control(Time::now());
      }
    }
    if(f[1].revents){
      auto n=read(sink[0],buf.data(),buf.size());
      require(n>=28 && n<=1420 && buf[9]==17,"UDP");
      if(buf[22]==0 && buf[23]==53){
        // A single IN A query for agent.test, served only by the fixture.
        require(n==56 && buf[55]==1 && buf[53]==1,"DNS query");
        write16(buf,30,0x8180);
        write16(buf,34,1);
        constexpr unsigned char answer[]={192,12,0,1,0,1,0,0,0,1,0,4,203,0,113,42};
        std::copy_n(answer,sizeof(answer),buf.begin()+n);
        n+=sizeof(answer);
        write16(buf,2,n);write16(buf,24,n-20);write16(buf,10,0);
        unsigned sum=0;
        for(int i=0;i<20;i+=2)sum+=unsigned(buf[i])*256+buf[i+1];
        while(sum>>16)sum=(sum&65535)+(sum>>16);
        write16(buf,10,static_cast<uint16_t>(~sum));
      }
      std::swap_ranges(buf.begin()+12,buf.begin()+16,buf.begin()+16);
      std::swap_ranges(buf.begin()+20,buf.begin()+22,buf.begin()+22);
      write16(buf,26,0);
      require(write(sink[0],buf.data(),n)==n,"echo");
      remote.transmit(sink[1],buf,true,false,1);
    }
  }
}catch(const std::exception& e){std::cerr<<"peer: "<<e.what()<<'\n';return 1;}
