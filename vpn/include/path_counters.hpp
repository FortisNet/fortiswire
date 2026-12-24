#pragma once
// Aggregate path counters for tests and benchmarks. Compiled out unless
// FW_PATH_COUNTERS is defined. Each worker thread owns its own set. The
// report is one line per worker. It never contains addresses, keys, sequence
// numbers or packet contents, and nothing is printed per packet.
#include <cstdint>
#include <cstdio>
#include <ctime>
#ifdef __linux__
#include <sys/resource.h>
#endif

namespace vpn::lab {
// A dropped record consumed its sequence but left no datagram on the socket.
// Only a delivered record may be counted as sent traffic.
enum class Sent : unsigned char { delivered, dropped, failed };

struct PathCounters {
  // Waits. A ready count is per descriptor, per wakeup.
  uint64_t wakeups = 0, timeouts = 0, socket_ready = 0, adapter_ready = 0;
  // Adapter to peer. Reads include the empty read that ends a drain.
  uint64_t adapter_reads = 0, adapter_empty = 0, inner_read = 0, inner_read_bytes = 0;
  uint64_t out_oversize = 0, out_denied = 0;
  // Record layer, outbound. send_calls counts socket or driver entries.
  uint64_t send_calls = 0, sequences = 0, records_sent = 0, records_sent_bytes = 0;
  uint64_t send_dropped = 0, send_failed = 0, controls_sent = 0;
  // Record layer, inbound. Rejected covers malformed, replayed and unauthenticated.
  uint64_t receive_calls = 0, receive_empty = 0, receive_rejected = 0;
  uint64_t records_received = 0, records_received_bytes = 0, controls_received = 0, in_denied = 0;
  // Peer to adapter.
  uint64_t deliver_calls = 0, delivered = 0, delivered_bytes = 0, adapter_drops = 0, copy_bytes = 0;
  // Packets taken from the adapter in one ready turn, 0 to 8 and above.
  uint64_t turn[9] = {};
  // Lifecycle. Control lateness is how long after its due time a control left.
  uint64_t renewals = 0, control_late_us_sum = 0, control_late_us_max = 0;
  // Thread CPU time, filled in when the worker reports.
  uint64_t cpu_ns_total = 0;
  // Times this thread slept and was woken, and times it was preempted. Linux only.
  uint64_t slept = 0, preempted = 0;
  // Thread time spent in this program's own code and inside the kernel.
  // The split bounds what a change to user code alone can save.
  uint64_t user_ns = 0, system_ns = 0;
  void switches() {
#ifdef __linux__
    rusage usage{};
    if (!getrusage(RUSAGE_THREAD, &usage)) {
      slept = uint64_t(usage.ru_nvcsw);
      preempted = uint64_t(usage.ru_nivcsw);
      user_ns = uint64_t(usage.ru_utime.tv_sec) * 1000000000u + uint64_t(usage.ru_utime.tv_usec) * 1000u;
      system_ns = uint64_t(usage.ru_stime.tv_sec) * 1000000000u + uint64_t(usage.ru_stime.tv_usec) * 1000u;
    }
#endif
  }

  void late(uint64_t us) {
    control_late_us_sum += us;
    if (us > control_late_us_max) control_late_us_max = us;
  }
  void took(uint64_t packets) { ++turn[packets < 8 ? packets : 8]; }
  static uint64_t cpu_ns() {
    timespec t{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t)) return 0;
    return uint64_t(t.tv_sec) * 1000000000u + uint64_t(t.tv_nsec);
  }
  void report(const char* label) const {
    std::fprintf(stderr,
      "FWPATH %s cpu_ns=%llu wakeups=%llu timeouts=%llu socket_ready=%llu adapter_ready=%llu"
      " adapter_reads=%llu adapter_empty=%llu inner_read=%llu inner_read_bytes=%llu"
      " out_oversize=%llu out_denied=%llu send_calls=%llu sequences=%llu records_sent=%llu"
      " records_sent_bytes=%llu send_dropped=%llu send_failed=%llu controls_sent=%llu"
      " receive_calls=%llu receive_empty=%llu receive_rejected=%llu records_received=%llu"
      " records_received_bytes=%llu controls_received=%llu in_denied=%llu deliver_calls=%llu"
      " delivered=%llu delivered_bytes=%llu adapter_drops=%llu copy_bytes=%llu"
      " turn=%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu renewals=%llu"
      " control_late_us_sum=%llu control_late_us_max=%llu\n",
      label, u(cpu_ns()), u(wakeups), u(timeouts), u(socket_ready), u(adapter_ready),
      u(adapter_reads), u(adapter_empty), u(inner_read), u(inner_read_bytes),
      u(out_oversize), u(out_denied), u(send_calls), u(sequences), u(records_sent),
      u(records_sent_bytes), u(send_dropped), u(send_failed), u(controls_sent),
      u(receive_calls), u(receive_empty), u(receive_rejected), u(records_received),
      u(records_received_bytes), u(controls_received), u(in_denied), u(deliver_calls),
      u(delivered), u(delivered_bytes), u(adapter_drops), u(copy_bytes),
      u(turn[0]), u(turn[1]), u(turn[2]), u(turn[3]), u(turn[4]), u(turn[5]), u(turn[6]),
      u(turn[7]), u(turn[8]), u(renewals), u(control_late_us_sum), u(control_late_us_max));
  }

 private:
  static unsigned long long u(uint64_t v) { return v; }
};

#ifdef FW_PATH_COUNTERS
inline thread_local PathCounters path_counters{};
#define FW_COUNT(field, n) (::vpn::lab::path_counters.field += (n))
#define FW_COUNTERS(statement) do { statement; } while (0)
// Report once when the owning worker leaves its transfer loop.
struct PathReport {
  const char* label;
  PathCounters* copy = nullptr;  // optional, owned by an in-process benchmark
  ~PathReport() {
    path_counters.cpu_ns_total = PathCounters::cpu_ns();
    path_counters.switches();
    if (copy) *copy = path_counters;
    else path_counters.report(label);
  }
};
#else
#define FW_COUNT(field, n) ((void)0)
#define FW_COUNTERS(statement) ((void)0)
#endif
}  // namespace vpn::lab
