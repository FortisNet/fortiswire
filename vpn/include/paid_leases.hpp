// Included inside registry. Only the root forced command can replace the
// verified snapshot. Workers never receive a signing key or query billing.
// Both --leases and the listener read the same root-owned profile on
// startup. Never infer availability from empty pins during a migration.
#ifdef FW_LONDON_PIN_MIGRATION
constexpr unsigned default_reserved = 8;
#else
constexpr unsigned default_reserved = 3;
#endif
unsigned reserved_profile(std::string_view value) {
  if (value.empty()) return default_reserved;
  require(value == "8\n", "invalid dedicated slot profile");
  return 8;
}
unsigned dedicated_slots = default_reserved;
unsigned app_channels = 32;
constexpr unsigned app_end = 31; // zero-based exclusive end, slot 32 monitors
#include "grant_pages.hpp"
bool paid = false;
std::string audience;
struct Leases {
  bool products = false;
  // D1 is read-only migration support. D2 contains the full, bounded
  // positive set, including at most one handover per reserved device.
  bool coordinated = false;
  std::vector<std::string> permitted;
  std::string classes;
  char tier(const std::string& id) const {
    const auto pos=std::find(permitted.begin(),permitted.end(),id)-permitted.begin();
    return size_t(pos)<classes.size()?classes[size_t(pos)]:'u';
  }
  bool accepts(const std::string& id) const {
    const auto& ids = coordinated ? permitted : revoked;
    return products && (std::find(ids.begin(), ids.end(), id) != ids.end()) == coordinated;
  }
  std::vector<std::string> revoked;
  unsigned long long revision{};
  long long issued{};
  std::array<std::string, max_devices> ids;
  std::array<long long, max_devices> ends{};
};
Leases leases;

Leases parse_leases(const std::string& body) {
  Leases result;
  std::istringstream input(body);
  std::string tag, host;
  require((input >> tag >> host >> result.revision >> result.issued) &&
          tag == "FortisWire-v1" && host == audience && result.revision &&
          result.issued > 0 && result.issued < 10000000000LL, "lease header");
  for (std::string number; input >> number;) {
    if (number=="D1" || number=="D2" || number=="D3") {
      result.coordinated = number!="D1";
      if (result.coordinated) {
        for (unsigned i=dedicated_slots; i<app_end; ++i) require(result.ids[i].empty(), "app slot collision");
      }
      result.products=true;
      for (std::string id; input >> id;) {
        // The signed class is observability metadata only. Strip it before
        // the same collision, size and membership checks as D2.
        if (number=="D3") {
          require(id.size()==33 && (id[0]=='p'||id[0]=='f'||id[0]=='u'),"invalid service class");
          result.classes.push_back(id.front());
          id.erase(0,1);
        }
        require(id.size()==32 && id.find_first_not_of("0123456789abcdef")==id.npos, "revocation id");
        if (result.coordinated) {
          require(result.permitted.size()<2*(app_channels-1-dedicated_slots) && !result.accepts(id), "invalid app set");
          result.permitted.push_back(id);
        } else result.revoked.push_back(id);
      }
      break;
    }
    const auto i = integer(number, max_devices) - 1;
    require(result.ids[i].empty() && (input >> result.ids[i] >> result.ends[i]) &&
            digest(result.ids[i]) && result.ends[i] > result.issued &&
            result.ends[i] <= result.issued + 900, "invalid lease");
  }
  return result;
}

// The highest revision adopted by this process. It outlives a cleared
// snapshot, so an older file refused once stays refused.
unsigned long long lease_floor{};

void adopt_leases(const std::string& value) {
  try {
    if (value.empty()) { leases = {}; return; }
    auto next = parse_leases(value);
    require(next.revision >= lease_floor, "lease rollback");
    lease_floor = next.revision;
    leases = std::move(next);
  } catch (const std::runtime_error&) {
    leases = {};
  }
}

void refresh_leases() {
  if (!paid) return;
  std::string value;
  try {
    check_authority();
    value = read_file(lease_file, true);
  } catch (const std::runtime_error&) {
    leases = {};
    return;
  }
  adopt_leases(value);
}

bool product_pool = false;
bool direct(unsigned i) {
  if (i>=32) return product_pool && leases.coordinated && i<app_channels;
  return product_pool && i>=(leases.coordinated ? dedicated_slots : 28u) && i<app_end && read_file(slot_file(i),true).empty();
}
// A restarted worker may still have an unexpired coordinated snapshot on
// disk. Require a newer full grant before accepting any product on it.
unsigned long long startup_revision{};
void remember_checkpoint() {
  if (!product_pool) return;
  const auto raw = read_file(lease_file, true);
  if (raw.empty()) return;
  const auto checkpoint = parse_leases(raw);
  if (checkpoint.coordinated) startup_revision = checkpoint.revision;
}
bool product_fresh(long long now) {
  return leases.products && leases.revision > startup_revision && leases.issued<=now+5 && now<leases.issued+65;
}
// Only a live association in the coordinated (positive-list) pool may
// outlast the admission heartbeat. Measure from signed issue time, never
// from the last packet or a disk reread. A new list replaces the old one.
bool product_continues(long long now, const std::string& id) {
  const bool grace = leases.coordinated && leases.revision > startup_revision &&
                     leases.issued <= now+5 && now < leases.issued+600;
  return (product_fresh(now) || grace) && leases.accepts(id);
}
bool independent(unsigned i) { return !access_key.empty() && i < 31; }

bool listed(unsigned i, const std::string& id, long long now) {
  return i < leases.ends.size() && leases.issued <= now + 5 && now < leases.ends[i] && leases.ids[i] == id;
}

bool permitted(unsigned i, const std::string& id) {
  if (!paid) return true;
  auto now = static_cast<long long>(std::time(nullptr));
  if (independent(i)) return leases.revision && leases.issued <= now+5 && now < leases.issued+65;
  return listed(i,id,now);
}

// A root-owned key descriptor selects exactly one profile. A failed JWT
// must never be retried as an older snapshot.
std::string verified_body(const std::string& packet, std::string pk, long long now) {
  require(!pk.empty() && packet.size() <= (app_channels>32 ? grant_pages::wire_limit : 4096), "lease input");
  if (pk.back() == '\n') pk.pop_back();
  auto hex = [](const std::string& text, unsigned n) {
    require(text.size() == n * 2 && text.find_first_not_of("0123456789abcdef") == text.npos, "lease hex");
    std::vector<unsigned char> bytes(n);
    auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (unsigned i = 0; i < n; ++i) bytes[i] = digit(text[2*i]) * 16 + digit(text[2*i+1]);
    return bytes;
  };
  constexpr std::string_view prefix = "fortisauth-v1 ";
  if (pk.starts_with(prefix)) {
    const auto key = hex(pk.substr(prefix.size()),32);
    long long issued = 0;
    auto verify = [&](std::string_view part) {
      const auto token = fortis::auth::VerifyServiceToken(part,key,"vpn.grants",audience,now);
      require(token && (!issued || issued==token->issued) && token->expires==token->issued+900,
              "service token lifetime");
      issued=token->issued;
      return token->data;
    };
    const bool paged = packet.starts_with("FWP1\n");
    require(!paged || (product_pool && app_channels>32), "expanded app pool required");
    auto body = paged ? grant_pages::assemble(packet,verify) : verify(packet);
    const auto next = parse_leases(body);
    require(next.issued == issued && (!paged || next.coordinated), "checkpoint identity");
    return body;
  }
  require(packet.size() > 129 && packet[128] == '\n', "signature length");
  const auto raw = hex(pk,32), sig = hex(packet.substr(0,128),64);
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
      EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519,nullptr,raw.data(),raw.size()), EVP_PKEY_free);
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
  const auto body = packet.substr(129);
  require(key && ctx && EVP_DigestVerifyInit(ctx.get(),nullptr,nullptr,nullptr,key.get()) == 1 &&
          EVP_DigestVerify(ctx.get(),sig.data(),sig.size(),reinterpret_cast<const unsigned char*>(body.data()),body.size()) == 1,
          "lease signature");
  return body;
}

// Reserve all dedicated slots even if no legacy customer is currently connected.
// The CLI can lower the ceiling or drain the gateway without killing peers.
unsigned app_budget(const std::string& raw) {
  const vpn::point::capacity::Profile profile{app_channels,true};
  // The issuer applies its paid reserve to this smaller pool before
  // opening a free window. Existing leases stay in the signed snapshot.
  const auto target = capacity::constrained(capacity::parse(profile,raw).target(profile),
                                            capacity::current_pressure());
  return target > dedicated_slots ? target-dedicated_slots : 0;
}
template<class CheckPool>
int accept_leases(CheckPool check_pool) {
  alarm(10);
  require(paid, "paid gateway required");
  std::string packet;
  for (char byte; std::cin.get(byte);) {
    require(byte && packet.size() < (app_channels>32 ? grant_pages::wire_limit : 4096), "lease length");
    packet += byte;
  }
  require(std::cin.eof(), "lease input");


  File dir(open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  require(!flock(dir.fd,LOCK_EX), "lease lock");
  check_authority();
  const auto descriptor = authority ? "fortisauth-v1 "+authority->grant : read_file("lease.pub");
  const auto body = verified_body(packet, descriptor, std::time(nullptr));
  const auto next = parse_leases(body);
  const auto prior = read_file(lease_file,true);
  const auto now = static_cast<long long>(std::time(nullptr));
  require(next.issued <= now+5 && next.issued > now-30 &&
          (prior.empty() || parse_leases(prior).revision < next.revision), "stale snapshot");
  std::string reply = "ok leases";
  if (next.coordinated) {
    require(product_pool, "app pool not provisioned");
    check_pool();
    for (unsigned i=dedicated_slots;i<app_end;++i)
      require(read_file(slot_file(i),true).empty(), "dedicated pin in app pool");
    reply += " " + std::to_string(app_budget(read_file("capacity.v1",true)));
  }
  publish(dir.fd,lease_file,body);
  std::cout << reply << std::endl;
  return 0;
}
