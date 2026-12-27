// Linux only. A device that changes network under a running gateway: Wi-Fi
// drops and returns, the phone flaps between uplinks, disappears, comes
// back, or is revoked. See gateway_fixture.hpp for what is real and what is
// stood in for.
#include "gateway_fixture.hpp"

namespace {
// Revocation against the daemon's own loop in its own process, as deployed.
void revoked_under_the_daemon_loop() {
  remove_marker("revoked-1");
  remove_marker("revoked-2");
  const auto keys = device("client"), other = device("alternate");
  Gateway gateway({{"127.0.0.2,127.0.0.3", "client.pem"}, {"127.0.0.2", "alternate.pem"}},
                  fortiswire::Profile::internet, true);
  Client phone(keys, "127.0.0.2", gateway.address(0)), neighbour(other, "127.0.0.2", gateway.address(1));
  expect(connect(phone) && connect(neighbour) && phone.pinned && phone.assignment.slot() == 1 &&
         neighbour.assignment.slot() == 2, "two devices behind one address under the daemon loop");
  expect(phone.send(1) && neighbour.send(2) && run([&] { return gateway.got(1, 0) && gateway.got(2, 1); }) &&
         !gateway.got(2, 0) && !gateway.got(1, 1), "each slot delivers to its own adapter");
  // The address changes without a handshake, then returns.
  phone.use("127.0.0.3");
  expect(phone.send(3), "send from the new address");
  settle();
  expect(!gateway.got(3), "the daemon loop accepted a record from an address without a handshake");
  phone.use("127.0.0.2");
  expect(phone.send(4) && run([&] { return gateway.got(4); }) && !gateway.got(3) && phone.active(),
         "the flow did not continue after the address returned");
  // A steady flow, then the operator revokes slot 1.
  uint16_t marker = 100;
  auto flow = [&] {
    if (phone.active()) phone.send(marker);
    neighbour.send(uint16_t(marker + 10000));
    ++marker;
  };
  for (int i = 0; i < 20; ++i) {
    flow();
    settle(5ms);
  }
  expect(run([&] { return gateway.got(119); }), "steady flow before revocation");
  touch("revoked-1");
  const auto revoked_at = Time::now();
  auto last_delivery = revoked_at;
  size_t delivered = gateway.seen[0].size();
  while (Time::now() < revoked_at + 1500ms) {
    flow();
    settle(5ms);
    if (gateway.seen[0].size() != delivered) {
      delivered = gateway.seen[0].size();
      last_delivery = Time::now();
    }
  }
  const auto stopped_after = std::chrono::duration_cast<std::chrono::milliseconds>(last_delivery - revoked_at).count();
  // The loop rereads the registry every 200 ms. The rest is allowance for a slow machine.
  expect(stopped_after <= 600, "a revoked session kept forwarding beyond the registry interval");
  expect(phone.closed, "the revoked client was not told to stop");
  expect(gateway.got(uint16_t(marker - 1 + 10000), 1) && neighbour.active(), "revocation of one slot stopped another");
  // Renewal: a fresh handshake from either approved address gets no answer.
  {
    Client again(keys, "127.0.0.2", gateway.address(0)), cellular(keys, "127.0.0.3", gateway.address(0));
    settle(700ms);
    expect(!again.state && !cellular.state && !again.from_gateway && !cellular.from_gateway,
           "a revoked device was answered at renewal");
    expect(gateway.adapter_requests[0] == 1, "an adapter was requested for a revoked slot");
  }
  // Lifting the marker is the only way back, and it needs a full handshake.
  remove_marker("revoked-1");
  Client restored(keys, "127.0.0.3", gateway.address(0));
  expect(connect(restored) && restored.send(7) && run([&] { return gateway.got(7); }) &&
         gateway.adapter_requests[0] == 2, "admission after the marker was lifted");
  expect(!phone.send(8) || (settle(), !gateway.got(8)), "the revoked session came back with the slot");
  std::printf("daemon loop: revoked session stopped %lld ms after the marker\n", static_cast<long long>(stopped_after));
}

// Wi-Fi drops and returns, then a real handover to cellular.
void wifi_drops_and_returns() {
  const auto keys = device("client"), alternate = device("alternate"), outsider = device("outsider");
  Gateway gateway({{"127.0.0.2,127.0.0.3", "client.pem"}});
  Client wifi(keys, "127.0.0.2", gateway.address());
  expect(connect(wifi) && wifi.pinned && gateway.current() && peer_of(gateway.current()->socket.fd()) == "127.0.0.2",
         "first admission");
  auto* const first = gateway.current();
  wifi.relay();
  const auto before = wifi.wire.size();
  expect(wifi.send(1) && run([&] { return gateway.got(1); }), "flow on the first address");
  const auto record_one = wifi.wire.at(before);

  // The outer address changes under the same session, as after a NAT
  // rebinding or an uplink change the client has not noticed yet.
  wifi.use("127.0.0.3");
  expect(wifi.send(2) && wifi.send(3), "send from the second address");
  settle();
  expect(!gateway.got(2) && !gateway.got(3) && gateway.current() == first && !gateway.candidate(),
         "a record was accepted from an address that had not authenticated");
  // The old address comes back within the session's lifetime.
  wifi.use("127.0.0.2");
  expect(wifi.send(4) && run([&] { return gateway.got(4); }) && gateway.current() == first &&
         gateway.adapter_requests[0] == 1 && !gateway.got(2) && !gateway.got(3),
         "the flow did not continue on the same session after the address returned");
  gateway.inject(ipv4(internet_host, wifi.lease(), 5));
  expect(run([&] { return wifi.got(5); }), "the return direction after the address came back");
  // Replay of an earlier record: from the address it was sent from, and
  // from the other approved address.
  wifi.path->send(record_one);
  wifi.paths.at("127.0.0.3")->send(record_one);
  settle();
  expect(gateway.count(1) == 1 && gateway.current() == first, "a replayed record was delivered again");

  // Now the phone notices and starts over from cellular with a new
  // handshake. Until that one is authenticated the old session carries on.
  Client cellular(keys, "127.0.0.3", gateway.address());
  expect(run([&] { return gateway.candidate() != nullptr; }) && gateway.current() == first,
         "the new handshake did not become a candidate beside the running session");
  expect(wifi.send(6) && run([&] { return gateway.got(6); }), "the running session stopped before its replacement was ready");
  expect(connect(cellular) && gateway.current() != first && peer_of(gateway.current()->socket.fd()) == "127.0.0.3" &&
         gateway.adapter_requests[0] == 1 && cellular.assignment.slot() == 1,
         "handover to the second approved address");
  auto* const second = gateway.current();
  // Old and new address interleaved after the handover.
  for (uint16_t marker = 10; marker < 30; ++marker) {
    auto& sender = marker % 2 ? cellular : wifi;
    sender.send(marker);
    if (marker % 5 == 0) settle(20ms);
  }
  expect(run([&] {
           for (uint16_t marker = 11; marker < 30; marker += 2)
             if (!gateway.got(marker)) return false;
           return true;
         }), "the new session lost packets while the old address kept sending");
  settle();
  for (uint16_t marker = 10; marker < 30; marker += 2)
    expect(!gateway.got(marker), "the replaced session was still accepted");
  // Replay across the change: a record of the old session sent from the
  // new address, and from the old one, is not a record of the new session.
  cellular.path->send(record_one);
  wifi.path->send(record_one);
  for (const auto& datagram : wifi.wire) cellular.path->send(datagram);
  settle();
  expect(gateway.count(1) == 1 && gateway.count(4) == 1 && gateway.count(6) == 1 && gateway.current() == second,
         "a record of the replaced session was accepted by its successor");
  expect(cellular.send(30) && run([&] { return gateway.got(30); }), "the successor did not survive replayed datagrams");
  // Replay inside the new session still fails, in order and after a gap.
  cellular.relay();
  const auto mark = cellular.wire.size();
  expect(cellular.send(31) && cellular.send(32) && run([&] { return gateway.got(32); }), "two records");
  cellular.path->send(cellular.wire.at(mark));
  cellular.path->send(cellular.wire.at(mark + 1));
  cellular.path->send(cellular.wire.at(mark));
  settle();
  expect(gateway.count(31) == 1 && gateway.count(32) == 1, "replay protection after the handover");

  // An address the operator did not approve: no answer at all, for a
  // handshake or for the running session's records.
  Client stranger(keys, "127.0.0.4", gateway.address());
  settle(400ms);
  expect(!stranger.state && !stranger.from_gateway && !gateway.candidate() && gateway.current() == second,
         "an unlisted address was answered");
  cellular.use("127.0.0.4");
  cellular.send(33);
  settle();
  expect(!gateway.got(33), "a record was accepted from an unlisted address");
  cellular.use("127.0.0.3");
  expect(cellular.send(34) && run([&] { return gateway.got(34); }), "flow after the unlisted detour");

  // An approved address is not an approved device. Another certificate of
  // the same name from the same authority, and one with another name, both
  // from the approved second source: neither replaces the session.
  for (auto* wrong : {&alternate, &outsider}) {
    Client intruder(*wrong, "127.0.0.2", gateway.address());
    run([&] { return intruder.failed || intruder.closed; }, 1500ms);
    settle(100ms);
    expect(!intruder.active() && gateway.current() == second && !gateway.candidate(),
           "another device took the slot from an approved address");
    intruder.send(ipv4(lease_route(1).source, internet_host, 35));
    settle(100ms);
    expect(!gateway.got(35), "another device's record was delivered");
  }
  expect(cellular.send(36) && run([&] { return gateway.got(36); }) && gateway.adapter_requests[0] == 1,
         "the session did not survive refused candidates");
  // The gateway's own address is never a client.
  Client self(keys, "127.0.0.1", gateway.address());
  settle(300ms);
  expect(!self.state && gateway.current() == second && !gateway.candidate(), "the gateway's own address was admitted");
}

// The client is gone for longer than the gateway waits, then reconnects.
void disappears_and_reconnects() {
  const auto keys = device("client");
  Gateway gateway({{"127.0.0.2,127.0.0.3", "client.pem"}});
  Client phone(keys, "127.0.0.2", gateway.address());
  expect(connect(phone) && phone.send(1) && run([&] { return gateway.got(1); }), "flow before the outage");
  phone.relay();
  const auto mark = phone.wire.size();
  expect(phone.send(2) && run([&] { return gateway.got(2); }), "a record to replay later");
  const auto old_record = phone.wire.at(mark);
  // Nothing passes in either direction. No socket is closed.
  phone.forwarding = false;
  const auto silent_from = Time::now();
  // Six seconds from the last fresh acknowledgement, which can be up to one
  // control interval of a second older than the start of the silence.
  expect(!run([&] { return !gateway.current(); }, 4s),
         "the gateway gave up on a quiet client before its six-second limit");
  expect(run([&] { return !gateway.current(); }, 3s), "the gateway kept a session without acknowledgements");
  const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(Time::now() - silent_from).count();
  expect(waited >= 4000 && waited <= 7300, "the retry window is not the six seconds the state machine sets");
  expect(!gateway.slots[0].tun, "the adapter outlived the session");
  // The network returns. The old session's records are no longer a session.
  phone.forwarding = true;
  phone.send(3);
  phone.path->send(old_record);
  settle();
  expect(!gateway.got(3) && gateway.count(2) == 1 && !gateway.current() && !gateway.candidate(),
         "a record of an expired session was accepted");
  // A fresh handshake, here from the other approved address.
  Client back(keys, "127.0.0.3", gateway.address());
  expect(connect(back) && back.send(4) && run([&] { return gateway.got(4); }) && gateway.adapter_requests[0] == 2,
         "reconnection with a fresh handshake");
  back.path->send(old_record);
  phone.path->send(old_record);
  phone.send(5);
  settle();
  expect(gateway.count(2) == 1 && !gateway.got(5) && gateway.current(), "the expired session reached its successor");
  gateway.inject(ipv4(internet_host, back.lease(), 6));
  expect(run([&] { return back.got(6); }) && !phone.got(6), "the return direction went to the expired session");
  std::printf("in-process slot: quiet session retired after %lld ms\n", static_cast<long long>(waited));
}

// What a live session may send and receive, at the gateway itself.
void filters_on_a_live_session() {
  const auto keys = device("client");
  Gateway gateway({{"127.0.0.2", "client.pem"}, {"127.0.0.2", "alternate.pem"}});
  Client phone(keys, "127.0.0.2", gateway.address());
  expect(connect(phone) && phone.assignment.slot() == 1, "session without an IPv6 lease");
  const auto lease = phone.lease();
  uint16_t marker = 100;
  std::vector<uint16_t> refused;
  auto refuse = [&](std::vector<Byte> packet) {
    refused.push_back(marker_of(packet));
    expect(phone.send(packet), "the record itself is well formed");
  };
  // Every IPv6 packet, from the lease this slot would hold and from elsewhere.
  for (unsigned next : {17u, 6u, 58u, 0u, 43u, 44u, 59u, 60u})
    for (auto* source : {"fd46:5700:1::1", "2606:4700:4700::1111", "fe80::1"})
      refuse(ipv6(source, "2606:4700:4700::1111", marker++, Byte(next)));
  // IPv4 from a source this session does not hold.
  for (Address4 spoofed : std::array<Address4, 5>{{{192, 0, 2, 3}, {192, 0, 2, 2}, {8, 8, 8, 8}, {10, 0, 0, 1}, {0, 0, 0, 0}}})
    refuse(ipv4(spoofed, internet_host, marker++));
  // Destinations that are not the public internet.
  for (Address4 inside : std::array<Address4, 10>{{{10, 0, 0, 1}, {172, 16, 0, 1}, {192, 168, 1, 1}, {100, 64, 0, 1},
       {169, 254, 169, 254}, {127, 0, 0, 1}, {224, 0, 0, 251}, {255, 255, 255, 255}, {192, 0, 2, 2}, {192, 0, 2, 3}}})
    refuse(ipv4(lease, inside, marker++));
  // Fragments and options.
  for (unsigned field : {0x2000u, 0x0001u, 0x2010u}) {
    auto p = ipv4(lease, internet_host, marker++);
    write16(p, 6, uint16_t(field));
    write16(p, 10, 0);
    write16(p, 10, checksum(Bytes(p).first(20)));
    refuse(p);
  }
  {
    auto p = ipv4(lease, internet_host, marker++);
    p[9] = 1;
    write16(p, 10, 0);
    write16(p, 10, checksum(Bytes(p).first(20)));
    refuse(p);
  }
  // Records that are not one whole packet.
  {
    auto record = record_of(ipv4(lease, internet_host, marker));
    refused.push_back(marker++);
    record[1] = 2;
    expect(phone.ep.write(record), "two-member claim");
    record[1] = 1;
    write16(record, 4, uint16_t(read16(record, 4) - 1));
    refused.push_back(marker);
    expect(phone.ep.write(record), "length claim");
    const Byte unknown[]{7, 1, 0, 0, 0, 0};
    expect(phone.ep.write(unknown), "unknown record type");
  }
  expect(phone.send(1) && run([&] { return gateway.got(1); }), "a valid packet after the refused ones");
  settle(100ms);
  for (auto value : refused) expect(!gateway.got(value), "a refused packet reached the adapter");
  expect(gateway.seen[0].size() == 1 && gateway.seen[1].empty() && gateway.current() && phone.active(),
         "refusals changed the session or leaked to another slot");
  // Toward the client: only public sources for this lease, never IPv6.
  gateway.inject(ipv4({10, 0, 0, 1}, lease, 200));
  gateway.inject(ipv4({169, 254, 169, 254}, lease, 201));
  gateway.inject(ipv4(internet_host, {192, 0, 2, 3}, 202));
  gateway.inject(ipv6("2606:4700:4700::1111", "fd46:5700:1::1", 203));
  gateway.inject(ipv4(internet_host, lease, 204));
  expect(run([&] { return phone.got(204); }), "a valid reply");
  settle(100ms);
  expect(!phone.got(200) && !phone.got(201) && !phone.got(202) && !phone.got(203) && phone.received.size() == 1,
         "a refused packet reached the client");
}

// The same with an IPv6 lease: only the lease is a source.
void ipv6_lease_on_a_live_session() {
  const auto keys = device("client", fortiswire::Profile::dual), single = device("client");
  Gateway gateway({{"127.0.0.2", "client.pem"}}, fortiswire::Profile::dual);
  {
    // A client that did not negotiate the dual profile gets no session at all.
    Client old(single, "127.0.0.2", gateway.address());
    run([&] { return old.failed || old.closed; }, 1500ms);
    settle(100ms);
    expect(!old.active() && !gateway.current() && !gateway.candidate(), "an IPv4-only client on an IPv6 gateway");
  }
  Client phone(keys, "127.0.0.2", gateway.address());
  expect(connect(phone, 8s) && gateway.current() && gateway.current()->dual, "session with an IPv6 lease");
  for (auto* source : {"fd46:5700:2::1", "fd46:5700:1::2", "2606:4700:4700::1001", "fe80::1", "::"})
    phone.send(ipv6(source, "2606:4700:4700::1111", 300));
  for (auto* destination : {"fd46:5700:2::1", "fe80::1", "ff02::1", "::1", "2001:db8::1", "fd00::1"})
    phone.send(ipv6("fd46:5700:1::1", destination, 301));
  for (unsigned next : {0u, 43u, 44u, 59u, 60u})
    phone.send(ipv6("fd46:5700:1::1", "2606:4700:4700::1111", 302, Byte(next)));
  expect(phone.send(ipv6("fd46:5700:1::1", "2606:4700:4700::1111", 303)) && phone.send(304) &&
         run([&] { return gateway.got(303) && gateway.got(304); }), "leased IPv6 and IPv4");
  settle(100ms);
  expect(!gateway.got(300) && !gateway.got(301) && !gateway.got(302) && gateway.seen[0].size() == 2,
         "IPv6 outside the lease reached the adapter");
  gateway.inject(ipv6("2606:4700:4700::1111", "fd46:5700:2::1", 305));
  gateway.inject(ipv6("fe80::1", "fd46:5700:1::1", 306));
  gateway.inject(ipv6("2606:4700:4700::1111", "fd46:5700:1::1", 307));
  expect(run([&] { return phone.got(307); }), "IPv6 reply to the lease");
  settle(100ms);
  expect(!phone.got(305) && !phone.got(306), "IPv6 for another lease reached the client");

  // The same session held to the restricted policy, as a device is between
  // its setup grant and its activation. The grant itself needs the account
  // service to issue, so the flag it would set is set here directly.
  const auto lease = phone.lease();
  const Address4 account{1, 1, 1, 4}, directory{1, 1, 1, 5};
  auto https = [](Address4 source, Address4 destination, uint16_t marker, bool reply = false) {
    auto p = ipv4(source, destination, marker);
    p[9] = 6;
    p[32] = 0x50;
    write16(p, reply ? 20 : 22, 443);
    write16(p, reply ? 22 : 20, 40000);
    write16(p, 10, 0);
    write16(p, 10, checksum(Bytes(p).first(20)));
    return p;
  };
  auto lookup = [&](Address4 resolver, const std::string& name, uint16_t marker) {
    auto p = ipv4(lease, resolver, marker, 28 + 12 + name.size() + 5);
    std::fill(p.begin() + 30, p.end(), Byte(0));
    write16(p, 22, 53);
    write16(p, 30, 0x0100);
    write16(p, 32, 1);
    std::copy(name.begin(), name.end(), p.begin() + 40);
    write16(p, p.size() - 4, 1);
    write16(p, p.size() - 2, 1);
    return p;
  };
  trial::configure(nullptr, nullptr, nullptr);
  gateway.current()->admission.restricted = true;
  phone.send(400);
  phone.send(https(lease, account, 401));
  settle(150ms);
  expect(!gateway.got(400) && !gateway.got(401), "a restricted session forwarded without configured services");
  trial::configure("production", "1.1.1.4", "1.1.1.5");
  phone.send(410);                                                             // ordinary traffic
  phone.send(https(lease, {1, 1, 1, 6}, 411));                                 // HTTPS elsewhere
  phone.send(ipv6("fd46:5700:1::1", "2606:4700:4700::1111", 412));             // the IPv6 lease
  phone.send(lookup({8, 8, 8, 8}, trial::accountName, 413));                   // another resolver
  phone.send(lookup(trial::resolver, std::string("\007example\003com", 12), 414));  // another name
  auto over_tcp = https(lease, trial::resolver, 415);
  write16(over_tcp, 22, 53);
  phone.send(over_tcp);                                                        // DNS over TCP
  expect(phone.send(https(lease, account, 420)) && phone.send(https(lease, directory, 421)) &&
         phone.send(lookup(trial::resolver, trial::accountName, 422)) &&
         run([&] { return gateway.got(420) && gateway.got(421) && gateway.got(422); }),
         "a restricted session lost its pinned services");
  settle(150ms);
  for (uint16_t refused = 410; refused <= 415; ++refused)
    expect(!gateway.got(refused), "a restricted session forwarded beyond its pinned services");
  gateway.inject(ipv4(internet_host, lease, 430));
  gateway.inject(https({1, 1, 1, 6}, lease, 431, true));
  gateway.inject(ipv6("2606:4700:4700::1111", "fd46:5700:1::1", 432));
  gateway.inject(https(account, lease, 433, true));
  expect(run([&] { return phone.got(433); }), "a restricted session lost replies from its pinned services");
  settle(150ms);
  expect(!phone.got(430) && !phone.got(431) && !phone.got(432), "a restricted session delivered other replies");
  // Activation lifts the policy on the same session.
  gateway.current()->admission.restricted = false;
  expect(phone.send(440) && phone.send(ipv6("fd46:5700:1::1", "2606:4700:4700::1111", 441)) &&
         run([&] { return gateway.got(440) && gateway.got(441); }), "an activated session");
  trial::configure(nullptr, nullptr, nullptr);
}

// Markers and registry answers that deny a slot, without a session.
void denial_markers() {
  remove_marker("revoked-3");
  expect(admitted(2), "a slot without a marker");
  touch("revoked-3");
  expect(!admitted(2) && admitted(1) && admitted(3), "a marker file denies exactly its slot");
  remove_marker("revoked-3");
  require(!mkdir("revoked-3", 0700), "test directory");
  expect(!admitted(2), "a directory as the marker");
  remove_marker("revoked-3");
  require(!symlink("nowhere/at/all", "revoked-3"), "test link");
  expect(!admitted(2), "a dangling link as the marker");
  remove_marker("revoked-3");
  require(!symlink("revoked-3", "revoked-3"), "test loop");
  expect(!admitted(2), "a link to itself as the marker");
  remove_marker("revoked-3");
  expect(admitted(2), "the slot after its marker is removed");
  // The registry's tombstone, as the managed gateway reads it.
  const std::string id(64, 'a'), other(63, 'a');
  remove_marker("deny-" + id);
  expect(!registry::denied(id), "a device without a tombstone");
  touch("deny-" + id, "revoked\n");
  expect(registry::denied(id) && !registry::denied(other + "b"), "a tombstone denies exactly its device");
  remove_marker("deny-" + id);
  require(!symlink("nowhere/at/all", ("deny-" + id).c_str()), "test link");
  expect(registry::denied(id), "a dangling link as the tombstone");
  remove_marker("deny-" + id);
  // A lookup that fails for another reason than absence denies.
  expect(registry::denied(std::string(300, 'a')), "an unreadable tombstone name did not deny");
  // A paid gateway lists each device with an end time.
  const auto now = static_cast<long long>(std::time(nullptr));
  registry::paid = true;
  registry::leases = {};
  expect(!registry::permitted(0, id), "a paid slot without a lease snapshot");
  registry::leases.revision = 5;
  registry::leases.issued = now;
  registry::leases.ids[0] = id;
  registry::leases.ends[0] = now + 60;
  expect(registry::permitted(0, id) && !registry::permitted(1, id) && !registry::permitted(0, other + "b"),
         "a lease lists one device on one slot");
  registry::leases.ends[0] = now;
  expect(!registry::permitted(0, id), "a lease at its end time");
  registry::leases.ends[0] = now + 60;
  registry::leases.issued = now + 6;
  expect(!registry::permitted(0, id), "a lease snapshot from the future");
  registry::leases.ids[0].clear();
  registry::leases.issued = now;
  expect(!registry::permitted(0, id), "a withdrawn lease");
  registry::leases = {};
  registry::paid = false;
  expect(registry::permitted(0, id), "an unpaid gateway does not consult leases");
}
// A roaming slot: any address, behind a stateless cookie, one device.
uint64_t cookie_window() {
  return uint64_t(std::chrono::duration_cast<std::chrono::seconds>(Time::now().time_since_epoch()).count() / 10);
}
struct Roaming {
  Credentials keys = device("client");
  Gateway gateway{{{"roam", "client.pem"}, {"roam", "alternate.pem"}}};
  std::unique_ptr<Client> holder, mover;
  std::vector<Byte> cookie_hello;  // a ClientHello carrying a cookie for 127.0.0.3
  uint64_t issued_in = 0;
  Association* held = nullptr;
  Time::time_point replayed_at{};
  uint16_t marker = 1000;

  void gateway_only(std::chrono::milliseconds time) {
    const auto until = Time::now() + time;
    while (Time::now() < until) {
      gateway.turn();
      poll(nullptr, 0, 1);
    }
  }
  bool flows(Client& client) {
    const auto value = marker++;
    return client.send(value) && run([&] { return gateway.got(value); }, 2s);
  }
  bool silent(Client& client) {
    const auto value = marker++;
    client.send(value);
    settle(80ms);
    return !gateway.got(value);
  }

  void moves() {
    expect(gateway.devices[0].allowed.roaming && gateway.slots[0].cookie && gateway.slots[1].cookie,
           "roaming slots listen behind a cookie");
    holder = std::make_unique<Client>(keys, "127.0.0.2", gateway.address());
    expect(connect(*holder) && holder->pinned && peer_of(gateway.current()->socket.fd()) == "127.0.0.2" &&
           holder->wire.size() >= 2 && flows(*holder), "admission from an unlisted address on a roaming slot");
    {
      // The gateway's own address is refused even with a valid cookie.
      Client self(keys, "127.0.0.1", gateway.address());
      settle(400ms);
      expect(!self.state && !gateway.candidate() && self.from_gateway, "the gateway's own address was admitted");
    }
    // A renewal starts on 127.0.0.3. The address changes after the gateway
    // has issued its cookie and before the client's answer leaves.
    auto* const before = gateway.current();
    mover = std::make_unique<Client>(keys, "127.0.0.3", gateway.address());
    mover->turn();
    expect(mover->wire.size() == 1, "first flight");
    mover->hold = true;
    expect(run([&] { return mover->wire.size() >= 2; }), "the cookie did not reach the client");
    cookie_hello = mover->wire[1];
    issued_in = cookie_window();
    expect(!gateway.candidate() && gateway.current() == before, "a cookie request opened a transport");
    mover->use("127.0.0.4");
    mover->release();
    gateway_only(120ms);
    expect(!gateway.candidate() && gateway.current() == before,
           "a cookie issued to one address opened a transport from another");
    expect(flows(*holder), "the running session stopped during a renewal that changed address");
    // The gateway answers the stale cookie with a new one for the new
    // address. An OpenSSL client does not take a second cookie request in
    // one handshake, so this attempt cannot finish: it is never admitted,
    // and the device comes back with a new handshake from where it is now.
    settle(1300ms);
    expect(!mover->state && mover->from_gateway >= 2 && !gateway.candidate() && gateway.current() == before,
           "a handshake that changed address after its cookie was admitted");
    auto renewed = std::make_unique<Client>(keys, "127.0.0.4", gateway.address());
    expect(connect(*renewed) && gateway.current() != before && peer_of(gateway.current()->socket.fd()) == "127.0.0.4" &&
           gateway.adapter_requests[0] == 1, "the renewal did not complete from the address it moved to");
    expect(flows(*renewed) && silent(*holder), "the replaced path was still accepted");
    holder = std::move(renewed);
    held = gateway.current();

    // The cookie from before the move, presented from elsewhere: another
    // address, another port of its own address, and the neighbouring slot
    // from its own address and port.
    Path elsewhere("127.0.0.5", gateway.address()), other_port("127.0.0.3", gateway.address());
    elsewhere.send(cookie_hello);
    other_port.send(cookie_hello);
    settle(150ms);
    expect(!gateway.candidate() && gateway.current() == held, "an old cookie was accepted from another address or port");
    auto& original = *mover->paths.at("127.0.0.3");
    original.aim(gateway.address(1));
    original.send(cookie_hello);
    settle(150ms);
    expect(!gateway.candidate(1) && !gateway.current(1), "a cookie of one slot was accepted by another");
    original.aim(gateway.address(0));

    // A phone flapping between uplinks: every move is a fresh handshake
    // from a new address, in quick succession.
    const char* uplinks[] = {"127.0.0.6", "127.0.0.7", "127.0.0.8"};
    for (int move = 0; move < 9; ++move) {
      const auto* address = uplinks[move % 3];
      auto next = std::make_unique<Client>(keys, address, gateway.address());
      auto* const old = gateway.current();
      expect(connect(*next) && gateway.current() != old && peer_of(gateway.current()->socket.fd()) == address,
             "a rapid move did not complete");
      expect(flows(*next) && silent(*holder), "the path before a rapid move was still accepted");
      holder = std::move(next);
    }
    held = gateway.current();
    expect(gateway.adapter_requests[0] == 1 && gateway.adapter_requests[1] == 0 && !gateway.current(1) &&
           !gateway.candidate(1) && gateway.seen[1].empty() && !gateway.slots[1].tun,
           "moves on one slot left state on another");
    for (const auto& owner : product_owners) require(owner.empty(), "a device slot was recorded as a product owner");

    // The same cookie again from its own address and port, still inside its
    // validity. The cookie is stateless, so this does open a handshake. It
    // proves nothing about the device and cannot finish.
    mover->paths.at("127.0.0.3")->send(cookie_hello);
    expect(run([&] { return gateway.candidate() != nullptr; }, 1s), "a replayed cookie is refused before the handshake");
    replayed_at = Time::now();
    expect(gateway.current() == held && flows(*holder), "a replayed cookie disturbed the running session");
  }

  void expiry() {
    // The handshake the replay opened ends unauthenticated at its deadline.
    expect(run([&] { return !gateway.candidate(); }, std::chrono::duration_cast<std::chrono::milliseconds>(
               replayed_at + 7s - Time::now())), "an unauthenticated handshake outlived its six-second limit");
    expect(gateway.current() == held && gateway.adapter_requests[0] == 1 && flows(*holder),
           "a replayed cookie replaced the session");
    // A cookie is good for the ten-second window it was issued in and the next.
    expect(run([&] { return cookie_window() >= issued_in + 2; }, 21s), "cookie windows");
    mover->paths.at("127.0.0.3")->send(cookie_hello);
    settle(400ms);
    expect(!gateway.candidate() && gateway.current() == held && flows(*holder), "a cookie was accepted after its validity");
  }
};

// The managed registry on disk. Its files must be owned by root, so this
// part runs only as root, in a disposable directory.
void managed_registry() {
  if (geteuid() != 0) {
    std::puts("handover: registry file checks skipped, they need root-owned files in a disposable directory");
    return;
  }
  const auto keys = device("client"), other = device("alternate");
  const auto id = registry::fingerprint(PeerCertificate("client.pem").certificate());
  const auto second = registry::fingerprint(PeerCertificate("alternate.pem").certificate());
  auto pin = [](const char* source, const std::string& digest) {
    std::ifstream in(source);
    std::stringstream text;
    text << in.rdbuf();
    touch("pin-" + digest + ".pem", text.str());
  };
  for (auto* name : {"slot-1", "leases"}) remove_marker(name);
  for (const auto& digest : {id, second}) remove_marker("deny-" + digest);
  pin("client.pem", id);
  pin("alternate.pem", second);
  touch("slot-1", id);
  registry::managed = true;
  registry::paid = false;
  registry::loaded = {};
  auto reload = [] {
    // What a restarted gateway knows: nothing but the files.
    registry::loaded = {};
    registry::leases = {};
    return std::make_unique<Gateway>(std::initializer_list<Gateway::Slot>{{"127.0.0.2,127.0.0.3", nullptr}},
                                     fortiswire::Profile::internet, false, true);
  };
  auto unanswered = [](const Credentials& credentials, Gateway& gateway, const char* source) {
    Client client(credentials, source, gateway.address());
    settle(500ms);
    return !client.state && !client.from_gateway && !gateway.current() && !gateway.candidate();
  };
  auto gateway = reload();
  {
    Client phone(keys, "127.0.0.2", gateway->address());
    expect(connect(phone) && admitted(0) && registry::loaded[0] == id && phone.send(1) &&
           run([&] { return gateway->got(1); }), "a granted device on a managed slot");
    // Revocation writes a tombstone. The running session ends at the next registry check.
    touch("deny-" + id, "revoked\n");
    const auto at = Time::now();
    expect(run([&] { return !gateway->current(); }, 1s) && Time::now() - at <= 450ms && !admitted(0) &&
           registry::active(0).empty(), "a revoked device kept its managed session");
    phone.send(2);
    settle();
    expect(!gateway->got(2) && run([&] { return phone.closed; }, 1s), "a revoked session still forwarded");
    expect(unanswered(keys, *gateway, "127.0.0.2") && unanswered(keys, *gateway, "127.0.0.3"),
           "a revoked device was answered at renewal");
  }
  // The denial is a file: it survives a restart, and a repeated grant of the slot.
  gateway = reload();
  expect(!admitted(0) && unanswered(keys, *gateway, "127.0.0.2"), "a denial did not survive a reload");
  touch("slot-1", id);
  gateway = reload();
  expect(!admitted(0) && registry::denied(id) && unanswered(keys, *gateway, "127.0.0.2"),
         "writing the slot again lifted a denial");
  // The slot itself can go to another device. The revoked one stays out.
  touch("slot-1", second);
  gateway = reload();
  {
    Client replacement(other, "127.0.0.2", gateway->address());
    expect(connect(replacement) && registry::loaded[0] == second && replacement.send(3) &&
           run([&] { return gateway->got(3); }), "the slot's next device");
    Client revoked(keys, "127.0.0.3", gateway->address());
    run([&] { return revoked.failed || revoked.closed; }, 1500ms);
    settle(100ms);
    expect(!revoked.active() && gateway->current() && replacement.send(4) && run([&] { return gateway->got(4); }),
           "the revoked device entered on the next device's grant");
    // A registry that cannot be read keeps no earlier authority.
    touch("slot-1", "not a digest");
    expect(run([&] { return !gateway->current(); }, 1s) && gateway->slots[0].registry_fault && !gateway->slots[0].enabled,
           "an unreadable grant kept its session");
    touch("slot-1", second);
    require(!chmod("slot-1", 0666), "test mode");
    settle(300ms);
    expect(!gateway->slots[0].enabled && unanswered(other, *gateway, "127.0.0.2"), "a grant others can write was honoured");
    require(!chmod("slot-1", 0644), "test mode");
  }
  // A paid gateway: the lease snapshot names the device and an end time.
  registry::paid = true;
  registry::audience = "192.0.2.1";
  gateway = reload();
  expect(unanswered(other, *gateway, "127.0.0.2"), "a paid slot without a lease snapshot");
  const auto now = static_cast<long long>(std::time(nullptr));
  auto snapshot = [&](unsigned revision, const std::string& device_id, long long end) {
    touch("leases", "FortisWire-v1 192.0.2.1 " + std::to_string(revision) + " " + std::to_string(now) + " 1 " +
                    device_id + " " + std::to_string(end) + "\n");
  };
  snapshot(7, id, now + 600);
  settle(300ms);
  expect(unanswered(other, *gateway, "127.0.0.2"), "a lease for another device admitted this one");
  snapshot(8, second, now + 4);
  {
    Client paying(other, "127.0.0.2", gateway->address());
    expect(connect(paying) && paying.send(5) && run([&] { return gateway->got(5); }), "a leased device");
    expect(run([&] { return !gateway->current(); }, 6s) && std::time(nullptr) >= now + 4 && std::time(nullptr) <= now + 5,
           "a session did not end with its lease");
    paying.send(6);
    settle();
    expect(!gateway->got(6) && unanswered(other, *gateway, "127.0.0.3"), "an ended lease still forwarded");
  }
  snapshot(9, second, now + 600);
  {
    Client paying(other, "127.0.0.2", gateway->address());
    expect(connect(paying), "a renewed lease");
    remove_marker("leases");
    expect(run([&] { return !gateway->current(); }, 1s), "a missing lease snapshot kept its session");
    touch("leases", "FortisWire-v1 192.0.2.1 nonsense\n");
    settle(300ms);
    expect(!gateway->current() && unanswered(other, *gateway, "127.0.0.2"), "a malformed lease snapshot admitted a device");
  }
  gateway.reset();
  for (auto* name : {"slot-1", "leases"}) remove_marker(name);
  for (const auto& digest : {id, second}) {
    remove_marker("deny-" + digest);
    remove_marker("pin-" + digest + ".pem");
  }
  registry::managed = false;
  registry::paid = false;
  registry::leases = {};
  registry::loaded = {};
  std::puts("handover: registry tombstone, reload, replacement device and lease end checked as root");
}
}  // namespace

int main() {
  alarm(170);
  std::signal(SIGPIPE, SIG_IGN);
  unsetenv("FW_DUAL_STACK");
  revoked_under_the_daemon_loop();
  denial_markers();
  {
    // The roaming gateway stays up across the other scenarios, so that a
    // cookie it issued early can be shown to expire without a separate wait.
    Roaming roaming;
    roaming.moves();
    wifi_drops_and_returns();
    filters_on_a_live_session();
    ipv6_lease_on_a_live_session();
    disappears_and_reconnects();
    roaming.expiry();
  }
  managed_registry();
  std::printf("handover: %u checks of address changes, outages, replay, revocation and live filters passed\n", checks);
}
