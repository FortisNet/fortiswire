#include "trial_receipt.hpp"
#include "local_routes.hpp"
// Guest benchmark of the managed gateway record path with the real driver.
// One mobile client runs transfer() with userspace records. One gateway
// association is bound to a /dev/fortiswire-gateway session and driven by
// the same calls as GatewaySlot::run for an established slot: poll, drain,
// transmit. Idle listener sockets pad the poll set to the requested slot
// count. Local datagram sockets replace both TUNs, so adapter and forwarding
// cost are excluded. Registry, admission tickets and the privilege drop of
// the real dispatcher are not exercised. Run only as init of a disposable
// guest: it needs CAP_NET_ADMIN and the gateway device.
#include "point_worker.hpp"
#include "device_admission.hpp"
#include "fixture.hpp"
#include <sched.h>
#ifdef FW_ISOLATED_HOST_LAB
#include <grp.h>
#endif
#include <sys/resource.h>
#include <thread>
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
    require(poll(&f, 1, 8000) == 1 && read(pair[0], &value, 1) == 1 && value == expected, "client event");
  }
};

// FW_PATH_PIN=yes gives every thread its own CPU, so a result cannot come
// from two busy threads sharing one or from migration.
static void pin_thread(int cpu) {
  const auto* wanted = std::getenv("FW_PATH_PIN");
  if (!wanted || std::strcmp(wanted, "yes")) return;
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(cpu, &set);
  require(!sched_setaffinity(0, sizeof set, &set), "pin");
}

static uint64_t ns() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Time::now().time_since_epoch()).count());
}

int main(int argc, char** argv) {
  // gateway_path LABEL up|down|duplex SIZE PACKETS GATEWAY_BURST SLOTS [CLIENT_BURST]
  // The client keeps the scalar loop unless a budget is given for it too.
  // A ninth argument "single" turns on single-pass validation in the gateway only.
  require(argc >= 7 && argc <= 9,
          "usage: gateway_path LABEL up|down|duplex SIZE PACKETS GATEWAY_BURST SLOTS [CLIENT_BURST [single]]");
  const unsigned client_burst = argc >= 8 ? integer(argv[7], 8) : 1;
  single_pass = argc == 9 && std::string_view(argv[8]) == "single";
  const std::string_view direction = argv[2];
  const size_t size = integer(argv[3], inner_mtu);
  const size_t packets = integer(argv[4], 900000);
  const unsigned burst = integer(argv[5], 8), slot_count = integer(argv[6], max_devices);
  const bool up = direction != "down", down = direction != "up";
  require(size >= 28 && (direction == "up" || direction == "down" || direction == "duplex"), "case");
  alarm(120);
  receive_burst = burst;
  const int factory = open("/dev/fortiswire-gateway", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
  require(factory >= 0 && experimental::hardware_available(), "gateway device");
  Channel tun(SOCK_DGRAM, 1 << 20), exit_adapter(SOCK_DGRAM, 1 << 20), client(SOCK_STREAM);
  Link link;
  for (int fd : {link.a.fd(), link.b.fd()}) {
    int buffer = 4 << 20;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUFFORCE, &buffer, sizeof buffer);
    setsockopt(fd, SOL_SOCKET, SO_SNDBUFFORCE, &buffer, sizeof buffer);
  }
#ifdef FW_ISOLATED_HOST_LAB
  // Dedicated Alpine test hosts only. The factory and socket buffers are
  // ready. Drop all privileges before reading disposable credentials.
  require(!setgroups(0, nullptr) && !setgid(1000) && !setuid(1000) &&
          getuid() == 1000 && geteuid() == 1000, "drop lab privileges");
  require(!setpriority(PRIO_PROCESS, 0, 15), "lower lab priority");
#endif
  // The other slots of a shared dispatcher: one idle listener each.
  std::vector<Socket> listeners(slot_count);
  for (auto& socket : listeners) socket.bind_local();
  Channel broker(SOCK_SEQPACKET);

  Credentials keys("server", device_suites(), BufferMode::compact, fortiswire::Profile::internet,
                   "ca.pem", nullptr, factory);
  PeerCertificate pin("client.pem");
  const int outer = link.b.fd();
  Association remote(std::move(link.b), keys, 1);
  PathCounters client_counters, gateway_counters;
  Traffic tx;
  // The client's closing control ends the association. After the sinks have
  // finished that is the expected end of a run, not a failure.
  std::atomic<bool> stop{false}, active{false}, failed{false}, finishing{false};
  std::thread gateway([&] {
    pin_thread(1);
    alignas(16) Scratch scratch{};
    path_counters = {};
    rusage before{};
    getrusage(RUSAGE_THREAD, &before);
    std::vector<pollfd> fds(4 * slot_count + 1, pollfd{-1, POLLIN, 0});
    for (unsigned i = 0; i < slot_count; ++i) fds[4 * i].fd = listeners[i].fd();
    fds.back().fd = broker.pair[0];  // the adapter broker channel, idle here
    try {
      while (!stop.load(std::memory_order_relaxed)) {
        const auto now = Time::now();
        const bool established = remote.state && remote.state->active() && active.load(std::memory_order_relaxed);
        fds[1] = {outer, POLLIN, 0};
        fds[2] = {established ? exit_adapter.pair[1] : -1, POLLIN, 0};
        const auto until = std::min(remote.wake, now + 200ms);
        const auto ms = std::chrono::ceil<std::chrono::milliseconds>(until - now).count();
        const int n = poll(fds.data(), fds.size(), std::max(0, int(ms)));
        if (n < 0 && errno == EINTR) continue;
        require(n >= 0, "gateway poll");
        ++path_counters.wakeups;
        path_counters.timeouts += !n;
        path_counters.socket_ready += bool(fds[1].revents & POLLIN);
        path_counters.adapter_ready += bool(fds[2].revents & POLLIN);
        const bool immediate = n > 0 && Time::now() - now < 50us;
        if (!established) {
          if (remote.advance(fds[1].revents, pin, scratch, -1, true, factory)) {
            remote.control(Time::now());
            active = true;
          }
          continue;
        }
        if (fds[1].revents || fds[2].revents || remote.wake <= Time::now()) {
          require(!(fds[2].revents & (POLLERR | POLLNVAL | POLLHUP)), "adapter lost");
          const auto taken = remote.drain(fds[1].revents, pin, scratch, exit_adapter.pair[1], true, immediate);
          if (fds[2].revents & POLLIN)
            remote.transmit(exit_adapter.pair[1], scratch, true, false,
                            fds[1].revents ? int(std::clamp<size_t>(taken, 1, 4)) : 4);
        }
      }
    } catch (const std::exception& error) {
      if (!stop.load() && !finishing.load()) {
        std::fprintf(stderr, "gateway ended (%s)\n", error.what());
        failed = true;
      }
    }
    gateway_counters = path_counters;
    gateway_counters.cpu_ns_total = PathCounters::cpu_ns();
    gateway_counters.switches();
    gateway_counters.user_ns -= uint64_t(before.ru_utime.tv_sec) * 1000000000u + uint64_t(before.ru_utime.tv_usec) * 1000u;
    gateway_counters.system_ns -= uint64_t(before.ru_stime.tv_sec) * 1000000000u + uint64_t(before.ru_stime.tv_usec) * 1000u;
    gateway_counters.slept -= uint64_t(before.ru_nvcsw);
    gateway_counters.preempted -= uint64_t(before.ru_nivcsw);
  });
  std::thread local([&] {
    Supervisor s{client.pair[1], client.pair[1], "", true, false, &tx};
    s.counters = &client_counters;
    s.receive_burst = client_burst;
    pin_thread(2);
    try { transfer(false, link.a, tun.pair[1], true, 0, nullptr, true, s); } catch (const std::exception&) {}
  });
  client.expect('P');
  client.expect(1);
  require(write(client.pair[0], "G", 1) == 1, "grant");
  char suite{};
  pollfd wait{client.pair[0], POLLIN, 0};
  require(poll(&wait, 1, 8000) == 1 && read(client.pair[0], &suite, 1) == 1 && suite == 'K', "kernel record suite");
  client.expect('R');
  for (int i = 0; i < 400 && !active; ++i) usleep(5000);
  require(active && !failed, "gateway activation");

  Pool pool;
  synthetic(pool, 0, size, Route{{192, 0, 2, 1}, {1, 1, 1, 1}});
  synthetic(pool, 1, size, Route{{1, 1, 1, 1}, {192, 0, 2, 1}});
  std::atomic<bool> done{false};
  uint64_t got_up = 0, got_down = 0, last_up = 0, last_down = 0;
  auto sink = [&](int fd, uint64_t& count, uint64_t& last, int cpu) {
    pin_thread(cpu);
    Byte bytes[2048];
    for (;;) {
      pollfd f{fd, POLLIN, 0};
      if (poll(&f, 1, 200) == 1) {
        if (read(fd, bytes, sizeof bytes) == ssize_t(size)) { ++count; last = ns(); }
      } else if (done.load()) return;
    }
  };
  const auto* spacing = std::getenv("FW_PATH_GAP_US");
  const useconds_t gap = spacing ? integer(spacing, 1000000) : 0;
  auto generate = [&](int fd, size_t slot, int cpu) {
    pin_thread(cpu);
    const auto& packet = pool.writable(slot);
    for (size_t i = 0; i < packets && !failed; ++i) {
      require(write(fd, packet.data(), size) == ssize_t(size), "generator");
      if (gap) usleep(gap);
    }
  };
  const auto start = ns();
  std::vector<std::thread> sinks, sources;
  if (up) sinks.emplace_back(sink, exit_adapter.pair[0], std::ref(got_up), std::ref(last_up), 3);
  if (down) sinks.emplace_back(sink, tun.pair[0], std::ref(got_down), std::ref(last_down), 4);
  if (up) sources.emplace_back(generate, tun.pair[0], 0, 5);
  if (down) sources.emplace_back(generate, exit_adapter.pair[0], 1, 6);
  for (auto& t : sources) t.join();
  done = true;
  for (auto& t : sinks) t.join();
  const auto end = std::max(last_up, last_down);
  require(!failed, "gateway failed during the run");
  finishing = true;
  (void)!write(client.pair[0], "X", 1);
  local.join();
  stop = true;
  gateway.join();
  auto row = [&](const char* role, const PathCounters& c) {
    std::printf(",%s,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu", role,
      (unsigned long long)c.cpu_ns_total, (unsigned long long)c.wakeups, (unsigned long long)c.adapter_reads,
      (unsigned long long)c.inner_read, (unsigned long long)c.send_calls, (unsigned long long)c.records_sent,
      (unsigned long long)c.send_dropped, (unsigned long long)c.receive_calls, (unsigned long long)c.records_received,
      (unsigned long long)c.deliver_calls, (unsigned long long)c.delivered, (unsigned long long)c.adapter_drops);
  };
  // Same columns as bench/path.cpp, so bench/path_report.py reads both.
  std::printf("%s,%c,%s,%zu,%zu,%llu,%llu,%llu", argv[1], suite, argv[2], size, packets,
              (unsigned long long)got_up, (unsigned long long)got_down, (unsigned long long)(end > start ? end - start : 0));
  row("client", client_counters);
  row("exit", gateway_counters);
  std::printf(",%llu,%llu,%llu,%llu", (unsigned long long)tx.send_drops.load(),
              (unsigned long long)gateway_counters.send_dropped,
              (unsigned long long)client_counters.receive_empty, (unsigned long long)gateway_counters.receive_empty);
  // Sleeps and preemptions of the client and gateway threads.
  std::printf(",%llu,%llu,%llu,%llu", (unsigned long long)client_counters.slept,
              (unsigned long long)client_counters.preempted, (unsigned long long)gateway_counters.slept,
              (unsigned long long)gateway_counters.preempted);
  // User and kernel thread time, client first. The gateway thread's own
  // baseline before the run is subtracted.
  std::printf(",%llu,%llu,%llu,%llu\n", (unsigned long long)client_counters.user_ns,
              (unsigned long long)client_counters.system_ns, (unsigned long long)gateway_counters.user_ns,
              (unsigned long long)gateway_counters.system_ns);
}
