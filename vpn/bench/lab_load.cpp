// Load tool for the isolated gateway labs. Plain UDP sockets only: it knows
// nothing about FortisWire and is run inside the lab's client and backend
// namespaces, where the tunnel and the firewall are the system under test.
//
//   lab_load flood HOST PORT PAYLOAD SECONDS [PPS]  send as fast as the socket accepts, or paced
//                                                 PAYLOAD "mix" draws inner sizes 64, 576 and 1,420 in ratio 7:4:1
//   lab_load sink BIND PORT SECONDS               count what arrives
//   lab_load echo BIND PORT SECONDS               return every datagram to its sender
//   lab_load probe HOST PORT INTERVAL_MS COUNT    timed request and reply, prints delay statistics
//   lab_load serve BIND PORT PAYLOAD SECONDS      wait for one datagram, then flood its sender
//   lab_load pull HOST PORT SECONDS               ask a server for a flood and count it
//   lab_load tsend HOST PORT SECONDS              one TCP connection, write until the time is up
//   lab_load tsink BIND PORT SECONDS              accept one TCP connection and count its bytes
//   lab_load agent BIND PORT                      lab control: run each received command line with sh
//   lab_load call HOST PORT COMMAND...            send one command line to an agent, print its output
//
// FW_LAB_DEVICE binds every socket to one interface. FW_LAB_SOURCE sets the
// source address of client sockets. The agent runs arbitrary commands, so it
// refuses to start unless FORTIS_DISPOSABLE_LAB=yes.
//
// Every mode prints one line starting with its name.
#include <algorithm>
#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <vector>

using Clock = std::chrono::steady_clock;
static double seconds_since(Clock::time_point start) {
  return std::chrono::duration<double>(Clock::now() - start).count();
}
static sockaddr_in address(const char* host, const char* port) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(uint16_t(std::atoi(port)));
  if (inet_pton(AF_INET, host, &a.sin_addr) != 1) { std::fprintf(stderr, "bad address\n"); std::exit(2); }
  return a;
}
static void attach(int fd, const sockaddr_in* local) {
  if (const char* device = std::getenv("FW_LAB_DEVICE"))
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, device, socklen_t(std::strlen(device) + 1))) {
      std::perror("bind to device");
      std::exit(2);
    }
  if (const char* source = std::getenv("FW_LAB_SOURCE"); source && !local) {
    const auto from = address(source, "0");
    if (bind(fd, reinterpret_cast<const sockaddr*>(&from), sizeof from)) {
      std::perror("source");
      std::exit(2);
    }
  }
}
static int udp(const sockaddr_in* local, const sockaddr_in* remote) {
  const int fd = socket(AF_INET, SOCK_DGRAM, 0);
  attach(fd, local);
  int buffer = 8 << 20;
  setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buffer, sizeof buffer);
  setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof buffer);
#ifdef SO_NO_CHECK
  // FW_LAB_NO_UDP_CHECKSUM=yes sends IPv4 UDP with a zero checksum. A lab path
  // from a virtual ethernet device into a TUN can otherwise carry an
  // unfinished offloaded checksum that the far end would refuse.
  if (const char* flag = std::getenv("FW_LAB_NO_UDP_CHECKSUM"); flag && !std::strcmp(flag, "yes")) {
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NO_CHECK, &one, sizeof one);
  }
#endif
  if (fd < 0 || (local && bind(fd, reinterpret_cast<const sockaddr*>(local), sizeof *local)) ||
      (remote && connect(fd, reinterpret_cast<const sockaddr*>(remote), sizeof *remote))) {
    std::perror("socket");
    std::exit(2);
  }
  return fd;
}
static bool readable(int fd, int ms) {
  pollfd p{fd, POLLIN, 0};
  return poll(&p, 1, ms) == 1;
}

int main(int argc, char** argv) {
  if (argc < 4) return 2;
  const std::string mode = argv[1];
  std::vector<unsigned char> data(2048, 0x5a);
  if (mode == "flood" && (argc == 6 || argc == 7)) {
    const auto peer = address(argv[2], argv[3]);
    const int fd = udp(nullptr, &peer);
    const bool mix = !std::strcmp(argv[4], "mix");
    // Payload sizes for inner packets of 64, 576 and 1,420 bytes, 7:4:1.
    static const size_t table[12] = {36, 36, 36, 36, 36, 36, 36, 548, 548, 548, 548, 1392};
    const size_t fixed = mix ? 0 : size_t(std::atoi(argv[4]));
    const double limit = std::atof(argv[5]), pps = argc == 7 ? std::atof(argv[6]) : 0;
    unsigned long long sent = 0, refused = 0, bytes = 0;
    const auto start = Clock::now();
    while (seconds_since(start) < limit) {
      // Paced: stay on the schedule, never catch up with a burst larger than 64.
      if (pps > 0 && double(sent + refused) >= seconds_since(start) * pps) { usleep(50); continue; }
      for (int i = 0; i < (pps > 0 ? 1 : 64); ++i) {
        const size_t size = mix ? table[(sent + refused) % 12] : fixed;
        if (send(fd, data.data(), size, 0) == ssize_t(size)) { ++sent; bytes += size + 28; } else ++refused;
      }
    }
    std::printf("flood,%llu,%llu,%.3f,%llu\n", sent, refused, seconds_since(start), bytes);
  } else if ((mode == "sink" || mode == "echo") && argc == 5) {
    const auto local = address(argv[2], argv[3]);
    const int fd = udp(&local, nullptr);
    const double limit = std::atof(argv[4]);
    unsigned long long packets = 0, bytes = 0;
    double first = 0, last = 0;
    const auto start = Clock::now();
    while (seconds_since(start) < limit) {
      if (!readable(fd, 100)) continue;
      sockaddr_in from{};
      socklen_t length = sizeof from;
      const auto n = recvfrom(fd, data.data(), data.size(), 0, reinterpret_cast<sockaddr*>(&from), &length);
      if (n <= 0) continue;
      if (mode == "echo") sendto(fd, data.data(), size_t(n), 0, reinterpret_cast<sockaddr*>(&from), length);
      last = seconds_since(start);
      if (!packets) first = last;
      ++packets;
      bytes += size_t(n);
    }
    std::printf("%s,%llu,%llu,%.6f\n", mode.c_str(), packets, bytes, last - first);
  } else if (mode == "probe" && argc == 6) {
    const auto peer = address(argv[2], argv[3]);
    const int fd = udp(nullptr, &peer);
    const int interval = std::atoi(argv[4]), count = std::atoi(argv[5]);
    std::vector<double> delays;
    const auto start = Clock::now();
    for (int i = 0; i < count; ++i) {
      // Sequence number and send time. A late reply to an earlier request is discarded.
      const double sent = seconds_since(start);
      unsigned char request[64]{};
      std::memcpy(request, &i, sizeof i);
      send(fd, request, sizeof request, 0);
      const double deadline = sent + interval / 1000.0;
      while (seconds_since(start) < deadline) {
        const int left = int((deadline - seconds_since(start)) * 1000);
        if (!readable(fd, std::max(1, left))) continue;
        unsigned char reply[64];
        int seq = -1;
        if (recv(fd, reply, sizeof reply, 0) >= ssize_t(sizeof seq)) std::memcpy(&seq, reply, sizeof seq);
        if (seq == i) { delays.push_back(seconds_since(start) - sent); break; }
      }
      const double rest = deadline - seconds_since(start);
      if (rest > 0) usleep(useconds_t(rest * 1e6));
    }
    std::sort(delays.begin(), delays.end());
    auto at = [&](double q) { return delays.empty() ? 0.0 : 1e3 * delays[std::min(delays.size() - 1, size_t(q * double(delays.size())))]; };
    std::printf("probe,%d,%zu,%.3f,%.3f,%.3f,%.3f\n", count, delays.size(), at(0.5), at(0.95), at(0.99),
                delays.empty() ? 0.0 : 1e3 * delays.back());
  } else if (mode == "serve" && argc == 6) {
    const auto local = address(argv[2], argv[3]);
    const int fd = udp(&local, nullptr);
    const size_t size = size_t(std::atoi(argv[4]));
    const double limit = std::atof(argv[5]);
    sockaddr_in from{};
    socklen_t length = sizeof from;
    unsigned long long sent = 0, refused = 0;
    if (readable(fd, 20000) && recvfrom(fd, data.data(), data.size(), 0, reinterpret_cast<sockaddr*>(&from), &length) > 0) {
      const auto start = Clock::now();
      while (seconds_since(start) < limit)
        for (int i = 0; i < 64; ++i)
          (sendto(fd, data.data(), size, 0, reinterpret_cast<sockaddr*>(&from), length) == ssize_t(size) ? sent : refused)++;
    }
    std::printf("serve,%llu,%llu\n", sent, refused);
  } else if (mode == "pull" && argc == 5) {
    const auto peer = address(argv[2], argv[3]);
    const int fd = udp(nullptr, &peer);
    const double limit = std::atof(argv[4]);
    unsigned long long packets = 0, bytes = 0;
    double first = 0, last = 0;
    const auto start = Clock::now();
    send(fd, "B", 1, 0);
    while (seconds_since(start) < limit) {
      if (!readable(fd, 100)) { if (!packets) send(fd, "B", 1, 0); continue; }
      const auto n = recv(fd, data.data(), data.size(), 0);
      if (n <= 0) continue;
      last = seconds_since(start);
      if (!packets) first = last;
      ++packets;
      bytes += size_t(n);
    }
    std::printf("pull,%llu,%llu,%.6f\n", packets, bytes, last - first);
  } else if (mode == "tsend" && argc == 5) {
    const auto peer = address(argv[2], argv[3]);
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    attach(fd, nullptr);
    // A dead tunnel must not hang the lab: give up on a send that makes no progress.
    timeval patience{2, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &patience, sizeof patience);
    if (connect(fd, reinterpret_cast<const sockaddr*>(&peer), sizeof peer)) { std::perror("connect"); return 1; }
    const double limit = std::atof(argv[4]);
    unsigned long long bytes = 0;
    const auto start = Clock::now();
    std::vector<unsigned char> block(65536, 0x5a);
    while (seconds_since(start) < limit) {
      const auto n = send(fd, block.data(), block.size(), MSG_NOSIGNAL);
      if (n <= 0) break;
      bytes += size_t(n);
    }
    close(fd);
    std::printf("tsend,%llu,%.3f\n", bytes, seconds_since(start));
  } else if (mode == "tsink" && argc == 5) {
    const auto local = address(argv[2], argv[3]);
    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(listener, reinterpret_cast<const sockaddr*>(&local), sizeof local) || listen(listener, 1)) { std::perror("listen"); return 1; }
    unsigned long long bytes = 0;
    double first = 0, last = 0;
    const auto start = Clock::now();
    const double limit = std::atof(argv[4]);
    if (readable(listener, int(limit * 1000))) {
      const int fd = accept(listener, nullptr, nullptr);
      std::vector<unsigned char> block(65536);
      first = seconds_since(start);
      while (seconds_since(start) < limit && readable(fd, 200)) {
        const auto n = recv(fd, block.data(), block.size(), 0);
        if (n <= 0) break;
        bytes += size_t(n);
        last = seconds_since(start);
      }
    }
    std::printf("tsink,%llu,%.6f\n", bytes, last - first);
  } else if (mode == "agent" && argc == 4) {
    const char* lab = std::getenv("FORTIS_DISPOSABLE_LAB");
    if (!lab || std::strcmp(lab, "yes")) return 2;
    const auto local = address(argv[2], argv[3]);
    // Close-on-exec everywhere: a command may leave a long-running process
    // behind, and it must not keep the caller's connection open.
    const int listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    int one = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(listener, reinterpret_cast<const sockaddr*>(&local), sizeof local) || listen(listener, 8)) { std::perror("agent"); return 1; }
    for (;;) {
      const int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
      if (fd < 0) continue;
      std::string command;
      char c;
      while (command.size() < 4000 && recv(fd, &c, 1, 0) == 1 && c != '\n') command += c;
      command += " 2>&1";
      if (FILE* pipe = popen(command.c_str(), "r")) {
        char block[4096];
        size_t n;
        while ((n = fread(block, 1, sizeof block, pipe)) > 0) send(fd, block, n, MSG_NOSIGNAL);
        pclose(pipe);
      }
      close(fd);
    }
  } else if (mode == "call" && argc >= 5) {
    const auto peer = address(argv[2], argv[3]);
    int fd = -1;
    for (int attempt = 0; attempt < 100; ++attempt) {
      fd = socket(AF_INET, SOCK_STREAM, 0);
      if (!connect(fd, reinterpret_cast<const sockaddr*>(&peer), sizeof peer)) break;
      close(fd);
      fd = -1;
      usleep(100000);
    }
    if (fd < 0) { std::printf("call,unreachable\n"); return 1; }
    std::string command;
    for (int i = 4; i < argc; ++i) command += std::string(i > 4 ? " " : "") + argv[i];
    command += "\n";
    send(fd, command.data(), command.size(), MSG_NOSIGNAL);
    char block[4096];
    ssize_t n;
    while ((n = recv(fd, block, sizeof block, 0)) > 0) fwrite(block, 1, size_t(n), stdout);
    close(fd);
  } else {
    return 2;
  }
}
