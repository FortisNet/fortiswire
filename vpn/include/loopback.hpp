#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <fcntl.h>
#include <cerrno>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <stdexcept>
#include <utility>

namespace vpn::lab {
#ifdef FW_COLD_FAILURES
// Experiment D1. Keep the code that builds and throws an error out of line
// and marked cold, so the compiler lays the success path out contiguously.
// The check itself still runs on every call.
[[gnu::cold, gnu::noinline, noreturn]] inline void fail(const char* reason) { throw std::runtime_error(reason); }
inline void require(bool ok, const char* reason) {
  if (!ok) [[unlikely]] fail(reason);
}
#else
inline void require(bool ok, const char* reason) {
  if (!ok) throw std::runtime_error(reason);
}
#endif

// Outer IPv4 datagrams normally carry Don't Fragment on Linux, so a
// smaller hop on the path drops full-size records and reports it. Where that
// report is filtered, the records vanish silently. With the flag cleared the
// router fragments instead and the peer's kernel reassembles. Every case
// that worked before still works, and the filtered case works too, provided
// fragments pass. Apple platforms do not set the flag by default.
inline void allow_outer_fragmentation([[maybe_unused]] int fd, [[maybe_unused]] bool allow) {
#if defined(__linux__) && defined(IP_MTU_DISCOVER)
  const int mode = allow ? IP_PMTUDISC_DONT : IP_PMTUDISC_WANT;
  setsockopt(fd, IPPROTO_IP, IP_MTU_DISCOVER, &mode, sizeof mode);
#endif
}

// A router that cannot forward a datagram with Don't Fragment set reports it,
// and the kernel raises that report as a pending error on a connected socket.
// It only says one datagram was too large for the path, and it is not
// authenticated, so it must not end a session. Clear it and drop POLLERR from
// `events`. Any other error keeps its POLLERR, so the caller fails as before.
inline short forgive_path_size(int fd, short events) {
  if (!(events & POLLERR) || (events & (POLLNVAL | POLLHUP))) return events;
  int error = 0;
  socklen_t size = sizeof error;
  if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0 || error != EMSGSIZE) return events;
  return short(events & ~POLLERR);
}

// No externally supplied endpoint, wildcard bind, TUN or routing privileges.
class Socket {
  static int open_socket() {
#ifdef __APPLE__
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd >= 0 && (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || fcntl(fd, F_SETFL, O_NONBLOCK) < 0)) {
      close(fd);
      return -1;
    }
    return fd;
#else
    return socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
#endif
  }
  int fd_ = open_socket();
  explicit Socket(int descriptor) : fd_(descriptor) {}

 public:
  // Duplicate a supervisor-owned, connected nonblocking loopback UDP socket.
  static Socket from_local(int fd) {
    int type = 0;
    socklen_t size = sizeof(type);
    int flags = fcntl(fd, F_GETFL);
    require(flags >= 0 && (flags & O_NONBLOCK) && getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &size) == 0 &&
                type == SOCK_DGRAM,
            "connected datagram socket required");
    for (bool remote : {false, true}) {
      sockaddr_in addr{};
      socklen_t len = sizeof(addr);
      auto* sa = reinterpret_cast<sockaddr*>(&addr);
      int status = remote ? getpeername(fd, sa, &len) : getsockname(fd, sa, &len);
      require(status == 0 && len == sizeof(addr) && addr.sin_family == AF_INET &&
                  addr.sin_addr.s_addr == htonl(INADDR_LOOPBACK) && addr.sin_port,
              "loopback required");
    }
    int copy = fcntl(fd, F_DUPFD_CLOEXEC, 6);
    require(copy >= 0, "duplicate");
    return Socket(copy);
  }
  Socket() { require(fd_ >= 0, "socket"); }
  Socket(const Socket&) = delete;
  Socket& operator=(const Socket&) = delete;
  Socket(Socket&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  ~Socket() {
    if (fd_ >= 0) close(fd_);
  }
  int fd() const { return fd_; }
  bool readable(int timeout_ms) const {
    pollfd descriptor{fd_, POLLIN, 0};
    return poll(&descriptor, 1, timeout_ms) == 1 && (descriptor.revents & POLLIN);
  }
  sockaddr_in bind_local() const {
    sockaddr_in address{};
    address.sin_family = AF_INET;
#ifdef __APPLE__
    address.sin_len = sizeof(address);
#endif
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t n = sizeof(address);
    require(bind(fd_, reinterpret_cast<sockaddr*>(&address), n) == 0, "bind");
    require(getsockname(fd_, reinterpret_cast<sockaddr*>(&address), &n) == 0, "getsockname");
    return address;
  }
  void connect_local(const sockaddr_in& peer) const {
    require(peer.sin_addr.s_addr == htonl(INADDR_LOOPBACK) &&
                connect(fd_, reinterpret_cast<const sockaddr*>(&peer), sizeof(peer)) == 0,
            "connect");
  }
};
struct Link {
  Socket a, b;
  Link() {
    auto left = a.bind_local(), right = b.bind_local();
    a.connect_local(right);
    b.connect_local(left);
  }
};
}  // namespace vpn::lab
