// The TCP accelerator's relay over loopback, without privileges. The linker
// wraps its system calls (see the Makefile), so the firewall and tunnels can
// be imitated and every failure can be provoked. Everything else is real:
// sockets, epoll, resets and memory limits.
//
// With FW_REQUIRE_BBR=1 the kernel must really use BBR on both halves. Without
// it, a kernel that lacks BBR is imitated for that one option.
#include "accelerator.hpp"
#include <future>
#include <mutex>
#include <poll.h>
#include <thread>
using namespace vpn;
using namespace vpn::accelerator;

#define WRAP(type, name, ...) extern "C" type __real_##name(__VA_ARGS__); extern "C" type __wrap_##name(__VA_ARGS__)

namespace {
thread_local bool inside = false;  // only calls of the relay's thread are changed
std::mutex lock;
struct Fault { std::string call; int name, error, skip, times; };
std::vector<Fault> faults;
struct World {
  std::string source = "192.0.2.1", target = "1.1.1.1", memory;
  uint16_t port = 443, server = 0;
  int adapter = 1, pace = 0;
  int route = -1, links = -1;     // our ends of the imitated netlink sockets
  std::vector<int> replies;       // errors the kernel answers to route requests
  std::vector<std::string> requests, devices, congestion, steps;
  bool real_bbr = true;
} world;

// Fails `times` calls after `skip` good ones. `name` narrows it to one option.
void fault(std::string call, int error, int name = -1, int skip = 0, int times = 1) {
  std::lock_guard hold(lock);
  faults.push_back({std::move(call), name, error, skip, times});
}
bool failing(const char* call, int name = -1) {
  if (!inside) return false;
  std::lock_guard hold(lock);
  for (auto& f : faults)
    if (f.call == call && (f.name < 0 || f.name == name) && f.times && !(f.skip && f.skip--)) {
      --f.times;
      errno = f.error;
      return true;
    }
  return false;
}
template <class T> T with(T World::*field) { std::lock_guard hold(lock); return world.*field; }
template <class T, class V> void set(T World::*field, V value) { std::lock_guard hold(lock); world.*field = T(value); }
void step(std::string text) { std::lock_guard hold(lock); world.steps.push_back(std::move(text)); }
sockaddr_in endpoint(const std::string& ip, uint16_t port) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  require(inet_pton(AF_INET, ip.c_str(), &a.sin_addr) == 1, "test address");
  return a;
}
std::string algorithm(int fd) {
  char name[16]{};
  socklen_t size = sizeof name;
  require(!getsockopt(fd, IPPROTO_TCP, TCP_CONGESTION, name, &size), "read congestion control");
  return name;
}
// The kernel's own answer for a socket that is about to send.
void note_congestion(int fd) {
  const auto used = algorithm(fd);
  std::lock_guard hold(lock);
  world.congestion.push_back(world.real_bbr ? used : "bbr");
}
int pipe_end(int World::*ours) {
  int ends[2];
  require(!socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, ends), "test socket pair");
  std::lock_guard hold(lock);
  if (world.*ours >= 0) close(world.*ours);
  world.*ours = ends[0];
  return ends[1];
}
}  // namespace

WRAP(int, socket, int family, int type, int protocol) {
  if (!inside) return __real_socket(family, type, protocol);
  if (failing("socket", family)) return -1;
  // The route socket blocks and the adapter socket does not.
  if (family == AF_NETLINK) return pipe_end(type & SOCK_NONBLOCK ? &World::links : &World::route);
  return __real_socket(family, type, protocol);
}
WRAP(int, bind, int fd, const sockaddr* at, socklen_t size) {
  if (failing("bind", at->sa_family)) return -1;
  return inside && at->sa_family == AF_NETLINK ? 0 : __real_bind(fd, at, size);
}
WRAP(int, listen, int fd, int backlog) { return failing("listen") ? -1 : __real_listen(fd, backlog); }
WRAP(int, shutdown, int fd, int how) { return failing("shutdown", how) ? -1 : __real_shutdown(fd, how); }
WRAP(int, setsockopt, int fd, int level, int name, const void* value, socklen_t size) {
  if (!inside) return __real_setsockopt(fd, level, name, value, size);
  if (failing("setsockopt", level * 1000 + name)) return -1;
  if (level == IPPROTO_IP && name == IP_TRANSPARENT) return 0;
  if (level == SOL_SOCKET && name == SO_BINDTODEVICE) {
    std::lock_guard hold(lock);
    world.devices.emplace_back(static_cast<const char*>(value));
    return 0;
  }
  const int result = __real_setsockopt(fd, level, name, value, size);
  if (level == IPPROTO_TCP && name == TCP_CONGESTION) {
    require(std::string(static_cast<const char*>(value), size) == "bbr", "only BBR is requested");
    if (result && !std::getenv("FW_REQUIRE_BBR")) { set(&World::real_bbr, false); return 0; }
  }
  return result;
}
WRAP(int, getsockopt, int fd, int level, int name, void* value, socklen_t* size) {
  if (failing("getsockopt", level * 1000 + name)) return -1;
  if (inside && level == SOL_SOCKET && name == SO_BINDTOIFINDEX) {
    *static_cast<int*>(value) = with(&World::adapter);
    return 0;
  }
  return __real_getsockopt(fd, level, name, value, size);
}
WRAP(int, getpeername, int fd, sockaddr* at, socklen_t* size) {
  if (failing("getpeername")) return -1;
  if (!inside) return __real_getpeername(fd, at, size);
  const auto from = endpoint(with(&World::source), 40000);
  std::memcpy(at, &from, sizeof from);
  return 0;
}
WRAP(int, getsockname, int fd, sockaddr* at, socklen_t* size) {
  if (failing("getsockname")) return -1;
  if (!inside) return __real_getsockname(fd, at, size);
  const auto to = endpoint(with(&World::target), with(&World::port));
  std::memcpy(at, &to, sizeof to);
  return 0;
}
WRAP(int, connect, int fd, const sockaddr* at, socklen_t size) {
  if (failing("connect")) return -1;
  if (!inside) return __real_connect(fd, at, size);
  const auto asked = endpoint(with(&World::target), with(&World::port));
  require(!std::memcmp(at, &asked, sizeof asked), "the destination the customer dialled");
  note_congestion(fd);
  const auto to = endpoint("127.0.0.1", with(&World::server));
  return __real_connect(fd, reinterpret_cast<const sockaddr*>(&to), sizeof to);
}
WRAP(int, accept4, int fd, sockaddr* at, socklen_t* size, int flags) {
  if (failing("accept4")) return -1;
  const int customer = __real_accept4(fd, at, size, flags);
  if (inside && customer >= 0) note_congestion(customer);  // inherited from the listener
  return customer;
}
WRAP(ssize_t, send, int fd, const void* data, size_t size, int flags) {
  if (failing("send")) return -1;
  if (inside && !(flags & MSG_NOSIGNAL)) {  // a route request
    std::lock_guard hold(lock);
    world.requests.emplace_back(static_cast<const char*>(data), size);
    return ssize_t(size);
  }
  return __real_send(fd, data, size, flags);
}
WRAP(ssize_t, recv, int fd, void* data, size_t size, int flags) {
  if (failing("recv")) return -1;
  if (inside && size == 1024) {  // the answer to a route request
    std::lock_guard hold(lock);
    if (world.replies.empty()) return 0;
    struct { nlmsghdr head; nlmsgerr error; } reply{};
    const int error = world.replies.front();
    world.replies.erase(world.replies.begin());
    reply.head.nlmsg_type = error == 1 ? NLMSG_DONE : NLMSG_ERROR;
    reply.error.error = error;
    std::memcpy(data, &reply, sizeof reply);
    return sizeof reply;
  }
  return __real_recv(fd, data, size, flags);
}
WRAP(ssize_t, pread, int fd, void* data, size_t size, off_t offset) {
  if (failing("pread")) return -1;
  const auto text = with(&World::memory);
  if (!inside || text.empty()) return __real_pread(fd, data, size, offset);
  std::memcpy(data, text.data(), text.size());
  return ssize_t(text.size());
}
WRAP(int, epoll_create1, int flags) { return failing("epoll_create1") ? -1 : __real_epoll_create1(flags); }
WRAP(int, epoll_ctl, int fd, int operation, int target, epoll_event* event) {
  return failing("epoll_ctl", operation) ? -1 : __real_epoll_ctl(fd, operation, target, event);
}
WRAP(int, epoll_wait, int fd, epoll_event* events, int count, int timeout) {
  if (failing("epoll_wait")) return -1;
  if (const int pace = inside ? with(&World::pace) : 0) usleep(unsigned(pace) * 1000);
  return __real_epoll_wait(fd, events, count, timeout);
}
extern "C" int __real_setrlimit(int, const rlimit*);
extern "C" int __wrap_setrlimit(int resource, const rlimit* limit) {
  if (failing("setrlimit")) return -1;
  require(resource == RLIMIT_NOFILE && limit->rlim_cur == 4096, "descriptor limit");
  return 0;  // the test needs descriptors of its own
}
WRAP(int, setgroups, size_t count, const gid_t*) { step("groups " + std::to_string(count)); return failing("setgroups") ? -1 : 0; }
WRAP(int, setgid, gid_t id) { step("gid " + std::to_string(id)); return failing("setgid") ? -1 : 0; }
WRAP(int, setuid, uid_t id) { step("uid " + std::to_string(id)); return failing("setuid") ? -1 : 0; }

namespace {
void reset_world() {
  std::lock_guard hold(lock);
  faults.clear();
  const auto real = world.real_bbr;
  for (int fd : {world.route, world.links}) if (fd >= 0) close(fd);
  world = World{};
  world.real_bbr = real;
}
Descriptor make_server(int backlog = 128) {
  Descriptor fd(socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0));
  auto at = endpoint("127.0.0.1", 0);
  socklen_t size = sizeof at;
  require(!bind(fd.get(), reinterpret_cast<sockaddr*>(&at), size) && !listen(fd.get(), backlog) &&
          !getsockname(fd.get(), reinterpret_cast<sockaddr*>(&at), &size), "test server");
  set(&World::server, ntohs(at.sin_port));
  return fd;
}
void patient(int fd) {
  const timeval wait{10, 0};
  require(!setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait) &&
          !setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof wait), "test timeout");
}
Descriptor take(const Descriptor& server) {
  pollfd ready{server.get(), POLLIN, 0};
  require(poll(&ready, 1, 10000) == 1, "the destination is dialled");
  Descriptor fd(accept4(server.get(), nullptr, nullptr, SOCK_CLOEXEC));
  require(fd.get() >= 0, "test accept");
  patient(fd.get());
  return fd;
}
Descriptor try_dial(int window = 0) {
  Descriptor fd(socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0));
  patient(fd.get());
  if (window) require(!setsockopt(fd.get(), SOL_SOCKET, SO_RCVBUF, &window, sizeof window), "test window");
  const auto to = endpoint("127.0.0.1", listen_port);
  if (connect(fd.get(), reinterpret_cast<const sockaddr*>(&to), sizeof to)) return {};
  return fd;
}
template <class F> void eventually(F done, const char* what) {
  for (int i = 0; i < 1000; ++i) {
    if (done()) return;
    usleep(10000);
  }
  throw std::runtime_error(what);
}
Descriptor dial(int window = 0) {
  Descriptor fd;
  eventually([&] { fd = try_dial(window); return fd.get() >= 0; }, "the relay listens");
  return fd;
}
Byte pattern(size_t i) { return Byte(i * 31 + (i >> 11)); }
void put(int fd, size_t size, size_t from = 0) {
  std::vector<Byte> data(size);
  for (size_t i = 0; i < size; ++i) data[i] = pattern(from + i);
  for (size_t sent = 0; sent < size;) {
    const auto n = send(fd, data.data() + sent, size - sent, MSG_NOSIGNAL);
    require(n > 0, "test send");
    sent += size_t(n);
  }
}
// Reads to the end and checks every byte. Returns the count, or throws.
size_t drain(int fd, bool& was_reset) {
  std::vector<Byte> data(65536);
  size_t got = 0;
  for (;;) {
    const auto n = recv(fd, data.data(), data.size(), 0);
    if (n < 0) require(errno == ECONNRESET, "the test connection ends in time");
    was_reset = n < 0;
    if (n <= 0) return got;
    for (ssize_t i = 0; i < n; ++i) require(data[size_t(i)] == pattern(got + size_t(i)), "every byte is correct");
    got += size_t(n);
  }
}
size_t whole(int fd) { bool cut; const auto n = drain(fd, cut); require(!cut, "a clean end"); return n; }
size_t cut(int fd) { bool was; const auto n = drain(fd, was); require(was, "a reset"); return n; }
void take_bytes(int fd, size_t size) {
  std::vector<Byte> data(size);
  require(recv(fd, data.data(), size, MSG_WAITALL) == ssize_t(size), "test receive");
}
void reset(Descriptor& fd) {
  const linger now{1, 0};
  require(!setsockopt(fd.get(), SOL_SOCKET, SO_LINGER, &now, sizeof now), "test reset");
  fd.reset();
}

class Running {
  volatile std::sig_atomic_t stop_ = 0;
  Totals totals_;
  std::future<void> done_;

 public:
  explicit Running(Limits limits = {}) {
    done_ = std::async(std::launch::async, [this, limits] {
      inside = true;
      Relay relay(limits);
      relay.serve(stop_);
      totals_ = relay.totals();
    });
  }
  ~Running() { stop_ = 1; }
  Totals stop() { stop_ = 1; done_.get(); return totals_; }
};
void expect(const Totals& t, std::array<unsigned long long, 5> want, const char* what) {
  if (std::array{t.opened, t.refused, t.failed, t.aborted, t.pauses} == want) return;
  std::fprintf(stderr, "%s: opened %llu refused %llu failed %llu aborted %llu pauses %llu\n", what, t.opened, t.refused,
               t.failed, t.aborted, t.pauses);
  throw std::runtime_error(what);
}
template <class F> void rejects(const char* reason, F action) {
  auto job = std::async(std::launch::async, [&] { inside = true; action(); });
  try { job.get(); } catch (const std::exception& e) {
    if (std::string(e.what()) == reason) return;
    throw std::runtime_error(std::string("expected '") + reason + "', got '" + e.what() + "'");
  }
  throw std::runtime_error(std::string("accepted: ") + reason);
}

// Both ways, with half closes, and BBR on both halves.
void copies_and_uses_bbr() {
  auto server = make_server();
  Running relay;
  auto customer = dial();
  auto site = take(server);
  constexpr size_t size = 4 << 20;
  auto up = std::async(std::launch::async, [&] { put(customer.get(), size); shutdown(customer.get(), SHUT_WR); });
  require(whole(site.get()) == size, "upload");
  up.get();
  put(site.get(), size / 2);  // the other direction outlives a half close
  site.reset();
  require(whole(customer.get()) == size / 2, "download");
  expect(relay.stop(), {1, 0, 0, 0, 0}, "one clean connection");
  std::lock_guard hold(lock);
  require(world.devices == std::vector<std::string>{"fwpoint0"}, "bound to the customer's adapter");
  require(world.congestion == std::vector<std::string>{"bbr", "bbr"}, "BBR on both halves");
}
// A customer who reads late loses nothing, and the site is slowed down.
void slow_customer() {
  auto server = make_server();
  Running relay;
  auto customer = dial();
  auto site = take(server);
  constexpr size_t size = 48 << 20;
  std::atomic<size_t> sent{0};
  auto down = std::async(std::launch::async, [&] {
    for (; sent < size; sent += 1 << 20) put(site.get(), 1 << 20, sent);
    site.reset();
  });
  usleep(500000);
  require(sent < size, "a slow customer slows the site down");
  require(whole(customer.get()) == size, "late download");
  down.get();
  expect(relay.stop(), {1, 0, 0, 0, 0}, "slow customer");
}
void resets() {
  auto server = make_server();
  Running relay(Limits{.last_bytes = 1s});
  {  // The site answers and resets during an upload: the answer arrives first.
    auto customer = dial();
    auto site = take(server);
    put(customer.get(), 100000);
    take_bytes(site.get(), 1000);
    put(site.get(), 5000);
    site.reset();  // unread data makes this a reset
    require(cut(customer.get()) == 5000, "the last answer is delivered");
  }
  {  // The customer resets, and the site learns of it.
    auto customer = dial();
    auto site = take(server);
    put(customer.get(), 10);
    take_bytes(site.get(), 10);
    reset(customer);
    require(cut(site.get()) == 0, "a customer's reset is passed on");
  }
  {  // Last bytes nobody reads are given up after a while.
    auto customer = dial(2048);
    auto site = take(server);
    put(site.get(), 60000);
    usleep(200000);
    reset(site);
    usleep(500000);
    pollfd state{customer.get(), 0, 0};
    require(!poll(&state, 1, 0), "waits for a slow customer");
    require(poll(&state, 1, 5000) == 1 && (state.revents & POLLHUP), "and gives up");
  }
  // Both halves have news in one batch. The second must not touch a broken flow.
  set(&World::pace, 100);
  for (bool customer_first : {true, false}) {
    auto customer = dial();
    auto site = take(server);
    usleep(300000);
    put(customer.get(), 10);
    put(site.get(), 10);
    reset(customer_first ? customer : site);
    auto& left = customer_first ? site : customer;
    cut(left.get());
  }
  expect(relay.stop(), {5, 0, 0, 5, 0}, "resets");
}
// Short failures of the kernel cost nothing, permanent ones end the connection.
void interruptions() {
  auto server = make_server();
  Running relay;
  auto customer = dial();
  auto site = take(server);
  for (auto [call, error] : {std::pair{"recv", EINTR}, {"recv", EAGAIN}, {"send", ENOBUFS}, {"send", EAGAIN},
                            {"send", EINTR}, {"epoll_wait", EINTR}}) {
    fault(call, error);
    put(customer.get(), 5000);
    take_bytes(site.get(), 5000);
  }
  // Held data whose socket then breaks.
  fault("send", ENOBUFS);
  fault("send", EPIPE, -1, 0);
  put(customer.get(), 10);
  cut(customer.get());
  // A socket that refuses data at once, and one that fails to read.
  for (auto [call, error] : {std::pair{"send", EPIPE}, {"recv", EIO}}) {
    auto next = dial();
    auto other = take(server);
    fault(call, error);
    put(next.get(), 10);
    cut(next.get());
  }
  expect(relay.stop(), {3, 0, 0, 3, 0}, "interruptions");
}
void refusals() {
  auto server = make_server();
  Running relay;
  unsigned long long refused = 0;
  auto refuse = [&] { auto fd = dial(); cut(fd.get()); ++refused; };
  for (const char* source : {"192.0.2.2", "127.0.0.1"}) { set(&World::source, source); refuse(); }
  set(&World::source, "198.51.100.128");
  set(&World::target, "10.0.0.1"); refuse();
  set(&World::target, "1.1.1.1");
  set(&World::port, 22); refuse();
  set(&World::port, 80);
  fault("getpeername", ENOTCONN); refuse();
  fault("getsockname", ENOTCONN); refuse();
  fault("setsockopt", ENODEV, SOL_SOCKET * 1000 + SO_BINDTODEVICE); refuse();
  fault("getsockopt", ENODEV, SOL_SOCKET * 1000 + SO_BINDTOIFINDEX); refuse();
  set(&World::adapter, 0); refuse();
  set(&World::adapter, 1);
  fault("socket", EMFILE, AF_INET); refuse();
  // Without BBR a connection is refused, never carried with something else.
  for (int name : {TCP_CONGESTION, TCP_NODELAY, TCP_NOTSENT_LOWAT, TCP_WINDOW_CLAMP, TCP_KEEPIDLE}) {
    fault("setsockopt", ENOENT, IPPROTO_TCP * 1000 + name); refuse();
  }
  fault("setsockopt", EPERM, SOL_SOCKET * 1000 + SO_KEEPALIVE); refuse();
  // Destinations that cannot be reached, at once and after a moment.
  fault("connect", ENETUNREACH);
  { auto fd = dial(); cut(fd.get()); }
  const auto open = with(&World::server);
  set(&World::server, 1);
  { auto fd = dial(); cut(fd.get()); }
  set(&World::server, open);
  { auto fd = dial(); auto site = take(server); put(fd.get(), 10); take_bytes(site.get(), 10); }
  usleep(100000);
  const auto t = relay.stop();
  expect(t, {2, refused, 2, 0, 0}, "refusals");
  std::lock_guard hold(lock);
  require(world.devices.back() == "fwpoint255", "the last slot's adapter");
}
void full_and_again() {
  auto server = make_server();
  Running relay(Limits{.flows = 4});
  std::vector<Descriptor> customers, sites;
  for (int i = 0; i < 4; ++i) { customers.push_back(dial()); sites.push_back(take(server)); }
  eventually([] { return try_dial().get() < 0; }, "a full relay stops listening");
  put(customers[0].get(), 10);
  take_bytes(sites[0].get(), 10);
  customers.clear();
  for (auto& site : sites) whole(site.get());
  sites.clear();
  auto again = dial();
  auto site = take(server);
  put(again.get(), 10);
  take_bytes(site.get(), 10);
  const auto t = relay.stop();
  require(t.pauses == 1 && t.opened >= 5 && !t.refused, "one pause");
}
// Short of memory it stops accepting and ends what does not move.
void short_memory() {
  auto server = make_server();
  Limits limits;
  limits.connect = limits.stalled_short = limits.half_closed = limits.idle = 2s;
  Running relay(limits);
  auto idle = dial();
  auto idle_site = take(server);
  auto half = dial();
  auto half_site = take(server);
  shutdown(half.get(), SHUT_WR);
  require(whole(half_site.get()) == 0, "half close");
  auto stuck = dial();
  auto stuck_site = take(server);
  require(!fcntl(stuck_site.get(), F_SETFL, O_NONBLOCK), "nonblocking site");
  std::vector<Byte> data(1 << 20);
  for (int i = 0; i < 40; ++i) { (void)!send(stuck_site.get(), data.data(), data.size(), MSG_NOSIGNAL); usleep(5000); }
  // A destination whose queue is full never answers.
  auto silent = make_server(0);
  std::vector<Descriptor> queue;
  for (int i = 0; i < 4; ++i) {
    queue.emplace_back(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
    const auto to = endpoint("127.0.0.1", with(&World::server));
    (void)connect(queue.back().get(), reinterpret_cast<const sockaddr*>(&to), sizeof to);
  }
  usleep(100000);
  auto waiting = dial();
  usleep(100000);
  set(&World::memory, "TCP: inuse 9 orphan 0 tw 0 alloc 9 mem 2000000000\n");
  usleep(600000);
  require(try_dial().get() < 0, "pauses when memory is short");
  for (auto* fd : {&idle, &half, &waiting}) cut(fd->get());
  // Unreadable or unknown figures count as short.
  for (const char* text : {"TCP: inuse 9\n", "UDP: inuse 1\n"}) {
    set(&World::memory, text);
    usleep(400000);
    require(try_dial().get() < 0, "stays paused");
  }
  fault("pread", EIO, -1, 0, 2);
  usleep(600000);
  set(&World::memory, "TCP: inuse 9 orphan 0 tw 0 alloc 9 mem 0\n");
  auto server_again = make_server();
  auto again = dial();
  take(server_again);
  expect(relay.stop(), {5, 0, 1, 3, 1}, "short of memory");
}
// A withdrawn tunnel takes its connections with it and no others.
void withdrawn() {
  auto server = make_server();
  Running relay;
  auto kept = dial();
  auto kept_site = take(server);
  put(kept.get(), 10);
  take_bytes(kept_site.get(), 10);
  set(&World::adapter, 0x7ffffff0);
  std::vector<Descriptor> gone, sites;
  for (int i = 0; i < 2; ++i) { gone.push_back(dial()); sites.push_back(take(server)); }
  fault("recv", ENOBUFS);  // lost notices still lead to a check
  require(send(with(&World::links), "x", 1, 0) == 1, "adapter notice");
  for (auto& fd : gone) cut(fd.get());
  for (auto& fd : sites) cut(fd.get());
  put(kept.get(), 10);
  take_bytes(kept_site.get(), 10);
  expect(relay.stop(), {3, 0, 0, 2, 0}, "withdrawn tunnel");
}
// Every step of the setup is needed. BBR is one of them.
void setup_failures() {
  struct Case { const char* reason; const char* call; int error, name, skip; };
  for (const auto& c : std::initializer_list<Case>{
           {"accelerator setup", "socket", EMFILE, AF_INET, 0},
           {"accelerator setup", "socket", EMFILE, AF_NETLINK, 0},
           {"accelerator setup", "epoll_create1", EMFILE, -1, 0},
           {"accelerator transparency", "setsockopt", EPERM, SOL_SOCKET * 1000 + SO_REUSEADDR, 0},
           {"accelerator transparency", "setsockopt", EPERM, IPPROTO_IP * 1000 + IP_TRANSPARENT, 0},
           {"accelerator needs BBR", "setsockopt", ENOENT, IPPROTO_TCP * 1000 + TCP_CONGESTION, 0},
           {"accelerator port", "bind", EADDRINUSE, AF_INET, 0},
           {"accelerator adapters", "bind", EPERM, AF_NETLINK, 0},
           {"accelerator descriptors", "setrlimit", EPERM, -1, 0},
           {"accelerator listen", "listen", EINVAL, -1, 0},
           {"accelerator listener events", "epoll_ctl", ENOMEM, EPOLL_CTL_ADD, 0},
           {"accelerator adapter events", "epoll_ctl", ENOMEM, EPOLL_CTL_ADD, 1},
           {"accelerator wait", "epoll_wait", EBADF, -1, 0}}) {
    reset_world();
    fault(c.call, c.error, c.name, c.skip);
    rejects(c.reason, [] { const volatile std::sig_atomic_t never = 0; Relay().serve(never); });
  }
  // Failures while pausing and resuming end the process: PID 1 restarts it.
  for (auto [reason, call, error, name, skip] : std::initializer_list<Case>{
           {"accelerator pause", "shutdown", EINVAL, SHUT_RD, 0},
           {"accelerator resume", "listen", EINVAL, -1, 1},
           {"accelerator listener events", "epoll_ctl", ENOMEM, EPOLL_CTL_DEL, 0}}) {
    reset_world();
    fault(call, error, name, skip);
    fault("pread", EIO, -1, 0, 1);
    rejects(reason, [] { const volatile std::sig_atomic_t never = 0; Relay().serve(never); });
  }
}
void routes() {
  reset_world();
  auto install = [] { install_route(); };
  auto run_inside = [&] { std::async(std::launch::async, [&] { inside = true; install(); }).get(); };
  set(&World::replies, std::vector<int>{0, -EEXIST});  // a second start finds its own rule
  run_inside();
  {
    std::lock_guard hold(lock);
    require(world.requests.size() == 2, "a route and a rule");
    auto attributes = [](const std::string& message, size_t body) {
      std::map<int, uint32_t> found;
      for (size_t at = sizeof(nlmsghdr) + body; at < message.size(); at += 8) {
        rtattr head;
        uint32_t value;
        std::memcpy(&head, message.data() + at, sizeof head);
        std::memcpy(&value, message.data() + at + sizeof head, sizeof value);
        require(head.rta_len == 8, "attribute size");
        found[head.rta_type] = value;
      }
      return found;
    };
    const auto route = attributes(world.requests[0], sizeof(rtmsg));
    require(route.size() == 1 && route.at(RTA_OIF) == if_nametoindex("lo"), "local route");
    rtmsg body;
    std::memcpy(&body, world.requests[0].data() + sizeof(nlmsghdr), sizeof body);
    require(body.rtm_table == 194 && body.rtm_type == RTN_LOCAL && !body.rtm_dst_len, "route table");
    const auto rule = attributes(world.requests[1], sizeof(fib_rule_hdr));
    // The same numbers are fixed in the Node OS firewall.
    require(rule.at(FRA_FWMARK) == 0x46574143 && rule.at(FRA_FWMASK) == 0xffffffff && rule.at(FRA_PRIORITY) == 1940,
            "only marked packets");
  }
  reset_world(); set(&World::replies, std::vector<int>{-EPERM}); rejects("accelerator route refused", install);
  reset_world(); set(&World::replies, std::vector<int>{1}); rejects("accelerator route refused", install);
  reset_world(); rejects("accelerator route reply", install);
  reset_world(); fault("send", EPERM); rejects("accelerator route request", install);
  reset_world(); fault("socket", EPERM, AF_NETLINK); rejects("accelerator route socket", install);
}
// The whole process: route, listener, then no privileges, then work.
void whole_process() {
  for (const char* call : {"setgroups", "setgid", "setuid"}) {
    reset_world();
    set(&World::replies, std::vector<int>{0, 0});
    fault(call, EPERM);
    rejects("accelerator identity", [] { const volatile std::sig_atomic_t never = 0; run(never); });
  }
  reset_world();
  set(&World::replies, std::vector<int>{0, 0});
  auto server = make_server();
  volatile std::sig_atomic_t stop = 0;
  auto process = std::async(std::launch::async, [&] { inside = true; return run(stop); });
  auto customer = dial();
  auto site = take(server);
  put(customer.get(), 10);
  take_bytes(site.get(), 10);
  stop = 1;
  require(process.get() == 0, "clean stop");
  std::lock_guard hold(lock);
  require(world.steps == std::vector<std::string>{"groups 0", "gid 65532", "uid 65532"}, "gives up its identity in order");
}
void descriptors() {
  Descriptor a(dup(0)), b(dup(0));
  const int kept = b.get();
  a = std::move(b);
  require(a.get() == kept && b.get() < 0, "moved descriptor");
  auto& same = a;
  a = std::move(same);
  require(a.get() == kept, "moved to itself");
}
}  // namespace

int main() {
  std::signal(SIGPIPE, SIG_IGN);
  if (access("/proc/sys/net/ipv4/tcp_mem", R_OK)) {
    std::puts("accelerator relay: run this in the host's network namespace, others have no tcp_mem");
    return 1;
  }
  alarm(180);  // a relay that never stops must not hang the build
  int failed = 0;
  for (auto [name, test] : std::initializer_list<std::pair<const char*, void (*)()>>{
           {"copies both ways with BBR on both halves", copies_and_uses_bbr}, {"slow customer", slow_customer},
           {"resets", resets}, {"interruptions", interruptions}, {"refusals", refusals}, {"full and again", full_and_again},
           {"short of memory", short_memory}, {"withdrawn tunnel", withdrawn}, {"setup failures", setup_failures},
           {"routes", routes}, {"descriptors", descriptors}, {"whole process", whole_process}}) {
    reset_world();
    try { test(); std::printf("ok    %s\n", name); } catch (const std::exception& e) {
      ++failed;
      std::printf("FAIL  %s: %s\n", name, e.what());
    }
    std::fflush(stdout);
  }
  std::printf("accelerator relay: %s\n", world.real_bbr ? "the kernel used BBR" : "this kernel has no BBR, its use was imitated");
  return failed != 0;
}
