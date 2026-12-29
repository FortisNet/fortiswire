// Lab tool for the TCP accelerator: a web-like server and client. Plain
// sockets only. FW_LAB_DEVICE and FW_LAB_SOURCE place the client in a tunnel.
//   web server CC PORT                serve downloads (D), uploads (U) and echoes (E)
//   web rate HOST PORT D|U SECONDS    Mbit/s after a two second warm-up
//   web fetch HOST PORT KIB           milliseconds to fetch a file
//   web echo HOST PORT KIB            send a pattern, half close, verify what returns
//   web open HOST PORT MS             ok, or why a connection was not usable
//   web hold HOST PORT COUNT SECONDS  open COUNT connections at once, use each, keep them
//   web stall HOST PORT COUNT SECONDS start COUNT endless downloads and read nothing
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/tcp.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>
using Clock = std::chrono::steady_clock;
static double since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }
static sockaddr_in at(const char* ip, int port) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(uint16_t(port));
  inet_pton(AF_INET, ip, &a.sin_addr);
  return a;
}
static int dial(const char* ip, const char* port) {
  int f = socket(AF_INET, SOCK_STREAM, 0);
  if (const char* d = getenv("FW_LAB_DEVICE")) setsockopt(f, SOL_SOCKET, SO_BINDTODEVICE, d, socklen_t(strlen(d) + 1));
  if (const char* s = getenv("FW_LAB_SOURCE")) { auto a = at(s, 0); bind(f, (sockaddr*)&a, sizeof a); }
  auto a = at(ip, atoi(port));
  if (connect(f, (sockaddr*)&a, sizeof a)) { int e = errno; close(f); errno = e; return -1; }
  return f;
}
static bool all(int f, const char* b, size_t n) {
  while (n) { auto k = send(f, b, n, MSG_NOSIGNAL); if (k <= 0) return false; b += k; n -= size_t(k); }
  return true;
}
static bool ask(int f, char mode, long kib) { char q[16]; snprintf(q, sizeof q, "%c%08ld", mode, kib); return all(f, q, 9); }
static char pattern(size_t i) { return char((i * 131 + (i >> 9) * 17) & 255); }
static void answer(int f) {
  char q[10]{};
  std::vector<char> b(65536, 'x');
  if (recv(f, q, 9, MSG_WAITALL) == 9) {
    long left = atol(q + 1) * 1024;
    if (q[0] == 'D') {
      if (!left) left = 1L << 60;
      while (left > 0 && all(f, b.data(), size_t(std::min<long>(left, long(b.size()))))) left -= long(b.size());
      shutdown(f, SHUT_WR);
      while (read(f, b.data(), b.size()) > 0) {}
    } else if (q[0] == 'E') {
      for (;;) { auto n = read(f, b.data(), b.size()); if (n <= 0 || !all(f, b.data(), size_t(n))) break; }
      shutdown(f, SHUT_WR);
    } else {
      const auto t = Clock::now();
      const double end = double(atol(q + 1));
      long sum = 0, mark = 0;
      double from = 0;
      for (;;) {
        auto n = read(f, b.data(), b.size());
        if (n <= 0) break;
        sum += n;
        const double e = since(t);
        if (!from && e >= 2) { from = e; mark = sum; }
        if (e >= end) { char o[32]; int z = snprintf(o, sizeof o, "%.2f\n", double(sum - mark) * 8 / 1e6 / (e - from)); all(f, o, size_t(z)); break; }
      }
    }
  }
  close(f);
}
int main(int n, char** v) {
  signal(SIGPIPE, SIG_IGN);
  const std::string mode = n > 1 ? v[1] : "";
  std::vector<char> b(65536, 'x');
  if (mode == "server") {
    int l = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (setsockopt(l, IPPROTO_TCP, TCP_CONGESTION, v[2], socklen_t(strlen(v[2])))) return perror("cc"), 1;
    auto a = at("0.0.0.0", atoi(v[3]));
    if (bind(l, (sockaddr*)&a, sizeof a) || listen(l, 512)) return perror("listen"), 1;
    for (;;) { int f = accept(l, nullptr, nullptr); if (f >= 0) std::thread(answer, f).detach(); }
  }
  const auto t = Clock::now();
  if (mode == "open") {
    int f = dial(v[2], v[3]);
    if (f < 0) return printf("%s\n", strerror(errno)), 0;
    ask(f, 'D', 1);
    pollfd p{f, POLLIN, 0};
    if (poll(&p, 1, atoi(v[4])) <= 0) return puts("silent"), 0;
    auto k = read(f, b.data(), b.size());
    printf("%s after %.0f ms\n", k > 0 ? "ok" : k == 0 ? "closed" : strerror(errno), since(t) * 1000);
    return 0;
  }
  if (mode == "hold") {
    std::vector<int> held;
    int good = 0;
    for (int i = 0; i < atoi(v[4]); ++i) held.push_back(dial(v[2], v[3]));
    for (int f : held) if (f >= 0) ask(f, 'E', 0);
    for (int f : held) { char c = 'z', r = 0; if (f >= 0 && send(f, &c, 1, MSG_NOSIGNAL) == 1 && read(f, &r, 1) == 1 && r == c) ++good; }
    printf("held %d of %s\n", good, v[4]);
    fflush(stdout);
    sleep(unsigned(atoi(v[5])));
    return 0;
  }
  if (mode == "stall") {
    for (int i = 0; i < atoi(v[4]); ++i) { int f = dial(v[2], v[3]); if (f >= 0) ask(f, 'D', 0); }
    sleep(unsigned(atoi(v[5])));
    return 0;
  }
  int f = dial(v[2], v[3]);
  if (f < 0) return printf("%s\n", strerror(errno)), 1;
  if (mode == "rate" && v[4][0] == 'U') {
    ask(f, 'U', atol(v[5]));
    std::thread([&] { while (all(f, b.data(), b.size())) {} }).detach();
    char o[32]{};
    if (read(f, o, 31) <= 0) return puts("failed"), 1;
    printf("%s", o);
    fflush(stdout);
    _exit(0);
  }
  if (mode == "rate") {
    ask(f, 'D', 0);
    long sum = 0, mark = 0;
    double from = 0;
    for (;;) {
      auto k = read(f, b.data(), b.size());
      if (k <= 0) return puts("failed"), 1;
      sum += k;
      const double e = since(t);
      if (!from && e >= 2) { from = e; mark = sum; }
      if (e >= atof(v[5])) { printf("%.2f\n", double(sum - mark) * 8 / 1e6 / (e - from)); return 0; }
    }
  }
  if (mode == "fetch") {
    const long want = atol(v[4]);
    ask(f, 'D', want);
    long sum = 0;
    for (;;) { auto k = read(f, b.data(), b.size()); if (k <= 0) break; sum += k; }
    return printf("%.0f\n", sum == want * 1024 ? since(t) * 1000 : -1.0), 0;
  }
  if (mode == "echo") {
    const size_t want = size_t(atol(v[4])) * 1024;
    ask(f, 'E', 0);
    std::thread sender([&] {
      std::vector<char> out(40000);
      for (size_t i = 0; i < want;) { size_t k = std::min(out.size(), want - i); for (size_t j = 0; j < k; ++j) out[j] = pattern(i + j); if (!all(f, out.data(), k)) break; i += k; }
      shutdown(f, SHUT_WR);
    });
    size_t got = 0;
    bool same = true;
    for (;;) { auto k = read(f, b.data(), b.size()); if (k <= 0) break; for (ssize_t j = 0; j < k; ++j) same &= b[size_t(j)] == pattern(got + size_t(j)); got += size_t(k); }
    sender.join();
    return printf("%s %zu of %zu bytes\n", same && got == want ? "intact" : "DAMAGED", got, want), 0;
  }
  return 2;
}
