// The agent's resolver rule, on packets alone. It is an address rule: DNS on
// port 53 may only go to, and come from, the one configured resolver. It
// does not read DNS messages and keeps no record of questions asked, and
// the checks below state that as it is.
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>
#include <netinet/in.h>
#include "../agent/dns.hpp"

namespace {
unsigned checks = 0;
void expect(bool ok, const char* what) {
  ++checks;
  if (!ok) throw std::runtime_error(what);
}
using Packet = std::vector<unsigned char>;
using Address = std::array<unsigned char, 4>;
constexpr Address resolver{9, 9, 9, 9}, workload{10, 77, 0, 2}, elsewhere{8, 8, 8, 8};

Packet datagram(Address source, Address destination, unsigned char protocol, unsigned source_port,
                unsigned destination_port, const Packet& payload = {}) {
  Packet p(28 + payload.size());
  p[0] = 0x45;
  p[2] = static_cast<unsigned char>(p.size() >> 8);
  p[3] = static_cast<unsigned char>(p.size());
  p[6] = 0x40;
  p[8] = 64;
  p[9] = protocol;
  std::copy(source.begin(), source.end(), p.begin() + 12);
  std::copy(destination.begin(), destination.end(), p.begin() + 16);
  p[20] = static_cast<unsigned char>(source_port >> 8);
  p[21] = static_cast<unsigned char>(source_port);
  p[22] = static_cast<unsigned char>(destination_port >> 8);
  p[23] = static_cast<unsigned char>(destination_port);
  std::copy(payload.begin(), payload.end(), p.begin() + 28);
  return p;
}
Packet question(const std::string& name, unsigned count = 1) {
  Packet dns{0x12, 0x34, 0x01, 0x00, 0, static_cast<unsigned char>(count), 0, 0, 0, 0, 0, 0};
  for (unsigned i = 0; i < count; ++i) {
    dns.insert(dns.end(), name.begin(), name.end());
    for (unsigned char byte : {0, 0, 1, 0, 1}) dns.push_back(byte);
  }
  return dns;
}
bool configured_with(const char* value) {
  setenv("FORTISWIRE_AGENT_DNS", value, 1);
  try {
    vpn::agent::DnsPolicy policy;
  } catch (const std::invalid_argument&) {
    return false;
  }
  return true;
}

void configuration() {
  unsetenv("FORTISWIRE_AGENT_DNS");
  vpn::agent::DnsPolicy open;
  // No resolver configured: the rule is off and passes everything it is
  // shown, an empty buffer included. Leak protection then rests elsewhere.
  expect(open.permits({}, true) && open.permits({}, false) && open.configured_correctly() &&
         open.permits(datagram(workload, elsewhere, 17, 40000, 53), true), "an unconfigured rule refused a packet");
  for (auto* bad : {"", "nonsense", "9.9.9", "9.9.9.9.9", "9.9.9.256", "::1", "2620:fe::fe", "0.0.0.0", "0.9.9.9",
                    "127.0.0.1", "127.0.0.53", "224.0.0.251", "239.1.1.1", "240.0.0.1", "255.255.255.255",
                    "9.9.9.9 ", "9.9.9.9,8.8.8.8"})
    expect(!configured_with(bad), "unusable resolver accepted");
  // A private resolver inside the tunnel is a normal configuration.
  for (auto* good : {"9.9.9.9", "10.0.0.53", "192.168.1.1", "100.64.0.1", "169.254.0.53", "223.255.255.255", "1.0.0.0"})
    expect(configured_with(good), "usable resolver refused");
}

void addresses() {
  setenv("FORTISWIRE_AGENT_DNS", "9.9.9.9", 1);
  const vpn::agent::DnsPolicy policy;
  for (unsigned char protocol : {6, 17}) {
    // Port 53 goes to the configured resolver and nowhere else, over UDP
    // and over TCP alike.
    expect(policy.permits(datagram(workload, resolver, protocol, 40000, 53), true), "lookup to the resolver");
    for (Address other : std::array<Address, 8>{{{8, 8, 8, 8}, {9, 9, 9, 10}, {9, 9, 8, 9}, {149, 112, 112, 112},
         {10, 77, 0, 1}, {169, 254, 169, 254}, {127, 0, 0, 53}, {224, 0, 0, 251}}}) {
      expect(!policy.permits(datagram(workload, other, protocol, 40000, 53), true), "lookup to another resolver");
      expect(!policy.permits(datagram(other, workload, protocol, 53, 40000), false), "answer from another resolver");
    }
    expect(policy.permits(datagram(resolver, workload, protocol, 53, 40000), false), "answer from the resolver");
    // Each direction looks at one port only: the destination on the way
    // out, the source on the way in.
    expect(policy.permits(datagram(workload, elsewhere, protocol, 53, 40000), true) &&
           policy.permits(datagram(elsewhere, workload, protocol, 40000, 53), false),
           "port 53 on the unchecked side");
    // Only port 53 is DNS to this rule. DNS over TLS, multicast DNS, the
    // alternate port and DNS over HTTPS to any address pass it.
    for (unsigned port : {853u, 5353u, 5053u, 443u, 54u, 52u, 0x3500u, 0x0135u})
      expect(policy.permits(datagram(workload, elsewhere, protocol, 40000, port), true) &&
             policy.permits(datagram(elsewhere, workload, protocol, port, 40000), false), "another port");
  }
  // Other transports are not inspected at all.
  for (unsigned protocol = 0; protocol < 256; ++protocol) {
    if (protocol == 6 || protocol == 17) continue;
    if (!policy.permits(datagram(workload, elsewhere, static_cast<unsigned char>(protocol), 40000, 53), true))
      throw std::runtime_error("another transport refused");
  }
  ++checks;
}

void shapes() {
  setenv("FORTISWIRE_AGENT_DNS", "9.9.9.9", 1);
  const vpn::agent::DnsPolicy policy;
  const auto good = datagram(workload, resolver, 17, 40000, 53, question(std::string("\007example\003com", 12)));
  expect(policy.permits(good, true), "baseline lookup");
  // Truncated: nothing shorter than an IPv4 header, and no TCP or UDP
  // packet without its ports, in either direction and to any address.
  for (size_t size = 0; size < 24; ++size)
    for (bool outbound : {false, true})
      for (const auto* packet : {&good}) {
        Packet cut(packet->begin(), packet->begin() + size);
        if (policy.permits(cut, outbound)) throw std::runtime_error("truncated packet passed");
      }
  ++checks;
  // Not IPv4, or IPv4 with options: refused whatever it carries.
  for (unsigned first : {0x00u, 0x40u, 0x44u, 0x46u, 0x4fu, 0x60u, 0x65u, 0x55u}) {
    auto p = good;
    p[0] = static_cast<unsigned char>(first);
    expect(!policy.permits(p, true) && !policy.permits(p, false), "unexpected IP header passed");
  }
  // Fragments: a later fragment has no ports to check, so all are refused,
  // to the resolver as well. Don't Fragment alone is fine.
  for (unsigned field : {0x2000u, 0x0001u, 0x1fffu, 0x2001u, 0x6000u, 0x00b9u, 0x0100u}) {
    auto p = good;
    p[6] = static_cast<unsigned char>(field >> 8);
    p[7] = static_cast<unsigned char>(field);
    expect(!policy.permits(p, true) && !policy.permits(p, false), "fragment passed");
    auto icmp = p;
    icmp[9] = 1;
    expect(!policy.permits(icmp, true), "fragment of another transport passed");
  }
  for (unsigned field : {0x0000u, 0x4000u, 0x8000u}) {
    auto p = good;
    p[6] = static_cast<unsigned char>(field >> 8);
    p[7] = 0;
    expect(policy.permits(p, true), "unfragmented lookup refused");
  }
}

// The message itself is never parsed. Everything below is addressed to the
// configured resolver and passes; the same bytes to any other address are
// refused by the address rule alone. A resolver that is reachable through
// the tunnel therefore has to be robust on its own.
void messages() {
  setenv("FORTISWIRE_AGENT_DNS", "9.9.9.9", 1);
  const vpn::agent::DnsPolicy policy;
  const std::string name("\007example\003com", 12);
  std::vector<Packet> bodies;
  bodies.push_back({});                                   // no message at all
  bodies.push_back({0x12});                               // one byte
  bodies.push_back(Packet(11, 0xff));                     // shorter than a header
  bodies.push_back(question(name, 2));                    // two questions
  bodies.push_back(question(name, 40));                   // many questions
  auto claimed = question(name);
  claimed[5] = 9;                                         // count without the questions
  bodies.push_back(claimed);
  auto cut = question(name);
  cut.resize(cut.size() - 7);                             // truncated inside the name
  bodies.push_back(cut);
  Packet loop{0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0, 0xc0, 12, 0, 1, 0, 1};   // pointer to itself
  bodies.push_back(loop);
  Packet pair{0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0, 0xc0, 14, 0xc0, 12, 0, 1, 0, 1};  // two-step loop
  bodies.push_back(pair);
  Packet beyond{0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 0, 1, 0, 1};  // pointer past the end
  bodies.push_back(beyond);
  Packet label{0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0, 63, 'a'};                // label longer than the data
  bodies.push_back(label);
  bodies.push_back(Packet(1392, 0x41));                   // the largest that fits a 1420-byte packet
  bodies.push_back(Packet(4096, 0x41));                   // larger than any tunnel packet
  unsigned passed = 0;
  for (const auto& body : bodies)
    for (unsigned char protocol : {6, 17}) {
      if (!policy.permits(datagram(workload, resolver, protocol, 40000, 53, body), true) ||
          !policy.permits(datagram(resolver, workload, protocol, 53, 40000, body), false))
        throw std::runtime_error("the rule read a DNS message");
      if (policy.permits(datagram(workload, elsewhere, protocol, 40000, 53, body), true) ||
          policy.permits(datagram(elsewhere, workload, protocol, 53, 40000, body), false))
        throw std::runtime_error("a malformed message reached another resolver");
      ++passed;
    }
  checks += passed;
  // No pending-question state: an answer nobody asked for, an answer to
  // another port, with another identifier or for another name all pass when
  // they come from the resolver's port 53, and repeat without limit.
  auto unsolicited = question(name);
  unsolicited[2] = 0x81;
  unsolicited[3] = 0x80;
  for (unsigned port : {40000u, 40001u, 1u, 65535u})
    for (unsigned id : {0x1234u, 0x4321u}) {
      unsolicited[0] = static_cast<unsigned char>(id >> 8);
      for (int repeat = 0; repeat < 3; ++repeat)
        expect(policy.permits(datagram(resolver, workload, 17, 53, port, unsolicited), false),
               "the rule matched an answer to a question");
    }
  expect(policy.permits(datagram(resolver, workload, 17, 53, 40000, question(std::string("\005other\003net", 10))), false),
         "the rule compared an answer's name");
  // The IP length field is not compared with the bytes actually present.
  auto mismatch = datagram(workload, resolver, 17, 40000, 53, question(name));
  mismatch[2] = 0xff;
  mismatch[3] = 0xff;
  expect(policy.permits(mismatch, true), "the rule checked the IP length");
}
}  // namespace

int main() {
  configuration();
  addresses();
  shapes();
  messages();
  std::printf("agent resolver rule: %u checks of configuration, addresses, fragments and unparsed messages passed\n", checks);
}
