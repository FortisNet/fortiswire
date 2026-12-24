#include "trial_receipt.hpp"
#include "local_routes.hpp"
// Plan phase 7. The user code of the managed gateway per packet, for a cache
// and branch simulator, because neither the lab guests nor the container
// expose hardware counters. A local datagram socket stands in for the kernel
// session descriptor (the test fixture), so the gateway's own code runs
// unchanged without the driver: drain(), handle(), transmit(), outbound().
// The cipher and the network stack are in the kernel and are not simulated.
// `records` runs the userspace record owner instead, cipher included, which
// is what a client executes.
//
// gateway_cache in|out|records SESSIONS SIZE PACKETS
// Run under: valgrind --tool=cachegrind --instr-at-start=no --cache-sim=yes --branch-sim=yes
#include "point_worker.hpp"
#include "device_admission.hpp"
#include "fixture.hpp"
#include <sys/resource.h>
#include <vector>
#if __has_include(<valgrind/cachegrind.h>)
#include <valgrind/cachegrind.h>
#else
#define CACHEGRIND_START_INSTRUMENTATION
#define CACHEGRIND_STOP_INSTRUMENTATION
#endif

using namespace vpn;
using namespace vpn::point;
using Scratch = std::array<unsigned char, 16384>;
namespace registry {
std::vector<unsigned char> admission_key, access_key;
std::string audience = "192.0.2.1";
std::array<std::string, max_devices> loaded;
}
#include "gateway_association.hpp"

struct Datagrams {
  int fd[2]{};
  Datagrams() { require(!socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, fd), "socket pair"); }
  ~Datagrams() { close(fd[0]); close(fd[1]); }
  size_t drain() const {
    Byte bytes[2048];
    size_t count = 0;
    while (read(fd[0], bytes, sizeof bytes) >= 0) ++count;
    return count;
  }
};

// One established association of the dispatcher and the far ends of its
// session descriptor, adapter and control channel.
struct Slot {
  Link link;
  Datagrams session, tun;
  std::unique_ptr<Association> remote;
  PointState peer{false, Time::now()};
  Assignment assigned{false, 0};

  void controls(const PeerCertificate& pin, Scratch& scratch) {
    std::array<Byte, 8> control{};
    const auto message = peer.message();
    std::copy(message.begin(), message.end(), control.begin());
    control.back() = assigned.slot();
    require(write(session.fd[0], control.data(), control.size()) == 8, "client control");
    if (remote->advance(POLLIN, pin, scratch, -1, true, session.fd[1])) remote->control(Time::now());
  }
  bool replies() {
    bool ready = false;
    for (;;) {
      std::array<Byte, 16> reply{};
      if (read(session.fd[0], reply.data(), reply.size()) != 8) break;
      require(assigned.observe(reply[7], false), "assigned slot");
      const auto event = peer.observe(Bytes(reply).first(7), Time::now());
      require(event != PointState::Event::stop, "gateway closed");
      if (event == PointState::Event::configure) require(peer.grant(), "client grant");
      ready |= event == PointState::Event::ready;
    }
    return ready;
  }
  Slot(const Credentials& client_keys, const Credentials& keys, const PeerCertificate& pin, unsigned slot,
       Scratch& scratch) {
    Endpoint client(client_keys, link.a, false);
    const int outer = link.b.fd();
    remote = std::make_unique<Association>(std::move(link.b), keys, slot);
    for (int i = 0; i < 400 && !(remote->state && client.ready()); ++i) {
      require(client.step() || client.ready(), "client handshake");
      pollfd f[]{{link.a.fd(), POLLIN, 0}, {outer, POLLIN, 0}};
      poll(f, 2, 5);
      remote->advance(POLLIN, pin, scratch, -1, true, session.fd[1]);
    }
    require(remote->state && remote->ep.data_suite() == experimental::data_cipher, "association handshake");
    bool ready = false;
    for (int i = 0; i < 200 && !ready; ++i) {
      controls(pin, scratch);
      ready = replies();
    }
    require(ready && remote->state->active(), "association activation");
    session.drain();
  }
};

static uint64_t user_ns() {
  rusage use{};
  getrusage(RUSAGE_SELF, &use);
  return uint64_t(use.ru_utime.tv_sec) * 1000000000u + uint64_t(use.ru_utime.tv_usec) * 1000u;
}

int main(int argc, char** argv) {
  require(argc == 5, "usage: gateway_cache in|out|records SESSIONS SIZE PACKETS");
  const std::string_view mode = argv[1];
  const unsigned sessions = integer(argv[2], max_devices);
  const size_t size = integer(argv[3], inner_mtu), packets = integer(argv[4], 900000);
  require(size >= 28 && experimental::hardware_available(), "case");
  alarm(900);
  Pool pool;
  alignas(16) Scratch scratch{};
  uint64_t done = 0, spent = 0;

  if (mode == "records") {
    // The userspace record owner: seal and send, receive and open.
    Credentials client("client", device_suites(), BufferMode::compact, fortiswire::Profile::internet);
    // The descriptor only makes the gateway offer managed records. It is never bound.
    Datagrams factory;
    Credentials gateway("server", device_suites(), BufferMode::compact, fortiswire::Profile::internet,
                        "ca.pem", nullptr, factory.fd[1]);
    Pair pair(client, gateway);
    require(pair.establish() && pair.server.data_suite() == experimental::data_cipher, "managed records");
    std::array<Byte, single_header + inner_mtu> record{};
    record[0] = 1;
    const auto plain = Bytes(record).first(single_header + size);
    const auto before = user_ns();
    for (; done < packets; ++done) {
      CACHEGRIND_START_INSTRUMENTATION;
      const auto outcome = pair.client.send(plain);
      const auto got = pair.server.read(scratch);
      CACHEGRIND_STOP_INSTRUMENTATION;
      require(outcome == Sent::delivered && got.size() == plain.size(), "record");
    }
    spent = user_ns() - before;
  } else {
    require(mode == "in" || mode == "out", "mode");
    Credentials client_keys("client", device_suites(), BufferMode::compact, fortiswire::Profile::internet);
    Datagrams factory;
    Credentials keys("server", device_suites(), BufferMode::compact, fortiswire::Profile::internet,
                     "ca.pem", nullptr, factory.fd[1]);
    PeerCertificate pin("client.pem");
    std::vector<std::unique_ptr<Slot>> slots;
    for (unsigned i = 1; i <= sessions; ++i)
      slots.push_back(std::make_unique<Slot>(client_keys, keys, pin, i, scratch));
    // One record or packet per slot, each with that slot's leased address.
    constexpr size_t burst = 4;
    std::vector<std::array<Byte, single_header + inner_mtu>> records(sessions);
    for (unsigned i = 0; i < sessions; ++i) {
      const auto lease = lease_route(i + 1);
      const Route up{lease.source, {1, 1, 1, 1}}, down{{1, 1, 1, 1}, lease.source};
      synthetic(pool, 0, size, mode == "in" ? up : down);
      std::copy_n(pool.writable(0).begin(), size, records[i].begin() + single_header);
      if (mode == "in")
        require(!encode_single_in_place(std::span(records[i]).first(single_header + size), up).empty(), "inbound record");
    }
    auto last_control = Time::now();
    const auto before = user_ns();
    while (done < packets) {
      for (unsigned i = 0; i < sessions && done < packets; ++i) {
        auto& slot = *slots[i];
        auto& remote = *slot.remote;
        if (mode == "in") {
          const auto record = Bytes(records[i]).first(single_header + size);
          for (size_t k = 0; k < burst; ++k)
            require(write(slot.session.fd[0], record.data(), record.size()) == ssize_t(record.size()), "queue record");
          size_t taken = 0;
          CACHEGRIND_START_INSTRUMENTATION;
          for (int turn = 0; turn < 16 && taken < burst; ++turn)
            taken += remote.drain(POLLIN, pin, scratch, slot.tun.fd[1], true, true);
          CACHEGRIND_STOP_INSTRUMENTATION;
          require(taken == burst && slot.tun.drain() == burst, "delivered packets");
        } else {
          const auto packet = Bytes(records[i]).subspan(single_header, size);
          for (size_t k = 0; k < burst; ++k)
            require(write(slot.tun.fd[0], packet.data(), packet.size()) == ssize_t(packet.size()), "queue packet");
          CACHEGRIND_START_INSTRUMENTATION;
          remote.transmit(slot.tun.fd[1], scratch, true, false, int(burst));
          CACHEGRIND_STOP_INSTRUMENTATION;
          require(slot.session.drain() == burst, "sealed records");
        }
        done += burst;
      }
      // Keep every lease alive however slowly the simulator runs.
      if (Time::now() - last_control > 500ms) {
        for (auto& slot : slots) {
          slot->controls(pin, scratch);
          slot->replies();
        }
        last_control = Time::now();
      }
    }
    spent = user_ns() - before;
  }
  // The user time includes the load generation around the measured calls. It
  // is printed as a sanity figure only. The simulator's counts are exact.
  std::printf("%s,%u,%zu,%llu,%llu\n", argv[1], sessions, size, (unsigned long long)done,
              (unsigned long long)(spent / done));
}
