#pragma once
// Linux only. The managed gateway's slot, admission, cookie and association
// code on loopback sockets, for tests of a device that changes network.
// Only the TUN is replaced, by a datagram socket pair, and the supervisor's
// adapter reply is given here. 127.0.0.1 is the gateway and 127.0.0.2 onward
// are the outer addresses a client can appear from.
//
// A relay stands between each test client and the gateway. It decides which
// outer address the client's datagrams leave from, records them, and can
// hold or drop them, so an address change needs no second network.
#include "trial_receipt.hpp"
#include "fortisauth_authority.hpp"
#include "local_routes.hpp"
#include "point_worker.hpp"
#include "device_admission.hpp"
#include "peer_sources.hpp"
#include "capacity_policy.hpp"
#include <net/if.h>
#include <charconv>
#include <syslog.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <grp.h>
#include <ctime>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <vector>
#include <openssl/x509v3.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

using namespace vpn;
using namespace vpn::point;

// The pieces of the daemon that own privileged resources. The gateway
// logic below is included unchanged and compiled against these.
volatile std::sig_atomic_t stopping = 0;
struct File {
  int fd;
  explicit File(int descriptor) : fd(descriptor) { require(fd >= 0, "descriptor"); }
  File(const File&) = delete;
  void reset() {
    if (fd >= 0) close(std::exchange(fd, -1));
  }
  ~File() { reset(); }
};
struct Child {
  explicit Child(pid_t) {}
};
struct Adapter {
  explicit Adapter(unsigned) { throw std::runtime_error("no TUN in this test"); }
  int fd() const { return -1; }
  void activate(unsigned, bool = false) {}
};
#include "gateway_registry.hpp"
#include "gateway_capacity.hpp"
#include "slot_admission.hpp"
#include "shared_gateway.hpp"

namespace {
unsigned checks = 0;
// FW_TEST_TRACE=1 prints the label of every check that held, to place a failure.
void expect(bool ok, const char* what) {
  static const bool trace = std::getenv("FW_TEST_TRACE") != nullptr;
  ++checks;
  if (!ok) std::fprintf(stderr, "handover: %s\n", what);
  else if (trace) std::fprintf(stderr, "held: %s\n", what);
  require(ok, what);
}
using Address4 = std::array<Byte, 4>;
constexpr Address4 internet_host{1, 1, 1, 1};

std::vector<Byte> ipv4(Address4 source, Address4 destination, uint16_t marker, size_t size = 64) {
  std::vector<Byte> p(size, Byte(0x5a));
  p[0] = 0x45;
  p[1] = 0;
  write16(p, 2, uint16_t(size));
  write16(p, 4, 7);
  write16(p, 6, 0x4000);
  p[8] = 64;
  p[9] = 17;
  std::copy(source.begin(), source.end(), p.begin() + 12);
  std::copy(destination.begin(), destination.end(), p.begin() + 16);
  write16(p, 20, 40000);
  write16(p, 22, 443);
  write16(p, 24, uint16_t(size - 20));
  write16(p, 26, 0);
  write16(p, 28, marker);
  write16(p, 10, 0);
  write16(p, 10, checksum(Bytes(p).first(20)));
  return p;
}
std::vector<Byte> ipv6(const char* source, const char* destination, uint16_t marker, Byte next = 17) {
  std::vector<Byte> p(40 + 16);
  p[0] = 0x60;
  write16(p, 4, 16);
  p[6] = next;
  p[7] = 64;
  require(inet_pton(AF_INET6, source, p.data() + 8) == 1 && inet_pton(AF_INET6, destination, p.data() + 24) == 1,
          "test IPv6 address");
  write16(p, 40, 40000);
  write16(p, 42, 443);
  write16(p, 44, 16);
  write16(p, 46, 1);
  write16(p, 48, marker);
  return p;
}
std::vector<Byte> record_of(Bytes packet) {
  std::vector<Byte> record(single_header + packet.size());
  record[0] = 1;
  record[1] = 1;
  write16(record, 4, uint16_t(packet.size()));
  std::copy(packet.begin(), packet.end(), record.begin() + single_header);
  return record;
}
uint16_t marker_of(Bytes packet) {
  if (packet.size() >= 50 && packet[0] >> 4 == 6) return read16(packet, 48);
  return packet.size() >= 30 ? read16(packet, 28) : 0;
}
std::string peer_of(int fd) {
  sockaddr_in peer{};
  socklen_t length = sizeof peer;
  if (getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &length)) return {};
  char text[INET_ADDRSTRLEN]{};
  inet_ntop(AF_INET, &peer.sin_addr, text, sizeof text);
  return text;
}
void remove_marker(const std::string& name) {
  if (unlink(name.c_str()) && errno == EISDIR) rmdir(name.c_str());
}
void touch(const std::string& name, std::string_view content = "x") {
  remove_marker(name);
  const int fd = open(name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
  require(fd >= 0 && write(fd, content.data(), content.size()) == ssize_t(content.size()) && !close(fd), "test file");
}

struct Gateway;
struct Client;
std::vector<Gateway*> gateways;
std::vector<Client*> clients;

// One gateway process's worth of slots. `turn` is the body of the daemon's
// dispatch loop with the wait removed. The daemon's own loop runs instead
// when `forked` is set, in a child, as the supervisor starts it.
struct Gateway {
  std::vector<Device> devices;
  std::vector<GatewaySlot> slots;
  Credentials keys;
  const bool managed;
  int channel[2]{-1, -1};
  pid_t worker = -1;
  alignas(16) Scratch scratch{};
  std::vector<pollfd> fds;
  Time::time_point check{};
  // The test's end of each slot's adapter, and what arrived on it.
  std::vector<int> adapters;
  std::vector<unsigned> adapter_requests, adapter_denials;
  std::vector<std::vector<uint16_t>> seen;

  struct Slot {
    const char* sources;
    const char* pin;
  };
  Gateway(std::initializer_list<Slot> configuration, fortiswire::Profile profile = fortiswire::Profile::internet,
          bool forked = false, bool registry_managed = false)
      : devices(configuration.size()), slots(forked ? 0 : configuration.size()),
        keys("server", device_suites(), BufferMode::compact, profile), managed(registry_managed),
        fds(4 * configuration.size() + 1), adapters(configuration.size(), -1),
        adapter_requests(configuration.size()), adapter_denials(configuration.size()), seen(configuration.size()) {
    keys.configure_listener(RoamingCookie::configure);
    require(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, channel), "gateway channel");
    size_t i = 0;
    for (const auto& slot : configuration) {
      auto& device = devices[i];
      device.internet = true;
      reusable(*device.udp);
      device.local = device.udp->bind_local();
      device.allowed = PeerSources::parse(slot.sources, device.local.sin_addr);
      if (slot.pin) device.pin.emplace(slot.pin);
      // As the daemon does for a managed gateway: one secret per roaming slot.
      if (!forked && device.allowed.roaming) slots[i].cookie.emplace();
      ++i;
    }
    if (forked) {
      const auto parent = getpid();
      worker = fork();
      require(worker >= 0, "gateway fork");
      if (!worker) {
        close(channel[0]);
        const int flags = fcntl(channel[1], F_GETFL);
        if (flags < 0 || fcntl(channel[1], F_SETFL, flags & ~O_NONBLOCK)) _exit(3);
        try {
          dispatch(devices, channel[1], parent);
          _exit(0);
        } catch (const std::exception& error) {
          std::fprintf(stderr, "Gateway stopped (%s)\n", error.what());
          _exit(1);
        }
      }
      close(std::exchange(channel[1], -1));
      for (auto& device : devices) device.udp.reset();
    }
    gateways.push_back(this);
  }
  Gateway(const Gateway&) = delete;
  ~Gateway() {
    std::erase(gateways, this);
    for (auto& slot : slots) slot.retire();
    for (int fd : adapters) if (fd >= 0) close(fd);
    close(channel[0]);
    if (channel[1] >= 0) close(channel[1]);
    if (worker > 0) {
      // The daemon's loop ends when its supervisor's channel closes.
      int status = 0;
      while (waitpid(worker, &status, 0) < 0 && errno == EINTR) {}
      if (!WIFEXITED(status) || WEXITSTATUS(status)) {
        std::fprintf(stderr, "handover: the gateway worker ended badly\n");
        std::abort();
      }
    }
  }
  sockaddr_in address(size_t slot = 0) const { return devices[slot].local; }

  void turn() {
    supervise();
    for (size_t i = 0; i < adapters.size(); ++i) collect(i);
    if (worker > 0) return;
    const auto now = Time::now();
    if (now >= check) {
      if (managed) registry::refresh_leases();
      for (unsigned i = 0; i < slots.size(); ++i) {
        auto& slot = slots[i];
        if (!managed) {
          slot.enabled = admitted(i);
          continue;
        }
        try {
          refresh_pin(devices[i], slot, i);
          slot.registry_fault = false;
        } catch (const std::runtime_error&) {
          slot.registry_fault = true;
          slot.enabled = false;
          slot.candidate.reset();
          slot.retire();
          devices[i].pin.reset();
          registry::loaded[i].clear();
        }
      }
      check = now + 200ms;
    }
    for (unsigned i = 0; i < slots.size(); ++i) {
      auto& s = slots[i];
      auto* f = &fds[i * 4];
      auto& sock = devices[i].udp;
      f[0] = {sock && !s.pending && now >= s.earliest ? sock->fd() : -1, POLLIN, 0};
      const bool held = pressure_gate && s.current && s.current->blocked;
      f[1] = {s.current ? s.current->socket.fd() : -1, short(POLLIN | (held ? POLLOUT : 0)), 0};
      f[2] = {s.tun && !held ? s.tun->fd : -1, POLLIN, 0};
      f[3] = {s.candidate && !s.pending ? s.candidate->socket.fd() : -1, POLLIN, 0};
    }
    fds.back() = {channel[1], POLLIN, 0};
    require(poll(fds.data(), fds.size(), 0) >= 0, "gateway poll");
    for (unsigned i = 0; i < slots.size(); ++i)
      slots[i].run(devices[i], i, keys, channel[1], &fds[4 * i], scratch, false);
    if (fds.back().revents & POLLIN) {
      Rights reply;
      int fd = reply.receive(channel[1]);
      require(reply.slot && reply.slot <= slots.size(), "adapter slot");
      slots[reply.slot - 1].complete(fd);
    }
    for (auto& s : slots) if (s.allocating) s.allocate(slots, channel[1]);
  }

  // The supervisor's half: an adapter for a slot that is still admitted.
  void supervise() {
    for (;;) {
      unsigned char slot{};
      if (recv(channel[0], &slot, 1, 0) != 1) return;
      require(slot && slot <= adapters.size(), "adapter request");
      ++adapter_requests[slot - 1];
      // As the daemon's parent does: a registry it cannot read is a denial.
      bool allowed = false;
      try {
        if (managed) registry::refresh_leases();
        allowed = admitted(slot - 1);
      } catch (const std::exception&) {}
      if (!allowed) {
        ++adapter_denials[slot - 1];
        require(send(channel[0], &slot, 1, MSG_NOSIGNAL) == 1, "gateway denied");
        continue;
      }
      int pair[2];
      require(!socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, pair), "adapter");
      if (adapters[slot - 1] >= 0) close(adapters[slot - 1]);
      adapters[slot - 1] = pair[0];
      Rights reply;
      reply.slot = slot;
      reply.reply(channel[0], pair[1]);
      close(pair[1]);
    }
  }
  void collect(size_t slot) {
    if (adapters[slot] < 0) return;
    Byte packet[2048];
    for (;;) {
      const auto n = read(adapters[slot], packet, sizeof packet);
      if (n <= 0) return;
      seen[slot].push_back(marker_of(Bytes(packet, size_t(n))));
    }
  }
  bool got(uint16_t marker, size_t slot = 0) const { return count(marker, slot) > 0; }
  size_t count(uint16_t marker, size_t slot = 0) const {
    return size_t(std::count(seen[slot].begin(), seen[slot].end(), marker));
  }
  // A packet from the internet side for the slot's client.
  void inject(Bytes packet, size_t slot = 0) {
    require(adapters[slot] >= 0 && write(adapters[slot], packet.data(), packet.size()) == ssize_t(packet.size()),
            "adapter write");
  }
  Association* current(size_t slot = 0) { return slots[slot].current.get(); }
  Association* candidate(size_t slot = 0) { return slots[slot].candidate.get(); }
};

// One outer address and port of a client, as the gateway sees it.
struct Path {
  Socket socket;
  Path(const char* source, const sockaddr_in& gateway) {
    sockaddr_in local{};
    local.sin_family = AF_INET;
    require(inet_pton(AF_INET, source, &local.sin_addr) == 1 &&
            !bind(socket.fd(), reinterpret_cast<sockaddr*>(&local), sizeof local), "test source address");
    aim(gateway);
  }
  void aim(const sockaddr_in& gateway) { socket.connect_local(gateway); }
  void send(Bytes datagram) const { (void)::send(socket.fd(), datagram.data(), datagram.size(), 0); }
  size_t discard() const {
    Byte bytes[2048];
    size_t count = 0;
    while (recv(socket.fd(), bytes, sizeof bytes, 0) > 0) ++count;
    return count;
  }
};

struct Client {
  using Datagram = std::vector<Byte>;
  const sockaddr_in gateway;
  Link inner;  // a is the client's own socket, b is the relay's end of it
  std::map<std::string, std::unique_ptr<Path>> paths;
  Path* path = nullptr;
  Endpoint ep;
  std::optional<PointState> state;
  Assignment assignment{false, 0};
  Time::time_point next{}, handshake_deadline = Time::now() + 6s;
  bool failed = false, closed = false, pinned = false;
  // Relay switches. `forwarding` off drops both directions without closing
  // anything. `hold` keeps outgoing datagrams back until release().
  bool forwarding = true, hold = false;
  std::vector<Datagram> wire, held, received;
  size_t from_gateway = 0;
  alignas(16) std::array<Byte, 16384> scratch{};

  Client(const Credentials& keys, const char* source, const sockaddr_in& destination)
      : gateway(destination), ep(keys, inner.a, false) {
    use(source);
    clients.push_back(this);
  }
  Client(const Client&) = delete;
  ~Client() { std::erase(clients, this); }

  // The client's datagrams now leave from this address. A first use opens a
  // new port. A return uses the same port again, as a surviving NAT mapping
  // would, and whatever was sent to it meanwhile is gone.
  void use(const char* source) {
    relay();
    auto& entry = paths[source];
    if (!entry) entry = std::make_unique<Path>(source, gateway);
    path = entry.get();
    path->discard();
  }
  void release() {
    hold = false;
    for (const auto& datagram : held) path->send(datagram);
    held.clear();
  }
  void relay() {
    Byte bytes[2048];
    for (;;) {
      const auto n = recv(inner.b.fd(), bytes, sizeof bytes, 0);
      if (n <= 0) break;
      wire.emplace_back(bytes, bytes + n);
      if (hold) held.push_back(wire.back());
      else if (forwarding && path) path->send(wire.back());
    }
    if (!path) return;
    for (;;) {
      const auto n = recv(path->socket.fd(), bytes, sizeof bytes, 0);
      if (n <= 0) break;
      ++from_gateway;
      if (forwarding) (void)::send(inner.b.fd(), bytes, size_t(n), 0);
    }
  }
  bool active() const { return state && state->active() && !closed && !failed; }
  bool control(bool closing = false) {
    std::array<Byte, 8> frame{};
    const auto message = state->message(closing);
    std::copy(message.begin(), message.end(), frame.begin());
    frame.back() = assignment.slot();
    return ep.write(frame);
  }
  void turn() {
    relay();
    const auto now = Time::now();
    if (failed || closed) return;
    if (!state) {
      if (now >= handshake_deadline || !ep.step()) {
        failed = true;
        return;
      }
      if (!ep.ready()) {
        if (now >= ep.wakeup(handshake_deadline) && !ep.on_timeout()) failed = true;
        relay();
        return;
      }
      pinned = ep.authorized_peer(PeerCertificate("server.pem"));
      state.emplace(false, now, ep.extended());
      next = now;
    }
    if (!ep.ready() || !state->valid(now)) {
      closed = true;
      return;
    }
    for (;;) {
      const auto data = ep.read(scratch);
      if (data.empty()) {
        if (ep.idle() || !ep.ready()) break;
        continue;
      }
      if (data[0] != 2) {
        if (data.size() > single_header) received.emplace_back(data.begin() + single_header, data.end());
        continue;
      }
      if (data.size() != 8 || !assignment.observe(data[7], !data[2] && !read16(data, 5))) {
        closed = true;
        return;
      }
      switch (state->observe(data.first(7), now)) {
        case PointState::Event::configure:
          state->grant();
          next = now;
          break;
        case PointState::Event::ready: next = now; break;
        case PointState::Event::stop: closed = true; return;
        case PointState::Event::none: break;
      }
    }
    if (now >= next) {
      if (!control()) {
        closed = true;
        return;
      }
      next = now + state->control_interval(now);
    }
    relay();
  }
  Address4 lease() const { return lease_route(assignment.slot()).source; }
  // One inner packet as a record of this session, whatever it claims.
  bool send(Bytes packet) {
    const auto record = record_of(packet);
    const bool ok = ep.write(record);
    relay();
    return ok;
  }
  bool send(uint16_t marker) { return send(ipv4(lease(), internet_host, marker)); }
  bool got(uint16_t marker) const {
    for (const auto& packet : received)
      if (marker_of(packet) == marker) return true;
    return false;
  }
};

template <class Done>
bool run(Done done, std::chrono::milliseconds limit = 4s) {
  const auto deadline = Time::now() + limit;
  for (;;) {
    for (int pass = 0; pass < 2; ++pass) {
      for (auto* client : clients) client->turn();
      for (auto* gateway : gateways) gateway->turn();
    }
    if (done()) return true;
    if (Time::now() >= deadline) return false;
    poll(nullptr, 0, 1);
  }
}
void settle(std::chrono::milliseconds time = 250ms) {
  run([] { return false; }, time);
}
bool connect(Client& client, std::chrono::milliseconds limit = 5s) {
  return run([&] { return client.active() || client.failed || client.closed; }, limit) && client.active();
}

Credentials device(const char* role, fortiswire::Profile profile = fortiswire::Profile::internet) {
  return Credentials(role, device_suites(), BufferMode::compact, profile);
}

}  // namespace
