#include "trial_receipt.hpp"
#include "local_routes.hpp"
// Accounting under forced backpressure on the managed gateway path. A local
// datagram socket stands in for the kernel session descriptor, so a refused
// write is reproducible without the driver. Record protection is not tested here.
#include "point_worker.hpp"
#include "device_admission.hpp"
#include "fixture.hpp"
#include <vector>

using namespace vpn;
using namespace vpn::point;
using Scratch = std::array<unsigned char, 16384>;
namespace registry {
std::vector<unsigned char> admission_key, access_key;
std::string audience = "192.0.2.1";
std::array<std::string, max_devices> loaded;
}
#include "gateway_association.hpp"

struct Datagrams {
  int fd[2]{};
  explicit Datagrams(int send_buffer = 0) {
    require(!socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, fd), "socket pair");
    if (send_buffer)
      require(!setsockopt(fd[1], SOL_SOCKET, SO_SNDBUF, &send_buffer, sizeof send_buffer), "send buffer");
  }
  ~Datagrams() { close(fd[0]); close(fd[1]); }
  // Count and discard everything queued for the far end.
  size_t drain(size_t expected_size = 0) const {
    Byte bytes[2048];
    size_t count = 0;
    for (;;) {
      const auto n = read(fd[0], bytes, sizeof bytes);
      if (n < 0) break;
      require(!expected_size || size_t(n) == expected_size, "queued datagram size");
      ++count;
    }
    return count;
  }
};

static const PathCounters& now_counted() { return path_counters; }

// Endpoint outcomes. A refused data record is a drop that spends a sequence.
// A refused control record ends the endpoint.
static void endpoint_outcomes() {
  Credentials client("client", device_suites(), BufferMode::compact, fortiswire::Profile::internet);
  Datagrams session(1);
  Credentials gateway("server", device_suites(), BufferMode::compact, fortiswire::Profile::internet,
                      "ca.pem", nullptr, session.fd[1]);
  Pair pair(client, gateway);
  require(pair.establish() && pair.server.data_suite() == experimental::data_cipher, "managed records");
  require(pair.server.bind_gateway(session.fd[1]), "fixture descriptor");
  path_counters = {};
  transport_metrics = {};
  std::array<Byte, 1400> record{};
  record[0] = 1;
  const auto before = pair.server.writes_left();
  uint64_t delivered = 0, dropped = 0;
  for (int i = 0; i < 4096 && dropped < 8; ++i) {
    const auto outcome = pair.server.send(record);
    require(outcome != Sent::failed, "data record ended the endpoint");
    ++(outcome == Sent::delivered ? delivered : dropped);
  }
  require(delivered && dropped == 8, "backpressure not reached");
  require(pair.server.write(record) && pair.server.ready(), "tolerated drop retired the endpoint");
  ++dropped;
  const auto& c = now_counted();
  require(before - pair.server.writes_left() == delivered + dropped, "sequence budget");
  require(c.sequences == delivered + dropped && c.send_calls == c.sequences, "consumed sequences");
  require(c.records_sent == delivered && c.records_sent_bytes == delivered * record.size() &&
          c.send_dropped == dropped && !c.send_failed, "delivered and dropped records");
  require(transport_metrics.sent == delivered && transport_metrics.dropped == dropped &&
          transport_metrics.tx_bytes == delivered * record.size(), "operator transport counters");
  require(session.drain(record.size()) == delivered, "datagrams on the descriptor");
  // Refill, then try a control message. It may not be silently lost.
  while (pair.server.send(record) == Sent::delivered) {}
  constexpr Byte control[8]{2, 1};
  require(pair.server.send(control) == Sent::failed && !pair.server.ready() &&
          now_counted().send_failed == 1 && !now_counted().controls_sent, "refused control");
  require(!pair.server.write(record), "retired endpoint wrote again");
}

// The gateway association under a full descriptor and a full adapter.
static void association_accounting() {
  Link link;
  Datagrams session(1), tun, sink(1);
  Credentials client_keys("client", device_suites(), BufferMode::compact, fortiswire::Profile::internet);
  Credentials keys("server", device_suites(), BufferMode::compact, fortiswire::Profile::internet,
                   "ca.pem", nullptr, session.fd[1]);
  PeerCertificate pin("client.pem");
  Endpoint client(client_keys, link.a, false);
  const int outer = link.b.fd();
  Association remote(std::move(link.b), keys, 1);
  Scratch scratch{};
  for (int i = 0; i < 400 && !(remote.state && client.ready()); ++i) {
    require(client.step() || client.ready(), "client handshake");
    pollfd f[]{{link.a.fd(), POLLIN, 0}, {outer, POLLIN, 0}};
    poll(f, 2, 5);
    remote.advance(POLLIN, pin, scratch, -1, true, session.fd[1]);
  }
  require(remote.state && remote.ep.data_suite() == experimental::data_cipher, "association handshake");
  // Play the client's control channel in the clear on the descriptor's far end.
  PointState peer(false, Time::now());
  Assignment assigned(false, 0);
  bool ready = false;
  for (int i = 0; i < 200 && !ready; ++i) {
    std::array<Byte, 8> control{};
    const auto message = peer.message();
    std::copy(message.begin(), message.end(), control.begin());
    control.back() = assigned.slot();
    require(write(session.fd[0], control.data(), control.size()) == 8, "client control");
    if (remote.advance(POLLIN, pin, scratch, -1, true, session.fd[1])) remote.control(Time::now());
    for (;;) {
      std::array<Byte, 16> reply{};
      if (read(session.fd[0], reply.data(), reply.size()) != 8) break;
      require(assigned.observe(reply[7], false), "assigned slot");
      const auto event = peer.observe(Bytes(reply).first(7), Time::now());
      require(event != PointState::Event::stop, "gateway closed");
      if (event == PointState::Event::configure) require(peer.grant(), "client grant");
      ready |= event == PointState::Event::ready;
    }
  }
  require(ready && remote.state->active(), "association activation");
  session.drain();

  // Outbound. More packets than the descriptor accepts. First without the
  // gate, to check the accounting of every packet read.
  pressure_gate = false;
  Pool pool;
  constexpr size_t size = 1200, offered = 48;
  synthetic(pool, 0, size, Route{{1, 1, 1, 1}, {192, 0, 2, 1}});
  for (size_t i = 0; i < offered; ++i)
    require(write(tun.fd[0], pool.writable(0).data(), size) == ssize_t(size), "adapter enqueue");
  path_counters = {};
  const auto before = remote.ep.writes_left();
  for (size_t turn = 0; turn < offered; ++turn) remote.transmit(tun.fd[1], scratch, true, false, 4);
  auto c = now_counted();
  const auto on_wire = session.drain(single_header + size);
  require(c.inner_read == offered && c.inner_read_bytes == offered * size && !c.out_denied, "adapter packets");
  require(c.sequences == offered && before - remote.ep.writes_left() == offered, "spent sequences");
  require(c.send_dropped && c.records_sent + c.send_dropped == offered && !c.send_failed, "drop accounting");
  require(on_wire == c.records_sent, "delivered records differ from the descriptor");
  require(remote.ep.ready() && remote.state->valid(Time::now()), "pressure ended the association");
  require(c.turn[4] == offered / 4 && c.adapter_empty == offered - offered / 4, "turn sizes");

  // With the gate, one turn stops at the first refused send and leaves the
  // rest in the adapter, so no further sequence is spent on a full socket.
  pressure_gate = true;
  remote.blocked = false;
  for (size_t i = 0; i < 16; ++i)
    require(write(tun.fd[0], pool.writable(0).data(), size) == ssize_t(size), "adapter enqueue");
  path_counters = {};
  for (int turn = 0; turn < 8 && !remote.blocked; ++turn) remote.transmit(tun.fd[1], scratch, true, false, 4);
  c = now_counted();
  require(remote.blocked && c.send_dropped == 1 && c.inner_read < 16 && c.sequences == c.inner_read,
          "gate did not stop at the first refused send");
  const auto spent = c.sequences;
  remote.transmit(tun.fd[1], scratch, true, false, 4);
  require(now_counted().sequences == spent && now_counted().adapter_reads == c.adapter_reads,
          "a blocked slot read its adapter");
  remote.blocked = false;
  session.drain();
  for (Byte rest[2048]; read(tun.fd[1], rest, sizeof rest) > 0;) {}

  // Inbound. More records than the adapter accepts.
  constexpr size_t inbound = 32;
  alignas(16) std::array<Byte, 16 + max_packet> frame{};
  synthetic(pool, 1, size, Route{{192, 0, 2, 1}, {1, 1, 1, 1}});
  std::copy_n(pool.writable(1).begin(), size, frame.begin() + single_header);
  const auto record = encode_single_in_place(std::span(frame).first(single_header + size),
                                             Route{{192, 0, 2, 1}, {1, 1, 1, 1}});
  require(!record.empty(), "inbound record");
  path_counters = {};
  for (size_t i = 0; i < inbound; ++i) {
    require(write(session.fd[0], record.data(), record.size()) == ssize_t(record.size()), "inbound enqueue");
    require(!remote.advance(POLLIN, pin, scratch, sink.fd[1], true, session.fd[1]), "unexpected activation");
    session.drain();
  }
  c = now_counted();
  const auto accepted = sink.drain(size);
  require(c.records_received == inbound && c.receive_calls == inbound && !c.receive_rejected, "received records");
  require(c.adapter_drops && c.delivered + c.adapter_drops == inbound && c.deliver_calls == inbound,
          "adapter drop accounting");
  require(accepted == c.delivered && c.delivered_bytes == accepted * size, "delivered packets differ from the adapter");
  // An empty descriptor is idle, not a rejected record.
  require(!remote.advance(POLLIN, pin, scratch, sink.fd[1], true, session.fd[1]) && remote.ep.idle() &&
          now_counted().receive_empty == 1, "idle read");

  // Receive drain. The scalar default takes one record per wakeup whatever
  // is queued. The opt-in budget grows only across immediate wakeups, keeps
  // order, treats a refused packet on its own and stops at an empty read.
  Datagrams wide;
  constexpr size_t queued = 21, denied_at = 9;
  auto enqueue = [&](size_t index) {
    const bool denied = index == denied_at;
    const Route route{{192, 0, 2, 1}, {Byte(denied ? 10 : 1), 1, 1, 1}};
    synthetic(pool, 1, size, route);
    pool.writable(1)[30] = Byte(index);
    std::copy_n(pool.writable(1).begin(), size, frame.begin() + single_header);
    frame[0] = 1; frame[1] = 1;
    write16(frame, 2, 0);
    write16(frame, 4, size);
    require(write(session.fd[0], frame.data(), single_header + size) == ssize_t(single_header + size), "queue record");
  };
  for (size_t i = 0; i < queued; ++i) enqueue(i);
  path_counters = {};
  require(remote.receive.maximum == 4, "default gateway receive budget");
  remote.receive = ReceiveDrain(1);
  require(remote.receive.maximum == 1 && remote.drain(POLLIN, pin, scratch, wide.fd[1], true, true) == 1 &&
          remote.drain(POLLIN, pin, scratch, wide.fd[1], true, true) == 1 &&
          now_counted().receive_calls == 2 && !now_counted().receive_empty, "scalar drain read ahead");
  remote.receive = ReceiveDrain(8);
  // A wakeup that had to wait never raises the budget.
  require(remote.drain(POLLIN, pin, scratch, wide.fd[1], true, false) == 1 &&
          remote.drain(POLLIN, pin, scratch, wide.fd[1], true, false) == 1, "budget grew without a backlog");
  size_t steps[] = {2, 4, 8, 3, 0};
  for (auto expected : steps)
    require(remote.drain(POLLIN, pin, scratch, wide.fd[1], true, true) == expected, "drain budget");
  c = now_counted();
  require(c.records_received == queued && c.receive_empty == 2 && c.receive_calls == queued + 2 &&
          c.in_denied == 1 && c.delivered == queued - 1 && remote.receive.limit == 1, "drain accounting");
  for (size_t i = 0; i < queued; ++i) {
    if (i == denied_at) continue;
    Byte bytes[2048];
    require(read(wide.fd[0], bytes, sizeof bytes) == ssize_t(size) && bytes[30] == Byte(i), "drain order");
  }
  require(remote.ep.ready() && remote.state->valid(Time::now()), "drain ended the association");
}

// A burst that arrives while the worker is held up must wait in the socket.
static size_t burst_kept(bool widen) {
  lab::Link link;
  int before = 0, after = 0, larger = 0;
  socklen_t size = sizeof before;
  auto limit = [&](int& value) {
    require(!getsockopt(link.b.fd(), SOL_SOCKET, SO_RCVBUF, &value, &size), "receive limit");
  };
  limit(before);
  if (widen) widen_receive(link.b.fd());
  limit(after);
  require(widen ? after > before : after == before, "receive queue size");
  std::array<Byte, 1447> record{};
  for (int i = 0; i < 300; ++i)
    require(send(link.a.fd(), record.data(), record.size(), 0) == ssize_t(record.size()), "burst");
  size_t kept = 0;
  while (recv(link.b.fd(), record.data(), record.size(), MSG_DONTWAIT) > 0) ++kept;
  // A queue that is already larger is left alone.
  if (widen) {
    const int configured = session_receive_buffer;
    session_receive_buffer = configured / 4;
    widen_receive(link.b.fd());
    session_receive_buffer = configured;
    limit(larger);
    require(larger == after, "receive queue shrank");
  }
  return kept;
}
static void receive_queue() {
  const auto kept = burst_kept(false), widened = burst_kept(true);
  std::printf("burst of 300 full records: %zu kept by default, %zu with the session queue\n", kept, widened);
  // Older kernels cap an unprivileged request at 208 KiB, doubled to 416 KiB.
  require(widened > kept, "session queue keeps more of a burst");
  const int configured = std::exchange(session_receive_buffer, 0);
  lab::Link link;
  int before = 0, after = 0;
  socklen_t size = sizeof before;
  getsockopt(link.a.fd(), SOL_SOCKET, SO_RCVBUF, &before, &size);
  widen_receive(link.a.fd());
  getsockopt(link.a.fd(), SOL_SOCKET, SO_RCVBUF, &after, &size);
  require(before && before == after, "off switch");
  session_receive_buffer = configured;
}

int main() {
  alarm(60);
  receive_queue();
  if (!experimental::hardware_available()) {
    std::puts("SKIPPED: managed records need AES acceleration on this host");
    return 77;
  }
  endpoint_outcomes();
  association_accounting();
  std::puts("delivered, dropped and consumed records stay distinct under descriptor and adapter pressure");
}
