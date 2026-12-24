// A userspace record owner whose socket refuses a datagram. With tolerance
// on, the record is lost and the session continues. With it off, the first
// refusal ends the endpoint, which is the behaviour before this change.
// The refusal is forced by placing a full local datagram socket on the
// endpoint's descriptor number after the handshake.
#include "session.hpp"
#include <cstdio>
using namespace vpn;
using namespace vpn::lab;

static void run(bool tolerant) {
  Credentials client("client", device_suites()), server("server", device_suites());
  Pair pair(client, server);
  require(pair.establish() && pair.client.data_suite() == experimental::data_cipher, "AEGIS records");
  int full[2];
  require(!socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0, full), "socket pair");
  int small = 1;
  setsockopt(full[1], SOL_SOCKET, SO_SNDBUF, &small, sizeof small);
  require(dup2(full[1], pair.link.a.fd()) == pair.link.a.fd(), "replace descriptor");
  pair.client.tolerate_send_pressure(tolerant);
  std::array<Byte, 1400> data{};
  data[0] = 1;
  const auto before = pair.client.writes_left();
  unsigned delivered = 0, dropped = 0;
  for (int i = 0; i < 4096; ++i) {
    const auto outcome = pair.client.send(data);
    if (outcome == Sent::failed) break;
    ++(outcome == Sent::delivered ? delivered : dropped);
    if (dropped == 4) break;
  }
  require(delivered > 0, "nothing was sent before the socket filled");
  if (!tolerant) {
    require(!dropped && !pair.client.ready() && !pair.client.write(data), "a refused send did not end the endpoint");
  } else {
    require(dropped == 4 && pair.client.ready(), "a refused send ended the endpoint");
    require(before - pair.client.writes_left() == delivered + dropped, "a dropped record did not spend its sequence");
    // A refused control is a lost control. The caller sends the next one on time.
    constexpr Byte control[8]{2, 0};
    require(pair.client.write(control) && pair.client.ready(), "a refused control ended the endpoint");
    // Exactly the delivered records are on the socket: no dropped record was queued or retried.
    unsigned queued = 0;
    for (Byte wire[2048]; recv(full[0], wire, sizeof wire, 0) > 0;) ++queued;
    require(queued == delivered, "a dropped record reached the socket");
    // Room again: the next record is delivered with a fresh sequence.
    require(pair.client.send(data) == Sent::delivered, "send after the socket drained");
  }
  close(full[0]);
  close(full[1]);
}

// Only a path-size report is forgiven. A refused connection stays an error,
// stays pending for the caller, and a socket without an error is untouched.
static void pending_errors() {
  const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
  sockaddr_in closed{};
  closed.sin_family = AF_INET;
  closed.sin_port = htons(9);
  closed.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  require(fd >= 0 && !connect(fd, reinterpret_cast<const sockaddr*>(&closed), sizeof closed), "connect");
  require(forgive_path_size(fd, POLLIN) == POLLIN && forgive_path_size(fd, 0) == 0, "events without an error changed");
  require(send(fd, "x", 1, 0) == 1, "send to a closed port");
  pollfd wait{fd, POLLIN, 0};
  require(poll(&wait, 1, 1000) == 1 && (wait.revents & POLLERR), "no refusal reported");
  require(forgive_path_size(fd, wait.revents) & POLLERR, "a refused connection was forgiven");
  require(forgive_path_size(fd, short(POLLERR | POLLHUP)) == short(POLLERR | POLLHUP), "a hang-up was forgiven");
  close(fd);
}

int main() {
  if (!experimental::hardware_available()) { std::puts("SKIPPED: AEGIS records need AES acceleration"); return 77; }
  run(false);
  run(true);
  pending_errors();
  std::puts("refused sends: old rule ends the endpoint, tolerant rule loses one record and continues");
}
