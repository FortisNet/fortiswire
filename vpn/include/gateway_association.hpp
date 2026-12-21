#pragma once
// Included after the registry in the supervisor and in isolated UDP tests.
struct Association {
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
        return false;
      }
      auto inbound = lease_route(assignment.slot());
      if (internet && (data.size() < 6 || data[1] != 1 || read16(data, 4) != data.size() - 6 ||
                       !exit_route(inbound, data.subspan(6), true))) return false;
      auto decoded = decode(data, inbound);
      if (!decoded.count || decoded.count > balanced.limit || read16(data, 2)) return false;
      auto members = std::span(decoded.members).first(decoded.count);
      for (auto p : members) if (p.size() > inner_mtu) return false;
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
          auto packet = std::span(translated).first(p.size());
          map_host(packet, true, local_slot);
          deliver_packet(tun, packet);
        }
      }
    }
    return false;
  }

  void transmit(int tun, Scratch& scratch, bool internet, bool finish, int budget) {
    auto frame = std::span(scratch).subspan<16 - single_header>();
    auto buf = frame.subspan<single_header, max_packet>();
    const auto leased = lease_route(local_slot);
    while (budget--) {
      require(state->valid(Time::now()) && ep.ready(), "expired");
      auto n = read(tun, buf.data(), buf.size());
      if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
      require(n > 0, "adapter closed");
      if (size_t(n) > inner_mtu) continue;
      if (admission.restricted && !trial::permitted(Bytes(buf).first(n),false)) continue;
      if (dual && buf[0] >> 4 == 6) {
        auto record = encode_v6(frame.first(single_header + n), assignment.slot(), false);
        if (!record.empty()) require(ep.write(record), "packet send");
        continue;
      }
      Route route{leased.destination, leased.source};
      if (internet && !exit_route(route, Bytes(buf).first(n), false)) continue;
      if (internet && finish) finish_tcp_checksum(buf.first(n));
      if (local_slot != assignment.slot()) {
        if (!route.permits(Bytes(buf).first(n))) continue;
        map_host(buf.first(n), false, assignment.slot());
        route.destination = lease_route(assignment.slot()).source;
      }
      auto record = encode_single_in_place(frame.first(single_header + n), route);
      if (!record.empty()) require(ep.write(record), "packet send");
    }
  }
};
