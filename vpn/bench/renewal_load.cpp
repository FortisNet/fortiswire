// Phase 1. How much time does a renewing client get between asking for a
// replacement session and the moment the current key runs out, under load?
// A mobile-mode client (which requests renewal with 'N' and keeps forwarding)
// and an exit worker run transfer() over UDP loopback with AEGIS records.
// One direction is flooded, optionally paced, until the session ends.
//
//   renewal_load LABEL up|down SIZE HEADROOM_MS [PPS]
//
// Output: label,direction,size,headroom_ms,pps,request_s,end_s,lead_s,delivered,offered
// request_s is when 'N' arrived, end_s when the first worker stopped, both
// from the moment traffic started. lead_s is the difference: the time a
// replacement had to finish. No replacement is actually built here.
#include "point_worker.hpp"
#include "fixture.hpp"
#include <thread>
using namespace vpn;
using namespace vpn::point;

struct Channel {
  int pair[2];
  explicit Channel(int kind, int buffer = 0) {
    require(!socketpair(AF_UNIX, kind, 0, pair), "socketpair");
    require(!fcntl(pair[1], F_SETFL, O_NONBLOCK), "nonblocking worker end");
    if (buffer) for (int fd : pair) {
      setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof buffer);
      setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buffer, sizeof buffer);
    }
  }
  ~Channel() { close(pair[0]); close(pair[1]); }
  char next(int ms) {
    pollfd f{pair[0], POLLIN, 0};
    char value{};
    return poll(&f, 1, ms) == 1 && read(pair[0], &value, 1) == 1 ? value : 0;
  }
};
static double seconds(Time::time_point from) { return std::chrono::duration<double>(Time::now() - from).count(); }

int main(int argc, char** argv) {
  require(argc == 5 || argc == 6, "usage: renewal_load LABEL up|down SIZE HEADROOM_MS [PPS]");
  const bool up = std::string_view(argv[2]) == "up";
  const size_t size = integer(argv[3], inner_mtu);
  const unsigned headroom = unsigned(std::atoi(argv[4]));
  const double pps = argc == 6 ? std::atof(argv[5]) : 0;
  alarm(120);
  Channel tun(SOCK_DGRAM, 1 << 20), exit_adapter(SOCK_DGRAM, 1 << 20), client(SOCK_STREAM), server(SOCK_STREAM);
  Link link;
  for (int fd : {link.a.fd(), link.b.fd()}) {
    int buffer = 4 << 20;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buffer, sizeof buffer);
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof buffer);
  }
  Traffic tx, rx;
  std::atomic<bool> client_done{false}, exit_done{false};
  std::thread remote([&] {
    Supervisor s{server.pair[1], server.pair[1], "", false, false, &rx};
    try { transfer(true, link.b, exit_adapter.pair[1], true, 1, nullptr, true, s); } catch (const std::exception&) {}
    exit_done = true;
  });
  std::thread local([&] {
    Supervisor s{client.pair[1], client.pair[1], "", true, true, &tx};
    s.renewal_headroom_ms = headroom;
    try { transfer(false, link.a, tun.pair[1], true, 0, nullptr, true, s); } catch (const std::exception&) {}
    client_done = true;
  });
  auto expect = [](Channel& c, char want) { require(c.next(8000) == want, "worker event"); };
  expect(client, 'P');
  expect(client, 1);
  require(write(client.pair[0], "G", 1) == 1, "grant");
  expect(server, 'P');
  require(write(server.pair[0], "G", 1) == 1, "grant");
  require(client.next(8000) != 0, "suite");
  expect(client, 'R');
  expect(server, 'R');

  Pool pool;
  synthetic(pool, 0, size, up ? Route{{192, 0, 2, 1}, {1, 1, 1, 1}} : Route{{1, 1, 1, 1}, {192, 0, 2, 1}});
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> offered{0}, delivered{0};
  const auto start = Time::now();
  std::thread source([&] {
    const int fd = up ? tun.pair[0] : exit_adapter.pair[0];
    fcntl(fd, F_SETFL, O_NONBLOCK);
    const auto& packet = pool.writable(0);
    while (!stop) {
      if (pps > 0 && double(offered) >= seconds(start) * pps) { usleep(50); continue; }
      // A full adapter queue drops, as a TUN device would.
      if (write(fd, packet.data(), size) == ssize_t(size)) ++offered; else usleep(20);
    }
  });
  std::thread sink([&] {
    const int fd = up ? exit_adapter.pair[0] : tun.pair[0];
    Byte bytes[2048];
    while (!stop) {
      pollfd f{fd, POLLIN, 0};
      if (poll(&f, 1, 50) == 1 && read(fd, bytes, sizeof bytes) > 0) ++delivered;
    }
  });
  double request = -1, end = -1;
  while (seconds(start) < 60 && end < 0) {
    if (request < 0 && client.next(1) == 'N') request = seconds(start);
    if (client_done || exit_done) end = seconds(start);
  }
  stop = true;
  (void)!write(client.pair[0], "X", 1);
  (void)!write(server.pair[0], "X", 1);
  source.join();
  sink.join();
  local.join();
  remote.join();
  std::printf("%s,%s,%zu,%u,%.0f,%.3f,%.3f,%.3f,%llu,%llu\n", argv[1], argv[2], size, headroom, pps, request, end,
              request >= 0 && end >= 0 ? end - request : -1.0, (unsigned long long)delivered.load(),
              (unsigned long long)offered.load());
}
