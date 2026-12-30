#include "registry_fixture.hpp"

void local_routes() {
  using namespace vpn;
  std::array<LocalRoute,3> slots{{{true,false,"A",{}},{true,true,{},"B"},{true,false,{},{}}}};
  require(choose_route(slots,"A")==0 && choose_route(slots,"B")==3 &&
          choose_route(slots,"C")==2,"local admission");
  slots[2].enabled=false;
  require(choose_route(slots,"C")==3,"no eviction");
  slots[0].busy=true;
  require(choose_route(slots,"A")==3,"renewal race");
  for (unsigned slot : {31u,32u,33u,128u,129u,255u,256u})
  for (bool outbound : {false,true}) for (auto protocol : {6,17}) {
    std::array<Byte,40> packet{};
    packet[0]=0x45; packet[8]=64; packet[9]=protocol;
    packet[32]=0x50;
    write16(packet,2,40);
    write16(packet,24,20);
    auto route=lease_route(29);
    if (!outbound) std::swap(route.source,route.destination);
    std::copy(route.source.begin(),route.source.end(),packet.begin()+12);
    std::copy(route.destination.begin(),route.destination.end(),packet.begin()+16);
    write16(packet,10,checksum(Bytes(packet).first(20)));
    if (protocol==6) finish_tcp_checksum(packet);
    auto original=packet;
    map_host(packet,outbound,slot);
    require(packet[outbound?15:19]==local_route(slot).source[3] && checksum(Bytes(packet).first(20))==0,"IP translation");
    if (protocol==6) {
      auto expected=packet;
      finish_tcp_checksum(expected);
      require(packet==expected,"TCP translation");
    } else require(read16(packet,26)==0,"UDP no checksum");
    map_host(packet,outbound,29);
    require(packet==original,"reverse mapping");
  }
}
int main() {
  local_routes();
  vpn::lab::BindingCache cache;
  auto start=std::chrono::steady_clock::now();
  std::array<unsigned char,32> digest{};
  int calls=0;
  auto verify=[&] { ++calls; return true; };
  require(cache.check(digest,start,verify) && cache.check(digest,start,verify) && calls==1,"binding cache hit");
  require(!cache.check(digest,start+std::chrono::minutes(5),[]{return false;}),"binding expiry");
  digest[0]=1;
  require(!cache.check(digest,start,[]{return false;}) && cache.check(digest,start,verify) && calls==2,
          "no negative caching");
  std::string key, jwt, legacy, body;
  std::getline(std::cin, key);
  std::getline(std::cin, jwt);
  std::string pin, ticket, too_long, wrong_service;
  std::getline(std::cin, pin);
  std::getline(std::cin, ticket);
  std::getline(std::cin, too_long);
  std::getline(std::cin, wrong_service);
  std::getline(std::cin, legacy);
  body.assign(std::istreambuf_iterator<char>(std::cin), {});
  registry::audience = "192.0.2.1";
  const auto descriptor = "fortisauth-v1 " + key;
  constexpr long long now = 1800000000;
  require(registry::verified_body(jwt, descriptor, now) == body, "jwt");
  require(registry::verified_body(legacy + "\n" + body, key, now) == body, "legacy");
  const auto grant = registry::parse_leases(body);
  registry::leases=grant;
  require(!registry::product_fresh(now), "no direct slots on legacy heartbeat");
  const auto id=std::string(32,'b');
  {
    const auto other=std::string(32,'9');
    bool collision=false;
    try { (void)registry::parse_leases(body+"D2 "+id+"\n"); }
    catch (const std::runtime_error&) { collision=true; }
    require(collision,"overlapping dedicated slots");
    const auto header=body.substr(0,body.find('\n')+1);
    auto labelled=registry::parse_leases(header+"D3 f"+id+" p"+other+"\n");
    require(labelled.accepts(id)&&labelled.accepts(other)&&labelled.tier(id)=='f'&&labelled.tier(other)=='p',"labels");
    for (auto suffix:{"x"+id,"p"+id+" f"+id,"u"+id.substr(1)}) {
      bool invalid=false;
      try { (void)registry::parse_leases(header+"D3 "+suffix+"\n"); }
      catch (const std::runtime_error&) { invalid=true; }
      require(invalid,"invalid tier accepted");
    }
    auto both=registry::parse_leases(header+"D2 "+id+" "+other+"\n");
    require(both.accepts(id) && both.accepts(other),"mixed pool");
    auto paid=registry::parse_leases(header+"D2 "+other+"\n");
    require(!paid.accepts(id) && paid.accepts(other),"isolated withdrawal");
    registry::leases = both;
    require(!registry::product_fresh(now+65) && registry::product_continues(now+65,id) &&
            registry::product_continues(now+599,id) && !registry::product_continues(now+600,id) &&
            !registry::product_continues(now-6,id), "incumbent only, hard ten-minute deadline");
    registry::startup_revision = both.revision;
    require(!registry::product_continues(now+90,id),"disk state cannot extend a session");
    registry::startup_revision = 0;
    registry::leases = paid;
    require(!registry::product_continues(now+90,id) && registry::product_continues(now+90,other),
            "replacement list withdraws immediately");
    require(!registry::parse_leases(header+"D2 \n").accepts(id),"empty pool");
    const auto dedicated = registry::reserved_profile("");
    registry::dedicated_slots = registry::reserved_profile("8\n");
    require(registry::app_budget("") == 23 && registry::app_budget("24 0 1\n") == 15,
            "keep London dedicated routes out of app budget");
    for (auto invalid : {"0\n", "3\n", "8", "9\n", "8\n8\n"}) {
      bool rejected = false;
      try { (void)registry::reserved_profile(invalid); }
      catch (const std::runtime_error&) { rejected = true; }
      require(rejected, "invalid reservation accepted");
    }
    registry::dedicated_slots = dedicated;
    require(registry::app_budget("")==31-dedicated &&
            registry::app_budget("24 0 1\n")==23-dedicated &&
            registry::app_budget("4 0 2\n")==0 &&
            registry::app_budget("32 1 2\n")==0,"live app budget");
  }
  registry::leases=registry::parse_leases(body+"D1 "+id+"\n");
  require(registry::product_fresh(now+64) && !registry::product_fresh(now+65) &&
          !registry::product_fresh(now-6) && registry::leases.revoked==std::vector<std::string>{id},
          "signed direct withdrawal and heartbeat deadline");
  bool malformed=false;
  try { (void)registry::parse_leases(body+"D1 truncated\n"); }
  catch (const std::runtime_error&) { malformed=true; }
  require(malformed,"malformed withdrawal accepted");
  require(grant.ends[31] == now+900 && grant.ends[0] == now+60, "capacity");
  // A snapshot older than one already adopted stays refused on every later
  // refresh. The refusal clears the leases and keeps the floor.
  {
    auto snapshot = [&](unsigned revision) {
      return "FortisWire-v1 192.0.2.1 " + std::to_string(revision) + " " + std::to_string(now) + "\n";
    };
    registry::leases = {};
    registry::lease_floor = 0;
    registry::adopt_leases(snapshot(5));
    require(registry::leases.revision == 5, "first snapshot");
    for (int refresh = 0; refresh < 3; ++refresh) {
      registry::adopt_leases(snapshot(4));
      require(!registry::leases.revision && registry::lease_floor == 5, "lease rollback adopted");
    }
    registry::adopt_leases(snapshot(5));
    require(registry::leases.revision == 5, "the current snapshot again");
    registry::adopt_leases("FortisWire-v1 192.0.2.1 nonsense\n");
    registry::adopt_leases(snapshot(4));
    require(!registry::leases.revision, "rollback after a malformed snapshot");
    registry::adopt_leases({});
    registry::adopt_leases(snapshot(4));
    require(!registry::leases.revision, "rollback after a missing snapshot");
    registry::adopt_leases(snapshot(6));
    require(registry::leases.revision == 6 && registry::lease_floor == 6, "a newer snapshot");
    registry::leases = {};
    registry::lease_floor = 0;
  }
  require(pin.size() == 64 && pin != key, "dedicated ticket key");
  std::vector<unsigned char> pk;
  for (size_t i=0; i<pin.size(); i+=2)
    pk.push_back(std::stoul(pin.substr(i,2),nullptr,16));
  const auto cert = std::string(63,'0') + "1";
  registry::paid = true;
  registry::access_key = pk;
  registry::leases = {};
  require(!registry::permitted(0,cert), "missing checkpoint");
  registry::leases.revision = 1;
  registry::leases.issued = std::time(nullptr);
  require(registry::permitted(0,cert) && !registry::permitted(31,cert),
          "fresh checkpoint, positive grant required on monitor slot");
  registry::leases.issued -= 65;
  require(!registry::permitted(0,cert), "stale checkpoint");
  registry::leases.issued = std::time(nullptr)+60;
  require(!registry::permitted(0,cert), "future checkpoint");
  registry::access_key.clear();
  registry::paid = false;
  DeviceAdmission gate;
  auto accept = [&](std::string_view wire, long long at, bool active=false) {
    return gate.observe(wire,pk,registry::audience,1,cert,at,active);
  };
  require(!accept(too_long,now) && !accept(wrong_service,now) &&
          !accept(ticket,now-1) && !accept(ticket,now+60) && !accept("",now,true),
          "invalid ticket");
  require(accept(ticket,now) && gate.valid(now+59) && !gate.valid(now+60) &&
          !accept("",now) && accept("",now+61,true) && !accept(wrong_service,now,true),
          "ticket admission lifecycle");
  auto reject = [&](std::string wire, std::string pin, long long time) {
    try { registry::verified_body(wire, pin, time); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("unexpected grant");
  };
  reject(jwt,descriptor,now-1);
  reject(jwt,descriptor,now+900);
  reject(jwt,key,now);
  reject(legacy+"\n"+body,descriptor,now);
  reject(jwt+"=",descriptor,now);
  reject(jwt,"fortisauth-v1 "+std::string(64,'0'),now);
  registry::audience = "192.0.2.2";
  reject(jwt,descriptor,now);
  registry::audience = "192.0.2.1";
  jwt[100] ^= 1;
  reject(jwt,descriptor,now);
  std::cout << "32 grants verified in " << jwt.size() << " bytes\n";
}
