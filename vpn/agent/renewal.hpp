#pragma once
#include "meter.hpp"
#include <sys/socket.h>
#include <ctime>

namespace vpn::agent {
namespace auth=fortis::auth::agent;
// Private duplex stream to fortisauth-agent renew. The packet loop never
// waits for account I/O. An unresponsive signer cannot extend the deadline.
class Renewal {
  using Clock=std::chrono::steady_clock;
  int fd_;
  std::string previous_,input_;
  auth::Request request_;
  auth::Lease current_;
  std::optional<auth::Lease> next_;
  Clock::time_point end_,next_end_;
  long long lead_;
  void disable(){fd_=-1;}
  void activate(auth::Lease lease, Clock::time_point end){
    current_=lease;
    end_=end;
    lead_=std::clamp((lease.expires-std::time(nullptr))/3,1LL,10LL);
  }
public:
  unsigned count=0;
  Renewal(int fd,auth::Request request,auth::Lease lease,Clock::time_point end)
      :fd_(fd),previous_(request.nonce),request_(std::move(request)){
    request_.nonce.clear();
    activate(lease,end);
  }
  bool alive()const{return Clock::now()<end_ && std::time(nullptr)<current_.expires;}
  bool update(Meter& meter,std::span<const unsigned char> issuer){
    const auto now=std::time(nullptr);
    if(!alive()){
      if(!next_ || now<current_.expires || now>=next_->expires || Clock::now()>=next_end_)return false;
      meter.renew(*next_,Clock::now());
      previous_=std::exchange(request_.nonce,{});
      activate(*next_,next_end_);
      next_.reset();
      ++count;
    }
    if(fd_<0 || next_ || current_.expires-now>lead_)return true;
    if(request_.nonce.empty()){
      request_.nonce=auth::challenge();
      const auto line=previous_+" "+request_.nonce+"\n";
      if(send(fd_,line.data(),line.size(),MSG_DONTWAIT|MSG_NOSIGNAL)!=ssize_t(line.size()))disable();
      return true;
    }
    char buf[1024];
    auto n=recv(fd_,buf,sizeof(buf),MSG_DONTWAIT);
    if(n<0 && (errno==EAGAIN || errno==EINTR))return true;
    if(n<=0 || input_.size()+n>4097){disable();return true;}
    input_.append(buf,n);
    if(input_.find('\n')==input_.npos)return true;
    if(input_.back()!='\n'){disable();return true;}
    input_.pop_back();
    auto candidate=auth::inspect_lease(input_,issuer,request_,now,previous_);
    input_.clear();
    if(!candidate || candidate->expires<=current_.expires || !alive()){disable();return true;}
    next_=candidate;
    next_end_=Clock::now()+std::chrono::seconds(candidate->expires-now);
    return true;
  }
};
}
