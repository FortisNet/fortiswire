#pragma once
// TCP accelerator for managed internet exits. Linux only, off by default.
//
// The firewall hands new TCP connections from the tunnels to a transparent
// listener here. This process ends the customer's connection on the gateway,
// opens a second one to the same destination and copies bytes between them.
// The gateway is then a TCP sender, so BBR and fast local recovery apply to
// each half of the path. TLS stays end to end: only TCP is terminated.
//
// It fails open. With no listener the firewall rule does not match and the
// connection is forwarded and translated as before. The listener is closed
// while the process is full or the host is short of TCP memory.
//
// Nothing about a destination or a customer is logged.
#include "exit_route.hpp"
#include "local_routes.hpp"
#include "point_worker.hpp"
#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <grp.h>
#include <linux/fib_rules.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/sockios.h>
#include <map>
#include <memory>
#include <net/if.h>
#include <netinet/tcp.h>
#include <sstream>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <vector>

namespace vpn::accelerator {
using namespace std::chrono_literals;
using lab::require;
using Time = std::chrono::steady_clock;
// Shared with the Node OS firewall (image/kernel/vpn-firewall.hpp).
inline constexpr uint16_t listen_port = 19443;
inline constexpr uint32_t packet_mark = 0x46574143, route_table = 194, rule_priority = 1940;
inline constexpr uid_t user = 65532;

inline constexpr size_t chunk = 65536;
// Unsent bytes a connection may hold before its source is left alone. What is
// in flight is bounded by the congestion window, so this bounds the rest.
inline constexpr int unsent_limit = 128 * 1024;
// Most a destination may send ahead of a slow customer. Enough for 100 Mbit/s
// at 160 ms.
inline constexpr int window_limit = 2 * 1024 * 1024;

struct Limits {
  size_t flows = 1024;
  std::chrono::seconds connect = 15s, stalled = 300s, stalled_short = 5s, last_bytes = 5s, half_closed = 300s, idle = 7200s;
};

// The slot that owns a tunnel address, or zero.
inline unsigned slot_of(in_addr source) {
  const auto ip = ntohl(source.s_addr);
  const unsigned last = ip & 255;
  const unsigned slot = ip >> 8 == 0xc00002 ? (last == 1 ? 1 : last >= 3 && last <= 129 ? last - 1 : 0)
                      : ip >> 8 == 0xc63364 ? (last >= 1 && last <= 128 ? last + 128 : 0) : 0;
  return slot;
}
inline bool public_target(const sockaddr_in& to) {
  const auto* ip = reinterpret_cast<const Byte*>(&to.sin_addr);
  const auto port = ntohs(to.sin_port);
  return to.sin_family == AF_INET && point::public_v4(Bytes(ip, 4)) && (port == 80 || port == 443);
}

class Descriptor {
  int fd_ = -1;

 public:
  Descriptor() = default;
  explicit Descriptor(int fd) : fd_(fd) {}
  Descriptor(Descriptor&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  Descriptor& operator=(Descriptor&& other) noexcept {
    if (this != &other) { reset(); fd_ = std::exchange(other.fd_, -1); }
    return *this;
  }
  ~Descriptor() { reset(); }
  void reset() { if (fd_ >= 0) close(std::exchange(fd_, -1)); }
  int get() const { return fd_; }
};

inline bool option(int fd, int level, int name, int value) {
  return !setsockopt(fd, level, name, &value, sizeof value);
}
inline bool sender(int fd) {
  return !setsockopt(fd, IPPROTO_TCP, TCP_CONGESTION, "bbr", 3) && option(fd, IPPROTO_TCP, TCP_NODELAY, 1) &&
         option(fd, IPPROTO_TCP, TCP_NOTSENT_LOWAT, unsent_limit);
}

// Packets the firewall marked are delivered locally although their address is
// not ours. Unmarked traffic never sees this table.
inline void install_route() {
  Descriptor link(socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE));
  require(link.get() >= 0, "accelerator route socket");
  auto request = [&](auto& message, uint16_t type) {
    message.head.nlmsg_type = type;
    message.head.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_EXCL;
    message.head.nlmsg_len = sizeof message;
    require(send(link.get(), &message, sizeof message, 0) == ssize_t(sizeof message), "accelerator route request");
    alignas(nlmsghdr) char reply[1024];
    const auto n = recv(link.get(), reply, sizeof reply, 0);
    require(n >= ssize_t(NLMSG_LENGTH(sizeof(nlmsgerr))), "accelerator route reply");
    const auto* head = reinterpret_cast<const nlmsghdr*>(reply);
    const int error = head->nlmsg_type == NLMSG_ERROR ? static_cast<const nlmsgerr*>(NLMSG_DATA(head))->error : -EPROTO;
    require(!error || error == -EEXIST, "accelerator route refused");
  };
  struct Attribute { rtattr head; uint32_t value; };
  auto attribute = [](uint16_t type, uint32_t value) { return Attribute{{sizeof(Attribute), type}, value}; };
  struct { nlmsghdr head; rtmsg body; Attribute device; } route{};
  route.body.rtm_family = AF_INET;
  route.body.rtm_table = route_table;
  route.body.rtm_protocol = RTPROT_STATIC;
  route.body.rtm_scope = RT_SCOPE_HOST;
  route.body.rtm_type = RTN_LOCAL;
  route.device = attribute(RTA_OIF, if_nametoindex("lo"));
  request(route, RTM_NEWROUTE);
  struct { nlmsghdr head; fib_rule_hdr body; Attribute mark, mask, priority; } rule{};
  rule.body.family = AF_INET;
  rule.body.table = route_table;
  rule.body.action = FR_ACT_TO_TBL;
  rule.mark = attribute(FRA_FWMARK, packet_mark);
  rule.mask = attribute(FRA_FWMASK, 0xffffffff);
  rule.priority = attribute(FRA_PRIORITY, rule_priority);
  request(rule, RTM_NEWRULE);
}

struct Totals { unsigned long long opened{}, refused{}, failed{}, aborted{}, pauses{}; };

class Relay {
  struct Flow;
  // One TCP connection of a flow. `held` is data for this socket that it did
  // not accept. Its source is not read again until the socket has room.
  struct Side {
    Descriptor fd;
    Flow* flow = nullptr;
    std::vector<Byte> held;
    size_t offset = 0;
    uint32_t interest = 0;
    bool ended = false;    // the peer finished sending
    bool closed = false;   // we finished sending
    bool full = false;     // wait for room before reading the other side
  };
  struct Flow {
    Side side[2];          // customer, destination
    unsigned device = 0, survivor = 0;
    bool connected = false;
    bool broken = false;   // one half was reset, the other still gets its last bytes
    Time::time_point moved = Time::now();
  };

  const Limits limits_;
  Descriptor listener_, links_, epoll_, memory_;
  long memory_low_ = 0;
  bool listening_ = true, sweep_links_ = false;
  std::map<Flow*, std::unique_ptr<Flow>> flows_;
  std::vector<std::unique_ptr<Flow>> dead_;  // freed after the event batch
  std::vector<Flow*> broken_;
  std::vector<Byte> buffer_ = std::vector<Byte>(chunk);
  Totals totals_;

  void watch(Side& side, uint32_t wanted) {
    if (side.interest == wanted) return;
    epoll_event event{};
    event.events = wanted;
    event.data.ptr = &side;
    // A socket nobody waits for is removed: epoll reports hang-ups regardless.
    const int operation = !side.interest ? EPOLL_CTL_ADD : !wanted ? EPOLL_CTL_DEL : EPOLL_CTL_MOD;
    require(!epoll_ctl(epoll_.get(), operation, side.fd.get(), &event), "accelerator events");
    side.interest = wanted;
  }
  void arrange(Flow& flow) {
    if (!flow.connected) { watch(flow.side[1], EPOLLOUT); return; }
    for (int i : {0, 1}) {
      auto& side = flow.side[i];
      auto& other = flow.side[1 - i];
      watch(side, (!side.ended && !other.full ? uint32_t(EPOLLIN) : 0) | (side.full ? uint32_t(EPOLLOUT) : 0));
    }
  }
  void finish(Flow& flow, bool reset) {
    if (reset)
      for (auto& side : flow.side) {
        const linger now{1, 0};
        setsockopt(side.fd.get(), SOL_SOCKET, SO_LINGER, &now, sizeof now);
      }
    for (auto& side : flow.side) side.fd.reset();
    if (flow.broken) std::erase(broken_, &flow);
    auto found = flows_.find(&flow);
    dead_.push_back(std::move(found->second));
    flows_.erase(found);
  }

  // False when the connection broke.
  bool flush(Side& to) {
    while (to.offset < to.held.size()) {
      const auto n = send(to.fd.get(), to.held.data() + to.offset, to.held.size() - to.offset, MSG_NOSIGNAL);
      if (n < 0) return errno == EAGAIN || errno == EINTR || errno == ENOBUFS;
      to.offset += size_t(n);
      to.flow->moved = Time::now();
    }
    std::vector<Byte>().swap(to.held);
    to.offset = 0;
    int unsent = 0;
    to.full = !ioctl(to.fd.get(), SIOCOUTQNSD, &unsent) && unsent >= unsent_limit;
    return true;
  }
  // The side that broke, or nothing.
  Side* forward(Side& from, Side& to) {
    const auto n = recv(from.fd.get(), buffer_.data(), buffer_.size(), 0);
    if (n < 0) return errno == EAGAIN || errno == EINTR ? nullptr : &from;
    from.flow->moved = Time::now();
    if (!n) {
      from.ended = true;
      return nullptr;
    }
    const auto sent = send(to.fd.get(), buffer_.data(), size_t(n), MSG_NOSIGNAL);
    // Bytes a broken side did not take are lost, as they would be on the way.
    if (sent < 0 && errno != EAGAIN && errno != EINTR && errno != ENOBUFS) return &to;
    const auto taken = size_t(std::max<ssize_t>(sent, 0));
    if (taken == size_t(n)) return flush(to) ? nullptr : &to;
    to.held.assign(buffer_.begin() + ssize_t(taken), buffer_.begin() + n);
    to.offset = 0;
    to.full = true;
    return nullptr;
  }
  // One half was reset. A server may answer and reset while a customer is
  // still uploading, so what it had sent is delivered before the reset is
  // passed on. A reset sent at once would discard it.
  void broke(Flow& flow, Side& bad) {
    auto& good = flow.side[&bad == &flow.side[0] ? 1 : 0];
    ++totals_.aborted;
    flow.broken = true;
    flow.survivor = &good == &flow.side[0] ? 0 : 1;
    flow.moved = Time::now();
    broken_.push_back(&flow);
    watch(bad, 0);
    watch(good, 0);
    for (size_t taken = 0; taken < size_t(window_limit);) {
      const auto n = recv(bad.fd.get(), buffer_.data(), buffer_.size(), 0);
      if (n <= 0) break;
      good.held.insert(good.held.end(), buffer_.begin(), buffer_.begin() + n);
      taken += size_t(n);
    }
    settle(flow, good);
  }
  void settle(Flow& flow, Side& good) {
    int waiting = 0;
    if (!flush(good) || Time::now() - flow.moved >= limits_.last_bytes ||
        (good.held.empty() && (ioctl(good.fd.get(), SIOCOUTQ, &waiting) || !waiting))) finish(flow, true);
  }
  void settle_broken() {
    const auto waiting = broken_;
    for (auto* flow : waiting) settle(*flow, flow->side[flow->survivor]);
  }
  void run(Side& side, uint32_t events) {
    auto& flow = *side.flow;
    // Its other half broke earlier in this batch of events.
    if (flow.broken) return;
    if (!flow.connected) {
      int error = 0;
      socklen_t size = sizeof error;
      if (getsockopt(side.fd.get(), SOL_SOCKET, SO_ERROR, &error, &size) || error || (events & (EPOLLERR | EPOLLHUP))) {
        ++totals_.failed;
        return finish(flow, true);
      }
      flow.connected = true;
      flow.moved = Time::now();
      return arrange(flow);
    }
    auto& other = flow.side[&side == &flow.side[0] ? 1 : 0];
    if (events & EPOLLERR) return broke(flow, side);
    if (side.full && (events & (EPOLLOUT | EPOLLHUP)) && !flush(side)) return broke(flow, side);
    if (!side.ended && !other.full && (events & (EPOLLIN | EPOLLHUP)))
      if (auto* bad = forward(side, other)) return broke(flow, *bad);
    // Pass a half close on once everything before it has been handed over.
    for (int i : {0, 1}) {
      auto& to = flow.side[i];
      if (flow.side[1 - i].ended && to.held.empty() && !to.closed) {
        shutdown(to.fd.get(), SHUT_WR);
        to.closed = true;
      }
    }
    if (flow.side[0].closed && flow.side[1].closed) return finish(flow, false);
    arrange(flow);
  }

  void accept_one(Descriptor customer) {
    sockaddr_in from{}, to{};
    socklen_t from_size = sizeof from, to_size = sizeof to;
    const linger now{1, 0};
    auto refuse = [&] {
      ++totals_.refused;
      setsockopt(customer.get(), SOL_SOCKET, SO_LINGER, &now, sizeof now);
    };
    if (getpeername(customer.get(), reinterpret_cast<sockaddr*>(&from), &from_size) ||
        getsockname(customer.get(), reinterpret_cast<sockaddr*>(&to), &to_size)) return refuse();
    // The firewall has checked all of this. A local process that dials the
    // listener directly fails here, as would any mistake in the rules.
    const auto slot = slot_of(from.sin_addr);
    if (!slot || !public_target(to)) return refuse();
    char name[IFNAMSIZ];
    std::snprintf(name, sizeof name, "fwpoint%u", slot - 1);
    // The next customer of a slot gets the same address on a new adapter.
    // Binding to this adapter keeps old data from ever reaching them.
    if (setsockopt(customer.get(), SOL_SOCKET, SO_BINDTODEVICE, name, socklen_t(std::strlen(name) + 1))) return refuse();
    auto flow = std::make_unique<Flow>();
    int index = 0;
    socklen_t size = sizeof index;
    if (getsockopt(customer.get(), SOL_SOCKET, SO_BINDTOIFINDEX, &index, &size) || index <= 0) return refuse();
    flow->device = unsigned(index);
    Descriptor destination(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
    // Keepalives only towards the destination: probes would wake a phone.
    if (destination.get() < 0 || !sender(destination.get()) ||
        !option(destination.get(), IPPROTO_TCP, TCP_WINDOW_CLAMP, window_limit) ||
        !option(destination.get(), SOL_SOCKET, SO_KEEPALIVE, 1) ||
        !option(destination.get(), IPPROTO_TCP, TCP_KEEPIDLE, 600)) return refuse();
    if (connect(destination.get(), reinterpret_cast<const sockaddr*>(&to), sizeof to) && errno != EINPROGRESS) {
      ++totals_.failed;
      setsockopt(customer.get(), SOL_SOCKET, SO_LINGER, &now, sizeof now);
      return;
    }
    flow->side[0].fd = std::move(customer);
    flow->side[1].fd = std::move(destination);
    for (auto& side : flow->side) side.flow = flow.get();
    auto* added = flow.get();
    flows_.emplace(added, std::move(flow));
    ++totals_.opened;
    arrange(*added);
  }
  void accept_all() {
    for (int i = 0; i < 64; ++i) {
      Descriptor customer(accept4(listener_.get(), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC));
      if (customer.get() < 0) return;
      accept_one(std::move(customer));
    }
  }

  bool short_of_memory() const {
    char text[512];
    const auto n = pread(memory_.get(), text, sizeof text - 1, 0);
    if (n <= 0) return true;
    text[n] = 0;
    const char* tcp = std::strstr(text, "TCP:");
    const char* pages = tcp ? std::strstr(tcp, " mem ") : nullptr;
    return !pages || std::atol(pages + 5) >= (listening_ ? memory_low_ : memory_low_ * 3 / 4);
  }
  // Shutting a listener down frees its place in the socket table but keeps
  // its port and transparency, so it can listen again without privileges.
  void admission() {
    const bool pressed = short_of_memory();
    // Connections whose receiver has stopped reading hold the most memory
    // and do the least with it. They go first when the host runs short.
    if (pressed) sweep(limits_.stalled_short);
    const bool full = flows_.size() >= (listening_ ? limits_.flows : limits_.flows * 3 / 4) || pressed;
    if (full == !listening_) return;
    if (full) {
      accept_all();
      require(!shutdown(listener_.get(), SHUT_RD), "accelerator pause");
      ++totals_.pauses;
    } else {
      require(!listen(listener_.get(), 256), "accelerator resume");
    }
    listening_ = !full;
    epoll_event event{};
    event.events = EPOLLIN;
    require(!epoll_ctl(epoll_.get(), listening_ ? EPOLL_CTL_ADD : EPOLL_CTL_DEL, listener_.get(), &event),
            "accelerator listener events");
  }
  // A withdrawn session loses its adapter. Its connections end with it.
  void check_adapters() {
    std::map<unsigned, bool> present;
    std::vector<Flow*> gone;
    for (auto& [flow, owned] : flows_) {
      auto [entry, added] = present.try_emplace(flow->device);
      if (added) {
        char name[IFNAMSIZ];
        entry->second = if_indextoname(flow->device, name) != nullptr;
      }
      if (!entry->second) gone.push_back(flow);
    }
    for (auto* flow : gone) { ++totals_.aborted; finish(*flow, true); }
  }
  void sweep(std::chrono::seconds stalled) {
    const auto now = Time::now();
    std::vector<Flow*> late;
    for (auto& [flow, owned] : flows_) {
      const auto& a = flow->side[0];
      const auto& b = flow->side[1];
      const auto limit = !flow->connected ? limits_.connect : a.full || b.full ? stalled
                       : a.ended || b.ended ? limits_.half_closed : limits_.idle;
      if (!flow->broken && now - flow->moved >= limit) late.push_back(flow);
    }
    for (auto* flow : late) {
      ++(flow->connected ? totals_.aborted : totals_.failed);
      finish(*flow, true);
    }
  }

 public:
  // Needs CAP_NET_ADMIN. Everything after it does not.
  explicit Relay(Limits limits = {})
      : limits_(limits), listener_(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)),
        links_(socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_ROUTE)),
        epoll_(epoll_create1(EPOLL_CLOEXEC)), memory_(open("/proc/net/sockstat", O_RDONLY | O_CLOEXEC)) {
    require(listener_.get() >= 0 && links_.get() >= 0 && epoll_.get() >= 0 && memory_.get() >= 0, "accelerator setup");
    require(bool(std::ifstream("/proc/sys/net/ipv4/tcp_mem") >> memory_low_) && memory_low_ > 0, "accelerator memory limit");
    require(option(listener_.get(), SOL_SOCKET, SO_REUSEADDR, 1) && option(listener_.get(), IPPROTO_IP, IP_TRANSPARENT, 1),
            "accelerator transparency");
    require(sender(listener_.get()), "accelerator needs BBR");
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    at.sin_port = htons(listen_port);
    require(!bind(listener_.get(), reinterpret_cast<sockaddr*>(&at), sizeof at), "accelerator port");
    sockaddr_nl links{};
    links.nl_family = AF_NETLINK;
    links.nl_groups = RTMGRP_LINK;
    require(!bind(links_.get(), reinterpret_cast<sockaddr*>(&links), sizeof links), "accelerator adapters");
    const rlimit files{4096, 4096};
    require(!setrlimit(RLIMIT_NOFILE, &files), "accelerator descriptors");
  }
  int probe() const { return listener_.get(); }
  const Totals& totals() const { return totals_; }

  void serve(const volatile std::sig_atomic_t& stopping) {
    require(!listen(listener_.get(), 256), "accelerator listen");
    epoll_event event{};
    event.events = EPOLLIN;
    require(!epoll_ctl(epoll_.get(), EPOLL_CTL_ADD, listener_.get(), &event), "accelerator listener events");
    event.data.ptr = &links_;
    require(!epoll_ctl(epoll_.get(), EPOLL_CTL_ADD, links_.get(), &event), "accelerator adapter events");
    std::array<epoll_event, 128> ready;
    auto check = Time::now(), sweep_at = check;
    while (!stopping) {
      const int n = epoll_wait(epoll_.get(), ready.data(), int(ready.size()), broken_.empty() ? 250 : 10);
      if (n < 0 && errno == EINTR) continue;
      require(n >= 0, "accelerator wait");
      bool arrivals = false;
      for (int i = 0; i < n; ++i) {
        void* owner = ready[size_t(i)].data.ptr;
        if (!owner) { arrivals = true; continue; }
        if (owner == &links_) {
          while (recv(links_.get(), buffer_.data(), buffer_.size(), 0) > 0 || errno == ENOBUFS) errno = 0;
          sweep_links_ = true;
          continue;
        }
        auto& side = *static_cast<Side*>(owner);
        // An earlier event in this batch may have ended the flow.
        if (side.fd.get() >= 0) run(side, ready[size_t(i)].events);
      }
      if (!broken_.empty()) settle_broken();
      if (std::exchange(sweep_links_, false)) check_adapters();
      if (arrivals && listening_) accept_all();
      const auto now = Time::now();
      if (now >= check || flows_.size() >= limits_.flows) {
        admission();
        check = now + 250ms;
      }
      if (now >= sweep_at) {
        sweep(limits_.stalled);
        sweep_at = now + 5s;
      }
      dead_.clear();
    }
  }
};

inline int run(const volatile std::sig_atomic_t& stopping) {
  install_route();
  Relay relay;
  require(!setgroups(0, nullptr) && !setgid(user) && !setuid(user), "accelerator identity");
  point::restrict_worker(relay.probe());
  std::fprintf(stderr, "TCP accelerator ready\n");
  relay.serve(stopping);
  const auto& t = relay.totals();
  std::fprintf(stderr, "TCP accelerator stopped (opened %llu, refused %llu, unreachable %llu, aborted %llu, pauses %llu)\n",
               t.opened, t.refused, t.failed, t.aborted, t.pauses);
  return 0;
}
}  // namespace vpn::accelerator
