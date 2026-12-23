#include "trial_receipt.hpp"
#include <cassert>
#include <iostream>
using namespace vpn;
// Invoke with a disposable Ed25519 key, product ID and hex challenge.
int main(int argc,char** argv) {
  trial::configure("production","1.1.1.4","1.1.1.5");
  if (argc!=4 || std::strlen(argv[3])!=64) return 1;
  std::array<Byte,trial::packet_size> p{};
  p[0]=0x45; p[8]=64; p[9]=17; p[12]=192; p[14]=2; p[15]=1;
  std::copy(trial::endpoint.begin(),trial::endpoint.end(),p.begin()+16);
  write16(p,2,p.size()); write16(p,10,checksum(Bytes(p).first(20)));
  write16(p,20,53001); write16(p,22,trial::port); write16(p,24,p.size()-20);
  std::memcpy(p.data()+28,"FWTRIAL1",8);
  constexpr std::string_view digits="0123456789abcdef";
  for (int i=0;i<32;i++) {
    auto a=digits.find(argv[3][2*i]), b=digits.find(argv[3][2*i+1]);
    if (a>=16 || b>=16) return 1;
    p[36+i]=Byte(a*16+b);
  }
  trial::Signer signer;
  trial::Reply reply{};
  assert(signer.answer(p,argv[2],reply).empty());
  signer.load(argv[1]);
  assert(signer.answer(p,"bad",reply).empty());
  for (size_t i=0;i<p.size();i++) assert(signer.answer(Bytes(p).first(i),argv[2],reply).empty());
  p.back()=1;
  assert(signer.answer(p,argv[2],reply).empty());
  p.back()=0;
  const auto record=signer.answer(p,argv[2],reply);
  assert(record.size()==reply.size());
  auto response=record.subspan(single_header);
  assert(read16(response,22)==53001 && read16(response,20)==trial::port);
  assert(checksum(response.first(20))==0);
  std::cout.write(reinterpret_cast<const char*>(response.data()+28),trial::payload);
}
