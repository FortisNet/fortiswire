#pragma once
#include "point_worker.hpp"
#include "products.hpp"
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/wait.h>

namespace vpn::agent {
using namespace vpn::point;
using Clock = std::chrono::steady_clock;
// Exactly one authenticated transport. The controller owns the TUN and
// assigns it to the active channel only. A candidate never sees that FD.
struct Child {
  Child(const Child&) = delete;
  Child& operator=(const Child&) = delete;
  pid_t pid = -1;
  int control = -1, packets = -1;
  Traffic* traffic = nullptr;
  Clock::time_point ready{}, deadline = Clock::now() + 6s;
  Clock::time_point last_data{};
  unsigned stage = 0;
  bool refresh = false;
  vpn::agent::Product credential;
  bool needs_replacement(const vpn::agent::Product& latest) const {
    return admitted() && (refresh || credential.generation < latest.generation);
  }
  bool admitted() const { return stage == 4; }
  bool advance(short events, unsigned slot) {
    if (events & (POLLERR | POLLHUP | POLLNVAL)) return false;
    if (admitted()) {
      if (!events) return true;
      char c;
      if (read(control, &c, 1) != 1 || c != 'N') return false;
      refresh = true;
      return true;
    }
    if (Clock::now() >= deadline) return false;
    if (!(events & POLLIN)) return true;
    unsigned char c;
    if (read(control, &c, 1) != 1) return false;
    switch (stage++) {
      case 0:
        return c == 'P';
      case 1:
        return c == slot && write(control, "G", 1) == 1;
      case 2:
#ifdef FW_AEGIS_LOOPBACK
        return c == 'L';
#else
        return c == 'A' || c == 'C' || c == 'K';
#endif
      case 3:
        ready = Clock::now();
        return c == 'R';
      default:
        return false;
    }
  }
  Child() {
    static_assert(std::atomic<int64_t>::is_always_lock_free);
    auto* mem = mmap(nullptr, sizeof(Traffic), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    require(mem != MAP_FAILED, "worker telemetry");
    traffic = new (mem) Traffic{};
  }
  auto age() const {
    auto ack = Clock::time_point(std::chrono::milliseconds(traffic->ack_received_ms.load()));
    return Clock::now() - std::max(ready, ack);
  }
  bool fresh() const { return admitted() && credential.valid() && age() < 1400ms; }
  ~Child() {
    if (pid > 0) {
      shutdown(control, SHUT_RDWR);
      kill(pid, SIGKILL);
      while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
      }
      close(control);
      close(packets);
    }
    munmap(traffic, sizeof(Traffic));
  }
};
inline auto start(sockaddr_in peer, const vpn::agent::Product& product, std::string directory, Child* other,
                  Child* extra = nullptr) {
  auto worker = std::make_unique<Child>();
  worker->credential = product;
  int ctl[2], packets[2];
  require(!socketpair(AF_UNIX, SOCK_STREAM, 0, ctl) &&
              !socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0, packets),
          "worker channels");
  const auto parent = getpid();
  auto child = fork();
  require(child >= 0, "worker spawn");
  if (!child) {
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != parent) _exit(1);
    // Keep only stderr and this worker's private channels. The broker,
    // TUN and every sibling descriptor must stay in the controller.
    int c = fcntl(ctl[1], F_DUPFD_CLOEXEC, 12), p = fcntl(packets[1], F_DUPFD_CLOEXEC, 12);
    if (c < 0 || p < 0 || dup2(c, 3) < 0 || dup2(p, 4) < 0 || close_range(5, ~0U, 0)) _exit(1);
    for (auto* sibling : {other, extra})
      if (sibling) munmap(sibling->traffic, sizeof(Traffic));
    // The transport worker cannot read the controller or the workload TUN.
    close(0);
    close(1);
    try {
      Socket sock;
      require(!connect(sock.fd(), reinterpret_cast<sockaddr*>(&peer), sizeof(peer)), "gateway");
      Supervisor supervisor{3, 3, directory, true, true};
      supervisor.traffic = worker->traffic;
      supervisor.admission = product.token;
      supervisor.renewed_certificate = product.certificate.get();
      transfer(false, sock, 4, true, 0, nullptr, true, supervisor);
    } catch (...) {
      _exit(1);
    }
    _exit(0);
  }
  worker->pid = child;
  worker->control = ctl[0];
  worker->packets = packets[0];
  close(ctl[1]);
  close(packets[1]);
  return worker;
}
}  // namespace vpn::agent
