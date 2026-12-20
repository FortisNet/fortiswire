// One process per isolated agent. The trusted supervisor provides a private
// command stream, an already provisioned TUN (fd 3) and product JWT (fd 4).
#include "point_worker.hpp"
#include "renewal.hpp"
#include "dns.hpp"
#include <sys/mman.h>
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
  pid_t pid=-1;
  int control=-1, packets=-1;
  Traffic* traffic=nullptr;
  Clock::time_point ready{},deadline=Clock::now()+6s;
  unsigned stage=0;
  bool admitted()const{return stage==4;}
  bool advance(short events,unsigned slot){
    if(events&(POLLERR|POLLHUP|POLLNVAL))return false;
    if(admitted())return !events;
    if(Clock::now()>=deadline)return false;
    if(!(events&POLLIN))return true;
    unsigned char c;
    if(read(control,&c,1)!=1)return false;
    switch(stage++){
      case 0:return c=='P';
      case 1:return c==slot && write(control,"G",1)==1;
      case 2:return c=='A'||c=='C'||c=='K';
      case 3:ready=Clock::now();return c=='R';
      default:return false;
    }
  }
  Child(){
    static_assert(std::atomic<int64_t>::is_always_lock_free);
    auto* mem=mmap(nullptr,sizeof(Traffic),PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
    require(mem!=MAP_FAILED,"worker telemetry");
    traffic=new(mem) Traffic{};
  }
  auto age()const{
    auto ack=Clock::time_point(std::chrono::milliseconds(traffic->ack_received_ms.load()));
    return Clock::now()-std::max(ready,ack);
  }
  bool fresh()const{return admitted() && age()<1400ms;}
  ~Child(){
    if(pid>0){
      shutdown(control,SHUT_RDWR);
      kill(pid,SIGKILL);
      while(waitpid(pid,nullptr,0)<0 && errno==EINTR){}
      close(control);close(packets);
    }
    munmap(traffic,sizeof(Traffic));
  }
};
auto start(sockaddr_in peer,std::string ticket,
           std::string directory="",Child* other=nullptr){
  auto worker=std::make_unique<Child>();
  int ctl[2],packets[2];
  require(!socketpair(AF_UNIX,SOCK_STREAM,0,ctl) &&
          !socketpair(AF_UNIX,SOCK_DGRAM|SOCK_NONBLOCK,0,packets),"worker channels");
  const auto parent=getpid();
  auto child=fork();
  require(child>=0,"worker spawn");
  if(!child){
    if(prctl(PR_SET_PDEATHSIG,SIGKILL) || getppid()!=parent)_exit(1);
    close(ctl[0]);close(packets[0]);close(tun);
    if(ctl[1]!=5 && packets[1]!=5)close(5);
    if(other){close(other->control);close(other->packets);munmap(other->traffic,sizeof(Traffic));}
    // The transport worker cannot read the controller or the workload TUN.
    close(0);close(1);
    try {
      Socket sock;
      require(!connect(sock.fd(),reinterpret_cast<sockaddr*>(&peer),sizeof(peer)),"gateway");
      Supervisor supervisor{ctl[1],ctl[1],directory,true};
      supervisor.traffic=worker->traffic;
      supervisor.admission=ticket;
      transfer(false,sock,packets[1],true,0,nullptr,true,supervisor);
    }catch(...){_exit(1);}
    _exit(0);
  }
  worker->pid=child;worker->control=ctl[0];worker->packets=packets[0];
  close(ctl[1]);close(packets[1]);
  return worker;
}
void report(const vpn::agent::Meter& m,unsigned switches,unsigned renewals,bool standby){
  std::cout<<"{\"state\":\"connected\",\"up\":"<<m.up<<",\"down\":"<<m.down
    <<",\"drops\":"<<m.dropped<<",\"remaining\":"<<m.remaining()
    <<",\"switches\":"<<switches<<",\"renewals\":"<<renewals
    <<",\"standby\":"<<(standby?"true":"false")<<"}"<<std::endl;
}
void run(char** argv,bool pair,bool automatic){
  const vpn::agent::DnsPolicy dns;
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
  if(automatic){
    sockaddr_storage endpoint{};
    socklen_t size=sizeof(endpoint);
    require(!getpeername(5,reinterpret_cast<sockaddr*>(&endpoint),&size) &&
            endpoint.ss_family==AF_UNIX,"private signer required");
    int type=0;size=sizeof(type);
    require(!getsockopt(5,SOL_SOCKET,SO_TYPE,&type,&size) && type==SOCK_STREAM,"renewal socket required");
  }
  restrict_worker(tun);
  require(!prctl(PR_SET_DUMPABLE,0),"process isolation");
  auto until=Clock::now()+15s;
  std::cout<<pending.nonce<<std::endl;
  const auto original=pending;
  auto wire=line(0,4096,until);
  auto consume=[&](const auth::Request&){return Clock::now()<until && !std::exchange(pending.nonce,{}).empty();};
  const auto now=std::time(nullptr);
  const auto lease=auth::authorize_lease(wire,issuer,pending,now,consume);
  require(lease.has_value(),"lease rejected");
  const auto end=Clock::now()+std::chrono::seconds(lease->expires-now);
  const auto setup=std::min(end,Clock::now()+6s);
  auto ticket=line(product,768,setup);
  require(!ticket.empty(),"missing VPN credential");
  auto second=pair?line(product,768,setup):std::string{};
  close(product);
  auto alternate=pair?address(argv[7],argv[8]):peer;
  require(!pair || alternate.sin_addr.s_addr!=peer.sin_addr.s_addr || alternate.sin_port!=peer.sin_port,
          "duplicate gateway");
  unsigned switches=0;
  auto active=start(peer,ticket);
  std::unique_ptr<Child> spare;
  auto launch=[&](){
    return switches%2 ? start(peer,ticket,"",active.get())
                      : start(alternate,second,"standby/",active.get());
  };
  if(pair)spare=launch();
  // Admit both workers concurrently. A missing spare must never block a
  // healthy primary. An authenticated spare can rescue a failed startup.
  while(!active || !active->admitted()){
    require(Clock::now()<setup && (active || spare),"gateway admission failed");
    pollfd f[]={{active?active->control:-1,POLLIN,0},{spare?spare->control:-1,POLLIN,0}};
    require(poll(f,2,50)>=0,"gateway poll");
    if(active && !active->advance(f[0].revents,expected))active.reset();
    if(spare && !spare->advance(f[1].revents,expected))spare.reset();
    if(spare && spare->admitted() && (!active || (!active->admitted() && Clock::now()+4s>=setup))){
      std::swap(active,spare);
      ++switches;
    }
  }
  auto retry=Clock::now()+2s;
  auto backoff=2s;
  vpn::agent::Renewal renewal(automatic?5:-1,original,*lease,end);
  require(renewal.alive(),"expired during setup");
  vpn::agent::Meter meter(*lease,Clock::now());
  report(meter,switches,renewal.count,spare && spare->fresh());
  std::string input;
  while(meter.remaining()>=28 && renewal.update(meter,issuer)){
    if(pair && !spare && Clock::now()>=retry){
      spare=launch();
      backoff=std::min(30s,backoff*2);
    }
    pollfd fds[]={{0,POLLIN,0},{active->control,POLLIN,0},{tun,POLLIN,0},
                  {active->packets,POLLIN,0},{spare?spare->control:-1,POLLIN,0},
                  {spare?spare->packets:-1,POLLIN,0}};
    int n=poll(fds,6,50);
    if(n<0 && errno==EINTR)continue;
    require(n>=0,"poll");
    const int errors=POLLERR|POLLHUP|POLLNVAL;
    if(spare && (!spare->advance(fds[4].revents,expected) || (fds[5].revents&errors))){
      spare.reset();
      retry=Clock::now()+backoff;
    }
    if(spare && (fds[5].revents&POLLIN)){
      char discard[2048];
      if(read(spare->packets,discard,sizeof(discard))<=0)spare.reset();
    }
    bool failed=fds[1].revents || (fds[3].revents&errors);
    bool fresh=spare && spare->fresh();
    active->traffic->armed.store(fresh,std::memory_order_relaxed);
    if(spare)spare->traffic->armed.store(false,std::memory_order_relaxed);
    if(fresh)backoff=2s;
    if(fresh && (failed || active->age()>1550ms)){
      std::swap(active,spare);
      if(failed)spare.reset();
      retry=Clock::now()+backoff;
      ++switches;
      continue;
    }
    require(!failed,"transport stopped");
    require(!((fds[0].revents|fds[2].revents)&errors),"descriptor lost");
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
          report(meter,switches,renewal.count,spare && spare->fresh());
        }
        input.clear();
      }
    }
    for(int i=2;i<=3;++i)if((fds[i].revents&POLLIN) && renewal.alive()){
      std::array<unsigned char,2048> packet;
      auto size=read(fds[i].fd,packet.data(),packet.size());
      if(size<0 && (errno==EAGAIN||errno==EINTR))continue;
      require(size>0,"packet read");
      // IPv4 profile only. Never bill host-generated IPv6 discovery frames.
      if(size<20 || size>1420 || packet[0]>>4!=4){++meter.dropped;continue;}
      if(!dns.permits({packet.data(),size_t(size)},i==2)){++meter.dropped;continue;}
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
    const bool automatic=argc>1 && std::string_view(argv[argc-1])=="--renew";
    if(automatic)--argc;
    require(argc==7 || argc==9,"usage: fortiswire-agent ISSUER ID REGION GATEWAY PORT SLOT [SPARE PORT] [--renew]");
    run(argv,argc==9,automatic);
    std::cout<<"{\"state\":\"disconnected\"}"<<std::endl;
    return 0;
  }catch(const std::exception& e){std::cerr<<"Agent stopped: "<<e.what()<<'\n';return 1;}
}
