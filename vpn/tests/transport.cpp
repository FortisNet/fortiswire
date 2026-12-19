#include "exit_route.hpp"
#include "session.hpp"
#include "point_state.hpp"
#include "path_quality.hpp"
#include "point_lease.hpp"
#include "standby_cadence.hpp"
#include "fixture.hpp"
#include <cstdio>
using namespace vpn;
using namespace vpn::lab;
namespace {
void cipher_policy_tests(Bytes payload) {
  using fortiswire::Profile;
  static_assert(x86_gcm_hardware(0x02000002).accelerated());
  static_assert(!x86_gcm_hardware(0x02000000).accelerated());
  static_assert(!x86_gcm_hardware(0x00000002).accelerated());
  static_assert(!x86_gcm_hardware(0xfdfffffd).accelerated());
  for (bool known : {false, true})
    for (bool aes : {false, true})
      for (bool multiply : {false, true})
        require(device_suites({aes, multiply, known}) ==
                    (known && aes && multiply ? Suite::aes_preferred : Suite::automatic_chacha), "feature policy");
  require(!allows(Suite::aes_preferred, name(Suite::aes256)) &&
              !allows(Suite::aes_preferred, "unapproved") && !allows(Suite::chacha, name(Suite::aes128)),
          "cipher allowlist");
  std::array<Byte, 16384> scratch{};
  for (auto profile : {Profile::supervised, Profile::point, Profile::pool, Profile::internet, Profile::dual}) {
    for (bool client_fast : {false, true}) {
      for (bool server_fast : {false, true}) {
        Credentials client("client", device_suites({client_fast, client_fast, true}), BufferMode::compact, profile);
        Credentials server("server", device_suites({server_fast, server_fast, true}), BufferMode::compact, profile);
        Pair pair(client, server);
        auto expected = name(client_fast && server_fast ? Suite::aes128 : Suite::chacha);
        require(pair.client.negotiated_suite().empty() && pair.establish() &&
                    pair.client.negotiated_suite() == expected && pair.server.negotiated_suite() == expected,
                "DTLS cipher matrix");
        require(pair.client.write(payload) && pair.link.b.readable(100) &&
                    std::ranges::equal(pair.server.read(scratch), payload) &&
                    pair.server.write(payload) && pair.link.a.readable(100) &&
                    std::ranges::equal(pair.client.read(scratch), payload), "bidirectional DTLS record");
      }
    }
  }
  Credentials local("client", device_suites()), peer("server", device_suites());
  Pair native(local, peer);
  require(native.establish() && native.client.negotiated_suite() ==
              name(detect_gcm_hardware().accelerated() ? Suite::aes128 : Suite::chacha), "host preference");
  Credentials accelerated("client", Suite::aes_preferred), fixed("server", Suite::aes256);
  require(!Pair(accelerated, fixed).establish(), "lab AES-256 rejected");
  Credentials software("server", Suite::chacha), legacy("client", Suite::aes128);
  require(!Pair(legacy, software).establish(), "no AES retry for software profile");
  Credentials fast_server("server", Suite::aes_preferred);
  Pair aes(accelerated, fast_server), chacha(accelerated, software);
  require(aes.establish() && chacha.establish() && !aes.client.same_association(chacha.client),
          "suite changes require fresh admission");
  std::printf("20 DTLS policy combinations passed, local suite %s\n", native.client.negotiated_suite().data());
}

void exit_tests() {
  using namespace vpn::point;
  Pool packets;
  auto allowed = [&](Route inner, bool outbound) {
    synthetic(packets, 0, 64, inner);
    auto route = outbound ? forward : reverse;
    auto packet = Bytes(packets.writable(0)).first(64);
    require(!exit_route(route, packet.first(27), outbound), "truncated exit");
    return exit_route(route, packet, outbound);
  };
  std::array<Byte, single_header + 48> frame{};
  auto ip6 = std::span(frame).subspan(single_header);
  ip6[0] = 0x60;
  ip6[5] = 8;
  ip6[6] = 17;
  ip6[7] = 64;
  require(inet_pton(AF_INET6, "fd46:5700:1::1", ip6.data() + 8) == 1 &&
          inet_pton(AF_INET6, "2606:4700:4700::1111", ip6.data() + 24) == 1, "v6 fixture");
  ip6[45] = 8;
  ip6[47] = 1;
  require(encode_v6(frame, 1, true).size() == frame.size() && decode_v6(frame, 1, true).size() == 48 &&
          decode_v6(frame, 1, false).empty() && decode_v6(frame, 2, true).empty(), "v6 lease binding");
  for (size_t i = 0; i < frame.size(); ++i)
    require(decode_v6(Bytes(frame).first(i), 1, true).empty(), "v6 truncation");
  for (int offset : {0, 1, 2, 3, 4, 5}) {
    frame[offset] ^= 1;
    require(decode_v6(frame, 1, true).empty(), "v6 invalid framing");
    frame[offset] ^= 1;
  }
  for (int offset : {5, 7, 45, 47}) {
    auto saved = ip6[offset];
    ip6[offset] = 0;
    require(!exit_v6(ip6, 1, true), "v6 invalid header");
    ip6[offset] = saved;
  }
  for (int next : {0, 6, 43, 44, 50, 59, 60}) {
    ip6[6] = Byte(next);
    require(!exit_v6(ip6, 1, true), "v6 extension, fragment or short TCP");
  }
  ip6[6] = 17;
  for (auto addr : {"::1", "::ffff:1.1.1.1", "fe80::1", "fd46:5700:2::1", "ff02::1",
                    "2001:db8::1", "2001::1", "2002::1", "3fff::1"}) {
    require(inet_pton(AF_INET6, addr, ip6.data() + 24) == 1 && !exit_v6(ip6, 1, true), "v6 special address");
  }
  Route web{forward.source, {1, 1, 1, 1}};
  require(allowed(web, true) && allowed({web.destination, web.source}, false), "public exit");
  auto other = lease_route(2).source;
  require(!allowed({other, web.destination}, true) && !allowed({web.destination, other}, false),
          "exit lease spoof");
  for (auto ip : std::array<std::array<Byte, 4>, 8>{{{10,0,0,1}, {100,64,0,1}, {127,0,0,1},
       {169,254,169,254}, {172,31,0,1}, {192,168,1,1}, {203,0,113,1}, {224,0,0,1}}}) {
    require(!allowed({web.source, ip}, true) && !allowed({ip, web.source}, false), "reserved exit");
  }
  std::array<Byte, 41> tcp{};
  for (size_t i = 0; i < tcp.size(); ++i) tcp[i] = Byte(i);
  tcp[9] = 6;
  finish_tcp_checksum(std::span(tcp).first(40));
  require(read16(tcp, 36) == 0xc49d, "even TCP checksum");
  finish_tcp_checksum(tcp);
  require(read16(tcp, 36) == 0x9c9c, "odd TCP checksum");
}
void lease_tests() {
  using namespace vpn::point;
  std::array<bool, 256> used{};
  for (unsigned i = 1; i <= max_devices; ++i) {
    auto route = lease_route(i);
    auto host = route.source.back();
    require(!used[host] && host != 0 && host != 2 && host != 255 && route.destination.back() == 2, "unique lease");
    used[host] = true;
    Assignment client(false, 0), server(true, i);
    require(!server.observe(0, false) && !client.observe(0, true), "unassigned device");
    require(server.observe(0, true) && client.observe(server.slot(), true) &&
            server.observe(client.slot(), false), "lease confirmation");
    const Byte other = i == 1 ? 2 : 1;
    require(!client.observe(other, false) && !server.observe(other, false) &&
            !client.observe(0, false) && !server.observe(255, false) && client.slot() == i, "lease rewriting");
  }
  for (unsigned slot : {0u, unsigned(max_devices) + 1, 255u, 257u}) {
    try {
      (void)lease_route(slot);
      throw std::runtime_error("invalid slot accepted");
    } catch (const std::invalid_argument&) {}
  }
  Pool packets;
  auto packet = synthetic(packets, 0, 100, lease_route(2));
  Buffer wire;
  const std::span<const Packet> one(&packet, 1);
  require(!encode(packets, one, lease_route(1), single, wire).count, "outbound cross-slot spoof");
  auto encoded = encode(packets, one, lease_route(2), single, wire);
  auto record = Bytes(wire).first(encoded.length);
  require(decode(record, lease_route(2)).count == 1 && !decode(record, lease_route(1)).count,
          "inbound cross-slot spoof");
  Assignment client(false, 0);
  require(!client.observe(max_devices + 1, true) && !client.slot(), "bad lease offer");
}
void point_tests() {
  lease_tests();
  using namespace std::chrono_literals;
  using Event = PointState::Event;
  const auto now = Time::now();
  vpn::point::PathQuality path;
  path.observe(17, now);
  require(path.lossPermille() == -1 && path.jitterMs() == -1, "no synthetic initial quality");
  require(path.windowSize() == 1, "new path starts without history");
  path.observe(18, now + 1100ms);
  require(path.lossPermille() == 0 && path.jitterMs() == 100, "heartbeat variation");
  path.observe(20, now + 3s);
  require(path.lossPermille() == 250 && path.jitterMs() == 100, "gap excluded from jitter");
  path.observe(19, now + 3100ms);
  path.observe(19, now + 3300ms);
  path.observe(21, now + 4s);
  require(path.lossPermille() == 0 && path.jitterMs() == 88, "late repair and duplicates");
  path.observe(53, now + 5s);
  path.observe(21, now + 5s);
  require(path.lossPermille() == 969, "large sequence jump and stale sample");
  for (unsigned i = 54; i <= 84; ++i) path.observe(i, now + 5s + std::chrono::seconds(i - 53));
  require(path.lossPermille() == 0, "loss ages out");
  require(path.windowSize() == 32, "bounded control history");
  require(path.steady(), "clean window recovers steady state");
  path.observe(85, now + 37s + 41ms);
  require(!path.steady(), "delay invalidates steady state");
  for (unsigned i = 86; i <= 90; ++i) {
    path.observe(i, now + 37s + 41ms + std::chrono::seconds(i - 85));
    require(path.steady() == (i == 90), "five stable intervals required");
  }
  path.observe(92, now + 44s);
  require(!path.steady(), "missing heartbeat prevents accelerated decision");
  using Cadence = vpn::point::StandbyCadence;
  static_assert(Cadence::interval(true, 0, -1, -1) == 50ms);
  static_assert(Cadence::interval(true, 4, 79, 0) == 125ms);
  static_assert(Cadence::interval(true, 32, 80, 0) == 50ms);
  static_assert(Cadence::interval(true, 32, 120, 31) == 125ms);
  static_assert(Cadence::interval(false, 0, -1, -1) == 250ms);
  static_assert(Cadence::interval(false, 32, 100, 0) == 250ms);
  static_assert(Cadence::skip_early(true, true, 10, 220ms));
  static_assert(!Cadence::skip_early(false, true, 0, 50ms));
  static_assert(!Cadence::skip_early(true, false, 0, 50ms));
  static_assert(!Cadence::skip_early(true, true, -1, 50ms));
  static_assert(!Cadence::skip_early(true, true, 11, 50ms));
  static_assert(!Cadence::skip_early(true, true, 10, 221ms));
  const auto tick = std::chrono::floor<std::chrono::seconds>(now);
  for (int offset = 0; offset < 1000; ++offset) {
    const auto wake = tick + std::chrono::milliseconds(offset);
    require(Cadence::idle_deadline(wake, true, 1s) == tick + 1s &&
            Cadence::idle_deadline(wake, false, 1s) == wake + 1s &&
            Cadence::idle_deadline(wake, true, 250ms) == wake + 250ms &&
            Cadence::idle_deadline(wake, true, 200ms) == wake + 200ms,
            "only ordinary Android sends share a monotonic deadline");
  }
  // A steady gateway samples the latest delivered control each second.
  // Sweep offsets for round trips up to 150 ms and 40 ms early/late ticks.
  // An ACK must still contain a sufficiently recent send for the 1280 ms
  // Android deadline even if the following arrival is 40 ms late.
  for (int rtt = 0; rtt <= 150; ++rtt) {
    for (int drift = -40; drift <= 40; ++drift) {
      const auto arrival = 1s + std::chrono::milliseconds(drift);
      const auto cutoff = arrival - std::chrono::milliseconds(rtt);
      auto sent = Cadence::resume_delay;
      for (unsigned i = 0; i < Cadence::sample_gaps && sent + Cadence::sample_gap <= cutoff; ++i)
        sent += Cadence::sample_gap;
      require(sent <= cutoff && arrival - sent + 1040ms < 1280ms,
              "steady ACK deadline after radio batching");
    }
  }
  vpn::point::StandbyCadence cadence;
  require(!cadence.update(now, false, 32), "disarmed traffic stays at normal cadence");
  require(cadence.update(now, true, 32) && cadence.update(now + 7999ms, true, 32) &&
          !cadence.update(now + 8s, true, 32), "idle boundary");
  require(cadence.update(now + 9s, true, 33) && cadence.update(now + 16s, true, 34) &&
          cadence.update(now + 23s, true, 34), "traffic wakes and extends fast mode");
  require(!cadence.update(now + 24s, false, 35) && cadence.update(now + 35s, true, 35),
          "disarm and rearm clear stale cadence");
  PointState c(false, now), s(true, now);
  require(!c.grant() && !s.grant() && !c.active(), "premature grant");
  require(c.control_interval(now) == 200ms, "initial grant cadence");
  require(!c.refresh_due(now, 1, 0), "no refresh before grant");
  auto one = c.message();
  require(s.observe(one, now) == Event::none && c.observe(one, now) == Event::stop, "role binding");
  auto reply = s.message();
  require(c.observe(reply, now) == Event::configure && c.grant() && !c.grant(), "client approval");
  require(c.observe(reply, now) == Event::none && !c.active(), "duplicate");
  require(s.observe(c.message(), now) == Event::configure && !s.active() && s.grant(), "server approval");
  require(c.observe(s.message(), now) == Event::ready && s.observe(c.message(), now) == Event::ready,
          "both ready");
  require(c.active() && s.active() && c.valid(now + 5s) && !c.valid(now + 6s), "ack deadline");
  require(c.control_interval(now + 2499ms) == 1s && c.control_interval(now + 2500ms) == 250ms,
          "stalled ack probe boundary");
  require(!c.refresh_due(now, 65537, 983039) && c.refresh_due(now, 65536, 0) &&
          c.refresh_due(now, 65537, 983040) && !s.refresh_due(now, 1, 0) &&
          !c.refresh_due(now + 6s, 1, 0), "refresh bounds");
  auto stalled = s.message();
  require(c.observe(stalled, now + 1s) == Event::none && c.observe(stalled, now + 5s) == Event::none &&
              !c.valid(now + 7s), "duplicate does not extend lifetime");
  require(c.control_interval(now + 2s) == 1s && c.control_interval(now + 5s) == 250ms,
          "only fresh ack restores normal cadence");
  require(c.last_ack() == now + 1s, "duplicate must not refresh standby progress");
  auto one_way = c;
  require(one_way.observe(s.message(), now + 3s) == Event::none &&
          one_way.last_ack() == now + 1s, "new heartbeat without ACK progress is not proof of uplink");
  auto bogus = s.message();
  write16(bogus, 5, 65535);
  require(c.observe(bogus, now + 2s) == Event::stop && c.observe({}, now + 2s) == Event::stop,
          "malformed controls");
  {
    PointState client(false,now,true,15), peer(true,now,true);
    for (int i=0;i<1200;++i) {
      auto t=now+std::chrono::seconds(i);
      if (client.observe(peer.message(),t)==Event::configure) require(client.grant(),"grant");
      if (peer.observe(client.message(),t)==Event::configure) require(peer.grant(),"grant");
      if (i<3) continue;
      require(client.refresh_due(t,1048576,i)==(i>=885),"idle adaptive");
      require(client.refresh_due(t,1048576,262144)==(i>=645),"medium adaptive");
      require(client.refresh_due(t,524288,i)==(i>=405),"busy adaptive");
      require(client.refresh_due(t,65536,i) && client.refresh_due(t,1048576,983040),"hard reserve");
    }
    require(!client.valid(now+1200s) && !peer.valid(now+1200s),"extended deadline");
  }
  for (int i = 2; i < 240; ++i) {
    auto t = now + std::chrono::seconds(i);
    require(c.observe(s.message(), t) == Event::none && s.observe(c.message(), t) == Event::none,
            "heartbeat");
    require(c.refresh_due(t, 1000000, 0) == (i >= 210), "refresh timer");
  }
  require(c.observe(s.message(true), now + 239s) == Event::stop && !s.valid(now + 240s), "lease and close");
  Credentials client("client", Suite::aes128), server("server", Suite::aes128);
  Credentials point_client("client", Suite::aes128, BufferMode::compact, fortiswire::Profile::point);
  Credentials point_server("server", Suite::aes128, BufferMode::compact, fortiswire::Profile::point);
  Credentials pool_client("client", Suite::aes128, BufferMode::compact, fortiswire::Profile::pool);
  Credentials pool_server("server", Suite::aes128, BufferMode::compact, fortiswire::Profile::pool);
  Credentials exit_client("client", Suite::aes128, BufferMode::compact, fortiswire::Profile::internet);
  Credentials exit_server("server", Suite::aes128, BufferMode::compact, fortiswire::Profile::internet);
  Credentials dual_client("client", Suite::aes128, BufferMode::compact, fortiswire::Profile::dual);
  Credentials dual_server("server", Suite::aes128, BufferMode::compact, fortiswire::Profile::dual);
  require(!Pair(dual_client, exit_server).establish() && !Pair(exit_client, dual_server).establish(),
          "no silent exit downgrade");
  {
    exit_client.configure_listener(adaptive::configure);
    Pair old(exit_client,exit_server);
    require(old.establish() && !old.client.extended() && !old.server.extended(),"legacy timer");
    exit_server.configure_listener(adaptive::configure);
    Pair updated(exit_client,exit_server);
    require(updated.establish() && updated.client.extended() && updated.server.extended(),"adaptive handshake");
  }
  auto read_key = [](const char* filename) {
    std::unique_ptr<BIO, decltype(&BIO_free)> input(BIO_new_file(filename, "r"), BIO_free);
    require(input != nullptr, "open test key");
    return std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>(
        PEM_read_bio_PrivateKey(input.get(), nullptr, nullptr, nullptr), EVP_PKEY_free);
  };
  auto device = read_key("client.key"), rejected = read_key("alternate.key");
  require(device && rejected, "load supplied keys");
  Credentials supplied("client", Suite::aes128, BufferMode::compact, fortiswire::Profile::internet,
                       "ca.pem", device.get());
  device.reset();
  require(Pair(supplied, exit_server).establish(), "supplied key lifetime");
  bool refused = false;
  try {
    Credentials wrong_key("client", Suite::aes128, BufferMode::compact, fortiswire::Profile::internet,
                          "ca.pem", rejected.get());
  } catch (const std::runtime_error&) { refused = true; }
  require(refused, "mismatched supplied key cannot fall back to disk");
  Pair internet(exit_client, exit_server), wrong_pool(pool_client, exit_server),
       wrong_exit(exit_client, pool_server), wrong_point(point_client, exit_server);
  require(internet.establish() && !wrong_pool.establish() && !wrong_exit.establish() &&
          !wrong_point.establish(), "exit ALPN isolation");
  Pair old_client(point_client, pool_server), old_server(pool_client, point_server), pool(pool_client, pool_server);
  require(!old_client.establish() && !old_server.establish() && pool.establish(), "pool ALPN isolation");
  Pair wrong(client, point_server), reverse_wrong(point_client, server), good(point_client, point_server);
  require(!wrong.establish() && !reverse_wrong.establish() && good.establish(), "separate ALPN");
}
void version_tests() {
  for (bool absent : {false, true}) {
    Credentials client("client", Suite::aes128), server("server", Suite::aes128);
    // Override only the test client's offer before constructing the pair.
    std::unique_ptr<SSL, decltype(&SSL_free)> probe(client.create(), SSL_free);
    constexpr unsigned char unknown[] =
        "\x0c"
        "fortiswire/2";
    require(probe && SSL_CTX_set_alpn_protos(SSL_get_SSL_CTX(probe.get()), absent ? nullptr : unknown,
                                             absent ? 0 : sizeof(unknown) - 1) == 0,
            "test offer");
    Pair rejected(client, server);
    require(!rejected.establish() && !rejected.client.ready() && !rejected.server.ready(), "version downgrade");
  }
  Socket unbound;
  bool rejected = false;
  try {
    auto invalid = Socket::from_local(unbound.fd());
  } catch (const std::runtime_error&) { rejected = true; }
  require(rejected, "unconnected socket");
}
struct Capture {
  Buffer wire{};
  size_t size;
  explicit Capture(Pair& pair) {
    require(pair.link.b.readable(100), "capture timeout");
    int n = recv(pair.link.b.fd(), wire.data(), wire.size(), 0);
    require(n > 0 && n <= 1472, "wire size");
    size = n;
  }
  void deliver(Pair& pair) const {
    require(send(pair.link.a.fd(), wire.data(), size, 0) == ssize_t(size), "inject own test datagram");
    require(pair.link.b.readable(100), "delivery timeout");
  }
};
}  // namespace
int main() {
  exit_tests();
  version_tests();
  point_tests();
  Lifetime life;
  require(!life.valid(life.deadline), "expiry");
  life.remaining = 0;
  require(!life.valid(Time::now()), "counter limit");
  std::array<Byte, 16384> scratch{};
  Pool pool;
  std::array<Packet, 1> q{synthetic(pool, 0, 1429)};
  Buffer record{};
  auto size = encode(pool, q, forward, single, record).length;
  auto payload = Bytes(record).first(size);
  cipher_policy_tests(payload);
  for (auto suite : {Suite::aes128, Suite::aes256, Suite::chacha}) {
    Credentials client("client", suite), server("server", suite), outsider("outsider", suite);
    if (suite == Suite::aes128) {
      Pair delayed(client, server);
      require(delayed.client.step(), "initial flight");
      Capture lost(delayed);
      require(delayed.establish() && delayed.client.write(payload) && delayed.link.b.readable(500) &&
                  std::ranges::equal(delayed.server.read(scratch), payload),
              "handshake retransmission");
      Pair expired(client, server);
      require(expired.client.step(), "deadline flight");
      Capture dropped(expired);
      require(!expired.establish(Time::now() + std::chrono::milliseconds(10)) && !expired.client.step() &&
                  !expired.server.step(),
              "handshake deadline");
    }
    Pair bad(outsider, server);
    require(!bad.establish() && !bad.client.write(payload), "wrong client");
    Pair wrong(client, outsider);
    require(!wrong.establish(), "wrong server");
    Pair pair(client, server);
    require(!pair.client.write(payload), "unauthenticated");
    require(pair.establish(), "handshake");
    require(!pair.client.write(record), "MTU");
    require(pair.client.write(payload), "write");
    Capture first(pair);
    auto modified = first;
    modified.wire[modified.size - 1] ^= 1;
    modified.deliver(pair);
    require(pair.server.read(scratch).empty(), "modified ciphertext");
    require(pair.client.write(payload), "second write");
    Capture second(pair);
    second.deliver(pair);
    require(decode(pair.server.read(scratch), forward).count == 1, "out of order");
    first.deliver(pair);
    require(decode(pair.server.read(scratch), forward).count == 1, "earlier authentic record");
    first.deliver(pair);
    require(pair.server.read(scratch).empty(), "replay");
    require(pair.server.write(payload) && pair.link.a.readable(100) && pair.client.read(scratch).size() == size,
            "reverse");
    Pair renewed(client, server);
    require(renewed.establish(), "fresh handshake");
    first.deliver(renewed);
    require(renewed.server.read(scratch).empty(), "old session");
    require(
        renewed.client.write(payload) && renewed.link.b.readable(100) && renewed.server.read(scratch).size() == size,
        "new session");
    pair.client.retire();
    require(!pair.client.write(payload), "retired");
  }
  for (auto mode : {BufferMode::compact, BufferMode::library}) {
    Credentials client("client", Suite::aes128, mode);
    Credentials server("server", Suite::aes128,
                       mode == BufferMode::compact ? BufferMode::library : BufferMode::compact);
    Pair mixed(client, server);
    require(mixed.establish() && mixed.client.write(payload) && mixed.link.b.readable(100) &&
                std::ranges::equal(mixed.server.read(scratch), payload),
            "mixed buffer policies");
  }
  Credentials c("client", Suite::aes128), s("server", Suite::chacha);
  require(!Pair(c, s).establish(), "no common suite");
  puts("mutual auth, full MTU, tamper, reorder, replay, renewal and cipher checks passed");
}
