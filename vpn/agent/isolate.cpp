// Trusted init for a dedicated --network none workload container.
// The only privileged operations happen before executing the workload.
#include "dns.hpp"
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <grp.h>
#include <fcntl.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <net/route.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/un.h>
#include <unistd.h>
#include <cstdlib>
namespace {
void check(bool ok,const char* stage){
  if(!ok){std::fprintf(stderr,"Isolation failed at %s\n",stage);std::exit(1);}
}
sockaddr ipv4(const char* addr) {
  sockaddr_in in{};
  in.sin_family=AF_INET;
  check(inet_pton(AF_INET,addr,&in.sin_addr)==1,"IPv4 address");
  sockaddr result{};
  static_assert(sizeof(result)==sizeof(in));
  std::memcpy(&result,&in,sizeof(in));
  return result;
}
}
int main(int argc,char** argv) {
  check(argc>=3 && argv[2][0]=='/',"usage: fortiswire-isolate TUN_IPV4 /absolute/workload [args...]");
  check(vpn::agent::DnsPolicy{}.configured_correctly(),"managed DNS configuration");
  const auto address=ipv4(argv[1]);
  check(!prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0) && !close_range(3,~0U,0),"inherited descriptors");
  int ctl=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0);
  auto* interfaces=if_nameindex();
  check(ctl>=0 && interfaces,"network namespace");
  for(auto* entry=interfaces;entry->if_index;++entry){
    ifreq current{};
    std::snprintf(current.ifr_name,IFNAMSIZ,"%s",entry->if_name);
    check(!ioctl(ctl,SIOCGIFFLAGS,&current) &&
          (!(current.ifr_flags&IFF_UP) || (current.ifr_flags&IFF_LOOPBACK)),"unexpected network interface");
  }
  if_freenameindex(interfaces);
  int channel=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
  sockaddr_un endpoint{};
  endpoint.sun_family=AF_UNIX;
  std::strcpy(endpoint.sun_path,"/bus/tun");
  check(channel>=0 && !connect(channel,reinterpret_cast<sockaddr*>(&endpoint),sizeof(endpoint)),"supervisor socket");
  int tun=open("/dev/net/tun",O_RDWR|O_NONBLOCK|O_CLOEXEC);
  ifreq iface{};
  std::strcpy(iface.ifr_name,"fwagent0");
  iface.ifr_flags=static_cast<short>(IFF_TUN|IFF_NO_PI|IFF_TUN_EXCL);
  check(tun>=0 && !ioctl(tun,TUNSETIFF,&iface),"exclusive TUN");
  iface.ifr_addr=address;
  check(!ioctl(ctl,SIOCSIFADDR,&iface),"address");
  iface.ifr_netmask=ipv4("255.255.255.255");
  check(!ioctl(ctl,SIOCSIFNETMASK,&iface),"netmask");
  iface.ifr_mtu=1420;
  check(!ioctl(ctl,SIOCSIFMTU,&iface),"MTU");
  iface.ifr_flags=IFF_UP;
  check(!ioctl(ctl,SIOCSIFFLAGS,&iface),"interface up");
  rtentry route{};
  route.rt_dst=route.rt_gateway=route.rt_genmask=ipv4("0.0.0.0");
  route.rt_flags=RTF_UP;
  route.rt_dev=iface.ifr_name;
  check(!ioctl(ctl,SIOCADDRT,&route),"private default route");
  close(ctl);
  char marker='T';
  iovec data{&marker,1};
  alignas(cmsghdr) unsigned char control[CMSG_SPACE(sizeof(int))]{};
  msghdr msg{};
  msg.msg_iov=&data;
  msg.msg_iovlen=1;
  msg.msg_control=control;
  msg.msg_controllen=sizeof(control);
  auto* header=CMSG_FIRSTHDR(&msg);
  header->cmsg_level=SOL_SOCKET;
  header->cmsg_type=SCM_RIGHTS;
  header->cmsg_len=CMSG_LEN(sizeof(int));
  std::memcpy(CMSG_DATA(header),&tun,sizeof(tun));
  check(sendmsg(channel,&msg,MSG_NOSIGNAL)==1,"TUN handoff");
  close(channel);
  close(tun);
  check(!prctl(PR_SET_KEEPCAPS,0) && !setgroups(0,nullptr) && !setresgid(65534,65534,65534) &&
        !setresuid(65534,65534,65534) && geteuid()==65534,"drop privileges");
  execv(argv[2],argv+2);
  check(false,"workload exec");
}
