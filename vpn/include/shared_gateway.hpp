#pragma once
using namespace vpn;
// Linux only. Included in the daemon's private namespace after Device.
// The parent knows how to configure a TUN, but never parses DTLS data.
// The child owns every association and all packet I/O on one poll loop.
using Scratch = std::array<unsigned char, 16384>;

struct Rights {
  uint16_t slot{};
  iovec data{&slot, sizeof(slot)};
  alignas(cmsghdr) unsigned char ancillary[CMSG_SPACE(sizeof(int))]{};
  msghdr msg{};
  Rights() {
    msg.msg_iov = &data;
    msg.msg_iovlen = 1;
    msg.msg_control = ancillary;
    msg.msg_controllen = sizeof(ancillary);
  }
  void reply(int channel, int fd) {
    auto* h = CMSG_FIRSTHDR(&msg);
    h->cmsg_level = SOL_SOCKET;
    h->cmsg_type = SCM_RIGHTS;
    h->cmsg_len = CMSG_LEN(sizeof(fd));
    std::memcpy(CMSG_DATA(h), &fd, sizeof(fd));
    require(sendmsg(channel, &msg, MSG_NOSIGNAL) == sizeof(slot), "adapter reply");
  }
  void request(int channel, unsigned index) {
    slot = index + 1;
    require(send(channel, &slot, sizeof(slot), MSG_NOSIGNAL | MSG_DONTWAIT) == sizeof(slot), "adapter request");
  }
  int receive(int channel) {
    require(recvmsg(channel, &msg, MSG_CMSG_CLOEXEC | MSG_DONTWAIT) == sizeof(slot) &&
            !(msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)), "adapter reply");
    auto* h = CMSG_FIRSTHDR(&msg);
    if (!h) return -1;
    require(h->cmsg_level == SOL_SOCKET &&
            h->cmsg_type == SCM_RIGHTS && h->cmsg_len == CMSG_LEN(sizeof(int)), "adapter identity");
    int fd;
    std::memcpy(&fd, CMSG_DATA(h), sizeof(fd));
    return fd;
  }
};

#include "roaming.hpp"

#include "gateway_association.hpp"

bool authorized(const Association& peer, unsigned i, bool established = false) {
  if (peer.product) {
    const auto now=std::time(nullptr);
    if (!peer.admission.valid(now)) return false;
    if (established) return registry::product_continues(now, peer.admission.product_id);
    return registry::product_fresh(now) && registry::leases.accepts(peer.admission.product_id);
  }
  if (!registry::independent(i)) return true;
  const auto now = std::time(nullptr);
  return peer.admission.authorized(now, registry::leases.revision,
    registry::listed(i, registry::loaded[i], now));
}

// The shared dispatcher owns these claims on one thread. A renewal can
// replace only the same device and a device cannot occupy two local slots.
std::array<std::string,capacity::ceiling> product_owners;
// Written on the single dispatcher thread and sampled alongside the
// current associations. Replacing a live association is not a new user.
struct SessionEvents {
  unsigned long long opened{}, replaced{}, retired{}, adapter_failures{}, io_failures{}, handshake_failures{}, elapsed_ms{}, handshakes{}, revoked{}, closed{};
  std::array<unsigned long long,6> durations{};
};
SessionEvents events;

struct GatewaySlot {
  bool product = false;
  std::optional<RoamingCookie> cookie;
  std::unique_ptr<Association> current, candidate;
  std::unique_ptr<File> tun;
  Time::time_point earliest{};
  bool enabled = true, registry_fault = false;
  // A slot cannot reuse a request until its single reply is drained. A
  // cancelled candidate leaves a tombstone so late rights are closed.
  bool pending = false, allocating = false;
  Time::time_point deadline{};

  void promote() {
    const auto now = Time::now();
    require((registry::admission_key.empty() || candidate->admission.valid(std::time(nullptr))) &&
            admitted(candidate->local_slot - 1) &&
            authorized(*candidate, candidate->local_slot-1) && candidate->state->valid(now),
            "admission expired");
    const auto index = candidate->local_slot-1;
    require(candidate->product == product && product == registry::direct(index), "slot changed");
    if (product) {
      for (unsigned i=0;i<product_owners.size();++i)
        require(i==unsigned(index) ? product_owners[i].empty() || product_owners[i]==candidate->spki
                                  : product_owners[i]!=candidate->spki, "slot occupied");
    }
    candidate->control(now);
    if (product) product_owners[index]=candidate->spki;
    if (index!=31) {
      ++(current ? events.replaced : events.opened);
      ++events.handshakes;
      const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(now-candidate->observed_start).count();
      events.elapsed_ms+=ms;
      if (current) transport_metrics.replacement(ms);
      constexpr std::array<int,5> bounds{50,100,250,500,1000};
      ++events.durations[std::lower_bound(bounds.begin(),bounds.end(),ms)-bounds.begin()];
    }
    // Only an admitted device gets the larger queue. Listeners and unfinished
    // handshakes keep the default, so strangers cannot make the host hold more.
    widen_receive(candidate->socket.fd());
    current = std::move(candidate);
    std::fprintf(stderr, "Private point active\n");
  }

  void complete(int fd) {
    std::unique_ptr<File> received;
    if (fd >= 0) received = std::make_unique<File>(fd);
    require(pending, "unexpected adapter reply");
    pending = false;
    if (!candidate) {
      received.reset();
      std::fprintf(stderr, "Late adapter reply discarded\n");
      return;
    }
    try {
      require(received && enabled && Time::now() < deadline, "adapter denied or late");
      tun = std::move(received);
      promote();
    } catch (const std::exception&) {
      if (candidate && candidate->local_slot!=32) ++events.adapter_failures;
      tun.reset();
      candidate.reset();
    }
  }

  void retire(const char* reason = "shutdown") {
    if (current) {
      // Monitor sessions are excluded from customer metrics. Keep their
      // termination reason local, without logging identities or traffic.
      if (current->local_slot == 32)
        std::fprintf(stderr, "Monitor session ended (%s)\n", reason);
      try { current->control(Time::now(), true); } catch (const std::exception&) {}
      if (current->product) product_owners[current->local_slot-1].clear();
      if (current->local_slot!=32) ++events.retired;
      current.reset();
    }
    tun.reset();
  }
  void install(int channel, unsigned i) {
    candidate->local_slot = i + 1;
    if (tun) promote();
    else {
      Rights{}.request(channel, i);
      pending = true;
      deadline = Time::now() + 2s;
    }
  }

  void allocate(std::span<GatewaySlot> slots, int channel) {
    allocating = false;
    std::array<LocalRoute, capacity::ceiling> routes{};
    for (size_t i = 0; i < slots.size(); ++i) {
      auto& s = slots[i];
      const bool occupied = &s != this && s.candidate;
      routes[i] = {s.enabled && s.product, s.pending || occupied, product_owners[i],
                   occupied ? std::string_view(s.candidate->spki) : std::string_view{}};
    }
    auto index = choose_route(std::span(routes).first(slots.size()), candidate->spki);
    if (index == slots.size()) { candidate.reset(); return; }
    auto& target = slots[index];
    if (&target != this) target.candidate = std::move(candidate);
    try { target.install(channel, index); }
    catch (const std::exception&) { target.candidate.reset(); }
  }

  void run(Device& d, unsigned i, const Credentials& keys, int channel, pollfd* f,
           Scratch& buf, bool finish, bool immediate = false) {
    if (!enabled) {
      candidate.reset();
      retire("disabled");
      if (f[0].revents & POLLIN) {
        unsigned char discard{};
        recv(d.udp->fd(), &discard, 1, 0);
      }
      return;
    }
    if (current && (f[1].revents || f[2].revents || current->wake <= Time::now())) {
      try {
        require(!(f[2].revents & (POLLERR | POLLNVAL | POLLHUP)), "adapter lost");
        if (f[1].revents & POLLOUT) current->blocked = false;
        const auto taken = current->drain(f[1].revents, *d.pin, buf, tun->fd, d.internet, immediate);
        // A duplex turn sends as many packets as it received, at least one.
        if (f[2].revents & POLLIN)
          current->transmit(tun->fd, buf, d.internet, finish,
                            (f[1].revents & POLLIN) ? int(std::clamp<size_t>(taken, 1, 4)) : 4);
      } catch (const std::exception& error) {
        if (current->local_slot!=32) {
          if (std::string_view(error.what())=="peer closed") ++events.closed;
          else ++events.io_failures;
        }
        // Only fixed diagnostics from the transport may reach this log.
        constexpr std::string_view known[] = {
            "adapter lost", "UDP lost", "expired", "kernel receive", "gateway control",
            "assignment", "device admission", "peer closed", "packet send", "adapter closed",
            "control limit", "packet delivery"};
        const char* reason = "transport failure";
        for (auto name : known)
          if (name == error.what()) reason = name.data();
        retire(reason);
      }
    }
    if (product && !registry::product_fresh(std::time(nullptr))) {
      // Discard a waiting datagram to avoid polling a readable listener
      // continuously while the current connection is in grace.
      if (d.udp && (f[0].revents & POLLIN)) {
        unsigned char discard{};
        recv(d.udp->fd(), &discard, 1, 0);
      }
      if (!pending) candidate.reset();
    } else if (!pending && !candidate && (f[0].revents & POLLIN)) {
      Endpoint::Handle hello(nullptr, SSL_free);
      if (cookie) {
        earliest = Time::now() + 25ms;
        hello = cookie->listen(*d.udp, keys, d.local);
      }
      if (hello || (!cookie && select_peer(*d.udp, d.allowed))) {
        candidate = std::make_unique<Association>(std::move(*d.udp), keys, i + 1, std::move(hello));
        candidate->product = product;
        if (i!=31) ++transport_metrics.candidates;
        d.udp.reset();
        earliest = Time::now() + 250ms;
      }
    }
    if (pending) {
      if (candidate && Time::now() >= deadline) {
        candidate.reset();
        if (i!=31) ++events.adapter_failures;
        std::fprintf(stderr, "Adapter request expired\n");
      }
      return;
    }
    if (candidate && (f[3].revents || candidate->wake <= Time::now())) {
      try {
        CandidateTimer timer;
        if (candidate->advance(f[3].revents, *d.pin, buf, -1, d.internet, keys.factory())) {
          require(admitted(i) && authorized(*candidate,i), "revoked");
          if (product && !candidate->dual && d.internet) allocating = true;
          else install(channel, i);
        }
      } catch (const std::exception& error) {
        if (i!=31) {
          ++events.handshake_failures;
          ++transport_metrics.failures;
        }
        std::fprintf(stderr, "Admission ended (%s)\n", error.what());
        candidate.reset();
        if (!current) tun.reset();
      }
    }
    if (!pending && !candidate && !d.udp && d.local.sin_port != 0) {
      d.udp.emplace();
      reusable(*d.udp);
      listen_on(*d.udp, d.local);
    }
  }
};

// Refresh permissions even when there is no traffic. Retire both the
// established flow and any renewal before installing a different pin.
void refresh_pin(Device& device, GatewaySlot& slot, unsigned i) {
  const bool product = registry::direct(i);
  if (product != slot.product) {
    slot.retire("profile changed");
    slot.candidate.reset();
    device.pin.reset();
    registry::loaded[i].clear();
    slot.product=product;
  }
  if (product) {
    if (!device.pin) device.pin.emplace("product-ca.pem");
    if (slot.current && !authorized(*slot.current,i,true)) { ++events.revoked; slot.retire(); }
    // Keep packet I/O alive for the incumbent alone. New handshakes,
    // renewals and late adapter replies still pass the strict admission gate.
    const bool fresh = registry::product_fresh(std::time(nullptr));
    slot.enabled = (fresh || slot.current) && device.pin->current();
    return;
  }
  // Overflow adapters have no independent certificate or UDP listener.
  // With no complete D2 list they must remain closed, even during restart.
  if (registry::product_pool && i >= 32) {
    slot.enabled = false;
    return;
  }
  auto id = registry::active(i);
  if (!registry::permitted(i,id)) id.clear();
  if (id != registry::loaded[i]) {
    slot.candidate.reset();
    slot.retire("pin changed");
    device.pin.reset();
    if (!id.empty()) {
      device.pin.emplace(("pin-" + id + ".pem").c_str());
      require(registry::fingerprint(device.pin->certificate()) == id, "stored pin digest");
    }
    registry::loaded[i] = id;
  }
  if (slot.current && !authorized(*slot.current,i)) slot.retire("authorization expired");
  slot.enabled = device.pin && device.pin->current();
}

#include "session_counts.hpp"

// Phase 6. With more than one worker, worker k owns the slots whose index is
// k modulo the worker count and never touches any other slot: it closes
// their listeners and leaves them out of its wait. A slot, its socket, its
// adapter, its keys and its sequences therefore still have exactly one owner
// and one thread. The default is one worker, which is the previous design.
void dispatch(std::vector<Device>& devices, int channel, pid_t parent, unsigned worker = 0, unsigned workers = 1) {
  const bool internet = devices.front().internet;
  auto owned = [&](size_t i) { return i % workers == worker; };
  for (size_t i = 0; i < devices.size(); ++i)
    if (!owned(i)) devices[i].udp.reset();
  // Any descriptor this worker owns will do for the nonblocking check.
  int probe = channel;
  for (size_t i = 0; i < devices.size() && probe == channel; ++i)
    if (owned(i) && devices[i].udp) probe = devices[i].udp->fd();
  if (!registry::managed) restrict_worker(probe);
  int factory = -1;
#if defined(FW_KERNEL_GATEWAY) && defined(FW_AEGIS_MANAGED)
  std::optional<File> gateway;
  if (internet && registry::managed && experimental::hardware_available()) {
    int fd = open("/dev/fortiswire-gateway", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (fd >= 0) factory = gateway.emplace(fd).fd;
    else require(errno == ENOENT, "kernel gateway unavailable");
  }
#endif
  Credentials keys("server", device_suites(), BufferMode::compact,
                   internet && dual_stack() ? fortiswire::Profile::dual :
                   internet ? fortiswire::Profile::internet : fortiswire::Profile::pool, "ca.pem", nullptr, factory);
  std::optional<Credentials> product_keys;
  if (registry::product_pool) {
    require(internet && registry::managed,"product gateway");
    trial::configure(std::getenv("FW_TRIAL_ENV"),std::getenv("FW_TRIAL_ACCOUNT_IP"),std::getenv("FW_TRIAL_DIRECTORY_IP"),
                     std::getenv("FW_TRIAL_LIVE_ACCOUNT_IP"),std::getenv("FW_TRIAL_LIVE_DIRECTORY_IP"));
    if (const auto* path = std::getenv("FW_TRIAL_RECEIPT_KEY")) {
      require(trial::configured,"trial endpoints required");
      trial::signer.load(path);
    }
    product_keys.emplace("server", device_suites(), BufferMode::compact, keys.profile(),
                         "product-ca.pem", nullptr, factory);
    product_keys->configure_listener(RoamingCookie::configure);
    const auto* extended = std::getenv("FW_ADAPTIVE_SESSION");
    if (!extended || !std::strcmp(extended,"1"))
      product_keys->configure_listener(adaptive::configure);
  }
  if (registry::managed) {
    // Load the server key before giving up filesystem and network privileges.
    require(!setgroups(0, nullptr) && !setgid(65533) && !setuid(65533) &&
            !prctl(PR_SET_PDEATHSIG, SIGKILL) && getppid() == parent, "gateway identity");
    restrict_worker(probe);
  }
  const char* offload = std::getenv("FORTIS_DOCKER_RX_OFFLOAD");
  const bool finish = offload && !std::strcmp(offload, "yes");
  std::vector<GatewaySlot> slots(devices.size());
  if (registry::managed) {
    keys.configure_listener(RoamingCookie::configure);
    for (size_t i = 0; i < devices.size(); ++i)
      if (owned(i) && devices[i].allowed.roaming) slots[i].cookie.emplace();
  }
  std::vector<pollfd> fds(4 * slots.size() + 1);
  fds.back() = {channel, POLLIN, 0};
  // Linux checks the array length against RLIMIT_NOFILE, even for fd=-1.
  // 256 slots × four event positions + one control socket exceeds a 1024
  // limit. Keep stable event positions for run(), but poll only live FDs.
  // Reserve once so the packet loop never allocates these buffers again.
  std::vector<pollfd> active;
  std::vector<size_t> positions;
  if (slots.size() > 32) {
    active.reserve(fds.size());
    positions.reserve(fds.size());
  }
  alignas(16) Scratch scratch{};
  auto check = Time::now();
  auto report_at = check;
#ifdef FW_PATH_COUNTERS
  const PathReport report{"shared-gateway"};
#endif
  if (const auto* once = std::getenv("FW_SINGLE_PASS")) single_pass = !std::strcmp(once, "yes");
  if (const auto* pressure = std::getenv("FW_SEND_PRESSURE")) pressure_gate = std::strcmp(pressure, "fail") != 0;
  if (const auto* df = std::getenv("FW_OUTER_DF")) outer_df = std::strcmp(df, "off") != 0;
  if (const auto* queue = std::getenv("FW_RECEIVE_BUFFER"); queue && !std::strcmp(queue, "system")) session_receive_buffer = 0;
  // Experiment, off by default. Only a value of 2 to 4 turns it on.
  if (const auto* share = std::getenv("FW_AGGREGATE")) {
    const int wanted = std::atoi(share);
    aggregate = wanted >= 2 && wanted <= int(aggregate_limit) ? unsigned(wanted) : 0;
  }
#ifdef FW_KERNEL_GATEWAY
  if (const auto* batch = std::getenv("FW_GATEWAY_BATCH")) gateway_batching = std::strcmp(batch, "no") != 0;
#endif
  // Unset keeps the default of four. FW_RECEIVE_BURST=1 is the off switch.
  // Any value other than 2, 4 or 8 also selects one record per wakeup, so a
  // mistyped setting falls back to the simplest loop.
  if (const auto* burst = std::getenv("FW_RECEIVE_BURST")) {
    const std::string_view value = burst;
    receive_burst = value == "2" ? 2 : value == "4" ? 4 : value == "8" ? 8 : 1;
  }
  while (!stopping) {
    auto now = Time::now();
    if (now >= check) {
      registry::refresh_leases();
      for (unsigned i = 0; i < slots.size(); ++i) {
        auto& slot = slots[i];
        if (!owned(i)) continue;
        if (!registry::managed) {
          slot.enabled = admitted(i);
          continue;
        }
        try {
          refresh_pin(devices[i], slot, i);
          slot.registry_fault = false;
        } catch (const std::runtime_error&) {
          // An unreadable or malformed grant must never retain its previous
          // authority. Keep the broker alive for independently pinned slots.
          if (!slot.registry_fault) std::fprintf(stderr, "Gateway slot disabled: registry error\n");
          slot.registry_fault = true;
          slot.enabled = false;
          slot.candidate.reset();
          slot.retire("registry unavailable");
          devices[i].pin.reset();
          registry::loaded[i].clear();
        }
      }
      if (now>=report_at) {
        session_reporter.sample(slots);
        report_at=now+5s;
      }
      check = now + 200ms;
    }
    auto until = check;
    for (unsigned i = 0; i < slots.size(); ++i) {
      auto& s = slots[i];
      auto* f = &fds[i * 4];
      if (!owned(i)) {
        for (int k = 0; k < 4; ++k) f[k] = {-1, 0, 0};
        continue;
      }
      auto& sock = devices[i].udp;
      f[0] = {sock && !s.pending && now >= s.earliest ? sock->fd() : -1, POLLIN, 0};
      const bool held = pressure_gate && s.current && s.current->blocked;
      f[1] = {s.current ? s.current->socket.fd() : -1, short(POLLIN | (held ? POLLOUT : 0)), 0};
      f[2] = {s.tun && !held ? s.tun->fd : -1, POLLIN, 0};
      f[3] = {s.candidate && !s.pending ? s.candidate->socket.fd() : -1, POLLIN, 0};
      if (sock && s.earliest > now) until = std::min(until, s.earliest);
      if (s.current) until = std::min(until, s.current->wake);
      if (s.candidate) until = std::min(until, s.pending ? s.deadline : s.candidate->wake);
      if (!s.enabled && (s.current || s.candidate)) until = now;
    }
    auto ms = std::chrono::ceil<std::chrono::milliseconds>(until - now).count();
    const int timeout = std::max(0, int(ms));
    int n;
    if (slots.size() <= 32) {
      n = poll(fds.data(), fds.size(), timeout);
    } else {
      active.clear();
      positions.clear();
      for (size_t i = 0; i < fds.size(); ++i) {
        if (fds[i].fd < 0) continue;
        active.push_back(fds[i]);
        positions.push_back(i);
      }
      n = poll(active.data(), active.size(), timeout);
      if (n >= 0)
        for (size_t i = 0; i < active.size(); ++i)
          fds[positions[i]].revents = active[i].revents;
    }
    if (n < 0 && errno == EINTR) continue;
    require(n >= 0, "gateway poll");
    const bool immediate = n > 0 && Time::now() - now < 50us;
#ifdef FW_PATH_COUNTERS
    ++path_counters.wakeups;
    path_counters.timeouts += !n;
    for (unsigned i = 0; i < slots.size(); ++i) {
      path_counters.socket_ready += bool(fds[4 * i + 1].revents & POLLIN);
      path_counters.adapter_ready += bool(fds[4 * i + 2].revents & POLLIN);
    }
#endif
    if ((fds.back().revents & (POLLHUP | POLLERR | POLLNVAL)) || stopping) break;
    for (unsigned i = 0; i < slots.size(); ++i)
      if (owned(i)) slots[i].run(devices[i], i, slots[i].product ? *product_keys : keys, channel, &fds[4 * i], scratch, finish, immediate);
    // Finish after consuming the readiness snapshot for the previous owners.
    if (fds.back().revents & POLLIN) {
      Rights reply;
      int fd = reply.receive(channel);
      require(reply.slot && reply.slot <= slots.size(), "adapter slot");
      slots[reply.slot - 1].complete(fd);
    }
    // Moving a socket invalidates its old poll index. Drain this snapshot first.
    for (auto& s : slots) if (s.allocating) s.allocate(slots, channel);
  }
  for (auto& s : slots) s.retire();
}

void shared_gateway(std::vector<Device>& devices) {
  for (auto& d : devices) if (d.udp) reusable(*d.udp);
  // Several dispatcher processes, each owning its own share of the slots.
  // A managed gateway uses one per online CPU, at most four. The lab modes
  // use one. FW_GATEWAY_WORKERS=N sets it, and 1 restores a single
  // dispatcher. A product pool hands sessions from one slot to another, so
  // it always uses one worker.
  unsigned workers = 1;
  if (registry::managed) {
    const long online = sysconf(_SC_NPROCESSORS_ONLN);
    workers = unsigned(std::clamp<long>(online, 1, 4));
  }
  if (const auto* wanted = std::getenv("FW_GATEWAY_WORKERS")) {
    const int n = std::atoi(wanted);
    if (n >= 1 && n <= 8) workers = unsigned(n);
  }
  registry::remember_checkpoint();
  if (registry::product_pool || workers > devices.size()) workers = 1;
  session_reporter.start();
  auto parent = getpid();
  std::vector<std::unique_ptr<File>> channels;
  std::vector<std::unique_ptr<Child>> children;
  for (unsigned k = 0; k < workers; ++k) {
    int pair[2];
    require(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair), "gateway channel");
    File supervisor(pair[0]), worker(pair[1]);
    auto pid = fork();
    require(pid >= 0, "gateway fork");
    if (!pid) {
      supervisor.reset();
      channels.clear();  // a worker holds no other worker's channel
      if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != parent) _exit(2);
      try {
        dispatch(devices, worker.fd, parent, k, workers);
        _exit(0);
      } catch (const std::exception& e) {
        std::fprintf(stderr, "Gateway stopped (%s)\n", e.what());
        _exit(1);
      }
    }
    children.push_back(std::make_unique<Child>(pid));
    channels.push_back(std::make_unique<File>(std::exchange(supervisor.fd, -1)));
  }
  for (auto& d : devices) d.udp.reset();
  const auto profile = gateway_capacity::profile(unsigned(devices.size()));
  std::optional<gateway_capacity::Owner> owner;
  if (registry::managed) owner.emplace(profile);
  std::vector<pollfd> waits(workers);
  while (!stopping) {
    for (unsigned k = 0; k < workers; ++k) waits[k] = {channels[k]->fd, POLLIN, 0};
    session_reporter.publish(unsigned(devices.size()));
    int n = poll(waits.data(), waits.size(), 250);
    if (!n || (n < 0 && errno == EINTR)) continue;
    require(n > 0, "gateway worker lost");
    for (unsigned k = 0; k < workers; ++k) {
      if (!waits[k].revents) continue;
      const int channel = channels[k]->fd;
      uint16_t slot{};
      // A worker may only ask for an adapter of a slot it owns.
      require(recv(channel, &slot, sizeof(slot), MSG_TRUNC) == sizeof(slot) && slot && slot <= devices.size() &&
              (slot - 1) % workers == k, "gateway worker lost");
      try {
        std::optional<gateway_capacity::Lock> lock;
        if (registry::managed) lock.emplace(LOCK_SH | LOCK_NB);
        registry::refresh_leases();
        require(admitted(slot - 1), "revoked");
        if (registry::managed) gateway_capacity::admit(profile, slot);
        Adapter tun(slot - 1);
        tun.activate(slot, devices.front().internet && dual_stack());
        Rights reply;
        reply.slot = slot;
        reply.reply(channel, tun.fd());
      } catch (const std::exception&) {
        require(send(channel, &slot, sizeof(slot), MSG_NOSIGNAL) == sizeof(slot), "gateway denied");
      }
    }
  }
  channels.clear();
}
