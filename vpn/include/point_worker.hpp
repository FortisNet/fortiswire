#pragma once
// Explicitly provisioned point-to-point transport. No discovery or route privileges.
// The supervisor passes a nonblocking packet descriptor and controls stdin.
#include "session.hpp"
#include "point_state.hpp"
#include "path_quality.hpp"
#include "standby_cadence.hpp"
#include "point_lease.hpp"
#include "exit_route.hpp"
#include <atomic>
#include <charconv>
#include <cstdio>
#include <csignal>
#include <string_view>
#ifdef __linux__
#include <linux/capability.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif

namespace vpn::point {
using namespace vpn::lab;
using namespace std::chrono_literals;
constexpr Route outbound{{192, 0, 2, 1}, {192, 0, 2, 2}};

inline unsigned integer(std::string_view text, unsigned maximum) {
  unsigned value{};
  auto last = text.data() + text.size();
  auto parsed = std::from_chars(text.data(), last, value);
  require(parsed.ec == std::errc{} && parsed.ptr == last && value && value <= maximum, "invalid number");
  return value;
}

inline sockaddr_in address(const char* host, const char* port) {
  sockaddr_in result{};
#ifdef __APPLE__
  result.sin_len = sizeof(result);
#endif
  result.sin_family = AF_INET;
  result.sin_port = htons(integer(port, 65535));
  require(inet_pton(AF_INET, host, &result.sin_addr) == 1, "literal IPv4 required");
  auto ip = ntohl(result.sin_addr.s_addr);
  require(ip >= 0x01000000 && ip < 0xe0000000 && (ip >> 8) != 0xc00002, "invalid outer address");
  return result;
}

// Optional per-association counters. Count accepted inner IP bytes only.
struct Traffic {
  std::atomic<uint64_t> sent{0}, received{0}, adapter_drops{0};
  // Packets whose sequence was spent while the outer socket refused the datagram.
  std::atomic<uint64_t> send_drops{0};
  // Monotonic control progress for local handoff policy. Does not extend a lease.
  std::atomic<int64_t> last_control_ms{0};
  // Receipt time advances only when the peer acknowledges a newer control.
  std::atomic<int64_t> ack_received_ms{0};
  std::atomic<unsigned> control_window{0};
  std::atomic<bool> steady_path{false};
  std::atomic<int> loss_permille{-1}, jitter_ms{-1};
  std::atomic<bool> armed{false}, fast{false};
#ifdef FW_LOOPBACK_TEST
  std::atomic<bool> fixed_cadence{false};
#endif
};

// Outer datagrams may be fragmented by default: a smaller hop then costs
// speed, not the connection. FW_OUTER_DF=on keeps Don't Fragment set.
// Measurements are in docs/benchmarks/two-guest-lab.
#ifndef OUTER_DF_DEFAULT
#define OUTER_DF_DEFAULT false
#endif
// Embedded clients supply their own control channel and credential directory.
// They never redirect process-wide stdio or change the working directory.
struct Supervisor {
  int input = STDIN_FILENO;
  int output = STDOUT_FILENO;
  std::string directory;
  bool mobile = false;
  bool overlap = false;
  Traffic* traffic = nullptr;
  EVP_PKEY* private_key = nullptr;
  bool mobile_dual = false;
  // Optional second descriptor owned by the embedded controller. A candidate
  // starts on a private datagram socket. Only T can grant it the actual TUN.
  int promoted_adapter = -1;
#if defined(FW_KERNEL_GATEWAY) && defined(FW_AEGIS_LONDON)
  int gateway = -1;
#endif
  bool rapid_controls = false;
  std::string_view admission{}; // borrowed for this synchronous transfer only
  X509* renewed_certificate = nullptr; // borrowed during transfer
  // For mobile clients. Ask for renewal early enough that this many
  // milliseconds of traffic at the observed record rate still fit, up to
  // half a key. At low rates this equals the fixed reserve. Zero keeps the
  // fixed reserve at every rate.
  unsigned renewal_headroom_ms = 3000;
  // Let routers fragment outer datagrams instead of dropping them: clears
  // Don't Fragment on Linux and Android. True keeps the flag, as before.
  bool outer_df = OUTER_DF_DEFAULT;
  // Off by default. On Linux and Android, receive and send up to this many
  // datagrams per system call on the userspace record path. Zero or one
  // keeps one call per datagram.
  unsigned socket_batch = 0;
  // Off by default, and only with socket_batch. Send equal-length datagrams
  // of one turn through UDP_SEGMENT.
  bool socket_segment = false;
  // A send refused by a full socket loses that packet and keeps the session.
  // The worker then leaves the adapter alone until the socket is writable.
  // False restores the old rule: the first refused send ends the session.
  bool send_pressure = true;
  // Experiment A, off by default. Validate each IPv4 exit packet once and
  // pass proof to the encoder or deliverer, instead of validating twice.
  bool single_pass = false;
  // Experiment, plan phase 8, off by default. With a value above one, IPv4
  // exit packets that are waiting together share a record, up to four, and
  // records that carry several are accepted. The peer must have it on too:
  // a peer without it refuses such records. Nothing ever waits to fill one.
  unsigned aggregate = 0;
  // Most records taken per socket wakeup, 1 to 8. Four is the default.
  // One restores the scalar loop: one record, then back to the wait.
  unsigned receive_burst = 4;
#ifdef FW_PATH_COUNTERS
  PathCounters* counters = nullptr; // test builds: receives the totals instead of stderr
#endif
  void notify(char state) const {
    require(write(output, &state, 1) == 1, "supervisor unavailable");
  }
};

inline void handshake(Endpoint& ep, int fd, int control) {
  auto deadline = Time::now() + 6s;
  for (int i = 0; i < 128 && Time::now() < deadline; ++i) {
    require(ep.step(), "handshake refused");
    if (ep.ready()) return;
    auto wake = ep.wakeup(deadline);
    auto wait = std::chrono::ceil<std::chrono::milliseconds>(wake - Time::now()).count();
    pollfd events[]{{control, POLLIN, 0}, {fd, POLLIN, 0}};
    auto n = poll(events, 2, std::max(0, int(wait)));
    if (n < 0 && errno == EINTR) continue;
    require(n >= 0 && !events[0].revents, "setup cancelled");
    if (Time::now() >= wake) require(ep.on_timeout(), "handshake timer");
  }
  throw std::runtime_error("handshake expired");
}

inline void restrict_worker(int packets) {
#ifdef __linux__
  __user_cap_header_struct hdr{_LINUX_CAPABILITY_VERSION_3, 0};
  __user_cap_data_struct caps[2]{};
  require(!prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) && !syscall(SYS_capset, &hdr, caps), "drop privileges");
#endif
  auto flags = fcntl(packets, F_GETFL);
  require(packets > 2 && flags >= 0 && (flags & O_NONBLOCK), "packet adapter required");
}

// The packet descriptor carries whole datagrams. A full adapter should
// lose only this packet, never block the DTLS control loop. A short write
// or a permanent descriptor error still terminates the worker.
inline void deliver_packet(int fd, Bytes packet, Traffic* traffic = nullptr) {
  auto n = write(fd, packet.data(), packet.size());
  FW_COUNT(deliver_calls, 1);
  if (n < 0 && errno == EINTR) {
    n = write(fd, packet.data(), packet.size());
    FW_COUNT(deliver_calls, 1);
  }
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS || errno == EINTR)) {
    FW_COUNT(adapter_drops, 1);
    if (traffic) traffic->adapter_drops.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  require(n == ssize_t(packet.size()), "packet write");
  FW_COUNTERS(++path_counters.delivered; path_counters.delivered_bytes += packet.size());
  if (traffic) traffic->received.fetch_add(packet.size(), std::memory_order_relaxed);
}

inline void transfer(bool server, Socket& sock, int packets, bool pooled = false, Byte slot = 0,
                     const PeerCertificate* pinned = nullptr, bool internet = false, const Supervisor& supervisor = {}) {
  require(!internet || pooled, "exit requires a pinned lease");
  require(supervisor.admission.empty() || (!server && internet && pooled && supervisor.admission.size() <= 768),
          "admission profile");
#ifdef FW_PATH_COUNTERS
  path_counters = {};
  const PathReport report{server ? "point-server" : "point-client", supervisor.counters};
#endif
  const auto* offload = std::getenv("FORTIS_DOCKER_RX_OFFLOAD");
  const bool finish_checksum = internet && server && offload && !std::strcmp(offload, "yes");
  Assignment assignment(server, server && !pooled ? 1 : slot);
  const bool dual = internet && (supervisor.mobile ? supervisor.mobile_dual : dual_stack());
  const auto profile = dual ? fortiswire::Profile::dual : internet ? fortiswire::Profile::internet : pooled ? fortiswire::Profile::pool : fortiswire::Profile::point;
  const auto& prefix = supervisor.directory;
  Credentials credentials(prefix + (server ? "server" : "client"), device_suites(), BufferMode::compact, profile,
                          (prefix + "ca.pem").c_str(), supervisor.private_key);
  if (!server && supervisor.renewed_certificate) credentials.use_client_certificate(supervisor.renewed_certificate);
  std::optional<PeerCertificate> expected;
  if (!pinned) pinned = &expected.emplace((prefix + (server ? "client.pem" : "server.pem")).c_str());
  const auto expiry_hint = adaptive::expiry(supervisor.admission);
  if (!server && supervisor.mobile && expiry_hint) credentials.configure_listener(adaptive::configure);
  Endpoint ep(credentials, sock, server);
  handshake(ep, sock.fd(), supervisor.input);
  require(ep.authorized_peer(*pinned), "peer pin");
  allow_outer_fragmentation(sock.fd(), !supervisor.outer_df);
  ep.tolerate_send_pressure(supervisor.send_pressure);
  ep.socket_batch(supervisor.socket_batch, supervisor.socket_segment);
#if defined(FW_KERNEL_GATEWAY) && defined(FW_AEGIS_LONDON)
  if (server && internet)
    require(ep.bind_gateway(supervisor.gateway), "kernel session installation");
#endif
  auto route = server ? Route{outbound.destination, outbound.source} : outbound;
  Route reverse{route.destination, route.source};
  const auto start = Time::now();
  auto next = start;
  PointState state(server, start, ep.extended(), ep.spread(), expiry_hint - std::time(nullptr));
  using Event = PointState::Event;
  alignas(16) std::array<Byte, 16384> scratch{};
  // Only the owner of a verified spare opts in. A delayed ACK can arrive
  // after the uplink is lost. Remember when its request actually left.
  StandbyCadence cadence;
  PathQuality quality;
  bool fast = false;
  unsigned sample_gaps = 0;
  // Cover the full six-second liveness window at twenty sends per second.
  std::array<Time::time_point, 128> control_sent{};
  auto send_control = [&](bool closing = false) {
    auto control = state.message(closing);
    if (fast)
      control_sent[read16(control, 3) % control_sent.size()] = Time::now();
    if (!pooled) return ep.write(control);
    std::array<Byte, 8> extended{};
    std::copy(control.begin(), control.end(), extended.begin());
    extended.back() = assignment.slot();
    if (!supervisor.admission.empty() && !state.active() && !closing) {
      // Retransmit in encrypted control records until both sides grant.
      std::array<Byte, 776> frame;
      std::copy(extended.begin(), extended.end(), frame.begin());
      std::copy(supervisor.admission.begin(),supervisor.admission.end(),frame.begin()+8);
      return ep.write(Bytes(frame).first(8 + supervisor.admission.size()));
    }
    return ep.write(extended);
  };
  // Set by a refused send. While it is set the adapter is not read, so the
  // backlog stays in the adapter queue instead of spending sequences on
  // records the socket will refuse.
  bool blocked = false;
  Time::time_point blocked_since{};
  auto transmit = [&](Bytes record) {
    if (record.empty()) {
      FW_COUNT(out_denied, 1);
      return;
    }
    const auto outcome = ep.send(record);
    require(outcome != Sent::failed, "packet send");
    if (outcome == Sent::dropped && !blocked) {
      blocked = true;
      blocked_since = Time::now();
    }
    if (!supervisor.traffic) return;
    if (outcome == Sent::delivered)
      supervisor.traffic->sent.fetch_add(record.size() - single_header, std::memory_order_relaxed);
    else supervisor.traffic->send_drops.fetch_add(1, std::memory_order_relaxed);
  };
  uint32_t received = 0;
  bool requested = false;
  RenewalReserve reserve(start, std::chrono::milliseconds(supervisor.renewal_headroom_ms));
  // Only opportunistically drain a nonblocking adapter. A duplex wakeup
  // gets one record per direction. No packet waits for a batch to fill.
  Drain drain;
  ReceiveDrain receive(supervisor.receive_burst);
  // A wakeup this soon after the wait began means the socket already held data.
  constexpr auto immediate_wake = std::chrono::microseconds(50);
  const auto flags = fcntl(packets, F_GETFL);
  const bool burst = flags >= 0 && (flags & O_NONBLOCK);
  while (ep.ready()) {
    auto now = Time::now();
    require(state.valid(now), "lease or peer expired");
    // Loss hides the peer's writes from a count of arrivals. The highest
    // authenticated sequence does not, so use whichever is larger.
    const auto peer_used = std::max(received, ep.peer_writes());
    const auto spent = PointState::record_budget - std::min(PointState::record_budget, ep.writes_left());
    if (supervisor.mobile && !requested &&
        state.refresh_due(now, ep.writes_left(), peer_used, reserve.update(now, std::max(spent, peer_used)))) {
      requested = true;
      FW_COUNT(renewals, 1);
      if (!supervisor.overlap) require(send_control(true), "close before refresh");
      supervisor.notify('N');
      if (!supervisor.overlap) return;
    }
    if (auto* meter = supervisor.traffic; meter && supervisor.mobile && state.active()) {
      const bool armed = meter->armed.load(std::memory_order_relaxed);
      const auto bytes = meter->sent.load(std::memory_order_relaxed) +
                         meter->received.load(std::memory_order_relaxed);
      bool accelerated = cadence.update(now, armed, bytes);
#ifdef FW_LOOPBACK_TEST
      accelerated |= armed && meter->fixed_cadence.load(std::memory_order_relaxed);
#endif
      if (accelerated != fast) {
        fast = accelerated;
        sample_gaps = 0;
        if (fast) next = now;  // Wake on the first inner packet, not the next timer.
        meter->fast.store(fast, std::memory_order_relaxed);
      }
    }
    // A control that is due while the socket is full waits for room, for at
    // most three seconds. After that it is attempted regardless.
    const bool hold_control = blocked && now >= next && now - blocked_since < 3s;
    if (now >= next && !hold_control) {
      FW_COUNTERS(path_counters.late(uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(now - next).count())));
      require(send_control(), "control write");
      if (!fast) {
        next = StandbyCadence::idle_deadline(now, supervisor.rapid_controls, state.control_interval(now));
      } else if (sample_gaps) {
        --sample_gaps;
        next = now + StandbyCadence::sample_gap;
      } else {
        next = now + StandbyCadence::interval(supervisor.rapid_controls, quality.windowSize(),
                                             quality.jitterMs(), quality.lossPermille());
      }
    }
    pollfd fds[]{{supervisor.input, POLLIN, 0},
                 {sock.fd(), short(POLLIN | (blocked ? POLLOUT : 0)), 0},
                 {state.active() && !blocked ? packets : -1, POLLIN, 0}};
    auto delay = hold_control ? 20 : std::chrono::ceil<std::chrono::milliseconds>(next - now).count();
    // Datagrams already taken from the socket by a batched receive are
    // handled now. The wait must not sleep on them.
    const bool carried = ep.pending() > 0;
    auto n = poll(fds, 3, carried ? 0 : int(delay));
    if (carried && n >= 0) fds[1].revents |= POLLIN;
    if (n < 0 && errno == EINTR) continue;
    require(n >= 0, "wait");
    FW_COUNTERS(++path_counters.wakeups; path_counters.timeouts += !n;
                path_counters.socket_ready += bool(fds[1].revents & POLLIN);
                path_counters.adapter_ready += bool(fds[2].revents & POLLIN));
    const auto waited = Time::now() - now;
    now += waited;
    require(state.valid(now), "expired");
    if (fds[0].revents) {
      char command{};
      if (read(supervisor.input, &command, 1) != 1 || command == 'X') {
        send_control(true);
        return;
      }
      if (command == 'T' && supervisor.mobile && !server && pooled && state.active() &&
          supervisor.promoted_adapter >= 0 && packets != supervisor.promoted_adapter) {
        packets = supervisor.promoted_adapter;
        supervisor.notify('T');
        continue; // Discard readiness from the isolated socket.
      }
      // A different gateway has its own lease. Stop consuming packets before
      // acknowledging M, then release this lease when the controller commits.
      if (command == 'M' && supervisor.mobile && !server && pooled && state.active()) {
        supervisor.notify('M');
        pollfd release{supervisor.input, POLLIN, 0};
        char disposition{};
        if (poll(&release, 1, 3000) == 1 && read(supervisor.input, &disposition, 1) == 1 &&
            disposition == 'U' && state.valid(Time::now())) {
          // Controller has joined the failed candidate. No new lease or
          // counter reset. Recheck expiry before reading the adapter again.
          supervisor.notify('U');
          next = Time::now();
          continue;
        }
        send_control(true);
        return;
      }
      // The local controller has authenticated a successor on a different
      // socket. Relinquish the adapter without closing the peer's route.
      if (command == 'H' && !server && pooled && state.active()) {
        supervisor.notify('H');
        // Park the old socket until cutover so a final heartbeat cannot
        // encounter a closed port. No adapter or DTLS I/O after H.
        pollfd release{supervisor.input, POLLIN, 0};
        poll(&release, 1, 6000);
        return;
      }
      require(command == 'G' && state.grant(), "invalid grant");
      next = now;
    }
    fds[1].revents = forgive_path_size(fds[1].fd, fds[1].revents);
    for (auto& fd : fds) require(!(fd.revents & (POLLNVAL | POLLERR | POLLHUP)), "descriptor lost");
    if (fds[1].revents & POLLOUT) {
      blocked = false;
      // A held control goes out first, before the adapter is read again.
      if (now >= next) continue;
    }
    size_t inbound_taken = 0;
    if (fds[1].revents & POLLIN) {
     // One iteration is the scalar path. Later iterations only run when the
     // opt-in budget allows, and stop at the first read that finds nothing.
     const auto turn = now;
     // With socket batching one call returns what is queued, up to the
     // maximum, so the adaptive budget is not needed to avoid empty reads.
     const size_t inbound_budget = ep.socket_batching() > 1 ? std::max<size_t>(receive.maximum, ep.pending())
                                                            : receive.budget(waited < immediate_wake);
     bool drained = false, skip_adapter = false;
     for (size_t attempt = 0; inbound_taken < inbound_budget && attempt < 2 * ReceiveDrain::ceiling; ++attempt) {
      if (attempt && ep.batch_drained()) { drained = true; break; }
      if (attempt) {
        // Recheck the lease between records and bound the time of one turn.
        now = Time::now();
        require(state.valid(now), "expired");
        if (now - turn > std::chrono::microseconds(500)) break;
      }
      auto data = ep.read(scratch);
      if (data.empty()) {
        if (ep.idle() || !ep.ready()) { drained = true; skip_adapter = !attempt; break; }
        if (inbound_budget == 1) { skip_adapter = true; break; }
        continue;
      }
      ++inbound_taken;
      ++received;
      if (data[0] == 2) {
        if (pooled) {
          require(data.size() == 8 && assignment.observe(data[7], data[2] == 0 && read16(data, 5) == 0),
                  "invalid assignment");
          data = data.first(7);
        }
        const bool established = state.active();
        const auto event = state.observe(data, now);
        if (established && supervisor.mobile && supervisor.traffic && event != Event::stop) {
          quality.observe(read16(data, 3), now);
          if (!quality.steady()) sample_gaps = 0;
          supervisor.traffic->control_window.store(quality.windowSize(), std::memory_order_relaxed);
          supervisor.traffic->steady_path.store(quality.steady(), std::memory_order_relaxed);
          supervisor.traffic->loss_permille.store(quality.lossPermille(), std::memory_order_relaxed);
          supervisor.traffic->jitter_ms.store(quality.jitterMs(), std::memory_order_relaxed);
        }
        if (supervisor.traffic && state.active() && event != Event::stop && state.last_ack() == now) {
          auto progress = now;
          if (fast) {
            auto sent = control_sent[read16(data, 5) % control_sent.size()];
            if (sent != Time::time_point{} && now - sent < 6s) {
              progress = sent;
              if (StandbyCadence::skip_early(supervisor.rapid_controls, quality.steady(),
                                             quality.jitterMs(), now - sent)) {
                next = now + StandbyCadence::resume_delay;
                sample_gaps = StandbyCadence::sample_gaps;
              }
            }
          }
          supervisor.traffic->ack_received_ms.store(
              std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count(),
              std::memory_order_relaxed);
          supervisor.traffic->last_control_ms.store(
              std::chrono::duration_cast<std::chrono::milliseconds>(progress.time_since_epoch()).count(),
              std::memory_order_release);
        }
        switch (event) {
          case Event::configure:
            if (pooled) {
              auto assigned = lease_route(assignment.slot());
              route = server ? Route{assigned.destination, assigned.source} : assigned;
              reverse = Route{route.destination, route.source};
            }
            supervisor.notify('P');
            if (pooled && !server) supervisor.notify(char(assignment.slot()));
            break;
          case Event::ready:
            if (supervisor.mobile) {
              const auto suite = ep.data_suite();
              if (suite == name(Suite::aes128) || suite == dtls13_name(Suite::aes128)) supervisor.notify('A');
              else if (suite == name(Suite::chacha) || suite == dtls13_name(Suite::chacha)) supervisor.notify('C');
#if defined(FW_AEGIS_LOOPBACK) || defined(FW_AEGIS_LONDON) || defined(FW_AEGIS_MANAGED)
#ifdef FW_AEGIS_MANAGED
              else if (suite == experimental::data_cipher) supervisor.notify('K');
#else
              else if (suite == experimental::data_cipher) supervisor.notify('L');
#endif
#endif
              else require(false, "unsupported mobile cipher");
            }
            supervisor.notify('R');
            next = now;
            break;
          case Event::stop: return;
          case Event::none: break;
        }
      } else if (state.active()) {
        // Exit mode deliberately carries a single member with no padding.
        if (dual && data.size() > single_header && data[single_header] >> 4 == 6) {
          auto packet = decode_v6(data, assignment.slot(), server);
          if (!packet.empty()) deliver_packet(packets, packet, supervisor.traffic);
          if (inbound_budget == 1) skip_adapter = true;
          continue;
        }
        if (internet && supervisor.aggregate > 1 && data.size() >= 4 && data[1] > 1) {
          // Several packets in one record. All are checked before any is delivered.
          std::array<Bytes, aggregate_limit> members;
          const auto count = exit_members(data, reverse, server, members);
          if (!count) {
            FW_COUNT(in_denied, 1);
            if (inbound_budget == 1) skip_adapter = true;
            continue;
          }
          for (size_t i = 0; i < count; ++i) deliver_packet(packets, members[i], supervisor.traffic);
          continue;
        }
        if (internet && supervisor.single_pass) {
          // One framing check and one packet check, then deliver the proven bytes.
          const auto member = single_member(data);
          const auto view = member.empty() ? Checked() : exit_checked(reverse, member, server);
          if (!view) {
            FW_COUNT(in_denied, 1);
            if (inbound_budget == 1) skip_adapter = true;
            continue;
          }
          deliver_packet(packets, view.packet(), supervisor.traffic);
          continue;
        }
        auto inbound = reverse;
        if (internet && (data.size() < 6 || data[1] != 1 || read16(data, 4) != data.size() - 6 ||
                         !exit_route(inbound, data.subspan(6), server))) {
          FW_COUNT(in_denied, 1);
          if (inbound_budget == 1) skip_adapter = true;
          continue;
        }
        auto decoded = decode(data, inbound);
        if (!decoded.count || decoded.count > balanced.limit || read16(data, 2)) {
          FW_COUNT(in_denied, 1);
          if (inbound_budget == 1) skip_adapter = true;
          continue;
        }
        const auto members = std::span(decoded.members).first(decoded.count);
        if (std::any_of(members.begin(), members.end(), [](Bytes p) { return p.size() > inner_mtu; })) {
          FW_COUNT(in_denied, 1);
          if (inbound_budget == 1) skip_adapter = true;
          continue;
        }
        for (auto p : members) deliver_packet(packets, p, supervisor.traffic);
      }
     }
     receive.observe(inbound_taken, drained);
     // The scalar loop returned to the wait after an unusable record.
     if (skip_adapter && receive.maximum == 1) continue;
    }
    if (fds[2].revents & POLLIN) {
      // Inbound views have all been delivered synchronously. Keep headroom
      // beyond the MTU so a truncated oversized datagram is still rejected.
      static_assert(max_packet > inner_mtu);
      // Keep the IPv4 header aligned for checksum and address reads.
      auto frame = std::span(scratch).subspan<16 - single_header>();
      auto buf = frame.subspan<single_header, max_packet>();
      // A duplex turn sends as many packets as it received, at least one.
      const size_t budget = !burst ? 1 : !fds[1].revents ? std::min<size_t>(4, drain.limit)
                                       : std::clamp<size_t>(inbound_taken, 1, 4);
      size_t ready = 0;
      // With socket batching the turn's records are sealed as they are read
      // and leave together at the end, in the order they were read.
      const bool together = ep.socket_batching() > 1 && budget > 1;
      std::array<size_t, 8> held{};
      size_t holding = 0;
      auto emit = [&](Bytes record) {
        if (!together) { transmit(record); return; }
        if (record.empty()) { FW_COUNT(out_denied, 1); return; }
        require(ep.queue(record), "packet send");
        held[holding++] = record.size() - single_header;
      };
      // Phase 8 experiment. The packets of this turn share records where
      // they fit. Each is read straight to its place behind the ones held.
      const bool sharing = supervisor.aggregate > 1 && internet && !supervisor.single_pass && !finish_checksum &&
                           !together;
      static_assert(std::tuple_size<decltype(scratch)>::value >= 16 + Aggregate::room_needed);
      Aggregate shared{std::span<Byte>(scratch).subspan(16 - single_header)};
      // Sends the record held so far. The caller then clears it or carries a packet over.
      auto send_shared = [&] {
        const auto record = shared.finish();
        if (record.empty()) return;
        const auto payload = shared.payload();
        const auto outcome = ep.send(record);
        require(outcome != Sent::failed, "packet send");
        if (outcome == Sent::dropped && !blocked) {
          blocked = true;
          blocked_since = Time::now();
        }
        if (!supervisor.traffic) return;
        if (outcome == Sent::delivered) supervisor.traffic->sent.fetch_add(payload, std::memory_order_relaxed);
        else supervisor.traffic->send_drops.fetch_add(1, std::memory_order_relaxed);
      };
      for (; sharing && ready < budget; ++ready) {
        const auto place = shared.next().first(max_packet);
        auto len = read(packets, place.data(), place.size());
        FW_COUNT(adapter_reads, 1);
        if (len < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
          FW_COUNT(adapter_empty, 1);
          break;
        }
        require(len > 0, "adapter closed");
        if (size_t(len) > inner_mtu) { FW_COUNT(out_oversize, 1); continue; }
        FW_COUNTERS(++path_counters.inner_read; path_counters.inner_read_bytes += size_t(len));
        if (dual && place[0] >> 4 == 6) {
          // IPv6 travels alone, as before. Send what is held first to keep the order.
          send_shared();
          shared.clear();
          std::memmove(buf.data(), place.data(), size_t(len));
          transmit(encode_v6(frame.first(single_header + len), assignment.slot(), !server));
        } else {
          auto checked = route;
          if (!exit_route(checked, Bytes(place).first(len), !server)) { FW_COUNT(out_denied, 1); continue; }
          if (shared.fits(size_t(len))) shared.add(size_t(len));
          else {
            // It does not fit. The record so far leaves, and this packet starts the next.
            send_shared();
            shared.carry(size_t(len));
          }
          // Nothing more can join, so it leaves now and the next packet is
          // read to the front: a bulk transfer is never moved.
          if (!shared.open()) {
            send_shared();
            shared.clear();
          }
        }
        if (blocked) { ++ready; break; }
      }
      if (sharing) {
        send_shared();
        shared.clear();
      }
      for (; !sharing && ready < budget; ++ready) {
        auto len = read(packets, buf.data(), buf.size());
        FW_COUNT(adapter_reads, 1);
        if (len < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
          FW_COUNT(adapter_empty, 1);
          break;
        }
        require(len > 0, "adapter closed");
        if (size_t(len) > inner_mtu) { FW_COUNT(out_oversize, 1); continue; }
        FW_COUNTERS(++path_counters.inner_read; path_counters.inner_read_bytes += size_t(len));
        if (dual && buf[0] >> 4 == 6) {
          auto record = encode_v6(frame.first(single_header + len), assignment.slot(), !server);
          emit(record);
          continue;
        }
        if (internet && supervisor.single_pass && !finish_checksum) {
          const auto view = exit_checked(route, Bytes(buf).first(len), !server);
          if (!view) { FW_COUNT(out_denied, 1); continue; }
          transmit(encode_single_checked(frame.first(single_header + len), view));
          continue;
        }
        auto outbound_route = route;
        if (internet && !exit_route(outbound_route, Bytes(buf).first(len), !server)) { FW_COUNT(out_denied, 1); continue; }
        if (finish_checksum) finish_tcp_checksum(buf.first(len));
        auto record = encode_single_in_place(frame.first(single_header + len), outbound_route);
        emit(record);
        if (blocked) { ++ready; break; }
      }
      if (holding) {
        const int accepted = ep.flush();
        require(accepted >= 0, "packet send");
        if (size_t(accepted) < holding && !blocked) {
          blocked = true;
          blocked_since = Time::now();
        }
        if (supervisor.traffic) {
          uint64_t bytes = 0;
          for (int i = 0; i < accepted; ++i) bytes += held[size_t(i)];
          supervisor.traffic->sent.fetch_add(bytes, std::memory_order_relaxed);
          supervisor.traffic->send_drops.fetch_add(holding - size_t(accepted), std::memory_order_relaxed);
        }
      }
      FW_COUNTERS(path_counters.took(ready));
      if (burst && !fds[1].revents) {
        drain.observe(ready);
        drain.limit = std::min<size_t>(4, drain.limit);
      }
    }
  }
  throw std::runtime_error("session ended");
}
}  // namespace vpn::point
