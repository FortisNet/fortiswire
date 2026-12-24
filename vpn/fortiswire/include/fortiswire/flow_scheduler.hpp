#pragma once
// Experiment B. Three bounded packet schedulers with one interface, for
// comparison in a simulator. Not wired into any forwarding path.
//
//   Fifo       one queue, arrival order.
//   Drr        deficit round robin (Shreedhar and Varghese), fixed quantum.
//   ScrrBasic  self-clocked round robin, the basic variant: Sharafzadeh et
//              al., NSDI 2025, Appendix A.1, Algorithms 1 and 2, start-time
//              version, all weights equal. None of the paper's enhancements
//              (sparse flow optimisation, initial advance, no empty, no
//              packet metadata) is included.
//
// A scheduler stores handles and lengths, never packet bytes or pointers into
// a scratch buffer. The caller owns the buffers the handles refer to. Every
// structure has a fixed capacity, so memory is bounded and an arrival that
// does not fit is refused and counted. Flow numbers are local and ephemeral.
#include "packet.hpp"
#include <optional>
#include <vector>

namespace vpn::sched {
struct Item {
  uint32_t flow = 0, length = 0;
  uint64_t handle = 0;   // caller's reference to an owned buffer
  uint64_t virtual_time = 0;
};

struct Limits {
  uint32_t flows = 64;            // sub-queues
  uint32_t packets_per_flow = 64; // ring capacity of each
  uint64_t bytes = 1 << 20;       // total queued bytes
};

// Flow number from the validated IPv4 header: protocol, addresses and, for
// TCP and UDP, ports. The salt is per association and never leaves it.
inline uint32_t flow_of(Bytes p, uint32_t salt, uint32_t flows) {
  if (p.size() < 28 || !flows) return 0;
  uint32_t h = 2166136261u ^ salt;
  auto mix = [&](Byte b) { h = (h ^ b) * 16777619u; };
  mix(p[9]);
  for (size_t i = 12; i < 20; ++i) mix(p[i]);
  if (p[9] == 6 || p[9] == 17) for (size_t i = 20; i < 24; ++i) mix(p[i]);
  h ^= h >> 15;
  return h % flows;
}

class Ring {
  std::vector<Item> items_;
  uint32_t head_ = 0, count_ = 0;

 public:
  explicit Ring(uint32_t capacity = 0) : items_(capacity) {}
  bool empty() const { return !count_; }
  bool full() const { return count_ == items_.size(); }
  uint32_t size() const { return count_; }
  const Item& front() const { return items_[head_]; }
  void push(const Item& item) { items_[(head_ + count_++) % items_.size()] = item; }
  Item pop() {
    Item item = items_[head_];
    head_ = (head_ + 1) % uint32_t(items_.size());
    --count_;
    return item;
  }
};

struct Totals {
  uint64_t packets = 0, bytes = 0, refused = 0;
};

class Fifo {
  Ring queue_;
  Limits limits_;
  Totals totals_;

 public:
  explicit Fifo(Limits limits) : queue_(limits.flows * limits.packets_per_flow), limits_(limits) {}
  const Totals& totals() const { return totals_; }
  bool enqueue(uint32_t flow, uint32_t length, uint64_t handle) {
    if (!length || queue_.full() || totals_.bytes + length > limits_.bytes) return ++totals_.refused, false;
    queue_.push({flow, length, handle, 0});
    ++totals_.packets;
    totals_.bytes += length;
    return true;
  }
  std::optional<Item> dequeue() {
    if (queue_.empty()) return {};
    auto item = queue_.pop();
    --totals_.packets;
    totals_.bytes -= item.length;
    return item;
  }
};

// Intrusive list of active sub-queues, by index. No allocation after setup.
class ActiveList {
  static constexpr uint32_t none = UINT32_MAX;
  std::vector<uint32_t> next_;
  std::vector<bool> listed_;
  uint32_t head_ = none, tail_ = none, size_ = 0;

 public:
  explicit ActiveList(uint32_t flows) : next_(flows, none), listed_(flows, false) {}
  bool empty() const { return head_ == none; }
  uint32_t size() const { return size_; }
  uint32_t head() const { return head_; }
  bool listed(uint32_t flow) const { return listed_[flow]; }
  void append(uint32_t flow) {
    next_[flow] = none;
    listed_[flow] = true;
    if (tail_ == none) head_ = flow;
    else next_[tail_] = flow;
    tail_ = flow;
    ++size_;
  }
  uint32_t pop() {
    const uint32_t flow = head_;
    head_ = next_[flow];
    if (head_ == none) tail_ = none;
    listed_[flow] = false;
    --size_;
    return flow;
  }
};

class Drr {
  std::vector<Ring> queues_;
  std::vector<uint32_t> deficit_;
  ActiveList active_;
  Limits limits_;
  Totals totals_;
  uint32_t quantum_;
  bool credited_ = false;  // the head flow already received this visit's quantum

 public:
  Drr(Limits limits, uint32_t quantum)
      : queues_(limits.flows, Ring(limits.packets_per_flow)), deficit_(limits.flows, 0),
        active_(limits.flows), limits_(limits), quantum_(quantum ? quantum : 1) {}
  const Totals& totals() const { return totals_; }
  bool enqueue(uint32_t flow, uint32_t length, uint64_t handle) {
    if (!length || flow >= queues_.size() || queues_[flow].full() || totals_.bytes + length > limits_.bytes)
      return ++totals_.refused, false;
    queues_[flow].push({flow, length, handle, 0});
    if (!active_.listed(flow)) active_.append(flow);
    ++totals_.packets;
    totals_.bytes += length;
    return true;
  }
  std::optional<Item> dequeue() {
    // Each loop either returns a packet or moves one flow to the back with
    // more credit. A packet of length L needs at most ceil(L / quantum) visits.
    while (!active_.empty()) {
      const uint32_t flow = active_.head();
      auto& queue = queues_[flow];
      if (!credited_) {
        deficit_[flow] += quantum_;
        credited_ = true;
      }
      if (queue.front().length <= deficit_[flow]) {
        auto item = queue.pop();
        deficit_[flow] -= item.length;
        --totals_.packets;
        totals_.bytes -= item.length;
        if (queue.empty()) {
          deficit_[flow] = 0;
          active_.pop();
          credited_ = false;
        }
        return item;
      }
      active_.pop();
      active_.append(flow);
      credited_ = false;
    }
    return {};
  }
};

class ScrrBasic {
  std::vector<Ring> queues_;
  std::vector<uint64_t> clock_;  // finish time of the last packet enqueued per sub-queue
  ActiveList active_;
  Limits limits_;
  Totals totals_;
  // 64-bit byte clocks. At 100 Gbit/s they would take about 46 years to wrap.
  uint64_t virtual_clock_ = 0, virtual_dequeue_ = 0;
  int64_t rounds_ = 0;

 public:
  explicit ScrrBasic(Limits limits)
      : queues_(limits.flows, Ring(limits.packets_per_flow)), clock_(limits.flows, 0),
        active_(limits.flows), limits_(limits) {}
  const Totals& totals() const { return totals_; }
  uint64_t virtual_clock() const { return virtual_clock_; }

  // Algorithm 1.
  bool enqueue(uint32_t flow, uint32_t length, uint64_t handle) {
    if (!length || flow >= queues_.size() || queues_[flow].full() || totals_.bytes + length > limits_.bytes)
      return ++totals_.refused, false;
    if (!active_.listed(flow)) {
      active_.append(flow);
      ++rounds_;
    }
    // A returning flow starts at the global clock, so idleness earns no credit.
    const uint64_t start = std::max(virtual_clock_, clock_[flow]);
    clock_[flow] = start + length;
    queues_[flow].push({flow, length, handle, start});
    ++totals_.packets;
    totals_.bytes += length;
    return true;
  }

  // Algorithm 2.
  std::optional<Item> dequeue() {
    if (!totals_.packets) return {};
    const uint32_t flow = active_.head();
    auto& queue = queues_[flow];
    auto item = queue.pop();
    --totals_.packets;
    totals_.bytes -= item.length;
    if (!totals_.packets) {
      virtual_dequeue_ = item.virtual_time + item.length;
      virtual_clock_ = virtual_dequeue_;
    } else if (item.virtual_time > virtual_dequeue_) {
      virtual_dequeue_ = item.virtual_time;
    }
    const uint64_t virtual_next = item.virtual_time + item.length;
    if (virtual_next > virtual_clock_ || queue.empty()) {
      active_.pop();
      if (!queue.empty()) active_.append(flow);
      if (rounds_ <= 0) {
        virtual_clock_ = virtual_dequeue_;
        // The paper writes all_queues.length. Read here as the sub-queues
        // still in the schedule after this visit.
        rounds_ = active_.size();
      }
      --rounds_;
    }
    return item;
  }
};
}  // namespace vpn::sched
