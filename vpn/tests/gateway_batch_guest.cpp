// Driver-level test of the gateway batch interface. Runs as root inside a
// disposable guest whose kernel contains the FortisWire driver. It talks to
// /dev/fortiswire-gateway directly with fixed test keys over loopback UDP.
// No FortisWire worker, credential or network device is involved.
//
// Session A sends to a plain socket (the tap), so the test sees ciphertext and
// can replay, damage and reorder it before passing it to session B.
//
// On a driver without the batch interface the test checks that the probe is
// refused cleanly and that the scalar calls still work, then stops.
#include <arpa/inet.h>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

using Byte = unsigned char;
struct Direction { Byte key[16], nonce[16]; };
struct Install { Direction tx, rx; int32_t fd; uint32_t ms; };
struct Caps { uint32_t version, max_records, max_plain, reserved; };
struct Record { uint16_t length, outcome; uint32_t reserved; };
struct Batch {
  uint32_t version, count, done, reserved;
  Record record[8];
  Byte data[8][1436];
};
enum { delivered, dropped, rejected, empty, failed };
static int request(unsigned long number) { volatile unsigned long v = number; return int(unsigned(v)); }
static const int new_session = request(_IO('F', 0x72)), bind_session = request(_IOW('F', 0x71, Install)),
                 caps_call = request(_IOR('F', 0x73, Caps)), send_call = request(_IOWR('F', 0x74, Batch)),
                 recv_call = request(_IOWR('F', 0x75, Batch));

static void check(bool ok, const char* what) {
  if (ok) return;
  std::printf("GWBATCH-FAIL %s (errno %d)\n", what, errno);
  std::exit(1);
}
static sockaddr_in local(int fd) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  check(!bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a), "bind");
  socklen_t n = sizeof a;
  check(!getsockname(fd, reinterpret_cast<sockaddr*>(&a), &n), "getsockname");
  return a;
}
static Direction direction(Byte seed) {
  Direction d{};
  for (int i = 0; i < 16; ++i) d.key[i] = Byte(seed + i), d.nonce[i] = Byte(seed * 3 + i);
  return d;
}
static void clear(Batch& b, unsigned count) {
  b.version = 1;
  b.count = count;
  b.done = b.reserved = 0;
  for (auto& r : b.record) r.outcome = 0, r.reserved = 0;
}

struct Link {
  int factory, a, b, tap, send_fd, recv_fd;
  sockaddr_in a_addr, b_addr, tap_addr;
  // A seals with `seed` and sends to the tap. B opens with `seed`.
  Link(int factory_fd, Byte seed, uint32_t ms) : factory(factory_fd) {
    a = socket(AF_INET, SOCK_DGRAM, 0);
    b = socket(AF_INET, SOCK_DGRAM, 0);
    tap = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    int big = 8 << 20;
    setsockopt(b, SOL_SOCKET, SO_RCVBUFFORCE, &big, sizeof big);
    a_addr = local(a); b_addr = local(b); tap_addr = local(tap);
    check(!connect(a, reinterpret_cast<sockaddr*>(&tap_addr), sizeof tap_addr), "connect a");
    check(!connect(b, reinterpret_cast<sockaddr*>(&tap_addr), sizeof tap_addr), "connect b");
    send_fd = ioctl(factory, new_session);
    recv_fd = ioctl(factory, new_session);
    check(send_fd >= 0 && recv_fd >= 0, "new session");
    Install sa{direction(seed), direction(Byte(seed + 100)), a, ms};
    Install sb{direction(Byte(seed + 100)), direction(seed), b, ms};
    check(!ioctl(send_fd, bind_session, &sa) && !ioctl(recv_fd, bind_session, &sb), "bind session");
  }
  ~Link() { close(send_fd); close(recv_fd); close(a); close(b); close(tap); }
  std::vector<std::vector<Byte>> captured() {
    std::vector<std::vector<Byte>> out;
    for (;;) {
      pollfd p{tap, POLLIN, 0};
      if (poll(&p, 1, 50) != 1) break;
      std::vector<Byte> d(2048);
      const auto n = recv(tap, d.data(), d.size(), 0);
      if (n <= 0) break;
      d.resize(size_t(n));
      out.push_back(d);
    }
    return out;
  }
  void forward(const std::vector<Byte>& d) {
    check(sendto(tap, d.data(), d.size(), 0, reinterpret_cast<sockaddr*>(&b_addr), sizeof b_addr) == ssize_t(d.size()),
          "forward");
  }
};

int main() {
  const int factory = open("/dev/fortiswire-gateway", O_RDWR | O_CLOEXEC);
  check(factory >= 0, "open gateway device");
  static Batch out, in;
  {
    Link link(factory, 1, 60000);
    Caps caps{};
    if (ioctl(link.send_fd, caps_call, &caps) != 0) {
      // Old driver: the probe must fail with ENOTTY and change nothing.
      check(errno == ENOTTY, "old driver must refuse the probe with ENOTTY");
      clear(out, 1);
      out.record[0].length = 4;
      check(ioctl(link.send_fd, send_call, &out) != 0 && errno == ENOTTY, "old driver accepted a batch");
      const Byte plain[] = {1, 2, 3, 4};
      check(write(link.send_fd, plain, 4) == 4, "scalar write on old driver");
      auto wire = link.captured();
      check(wire.size() == 1 && wire[0].size() == 4 + 21 && wire[0][0] == 0xe1 && wire[0][4] == 0, "scalar record");
      link.forward(wire[0]);
      usleep(20000);
      Byte back[1500];
      check(read(link.recv_fd, back, sizeof back) == 4 && !memcmp(back, plain, 4), "scalar read on old driver");
      std::puts("GWBATCH-OLD-DRIVER probe refused with ENOTTY, scalar calls work");
      return 0;
    }
    check(caps.version == 1 && caps.max_records == 8 && caps.max_plain == 1435 && !caps.reserved, "capabilities");

    // Invalid requests are refused whole and consume nothing.
    auto refused = [&](int call, const char* what) {
      check(ioctl(link.send_fd, call, &out) != 0 && errno == EINVAL, what);
    };
    clear(out, 1); out.record[0].length = 4; out.version = 2; refused(send_call, "wrong version");
    clear(out, 0); refused(send_call, "zero count");
    clear(out, 9); refused(send_call, "count above the maximum");
    clear(out, 1); out.record[0].length = 4; out.reserved = 1; refused(send_call, "reserved header field");
    clear(out, 1); out.record[0].length = 4; out.record[0].reserved = 1; refused(send_call, "reserved record field");
    clear(out, 2); out.record[0].length = 4; out.record[1].length = 0; refused(send_call, "zero length");
    clear(out, 2); out.record[0].length = 4; out.record[1].length = 1436; refused(send_call, "length above the maximum");
    clear(out, 1); out.record[0].length = 4; out.record[0].outcome = 1; refused(send_call, "outcome set by the caller");
    clear(out, 1); out.version = 3; refused(recv_call, "wrong version on receive");
    check(link.captured().empty(), "a refused request sent a datagram");

    // Eight records of different lengths in one call. Sequences 0 to 7, in slot order.
    const uint16_t lengths[8] = {1, 64, 127, 512, 1000, 1400, 1434, 1435};
    clear(out, 8);
    for (unsigned i = 0; i < 8; ++i) {
      out.record[i].length = lengths[i];
      for (unsigned j = 0; j < lengths[i]; ++j) out.data[i][j] = Byte(i * 31 + j);
    }
    check(!ioctl(link.send_fd, send_call, &out) && out.done == 8, "send batch");
    for (auto& r : out.record) check(r.outcome == delivered, "delivered outcome");
    auto wire = link.captured();
    check(wire.size() == 8, "eight datagrams");
    for (unsigned i = 0; i < 8; ++i)
      check(wire[i].size() == size_t(lengths[i]) + 21 && wire[i][0] == 0xe1 && wire[i][1] == 0 && wire[i][2] == 0 &&
            wire[i][3] == 0 && wire[i][4] == i, "sequence and size in slot order");

    // The receiver sees: valid 0, damaged 1, valid 1, replayed 0, truncated 2, valid 2, garbage, valid 3.
    auto damaged = wire[1]; damaged[10] ^= 1;
    auto shortened = wire[2]; shortened.pop_back();
    link.forward(wire[0]); link.forward(damaged); link.forward(wire[1]); link.forward(wire[0]);
    link.forward(shortened); link.forward(wire[2]); link.forward(std::vector<Byte>(10, 7)); link.forward(wire[3]);
    usleep(30000);
    clear(in, 8);
    memset(in.data, 0xaa, sizeof in.data);
    check(!ioctl(link.recv_fd, recv_call, &in) && in.done == 8, "receive batch");
    const int expect_outcome[8] = {delivered, rejected, delivered, rejected, rejected, delivered, rejected, delivered};
    const int source[8] = {0, -1, 1, -1, -1, 2, -1, 3};
    for (unsigned i = 0; i < 8; ++i) {
      check(in.record[i].outcome == expect_outcome[i], "each record judged on its own");
      if (source[i] < 0) {
        check(in.record[i].length == 0, "rejected slot has a length");
        for (unsigned j = 0; j < 1436; ++j) check(in.data[i][j] == 0xaa, "rejected slot was written");
      } else {
        check(in.record[i].length == lengths[source[i]] &&
              !memcmp(in.data[i], out.data[source[i]], lengths[source[i]]), "plaintext differs");
      }
    }
    // The rest, then an empty socket. Empty is always the last processed slot.
    for (unsigned i = 4; i < 8; ++i) link.forward(wire[i]);
    usleep(30000);
    clear(in, 8);
    check(!ioctl(link.recv_fd, recv_call, &in) && in.done == 5 && in.record[4].outcome == empty, "empty ends the batch");
    for (unsigned i = 0; i < 4; ++i)
      check(in.record[i].outcome == delivered && in.record[i].length == lengths[i + 4], "second batch");
    clear(in, 4);
    check(!ioctl(link.recv_fd, recv_call, &in) && in.done == 1 && in.record[0].outcome == empty, "empty socket");
    // A record accepted in an earlier batch is a replay in a later one, and for the scalar read too.
    link.forward(wire[7]); link.forward(wire[5]);
    usleep(30000);
    clear(in, 8);
    check(!ioctl(link.recv_fd, recv_call, &in) && in.done == 3 && in.record[0].outcome == rejected &&
          in.record[1].outcome == rejected && in.record[2].outcome == empty, "replay across batches");
    // Scalar and batch calls share one sequence space and one window.
    const Byte scalar[] = {9, 9, 9};
    check(write(link.send_fd, scalar, 3) == 3, "scalar write after a batch");
    clear(out, 1); out.record[0].length = 2; out.data[0][0] = 5; out.data[0][1] = 6;
    check(!ioctl(link.send_fd, send_call, &out) && out.done == 1, "batch after a scalar write");
    wire = link.captured();
    check(wire.size() == 2 && wire[0][4] == 8 && wire[1][4] == 9, "shared sequence space");
    link.forward(wire[0]); link.forward(wire[1]);
    usleep(30000);
    Byte back[1500];
    check(read(link.recv_fd, back, sizeof back) == 3 && !memcmp(back, scalar, 3), "scalar read of a scalar record");
    clear(in, 2);
    check(!ioctl(link.recv_fd, recv_call, &in) && in.done == 2 && in.record[0].outcome == delivered &&
          in.record[0].length == 2 && in.data[0][0] == 5 && in.record[1].outcome == empty, "batch read of a batch record");
    std::puts("GWBATCH-PASS layout, validation, order, per-record replay and authentication, scalar interoperation");
  }
  {
    // Sequence exhaustion in the middle of a batch. One scalar write first,
    // so the last full batch cannot complete.
    Link link(factory, 40, 60000);
    const Byte one[] = {1};
    check(write(link.send_fd, one, 1) == 1, "first sequence");
    uint64_t spent = 1;
    unsigned last = 8;
    for (;;) {
      clear(out, 8);
      for (auto& r : out.record) r.length = 1;
      if (ioctl(link.send_fd, send_call, &out) != 0) break;
      spent += out.done;
      last = out.done;
      for (unsigned i = 0; i < out.done; ++i) check(out.record[i].outcome == delivered || out.record[i].outcome == dropped, "outcome at the limit");
      if (out.done < 8) continue;
    }
    check(errno == EKEYEXPIRED && spent == (1u << 20) && last == 7, "exactly 2^20 sequences, the last batch short");
    check(write(link.send_fd, one, 1) < 0 && errno == EKEYEXPIRED, "scalar write after exhaustion");
    std::printf("GWBATCH-PASS sequence limit: %llu sequences, last batch processed %u of 8, then refused\n",
                (unsigned long long)spent, last);
  }
  {
    // Expiry during use. The lifetime is 40 ms.
    Link link(factory, 80, 40);
    unsigned calls = 0;
    for (;; ++calls) {
      clear(out, 8);
      for (auto& r : out.record) r.length = 16;
      if (ioctl(link.send_fd, send_call, &out) != 0) break;
      check(calls < 2000000, "session never expired");
    }
    check(errno == EKEYEXPIRED && calls > 0, "send after expiry");
    clear(in, 8);
    check(ioctl(link.recv_fd, recv_call, &in) != 0 && errno == EKEYEXPIRED, "receive after expiry");
    std::printf("GWBATCH-PASS expiry: refused after %u batches\n", calls);
  }
  // The factory descriptor has no session and must refuse data calls.
  clear(out, 1); out.record[0].length = 1;
  check(ioctl(factory, send_call, &out) != 0 && errno == EKEYEXPIRED, "factory descriptor accepted a batch");
  std::puts("GWBATCH-DONE");
}
