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
struct Association {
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
      if (ep.data_suite() == experimental::data_cipher)
        require(ep.bind_gateway(factory), "gateway key installation");
#endif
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
        else FW_COUNT(in_denied, 1);
        return false;
      }
      if (single_pass && internet && !product && !admission.restricted && local_slot == assignment.slot()) {
        const auto member = single_member(data);
        const auto view = member.empty() ? Checked() : exit_checked(lease_route(assignment.slot()), member, true);
        if (!view) { FW_COUNT(in_denied, 1); return false; }
        deliver_packet(tun, view.packet());
        return false;
      }
      auto inbound = lease_route(assignment.slot());
      if (internet && (data.size() < 6 || data[1] != 1 || read16(data, 4) != data.size() - 6 ||
                       !exit_route(inbound, data.subspan(6), true))) { FW_COUNT(in_denied, 1); return false; }
      auto decoded = decode(data, inbound);
      if (!decoded.count || decoded.count > balanced.limit || read16(data, 2)) { FW_COUNT(in_denied, 1); return false; }
      auto members = std::span(decoded.members).first(decoded.count);
      for (auto p : members) if (p.size() > inner_mtu) { FW_COUNT(in_denied, 1); return false; }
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

  void transmit(int tun, Scratch& scratch, bool internet, bool finish, int budget) {
    auto frame = std::span(scratch).subspan<16 - single_header>();
    auto buf = frame.subspan<single_header, max_packet>();
    const auto leased = lease_route(local_slot);
#ifdef FW_PATH_COUNTERS
    uint64_t taken = 0;
    struct Turn { uint64_t& n; ~Turn() { path_counters.took(n); } } turn{taken};
#endif
    // A refused datagram loses only its own packet. Only a failed write ends
    // the association. Neither outcome may be retried with the same bytes.
    auto send = [&](Bytes record) {
      if (record.empty()) { FW_COUNT(out_denied, 1); return; }
      require(ep.send(record) != Sent::failed, "packet send");
    };
    while (budget--) {
      require(state->valid(Time::now()) && ep.ready(), "expired");
      auto n = read(tun, buf.data(), buf.size());
      FW_COUNT(adapter_reads, 1);
      if (n < 0 && (errno == EAGAIN || errno == EINTR)) { FW_COUNT(adapter_empty, 1); return; }
      require(n > 0, "adapter closed");
      if (size_t(n) > inner_mtu) { FW_COUNT(out_oversize, 1); continue; }
      FW_COUNTERS(++taken; ++path_counters.inner_read; path_counters.inner_read_bytes += size_t(n));
      if (admission.restricted && !trial::permitted(Bytes(buf).first(n),false)) { FW_COUNT(out_denied, 1); continue; }
      if (dual && buf[0] >> 4 == 6) {
        send(encode_v6(frame.first(single_header + n), assignment.slot(), false));
        continue;
      }
      Route route{leased.destination, leased.source};
      if (single_pass && internet && !finish && local_slot == assignment.slot()) {
        const auto view = exit_checked(route, Bytes(buf).first(n), false);
        if (!view) { FW_COUNT(out_denied, 1); continue; }
        send(encode_single_checked(frame.first(single_header + n), view));
        continue;
      }
      if (internet && !exit_route(route, Bytes(buf).first(n), false)) { FW_COUNT(out_denied, 1); continue; }
      if (internet && finish) finish_tcp_checksum(buf.first(n));
      if (local_slot != assignment.slot()) {
        if (!route.permits(Bytes(buf).first(n))) { FW_COUNT(out_denied, 1); continue; }
        map_host(buf.first(n), false, assignment.slot());
        route.destination = lease_route(assignment.slot()).source;
      }
      send(encode_single_in_place(frame.first(single_header + n), route));
    }
  }
};
