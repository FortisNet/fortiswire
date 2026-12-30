// Isolated UDP benchmark. Both endpoints live in this process. Credentials
// must be disposable and the loopback-only endpoint guard remains enabled.
#include "session.hpp"
#include "point_state.hpp"
#include <future>
#include <thread>
#include <cstdio>
#include <ctime>
#include <sys/resource.h>
#include <vector>
#if !defined(FW_AEGIS_LOOPBACK) || !defined(FW_REQUIRE_AEGIS)
#error "Only the strict loopback fixture is supported"
#endif
using namespace vpn;
using namespace vpn::lab;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
static double seconds(Clock::duration d) { return std::chrono::duration<double>(d).count(); }

int main(int argc, char** argv) {
  require(argc == 5, "sustained seconds records_per_second bytes up|down|both");
  const auto duration = std::stoul(argv[1]), rate = std::stoul(argv[2]), size = std::stoul(argv[3]);
  const std::string mode(argv[4]);
  require(duration && duration <= 3600 && rate <= 2000000 && size >= 64 && size <= 1420 &&
          (mode == "up" || mode == "down" || mode == "both"), "invalid parameters");
  setpriority(PRIO_PROCESS, 0, 15);
  Credentials client("client", device_suites()), server("server", device_suites());
  auto connect = [&] {
    auto pair = std::make_unique<Pair>(client, server);
    require(pair->establish() && pair->client.data_suite() == experimental::data_cipher, "session");
    return pair;
  };
  auto active = connect();
  std::future<std::unique_ptr<Pair>> pending;
  std::vector<Byte> data(size, 42);
  std::array<Byte, 16384> scratch{};
  unsigned long long sent = 0;
  auto begin = Clock::now(), last = begin, request = begin, epoch = begin;
  RenewalReserve reserve(begin, 3000ms);
  std::vector<double> renewal;
  double max_gap = 0;
  uint32_t minimum = PointState::record_budget;
  auto cpu = std::clock();
  for (;;) {
    auto now = Clock::now();
    const auto elapsed = seconds(now - begin);
    if (elapsed >= duration) break;
    if (rate && sent >= elapsed * rate) { std::this_thread::sleep_for(100us); continue; }
    const auto left = std::min(active->client.writes_left(), active->server.writes_left());
    minimum = std::min(minimum, left);
    if (!pending.valid() && (left <= reserve.update(now,PointState::record_budget-left) || now-epoch>=210s)) {
      request = now;
      pending = std::async(std::launch::async, connect);
    }
    if (pending.valid() && pending.wait_for(0s) == std::future_status::ready) {
      active = pending.get();
      epoch = Clock::now();
      renewal.push_back(seconds(epoch-request)*1000);
      reserve = RenewalReserve(epoch, 3000ms);
    }
    bool up = mode == "up" || (mode == "both" && !(sent & 1));
    auto& tx = up ? active->client : active->server;
    auto& rx = up ? active->server : active->client;
    std::memcpy(data.data(), &sent, sizeof sent);
    require(tx.write(data), "send");
    auto received = rx.read(scratch);
    if (received.empty() && (up ? active->link.b : active->link.a).readable(500)) received = rx.read(scratch);
    require(std::ranges::equal(received, data), "missing, duplicate or corrupt delivery");
    ++sent;
    auto delivered = Clock::now();
    max_gap = std::max(max_gap, seconds(delivered-last));
    last = delivered;
  }
  double wall = seconds(Clock::now()-begin);
  const auto measured_cpu = double(std::clock()-cpu)/CLOCKS_PER_SEC;
  // A handshake still pending at the deadline is not a measured switch.
  // Join it explicitly so that an exception cannot silently pass the run.
  const bool unfinished = pending.valid();
  if (unfinished) (void)pending.get();
  std::sort(renewal.begin(),renewal.end());
  auto percentile = [&](unsigned p) { return renewal.empty() ? -1.0 : renewal[(renewal.size()*p-1)/100]; };
  std::printf("seconds=%.3f direction=%s size=%lu records=%llu Mbps=%.3f switches=%zu pending=%d "
              "renew_ms_p50=%.3f p95=%.3f p99=%.3f worst_gap_ms=%.3f min_remaining=%u cpu_s=%.3f window=%u\n",
              wall, mode.c_str(), size, sent, sent*size*8e-6/wall, renewal.size(), int(unfinished),
              percentile(50),percentile(95),percentile(99),max_gap*1000,minimum,
              measured_cpu,replay_width);
}
