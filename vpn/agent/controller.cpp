// One process per isolated agent. The trusted supervisor provides a private
// command stream, an already provisioned TUN (fd 3) and product JWT (fd 4).
#include "point_worker.hpp"
#include "meter.hpp"
#include <iostream>
#include <linux/if_tun.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <ctime>
#include <sys/stat.h>
#include <sys/prctl.h>
namespace {
using namespace vpn::point;
namespace auth=fortis::auth::agent;
using Clock=std::chrono::steady_clock;
constexpr int tun=3, product=4;
std::array<unsigned char,32> key(std::string_view s){
  std::array<unsigned char,32> result{};
  require(s.size()==64,"issuer length");
  for(size_t i=0;i<32;i++){
    auto part=s.substr(i*2,2);
    auto [end,error]=std::from_chars(part.data(),part.data()+2,result[i],16);
    require(error==std::errc{} && end==part.data()+2,"issuer");
  }
  return result;
}
std::string line(int fd,size_t limit,Clock::time_point deadline){
  std::string s;
  while(s.size()<=limit){
    auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-Clock::now()).count();
    pollfd p{fd,POLLIN,0};char c;
    require(ms>0 && poll(&p,1,int(ms))==1 && read(fd,&c,1)==1,"missing input");
    if(c=='\n')return s;
    require(c>32 && c<127,"input encoding");
    s+=c;
  }
  throw std::runtime_error("input length");
}
struct Child {
  pid_t pid;
  int control;
  ~Child(){
    shutdown(control,SHUT_RDWR);
    kill(pid,SIGTERM);
    while(waitpid(pid,nullptr,0)<0 && errno==EINTR){}
  }
};
void report(const vpn::agent::Meter& m){
  std::cout<<"{\"state\":\"connected\",\"up\":"<<m.up<<",\"down\":"<<m.down
    <<",\"drops\":"<<m.dropped<<",\"remaining\":"<<m.remaining()<<"}"<<std::endl;
}
void run(char** argv){
  const auto issuer=key(argv[1]);
  auth::Request pending{argv[2],"vpn.connect",argv[3],auth::challenge()};
  require(pending.valid(),"identity or region");
  auto peer=address(argv[4],argv[5]);
  const unsigned expected=integer(argv[6],32);
  ifreq ifr{};
  require(!ioctl(tun,TUNGETIFF,&ifr) && (ifr.ifr_flags&IFF_TUN) && (ifr.ifr_flags&IFF_NO_PI) &&
          !(ifr.ifr_flags&IFF_VNET_HDR),"isolated TUN required");
  struct stat info{};
  require(!fstat(product,&info) && (S_ISFIFO(info.st_mode) || S_ISSOCK(info.st_mode)),
          "private product pipe required");
  restrict_worker(tun);
  require(!prctl(PR_SET_DUMPABLE,0),"process isolation");
  auto until=Clock::now()+15s;
  std::cout<<pending.nonce<<std::endl;
  auto wire=line(0,4096,until);
  auto consume=[&](const auth::Request&){return Clock::now()<until && !std::exchange(pending.nonce,{}).empty();};
  const auto now=std::time(nullptr);
  const auto lease=auth::authorize_lease(wire,issuer,pending,now,consume);
  require(lease.has_value(),"lease rejected");
  const auto end=Clock::now()+std::chrono::seconds(lease->expires-now);
  const auto setup=std::min(end,Clock::now()+6s);
  auto ticket=line(product,768,setup);
  require(!ticket.empty(),"missing VPN credential");
  close(product);
  int ctl[2],packets[2];
  require(!socketpair(AF_UNIX,SOCK_STREAM,0,ctl) &&
          !socketpair(AF_UNIX,SOCK_DGRAM|SOCK_NONBLOCK,0,packets),"worker channels");
  const auto parent=getpid();
  auto child=fork();
  require(child>=0,"worker spawn");
  if(!child){
    if(prctl(PR_SET_PDEATHSIG,SIGKILL) || getppid()!=parent)_exit(1);
    close(ctl[0]);close(packets[0]);close(tun);
    // The transport worker cannot read the controller or the workload TUN.
    close(0);close(1);
    try {
      Socket sock;
      require(!connect(sock.fd(),reinterpret_cast<sockaddr*>(&peer),sizeof(peer)),"gateway");
      Supervisor supervisor{ctl[1],ctl[1],"",true};
      supervisor.admission=ticket;
      transfer(false,sock,packets[1],true,0,nullptr,true,supervisor);
    }catch(...){_exit(1);}
    _exit(0);
  }
  Child guard{child,ctl[0]};
  close(ctl[1]);close(packets[1]);
  auto signal=[&](){
    pollfd p{ctl[0],POLLIN,0};unsigned char c;
    auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(setup-Clock::now()).count();
    require(ms>0 && poll(&p,1,int(ms))==1 && read(p.fd,&c,1)==1,"admission timeout");
    return c;
  };
  require(signal()=='P' && signal()==expected && write(ctl[0],"G",1)==1,"route mismatch");
  const auto suite=signal();
  require((suite=='A'||suite=='C'||suite=='K') && signal()=='R',"tunnel readiness");
  vpn::agent::Meter meter(*lease,Clock::now());
  report(meter);
  std::string input;
  auto alive=[&](){return Clock::now()<end && std::time(nullptr)<lease->expires;};
  while(alive() && meter.remaining()>=28){
    pollfd fds[]={{0,POLLIN,0},{ctl[0],POLLIN,0},{tun,POLLIN,0},{packets[0],POLLIN,0}};
    int n=poll(fds,4,100);
    if(n<0 && errno==EINTR)continue;
    require(n>=0 && !fds[1].revents,"transport stopped");
    for(auto p:fds)require(!(p.revents&(POLLERR|POLLHUP|POLLNVAL)),"descriptor lost");
    if(fds[0].revents&POLLIN){
      char c;
      require(read(0,&c,1)==1 && input.size()<=4096,"control input");
      if(c!='\n')input+=c;
      else {
        if(pending.nonce.empty() || Clock::now()>=until) {
          require(input=="vpn.status" || input=="vpn.disconnect","control operation");
          pending.operation=input;
          pending.nonce=auth::challenge();
          until=Clock::now()+10s;
          std::cout<<pending.nonce<<std::endl;
        }else{
          require(auth::authorize(input,issuer,pending,std::time(nullptr),consume),"control denied");
          if(pending.operation=="vpn.disconnect")return;
          report(meter);
        }
        input.clear();
      }
    }
    for(int i=2;i<=3;++i)if((fds[i].revents&POLLIN) && alive()){
      std::array<unsigned char,2048> packet;
      auto size=read(fds[i].fd,packet.data(),packet.size());
      if(size<0 && (errno==EAGAIN||errno==EINTR))continue;
      require(size>0,"packet read");
      // IPv4 profile only. Never bill host-generated IPv6 discovery frames.
      if(size<20 || size>1420 || packet[0]>>4!=4){++meter.dropped;continue;}
      if(!meter.admit(size,i==2,Clock::now()))continue;
      auto written=write(fds[5-i].fd,packet.data(),size);
      if(written<0 && (errno==EAGAIN||errno==ENOBUFS)){++meter.dropped;continue;}
      require(written==size,"packet write");
    }
  }
}
}
int main(int argc,char** argv){
  std::signal(SIGPIPE,SIG_IGN);
  try{
    require(argc==7,"usage: fortiswire-agent ISSUER ID REGION GATEWAY PORT SLOT");
    run(argv);
    std::cout<<"{\"state\":\"disconnected\"}"<<std::endl;
    return 0;
  }catch(const std::exception& e){std::cerr<<"Agent stopped: "<<e.what()<<'\n';return 1;}
}
