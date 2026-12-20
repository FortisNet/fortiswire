#pragma once
#include <arpa/inet.h>
#include <array>
#include <cstdlib>
#include <fstream>
#include <span>
#include <stdexcept>

namespace vpn::agent {
// The supervisor supplies the same resolver to both processes. Never write
// the host resolver file. A workload must receive a private read-only mount.
class DnsPolicy {
  std::array<unsigned char,4> server_{};
  const char* configured_=std::getenv("FORTISWIRE_AGENT_DNS");
public:
  DnsPolicy(){
    if(configured_ && (inet_pton(AF_INET,configured_,server_.data())!=1 ||
        !server_[0] || server_[0]==127 || server_[0]>=224))
      throw std::invalid_argument("invalid tunnel resolver");
  }
  bool configured_correctly()const{
    if(!configured_)return true;
    std::ifstream file("/etc/resolv.conf");
    std::string key,ip,extra;
    return (file>>key>>ip) && key=="nameserver" && ip==configured_ && !(file>>extra) && file.eof();
  }
  bool permits(std::span<const unsigned char> p,bool outbound)const{
    if(!configured_)return true;
    if(p.size()<20 || p[0]!=0x45 || (p[6]&0x3f) || p[7])return false;
    if(p[9]!=IPPROTO_TCP && p[9]!=IPPROTO_UDP)return true;
    if(p.size()<24)return false;
    const auto port=outbound?22:20;
    if(p[port]!=0 || p[port+1]!=53)return true;
    return std::equal(server_.begin(),server_.end(),p.begin()+(outbound?16:12));
  }
};
}
