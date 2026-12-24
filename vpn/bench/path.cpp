// Loopback benchmark of the point worker loop that the mobile clients embed.
// Client and exit workers run transfer() on two threads over real UDP loopback
// with the negotiated record cipher. Local datagram sockets replace both TUNs.
// It measures this loop on this host. It says nothing about a phone, a radio
// link or the managed kernel gateway, which runs a different dispatcher.
#include "point_worker.hpp"
#include "fixture.hpp"
#include <thread>
#include <vector>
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
  void expect(char expected) {
    pollfd f{pair[0], POLLIN, 0};
    char value{};
    require(poll(&f, 1, 8000) == 1 && read(pair[0], &value, 1) == 1 && value == expected, "worker event");
  }
};

static uint64_t ns() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Time::now().time_since_epoch()).count());
}

int main(int argc, char** argv) {
  // path LABEL up|down|duplex SIZE PACKETS [RECEIVE_BURST]
  // A seventh argument "single" turns on single-pass validation at both ends.
  require(argc >= 5 && argc <= 7,
          "usage: path LABEL up|down|duplex SIZE PACKETS [RECEIVE_BURST [single|sockbatch|sockgso|share]]");
  const unsigned burst = argc >= 6 ? integer(argv[5], 8) : 1;
  const bool single = argc == 7 && std::string_view(argv[6]) == "single";
  // "sockbatch" as the seventh argument turns socket batching on at both ends.
  const bool segment = argc == 7 && std::string_view(argv[6]) == "sockgso";
  const unsigned socket_batch = argc == 7 && (std::string_view(argv[6]) == "sockbatch" || segment) ? 4 : 0;
  // "share" lets waiting packets share a record at both ends (plan phase 8).
  const unsigned aggregate = argc == 7 && std::string_view(argv[6]) == "share" ? 4 : 0;
  const std::string_view direction = argv[2];
  const size_t size = integer(argv[3], inner_mtu);
  const size_t packets = integer(argv[4], 900000);
  const bool up = direction != "down", down = direction != "up";
  require(size >= 28 && (direction == "up" || direction == "down" || direction == "duplex"), "case");
  alarm(120);
  Channel tun(SOCK_DGRAM, 1 << 20), exit_adapter(SOCK_DGRAM, 1 << 20), client(SOCK_STREAM), server(SOCK_STREAM);
  Link link;
  for (int fd : {link.a.fd(), link.b.fd()}) {
    int buffer = 4 << 20;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buffer, sizeof buffer);
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof buffer);
  }
  PathCounters client_counters, server_counters;
  Traffic tx, rx;
  std::thread remote([&] {
    Supervisor s{server.pair[1], server.pair[1], "", false, false, &rx};
    s.counters = &server_counters;
    s.receive_burst = burst;
    s.single_pass = single;
    s.socket_batch = socket_batch;
    s.socket_segment = segment;
    s.aggregate = aggregate;
    try { transfer(true, link.b, exit_adapter.pair[1], true, 1, nullptr, true, s); } catch (const std::exception&) {}
  });
  std::thread local([&] {
    Supervisor s{client.pair[1], client.pair[1], "", true, false, &tx};
    s.counters = &client_counters;
    s.receive_burst = burst;
    s.single_pass = single;
    s.socket_batch = socket_batch;
    s.socket_segment = segment;
    s.aggregate = aggregate;
    try { transfer(false, link.a, tun.pair[1], true, 0, nullptr, true, s); } catch (const std::exception&) {}
  });
  client.expect('P');
  client.expect(1);
  require(write(client.pair[0], "G", 1) == 1, "grant");
  server.expect('P');
  require(write(server.pair[0], "G", 1) == 1, "grant");
  char suite{};
  pollfd wait{client.pair[0], POLLIN, 0};
  require(poll(&wait, 1, 8000) == 1 && read(client.pair[0], &suite, 1) == 1, "suite");
  client.expect('R');
  server.expect('R');

  Pool pool;
  synthetic(pool, 0, size, Route{{192, 0, 2, 1}, {1, 1, 1, 1}});
  synthetic(pool, 1, size, Route{{1, 1, 1, 1}, {192, 0, 2, 1}});
  std::atomic<bool> done{false};
  uint64_t got_up = 0, got_down = 0, last_up = 0, last_down = 0;
  // Each sink stops after the generators finish and its queue stays empty.
  auto sink = [&](int fd, uint64_t& count, uint64_t& last) {
    Byte bytes[2048];
    for (;;) {
      pollfd f{fd, POLLIN, 0};
      const int ready = poll(&f, 1, 200);
      if (ready == 1) {
        if (read(fd, bytes, sizeof bytes) == ssize_t(size)) { ++count; last = ns(); }
      } else if (done.load()) return;
    }
  };
  // A blocking write gives saturation without loss before the worker.
  // FW_PATH_GAP_US spaces the packets instead, for sparse traffic.
  const auto* spacing = std::getenv("FW_PATH_GAP_US");
  const useconds_t gap = spacing ? integer(spacing, 1000000) : 0;
  auto generate = [&](int fd, size_t slot) {
    const auto& packet = pool.writable(slot);
    for (size_t i = 0; i < packets; ++i) {
      require(write(fd, packet.data(), size) == ssize_t(size), "generator");
      if (gap) usleep(gap);
    }
  };
  const auto start = ns();
  std::vector<std::thread> threads;
  if (up) threads.emplace_back(sink, exit_adapter.pair[0], std::ref(got_up), std::ref(last_up));
  if (down) threads.emplace_back(sink, tun.pair[0], std::ref(got_down), std::ref(last_down));
  std::vector<std::thread> sources;
  if (up) sources.emplace_back(generate, tun.pair[0], 0);
  if (down) sources.emplace_back(generate, exit_adapter.pair[0], 1);
  for (auto& t : sources) t.join();
  done = true;
  for (auto& t : threads) t.join();
  const auto end = std::max(last_up, last_down);
  (void)!write(client.pair[0], "X", 1);
  (void)!write(server.pair[0], "X", 1);
  local.join();
  remote.join();
  auto row = [&](const char* role, const PathCounters& c) {
    std::printf(",%s,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu", role,
      (unsigned long long)c.cpu_ns_total, (unsigned long long)c.wakeups, (unsigned long long)c.adapter_reads,
      (unsigned long long)c.inner_read, (unsigned long long)c.send_calls, (unsigned long long)c.records_sent,
      (unsigned long long)c.send_dropped, (unsigned long long)c.receive_calls, (unsigned long long)c.records_received,
      (unsigned long long)c.deliver_calls, (unsigned long long)c.delivered, (unsigned long long)c.adapter_drops);
  };
  std::printf("%s,%c,%s,%zu,%zu,%llu,%llu,%llu", argv[1], suite, argv[2], size, packets,
              (unsigned long long)got_up, (unsigned long long)got_down, (unsigned long long)(end > start ? end - start : 0));
  row("client", client_counters);
  row("exit", server_counters);
  std::printf(",%llu,%llu,%llu,%llu", (unsigned long long)tx.send_drops.load(), (unsigned long long)rx.send_drops.load(),
              (unsigned long long)client_counters.receive_empty, (unsigned long long)server_counters.receive_empty);
  // Sleeps, preemptions, then user and kernel thread time, client first.
  std::printf(",%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
              (unsigned long long)client_counters.slept, (unsigned long long)client_counters.preempted,
              (unsigned long long)server_counters.slept, (unsigned long long)server_counters.preempted,
              (unsigned long long)client_counters.user_ns, (unsigned long long)client_counters.system_ns,
              (unsigned long long)server_counters.user_ns, (unsigned long long)server_counters.system_ns);
}
