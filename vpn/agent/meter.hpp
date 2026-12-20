#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fortisauth/agent_lease.hpp>

namespace vpn::agent {
// One bucket for both directions. A tenth of a second of burst, rounded
// up to at least one MTU. Refill retains fractional bytes.
class Meter {
  using Clock=std::chrono::steady_clock;
  using Time=Clock::time_point;
  Time last_;
  uint64_t rate_,capacity_,tokens_,fraction_=0,remaining_;
public:
  uint64_t up=0,down=0,dropped=0;
  explicit Meter(fortis::auth::agent::Lease limits,Time start)
    :last_(start),rate_(limits.bytes_per_second),capacity_(std::max<uint64_t>(1500,rate_/10)),
     tokens_(capacity_),remaining_(limits.bytes){}
  void renew(fortis::auth::agent::Lease limits,Time now){
    rate_=limits.bytes_per_second;
    capacity_=std::max<uint64_t>(1500,rate_/10);
    tokens_=std::min(tokens_,capacity_);
    last_=now;
    fraction_=0;
    remaining_=limits.bytes;
  }
  bool admit(size_t size,bool outbound,Time now) {
    using namespace std::chrono;
    if(now>last_) {
      auto dt=std::min<int64_t>(duration_cast<nanoseconds>(now-last_).count(),1000000000);
      auto credit=rate_*dt+fraction_;
      tokens_=std::min<uint64_t>(capacity_,tokens_+credit/1000000000);
      fraction_=tokens_==capacity_?0:credit%1000000000;
      last_=now;
    }
    if(!size || size>remaining_ || size>tokens_) {++dropped;return false;}
    tokens_-=size;
    remaining_-=size;
    (outbound?up:down)+=size;
    return true;
  }
  uint64_t remaining()const{return remaining_;}
};
}
