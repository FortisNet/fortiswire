// Socket batching on the userspace record path: several datagrams per send
// and receive call. Every datagram must still be judged on its own, arrive
// in order, and leave nothing behind in the batch when the socket is empty.
#include "session.hpp"
#include <cstdio>
#include <vector>
using namespace vpn;
using namespace vpn::lab;

int main() {
#ifndef __linux__
  std::puts("SKIPPED: socket batching is Linux and Android only");
  return 77;
#else
  if (!experimental::hardware_available()) { std::puts("SKIPPED: AEGIS records need AES acceleration"); return 77; }
  Credentials client("client", device_suites()), server("server", device_suites());
  Pair pair(client, server);
  require(pair.establish() && pair.client.data_suite() == experimental::data_cipher, "AEGIS records");
  alignas(16) std::array<Byte, 16384> scratch{};
  auto record = [](unsigned i, size_t size) {
    std::vector<Byte> r(size, Byte(i));
    r[0] = 1;
    return r;
  };
  // Batched receive starts only after the first authenticated record.
  pair.server.socket_batch(8);
  pair.client.socket_batch(8);
  require(pair.server.socket_batching() == 8 && !pair.server.pending(), "batching setting");
  require(pair.client.write(record(0, 32)), "first record");
  require(pair.link.b.readable(1000) && pair.server.read(scratch).size() == 32, "first record received");

  // Eight records of different sizes leave in one call and arrive in order.
  const size_t sizes[8] = {1, 64, 300, 777, 1000, 1400, 1434, 1435};
  const auto before = pair.client.writes_left();
  for (unsigned i = 0; i < 8; ++i) require(pair.client.queue(record(i + 1, sizes[i])), "queue");
  require(before - pair.client.writes_left() == 8, "a queued record did not spend its write");
  require(pair.client.flush() == 8 && pair.client.flush() == 0, "flush");
  require(pair.link.b.readable(1000), "datagrams");
  for (unsigned i = 0; i < 8; ++i) {
    const auto data = pair.server.read(scratch);
    require(data.size() == sizes[i] && (sizes[i] < 2 || data[1] == Byte(i + 1)), "order and content");
    require(pair.server.pending() == 7 - i, "pending count");
  }
  // The batch was full, so the socket may hold more: the next read asks again and finds nothing.
  require(!pair.server.batch_drained(), "a full batch cannot prove the socket empty");
  require(pair.server.read(scratch).empty() && pair.server.idle(), "empty socket");

  // Fewer than asked for: the batch itself proves the socket is empty.
  for (unsigned i = 0; i < 3; ++i) require(pair.client.queue(record(20 + i, 100)), "queue three");
  require(pair.client.flush() == 3 && pair.link.b.readable(1000), "three datagrams");
  for (unsigned i = 0; i < 3; ++i) require(pair.server.read(scratch).size() == 100, "three records");
  require(pair.server.batch_drained() && !pair.server.pending(), "short batch proves the socket empty");

  // A damaged datagram, an oversized one and a replay inside one batch.
  // Capture real ciphertext by reading the server's socket directly.
  require(pair.client.write(record(30, 200)) && pair.client.write(record(31, 200)), "two for capture");
  require(pair.link.b.readable(1000), "capture");
  Byte first[2048], second[2048];
  const auto n1 = recv(pair.link.b.fd(), first, sizeof first, 0);
  const auto n2 = recv(pair.link.b.fd(), second, sizeof second, 0);
  require(n1 == 221 && n2 == 221, "captured ciphertext");
  Byte damaged[2048];
  std::copy_n(second, n2, damaged);
  damaged[40] ^= 1;
  const Byte huge[2000]{0xe1};
  const int raw = pair.link.a.fd();
  require(send(raw, first, size_t(n1), 0) == n1 && send(raw, damaged, size_t(n2), 0) == n2 &&
          send(raw, huge, sizeof huge, 0) == ssize_t(sizeof huge) && send(raw, first, size_t(n1), 0) == n1 &&
          send(raw, second, size_t(n2), 0) == n2, "inject");
  require(pair.link.b.readable(1000), "injected datagrams");
  usleep(20000);
  // Valid, damaged, oversized, replayed, valid. A refused datagram is not an empty socket.
  require(pair.server.read(scratch).size() == 200, "valid datagram");
  require(pair.server.read(scratch).empty() && !pair.server.idle(), "damaged datagram accepted");
  require(pair.server.read(scratch).empty() && !pair.server.idle(), "oversized datagram accepted");
  require(pair.server.read(scratch).empty() && !pair.server.idle(), "replayed datagram accepted");
  const auto last = pair.server.read(scratch);
  require(last.size() == 200 && last[1] == Byte(31), "the datagram after three refused ones");
  require(pair.server.ready() && pair.client.ready(), "a refused datagram ended an endpoint");

  // Scalar and queued sends share one sequence space.
  require(pair.client.write(record(40, 50)) && pair.client.queue(record(41, 50)) && pair.client.flush() == 1 &&
          pair.client.write(record(42, 50)), "mixed sends");
  require(pair.link.b.readable(1000), "mixed");
  usleep(20000);
  for (unsigned i = 0; i < 3; ++i) {
    const auto data = pair.server.read(scratch);
    require(data.size() == 50 && data[1] == Byte(40 + i), "mixed order");
  }
  // UDP_SEGMENT: equal lengths go out as one send and arrive as separate
  // datagrams in order. A shorter last one is allowed. Mixed lengths fall
  // back to one datagram per message without reordering.
  pair.client.socket_batch(8, true);
  for (unsigned i = 0; i < 4; ++i) require(pair.client.queue(record(50 + i, i == 3 ? 700 : 1400)), "queue equal");
  require(pair.client.flush() == 4 && pair.link.b.readable(1000), "segmented send");
  usleep(20000);
  for (unsigned i = 0; i < 4; ++i) {
    const auto data = pair.server.read(scratch);
    require(data.size() == (i == 3 ? 700u : 1400u) && data[1] == Byte(50 + i), "segmented order and boundaries");
  }
  const size_t mixed[4] = {200, 1400, 64, 900};
  for (unsigned i = 0; i < 4; ++i) require(pair.client.queue(record(60 + i, mixed[i])), "queue mixed");
  require(pair.client.flush() == 4 && pair.link.b.readable(1000), "mixed send");
  usleep(20000);
  for (unsigned i = 0; i < 4; ++i) {
    const auto data = pair.server.read(scratch);
    require(data.size() == mixed[i] && data[1] == Byte(60 + i), "mixed order");
  }
  std::puts("socket batching: order, counts, per-datagram rejection, replay, shared sequences and segmentation passed");
#endif
}
