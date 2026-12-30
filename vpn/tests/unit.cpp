#include "batch.hpp"
#include "fixture.hpp"
#include "placement.hpp"
#include "point_state.hpp"
#include "../fortiswire/include/fortiswire/path_budget.hpp"
#include <cstdio>

using namespace vpn;
using namespace vpn::lab;
void single_record_tests() {
  Pool pool;
  Buffer reference{}, storage;
  for (size_t size = 28; size <= inner_mtu; ++size) {
    auto item = synthetic(pool, 0, size);
    auto expected = encode(pool, std::span(&item, 1), forward, single, reference);
    storage.fill(0xa5);
    std::ranges::copy(pool.view(item), storage.begin() + single_header);
    auto frame = std::span(storage).first(single_header + size);
    auto actual = encode_single_in_place(frame, forward);
    require(expected.count == 1 && actual.data() == storage.data() &&
                std::ranges::equal(actual, Bytes(reference).first(expected.length)) &&
                storage[frame.size()] == 0xa5, "single record parity and bounds");
    require(encode_single_in_place(frame, reverse).empty(), "wrong outbound route");
    frame[single_header + 10] ^= 1;
    require(encode_single_in_place(frame, forward).empty(), "corrupt IP checksum");
  }
  for (size_t n = 0; n < single_header + 28; ++n)
    require(encode_single_in_place(std::span(storage).first(n), forward).empty(), "short single record");
  auto oversized = synthetic(pool, 0, inner_mtu + 1);
  std::ranges::copy(pool.view(oversized), storage.begin() + single_header);
  require(encode_single_in_place(std::span(storage).first(single_header + oversized.length), forward).empty(),
          "oversized single record");
}

static void receive_drain_policy() {
  using vpn::ReceiveDrain;
  ReceiveDrain scalar;
  for (int i = 0; i < 16; ++i) {
    require(scalar.budget(true) == 1, "scalar receive budget");
    scalar.observe(1, false);
  }
  require(ReceiveDrain(0).maximum == 1 && ReceiveDrain(64).maximum == ReceiveDrain::ceiling, "receive bounds");
  ReceiveDrain burst(8);
  // Sparse packets: every wakeup waited, so no read can find the socket empty.
  for (int i = 0; i < 16; ++i) {
    require(burst.budget(false) == 1, "sparse receive budget");
    burst.observe(1, false);
  }
  // Backlog: double per immediate wakeup up to the maximum.
  for (size_t expected : {2u, 4u, 8u, 8u}) {
    require(burst.budget(true) == expected, "backlog receive budget");
    burst.observe(expected, false);
  }
  // An empty read falls back to the observed depth, never below one.
  require(burst.budget(true) == 8, "full budget");
  burst.observe(3, true);
  require(burst.budget(true) == 3, "observed depth");
  burst.observe(0, true);
  require(burst.budget(true) == 1, "minimum receive budget");
}

// Renewal lead time at one record per inner packet.
static void renewal_reserve_policy() {
  using namespace std::chrono_literals;
  using vpn::lab::PointState;
  using vpn::lab::RenewalReserve;
  const auto start = std::chrono::steady_clock::now();
  PointState client(false, start), server(true, start);
  const vpn::Byte pinned[]{2, 1, 0, 0, 1, 0, 1}, granted[]{2, 1, 1, 0, 2, 0, 2};
  (void)client.message();
  require(client.observe(pinned, start) == PointState::Event::configure && client.grant(), "offer");
  (void)client.message();
  require(client.observe(granted, start) == PointState::Event::ready, "active client");
  constexpr uint32_t budget = PointState::record_budget, fixed = PointState::minimum_reserve;
  const auto t = start + 1s;
  // The fixed reserve, and a request below it, behave as before.
  require(!client.refresh_due(t, fixed + 1, 0) && client.refresh_due(t, fixed, 0) &&
          client.refresh_due(t, budget, budget - fixed) && !client.refresh_due(t, budget, budget - fixed - 1) &&
          !client.refresh_due(t, fixed + 1, 0, 0), "fixed reserve changed");
  // A larger request only moves renewal earlier and stops at half the budget.
  require(client.refresh_due(t, 300000, 0, 300000) && !client.refresh_due(t, 300001, 0, 300000) &&
          client.refresh_due(t, budget, budget - 300000, 300000) &&
          client.refresh_due(t, budget / 2, 0, budget) && !client.refresh_due(t, budget / 2 + 1, 0, budget),
          "requested reserve bounds");
  require(!server.refresh_due(t, 1, budget, budget), "gateway requested renewal");
  // Disabled headroom never asks for more than the fixed reserve.
  RenewalReserve off(start, 0ms);
  require(off.update(start + 5s, 900000) == fixed, "disabled headroom");
  // 1 Gbit/s of 1,420-byte packets is 88,028 records a second. The fixed
  // reserve then lasts 0.74 s. Three seconds of headroom needs 264,084.
  RenewalReserve fast(start, 3000ms);
  require(fast.update(start + 500ms, 44014) == fixed, "rate before the first window");
  const auto needed = fast.update(start + 1s, 88028);
  require(needed == 264084 && fixed * 1000ull / 88028 == 744, "reserve at 1 Gbit/s");
  // One quiet second keeps the earlier rate. Two release it.
  require(fast.update(start + 2s, 88028) == needed && fast.update(start + 3s, 88028) == fixed, "rate decay");
  // The request is capped, so the client can still use half of every key.
  RenewalReserve spike(start, 3000ms);
  require(spike.update(start + 99ms, 99000) == fixed &&
          spike.update(start + 100ms, 100000) == budget/2, "fast first burst");
  RenewalReserve extreme(start, 60000ms);
  require(extreme.update(start + 1s, 500000) == budget / 2, "reserve cap");
}

static void path_budget() {
  using B = vpn::PathBudget;
  using F = vpn::OuterFamily;
  using P = vpn::Protection;
  require(B::overhead(F::ipv4, P::aegis128l) == 55 && B::overhead(F::ipv6, P::aegis128l) == 75 &&
          B::overhead(F::ipv4, P::dtls_aes128gcm) == 71 && B::overhead(F::ipv6, P::dtls_aes128gcm) == 91 &&
          B::overhead(F::ipv4, P::dtls_chacha20) == 63, "record overhead");
  require(B::outer_datagram(1420, F::ipv4, P::aegis128l) == 1475 &&
          B::largest_inner(1500, F::ipv4, P::aegis128l) == 1420 &&
          B::largest_inner(1500, F::ipv6, P::dtls_aes128gcm) == 1409 &&
          B::largest_inner(1400, F::ipv4, P::aegis128l) == 1345, "inner budget");
  // A 1,280-byte inner packet does not fit a 1,280-byte outer path.
  require(B::largest_inner(1280, F::ipv4, P::aegis128l) == 1225 && !B::carries_ipv6(1280, F::ipv4, P::aegis128l) &&
          !B::carries_ipv6(1334, F::ipv4, P::aegis128l) && B::carries_ipv6(1335, F::ipv4, P::aegis128l) &&
          B::carries_ipv6(1371, F::ipv6, P::dtls_aes128gcm) && !B::carries_ipv6(1370, F::ipv6, P::dtls_aes128gcm),
          "IPv6 minimum");
  require(!B::largest_inner(83, F::ipv4, P::aegis128l) && B::largest_inner(84, F::ipv4, P::aegis128l) == 29 &&
          !B::largest_inner(0, F::ipv6, P::dtls_aes128gcm), "unusable path");
  // The mobile adapters use link MTU minus 80, held between 1,280 and 1,420.
  // Record where that margin holds and where the 1,280 floor exceeds the path.
  auto heuristic = [](size_t link) { return std::min<size_t>(1420, std::max<size_t>(1280, link - 80)); };
  for (size_t link : {1500u, 1400u, 1360u})
    require(B::outer_datagram(heuristic(link), F::ipv4, P::aegis128l) <= link &&
            B::outer_datagram(heuristic(link), F::ipv4, P::dtls_aes128gcm) <= link &&
            B::outer_datagram(heuristic(link), F::ipv6, P::aegis128l) <= link, "margin of 80");
  require(B::outer_datagram(heuristic(1500), F::ipv6, P::dtls_aes128gcm) > 1500 &&
          B::outer_datagram(heuristic(1334), F::ipv4, P::aegis128l) > 1334 &&
          B::outer_datagram(heuristic(1350), F::ipv4, P::dtls_aes128gcm) > 1350, "known heuristic gaps moved");
}

int main() {
  path_budget();
  receive_drain_policy();
  renewal_reserve_policy();
  single_record_tests();
  cpu_set_t allowed;
  CPU_ZERO(&allowed);
  for (int i : {1, 3, 5, 7, 11}) CPU_SET(i, &allowed);
  Placement placement(allowed, 2, true);
  require(placement.generator() == 11 && placement.worker(0, false) == 1 && placement.worker(0, true) == 3 &&
              placement.worker(1, false) == 5 && placement.worker(1, true) == 7,
          "noncontiguous CPU mask");
  require(Placement(allowed, 3, false).worker(2, true) == -1, "scheduler control");
  bool rejected = false;
  try {
    Placement excess(allowed, 3, true);
  } catch (const std::runtime_error&) { rejected = true; }
  require(rejected, "oversubscribed CPU pinning");
  Pool pool;
  Buffer record{};
  std::array<Packet, 32> queue{};
  for (size_t i = 0; i < queue.size(); ++i) queue[i] = synthetic(pool, i, 64);
  auto encode_all = [&](Policy p) { return encode(pool, queue, forward, p, record); };
  require(!encode_all({0, 0}).count && !encode_all({17, 0}).count && !encode_all({2, 3}).count, "policy");
  require(encode_all(ultra).count == 16 && encode_all(balanced).count == 4, "bounded aggregate");
  auto r = encode_all(enhanced);
  require(r.count == 4 && r.length == 384, "padding");
  auto view = Bytes(record).first(r.length);
  auto decoded = decode(view, forward);
  require(decoded.count == 4 && !decode(view, reverse).count, "route");
  for (size_t i = 0; i < 4; ++i)
    require(!std::memcmp(decoded.members[i].data(), pool.view(queue[i]).data(), 64), "order");
  for (size_t i = 0; i < r.length; ++i) require(!decode(view.first(i), forward).count, "truncated");
  for (size_t i : {0, 1, 2, 3, 4, 5, 6, 8, 12, 14, 15, 16, 18, 22, 30, 72, 84, 383}) {
    record[i] ^= 0xff;
    require(!decode(view, forward).count, "malformed member or padding");
    record[i] ^= 0xff;
  }
  require(!decode(Bytes(record).first(r.length + 1), forward).count, "trailing");
  write16(record, 2, read16(record, 2) - 1);
  require(!decode(view.first(view.size() - 1), forward).count, "noncanonical bucket");
  queue[0] = synthetic(pool, 0, 1429);
  require(
      encode_all(enhanced).length == 1435 && !encode(pool, queue, forward, ultra, std::span(record).first(1434)).count,
      "MTU");
  queue[0] = synthetic(pool, 0, 1430);
  require(!encode_all(ultra).count, "oversize");
  queue[0] = synthetic(pool, 0, 64);
  queue[1] = synthetic(pool, 1, 64, reverse);
  require(!encode_all(ultra).count, "mixed peer");
  require(pool.view({32, 64}).empty() && pool.view({0, 1501}).empty(), "bad descriptor");
  auto& tcp = pool.writable(0);
  tcp[9] = 6;
  tcp[32] = 0x50;
  write16(tcp, 10, 0);
  write16(tcp, 10, checksum(Bytes(tcp).first(20)));
  require(forward.permits(pool.view(queue[0])), "valid TCP");
  tcp[32] = 0x40;
  require(!forward.permits(pool.view(queue[0])), "short TCP header");
  tcp[32] = 0xf0;
  require(!forward.permits(pool.view(queue[0])), "truncated TCP options");
  Drain drain;
  for (int i = 0; i < 20; ++i) drain.observe(32);
  require(drain.limit == 32, "drain cap");
  for (int i = 0; i < 20; ++i) drain.observe(0);
  require(drain.limit == 1, "sparse drain");
  Link link;
  Batch b;
  for (auto pkt : queue) require(b.enqueue(pool, pkt), "enqueue");
  require(!b.enqueue(pool, queue[0]) && b.flush(-1) < 0 && b.pending() == 32, "failure preserves pending");
  require(b.flush(link.a.fd()) == 32 && !b.pending(), "retry");
  size_t drops = 0;
  require(b.receive(link.b.fd(), pool, queue, drops) == 32 && drops == 0, "receive");
  std::array<Byte, 1501> big{};
  require(send(link.a.fd(), big.data(), big.size(), 0) == 1501 && send(link.a.fd(), nullptr, 0, 0) == 0,
          "send malformed");
  require(b.receive(link.b.fd(), pool, queue, drops) == 0 && drops == 2, "truncation");
  puts("record, route, pool, backpressure and batch checks passed");
}
