#pragma once
// Included after the registry in the supervisor and in isolated UDP tests.
// Most records one association takes per wakeup, 1 to 8. The default of
// four was measured with the kernel driver (docs/benchmarks/gateway-drain).
// FW_RECEIVE_BURST=1 restores one record per wakeup. Set once, before any
// admission.
static unsigned receive_burst = 4;
// Experiment A, off by default. FW_SINGLE_PASS=yes validates each IPv4 exit
// packet once on the plain path. Translated slots, trial traffic, restricted
// sessions and IPv6 keep the existing two-pass code.
static bool single_pass = false;
// After a refused send, leave the slot's adapter alone until its socket is
// writable. FW_SEND_PRESSURE=fail restores reading and dropping regardless.
static bool pressure_gate = true;
// Whether outer datagrams keep Don't Fragment. FW_OUTER_DF=on or off.
static bool outer_df = OUTER_DF_DEFAULT;
// Receive queue of an established session. The kernel default of 208 KiB holds
// under a hundred full-size records, so a worker that is held up for a few
// milliseconds loses packets that already reached the host. Linux doubles the
// request to cover its own bookkeeping: 512 KiB asks for a limit of 1 MiB.
// FW_RECEIVE_BUFFER=system keeps the kernel default.
static int session_receive_buffer = 512 * 1024;
// Never shrinks a queue. Capped by net.core.rmem_max, and a refusal is
// harmless: the session keeps the queue it has.
static inline void widen_receive(int fd) {
  int limit = 0;
  socklen_t size = sizeof limit;
  if (!session_receive_buffer || getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &limit, &size) ||
      limit >= 2 * session_receive_buffer) return;
  setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &session_receive_buffer, sizeof session_receive_buffer);
}
// Experiment, plan phase 8, off by default. FW_AGGREGATE=4 lets IPv4 exit
// packets that are waiting together share a record and accepts such records.
// Only for plain exit sessions on their own slot whose client has it on too.
static unsigned aggregate = 0;
#ifdef FW_KERNEL_GATEWAY
// On by default. An association uses the driver's batch calls when the
// driver offers them, and the scalar read and write when it does not.
// FW_GATEWAY_BATCH=no forces the scalar calls.
static bool gateway_batching = true;
static experimental::GatewayBatch& batch_buffer() {
  static experimental::GatewayBatch buffer;
  return buffer;
}
#endif
// Aggregate policy outcomes on the single dispatcher. No per-peer labels
// or payloads are retained. This also works without lab path counters.
struct PolicyOutcomes {
  unsigned long long inbound{},outbound{},oversize{};
};
PolicyOutcomes outcomes;
struct Association {
  const Time::time_point observed_start=Time::now();
  ReceiveDrain receive{receive_burst};
  Socket socket;
  Endpoint ep;
  Assignment assignment;
  unsigned local_slot;
  DeviceAdmission admission;
  bool product = false;
  Time::time_point next_receipt{};
  std::string spki;
  std::optional<PointState> state;
  Time::time_point timeout = Time::now() + 6s, wake{};
  unsigned steps = 0;
  const bool dual;

  void count_inbound() const {
    if (local_slot!=32) ++outcomes.inbound;
    FW_COUNT(in_denied, 1);
  }
  void count_outbound() const {
    if (local_slot!=32) ++outcomes.outbound;
    FW_COUNT(out_denied, 1);
  }
  void count_oversize() const {
    if (local_slot!=32) ++outcomes.oversize;
    FW_COUNT(out_oversize, 1);
  }

  Association(Socket&& sock, const Credentials& keys, unsigned slot,
              Endpoint::Handle listener = {nullptr, SSL_free})
      : socket(std::move(sock)), ep(keys, socket, true, std::move(listener)), assignment(true, slot), local_slot(slot),
        dual(keys.profile() == fortiswire::Profile::dual) {}

  void control(Time::time_point now, bool close = false) {
    auto msg = state->message(close);
    std::array<unsigned char, 8> plain{};
    std::copy(msg.begin(), msg.end(), plain.begin());
    // Only advertise a grant after the adapter is installed. Clients can
    // grant first once they have verified the pinned slot.
    if (!close && !state->active()) plain[2] = static_cast<unsigned char>(PointState::Phase::pinned);
    plain.back() = assignment.slot();
    require(ep.write(plain), "gateway control");
    wake = now + state->control_interval(now);
  }

  // Return true once per association, after both grants. No data is
  // delivered to the packet adapter during admission.
  bool advance(short events, const PeerCertificate& pin, Scratch& buf, int tun, bool internet, [[maybe_unused]] int factory = -1) {
    auto now = Time::now();
    events = forgive_path_size(socket.fd(), events);
    require(!(events & (POLLERR | POLLNVAL | POLLHUP)), "UDP lost");
    if (!state) {
      require(now < timeout, "handshake expired");
      if (!(events & POLLIN) && now < wake) return false;
      if (steps && now >= wake) require(ep.on_timeout(), "handshake timer");
      require(++steps <= 128 && ep.step(), "handshake refused");
      if (!ep.ready()) {
        wake = ep.wakeup(timeout);
        return false;
      }
      if (product) spki = ep.authenticated_spki();
      else require(ep.authorized_peer(pin), "peer pin");
#ifdef FW_KERNEL_GATEWAY
      if (ep.data_suite() == experimental::data_cipher) {
        require(ep.bind_gateway(factory, gateway_batching), "gateway key installation");
        ++transport_metrics.offloads;
      }
#endif
      // The kernel session owns this socket from here on and inherits the setting.
      allow_outer_fragmentation(socket.fd(), !outer_df);
      state.emplace(true, now, ep.extended());
      control(now);
      return false;
    }
    require(ep.ready() && state->valid(now), "expired");
    if (now >= wake) control(now);
    if (!(events & POLLIN)) return false;
    auto data = ep.read(buf);
    if (data.empty()) return false;
    ++accepted_;
    return handle(data, now, tun, internet);
  }

  // One authenticated record, from the scalar read or from a batch slot.
  bool handle(Bytes data, Time::time_point now, int tun, bool internet) {
    if (data[0] == 2) {
      require(data.size() >= 8 && data.size() <= 776 && assignment.observe(data[7], !data[2] && !read16(data, 5)), "assignment");
      const auto ticket = std::string_view(reinterpret_cast<const char*>(data.data()+8), data.size()-8);
      require(product ? admission.product(ticket, registry::access_key, spki, std::time(nullptr), state->active()) :
              admission.observe(ticket, registry::admission_key, registry::audience,
               assignment.slot(), registry::loaded[assignment.slot()-1], std::time(nullptr), state->active(), registry::access_key),
              "device admission");
      switch (state->observe(data.first(7), now)) {
        case PointState::Event::configure:
          require(state->grant(), "grant");
          control(now);
          break;
        case PointState::Event::ready: return true;
        case PointState::Event::stop: throw std::runtime_error("peer closed");
        case PointState::Event::none: break;
      }
    } else if (tun >= 0 && state->active()) {
      if (admission.restricted && (!internet || !trial::configured)) return false;
      if (dual && data.size() > single_header && data[single_header] >> 4 == 6) {
        if (admission.restricted) return false;
        auto packet = decode_v6(data, assignment.slot(), true);
        if (!packet.empty()) deliver_packet(tun, packet);
        else count_inbound();
        return false;
      }
      if (aggregate > 1 && internet && !product && !admission.restricted && local_slot == assignment.slot() &&
          data.size() >= 4 && data[1] > 1) {
        // Several packets in one record. All are checked before any is delivered.
        std::array<Bytes, aggregate_limit> members;
        const auto count = exit_members(data, lease_route(assignment.slot()), true, members);
        if (!count) { count_inbound(); return false; }
        for (size_t i = 0; i < count; ++i) deliver_packet(tun, members[i]);
        return false;
      }
      if (single_pass && internet && !product && !admission.restricted && local_slot == assignment.slot()) {
        const auto member = single_member(data);
        const auto view = member.empty() ? Checked() : exit_checked(lease_route(assignment.slot()), member, true);
        if (!view) { count_inbound(); return false; }
        deliver_packet(tun, view.packet());
        return false;
      }
      auto inbound = lease_route(assignment.slot());
      if (internet && (data.size() < 6 || data[1] != 1 || read16(data, 4) != data.size() - 6 ||
                       !exit_route(inbound, data.subspan(6), true))) { count_inbound(); return false; }
      auto decoded = decode(data, inbound);
      if (!decoded.count || decoded.count > balanced.limit || read16(data, 2)) { count_inbound(); return false; }
      auto members = std::span(decoded.members).first(decoded.count);
      for (auto p : members) if (p.size() > inner_mtu) { count_inbound(); return false; }
      for (auto p : members) {
        if (internet && product && trial::Signer::addressed(p)) {
          if (now >= next_receipt && admission.valid(std::time(nullptr))) {
            next_receipt = now + 500ms;
            trial::Reply reply{};
            const auto record = p.size()==trial::packet_size && !std::memcmp(p.data()+28,"FWOPEN01",8)
              ? (admission.activate(p.subspan(28),registry::access_key,std::time(nullptr)) ? trial::acknowledge(p,reply) : Bytes{})
              : trial::signer.answer(p, admission.product_id, reply);
            if (!record.empty()) require(ep.write(record), "trial confirmation");
          }
          continue;
        }
        if (admission.restricted && !trial::permitted(p,true)) continue;
        if (local_slot == assignment.slot()) deliver_packet(tun, p);
        else {
          std::array<Byte, inner_mtu> translated;
          std::copy(p.begin(), p.end(), translated.begin());
          FW_COUNT(copy_bytes, p.size());
          auto packet = std::span(translated).first(p.size());
          map_host(packet, true, local_slot);
          deliver_packet(tun, packet);
        }
      }
    }
    return false;
  }

  // Established associations only. Take the records this wakeup's budget
  // allows and report how many were authenticated. Each further record
  // rechecks the lease in advance(). Stop at the first empty read.
  size_t drain(short events, const PeerCertificate& pin, Scratch& buf, int tun, bool internet, bool immediate) {
    if (!(events & POLLIN) || !state) {
      advance(events, pin, buf, tun, internet);
      return 0;
    }
#ifdef FW_KERNEL_GATEWAY
    if (ep.gateway_batch() && receive.maximum > 1) {
      // One driver entry returns whatever is queued, up to the maximum, and
      // says when the socket is empty. No adaptive budget is needed: asking
      // for more than is there costs no extra system call.
      auto now = Time::now();
      events = forgive_path_size(socket.fd(), events);
      require(!(events & (POLLERR | POLLNVAL | POLLHUP)), "UDP lost");
      require(ep.ready() && state->valid(now), "expired");
      if (now >= wake) control(now);
      auto& batch = batch_buffer();
      const auto done = ep.receive_batch(batch, unsigned(receive.maximum));
      const auto first = accepted_;
      for (unsigned i = 0; i < done; ++i) {
        if (batch.record[i].outcome != experimental::GatewayBatch::delivered) continue;
        // The lease is rechecked before every record is acted on.
        now = Time::now();
        require(ep.ready() && state->valid(now), "expired");
        ++accepted_;
        handle(Bytes(batch.data[i], batch.record[i].length), now, tun, internet);
      }
      return accepted_ - first;
    }
#endif
    const size_t budget = receive.budget(immediate);
    const auto turn = Time::now();
    const auto before = accepted_;
    bool drained = false;
    for (size_t attempt = 0; accepted_ - before < budget && attempt < 2 * ReceiveDrain::ceiling; ++attempt) {
      if (attempt && Time::now() - turn > 500us) break;
      const auto seen = accepted_;
      advance(events, pin, buf, tun, internet);
      if (accepted_ == seen && (ep.idle() || budget == 1)) { drained = ep.idle(); break; }
    }
    receive.observe(accepted_ - before, drained);
    return accepted_ - before;
  }
  uint64_t accepted_ = 0;
  bool blocked = false;  // the last send was refused by a full socket

  // Policy and framing for one packet read into `frame` after its header.
  // Returns the record to seal, or nothing when the packet is refused.
  Bytes outbound(std::span<Byte> frame, size_t n, bool internet, bool finish) {
    auto buf = frame.subspan(single_header);
    if (admission.restricted && !trial::permitted(Bytes(buf).first(n),false)) return {};
    if (dual && buf[0] >> 4 == 6) return encode_v6(frame.first(single_header + n), assignment.slot(), false);
    const auto leased = local_route(local_slot);
    Route route{leased.destination, leased.source};
    if (internet && !exit_route(route, Bytes(buf).first(n), false)) return {};
    if (internet && finish) finish_tcp_checksum(buf.first(n));
    if (local_slot != assignment.slot()) {
      if (!route.permits(Bytes(buf).first(n))) return {};
      map_host(buf.first(n), false, assignment.slot());
      route.destination = lease_route(assignment.slot()).source;
    }
    return encode_single_in_place(frame.first(single_header + n), route);
  }

  void transmit(int tun, Scratch& scratch, bool internet, bool finish, int budget) {
    auto frame = std::span(scratch).subspan<16 - single_header>();
    auto buf = frame.subspan<single_header, max_packet>();
    const auto leased = local_route(local_slot);
#ifdef FW_PATH_COUNTERS
    uint64_t taken = 0;
    struct Turn { uint64_t& n; ~Turn() { path_counters.took(n); } } turn{taken};
#endif
#ifdef FW_KERNEL_GATEWAY
    if (ep.gateway_batch() && budget > 1 && !single_pass) {
      // Read the packets this turn allows straight into batch slots, then
      // seal and send them with one driver entry. Order is the read order.
      using Batch = experimental::GatewayBatch;
      auto& batch = batch_buffer();
      unsigned filled = 0;
      // Phase 8 experiment. IPv4 packets of this turn share a slot where they
      // fit. `used` and `members` describe the slot being filled.
      const bool sharing = aggregate > 1 && internet && !product && !admission.restricted &&
                           local_slot == assignment.slot();
      size_t used = 0, members = 0;
      auto close = [&] {
        if (!members) return;
        auto* held = batch.data[filled];
        held[0] = 1;
        held[1] = Byte(members);
        held[2] = held[3] = 0;
        batch.record[filled++].length = uint16_t(used);
        used = members = 0;
      };
      while (budget-- && filled < ep.gateway_batch() && !(blocked && pressure_gate)) {
        require(state->valid(Time::now()) && ep.ready(), "expired");
        // A packet read aside may need a slot of its own after the one being filled.
        if (members && filled + 1 == ep.gateway_batch()) break;
        auto slot = std::span<Byte>(batch.data[filled], Batch::slot);
        // The first packet of a slot is read in place. A later one is read
        // aside and copied in behind the others if it fits.
        const bool aside = members != 0;
        auto room = aside ? std::span<Byte>(buf) : slot.subspan(single_header);
        auto n = read(tun, room.data(), room.size());
        FW_COUNT(adapter_reads, 1);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) { FW_COUNT(adapter_empty, 1); break; }
        require(n > 0, "adapter closed");
        if (size_t(n) > inner_mtu) { count_oversize(); continue; }
        FW_COUNTERS(++taken; ++path_counters.inner_read; path_counters.inner_read_bytes += size_t(n));
        const bool alone = !sharing || (dual && room[0] >> 4 == 6);
        if (aside) {
          if (!alone && members < aggregate_limit && used + 2 + size_t(n) <= max_plain) {
            Route route{leased.destination, leased.source};
            if (!exit_route(route, Bytes(room).first(size_t(n)), false)) { count_outbound(); continue; }
            if (finish) finish_tcp_checksum(room.first(size_t(n)));
            write16(slot, used, uint16_t(n));
            std::memcpy(slot.data() + used + 2, room.data(), size_t(n));
            FW_COUNT(copy_bytes, size_t(n));
            used += 2 + size_t(n);
            ++members;
            continue;
          }
          // It does not fit or travels alone: the held slot is finished and
          // this packet becomes the first of the next slot.
          close();
          slot = std::span<Byte>(batch.data[filled], Batch::slot);
          std::memcpy(slot.data() + single_header, room.data(), size_t(n));
          FW_COUNT(copy_bytes, size_t(n));
        }
        if (alone) {
          const auto record = outbound(slot, size_t(n), internet, finish);
          if (record.empty()) { count_outbound(); continue; }
          batch.record[filled++].length = uint16_t(record.size());
          continue;
        }
        const auto packet = slot.subspan(single_header, size_t(n));
        Route route{leased.destination, leased.source};
        if (!exit_route(route, packet, false)) { count_outbound(); continue; }
        if (finish) finish_tcp_checksum(packet);
        write16(slot, 4, uint16_t(n));
        used = single_header + size_t(n);
        members = 1;
        if (used + 2 + 28 > max_plain) close();  // nothing more can fit
      }
      close();
      if (!filled) return;
      require(ep.send_batch(batch, filled), "packet send");
      for (unsigned i = 0; i < batch.done; ++i)
        if (batch.record[i].outcome == Batch::dropped) blocked = true;
      return;
    }
#endif
    // A refused datagram loses only its own packet. Only a failed write ends
    // the association. Neither outcome may be retried with the same bytes.
    auto send = [&](Bytes record) {
      if (record.empty()) { count_outbound(); return; }
      const auto outcome = ep.send(record);
      require(outcome != Sent::failed, "packet send");
      if (outcome == Sent::dropped) blocked = true;
    };
    while (budget-- && !(blocked && pressure_gate)) {
      require(state->valid(Time::now()) && ep.ready(), "expired");
      auto n = read(tun, buf.data(), buf.size());
      FW_COUNT(adapter_reads, 1);
      if (n < 0 && (errno == EAGAIN || errno == EINTR)) { FW_COUNT(adapter_empty, 1); return; }
      require(n > 0, "adapter closed");
      if (size_t(n) > inner_mtu) { count_oversize(); continue; }
      FW_COUNTERS(++taken; ++path_counters.inner_read; path_counters.inner_read_bytes += size_t(n));
      if (single_pass && internet && !finish && local_slot == assignment.slot() && !admission.restricted &&
          !(dual && buf[0] >> 4 == 6)) {
        Route route{leased.destination, leased.source};
        const auto view = exit_checked(route, Bytes(buf).first(n), false);
        if (!view) { count_outbound(); continue; }
        send(encode_single_checked(frame.first(single_header + n), view));
        continue;
      }
      send(outbound(frame, size_t(n), internet, finish));
    }
  }
};
