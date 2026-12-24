# FortisWire improvements by engineering area

Use the bold titles for a product or engineering overview. The descriptions explain what each improvement targets. This is a map of existing features and proposed experiments. Inclusion does not imply that a feature ships or that a performance gain has been measured.

| Area | Goal | Main owner |
|---|---|---|
| [CPU](#1-cpu-and-instruction-cache) | Do less work per packet | FortisWire |
| [Memory](#2-memory-and-data-cache) | Move and allocate fewer bytes | FortisWire and Node OS |
| [Kernel](#3-linux-kernel-and-system-calls) | Reduce crossings between the gateway and Linux | FortisWire driver and Node OS |
| [Networking](#4-networking-and-packet-sizing) | Process more traffic without fragmentation | FortisWire and native clients |
| [Scheduling](#5-scheduling-and-latency) | Keep interactive traffic responsive under load | FortisWire and Node OS |
| [Compression](#6-header-compression-and-reconstruction) | Transmit fewer redundant bytes | FortisWire and both peers |
| [Sessions](#7-cryptography-and-session-renewal) | Sustain secure transfers across key changes | FortisWire and native clients |
| [Clients](#8-client-efficiency-and-reliability) | Reduce battery use and interruptions | Flutter VPN and native adapters |
| [Measurement](#9-measurement-and-qualification) | Verify benefits on the actual customer path | All participating repositories |

## 1. CPU and instruction cache

- **Single-pass packet validation** — avoid parsing and checking unchanged bytes twice within one validated operation.
- **Flow computation caching (ONCache, A)** — reuse invariant calculations while checking current authorization and packet validity on every packet.
- **Cache-friendly execution stages (NanoPL, D)** — process independent, ready work together when instruction fetch limits throughput.
- **Hot and cold code separation** — keep uncommon setup and error handling out of the frequent path without delaying control traffic.
- **Profile-guided optimization (PGO)** — use representative training workloads to guide the compiler, then evaluate on different traffic.
- **Link-time optimization (LTO)** — compare whole-program optimization with current release flags, including code size and build cost.
- **SIMD and multi-buffer processing** — use supported hardware acceleration and reviewed libraries for independent operations.

## 2. Memory and data cache

- **Bounded buffer pools and lazy allocation** — reuse storage during bursts and minimize memory reserved for idle peers.
- **In-place packet encoding and copy reduction** — avoid intermediate buffers where ownership and lifetime permit.
- **Cache-line-aware data layout** — group frequently accessed fields and measure false sharing and padding costs.
- **Worker-local ownership and NUMA placement (E1)** — keep packet data near the CPU processing it where hardware permits.
- **DDIO receive-page coloring (Sepia, E2)** — investigate physical NIC receive-buffer placement on qualified bare-metal Intel hosts only.

## 3. Linux kernel and system calls

- **Batched kernel gateway operations** — submit or receive several independently protected records per descriptor operation.
- **UDP message batching** — evaluate sendmmsg and recvmmsg where userspace owns the socket.
- **TUN segmentation and checksum offloads** — handle virtual network headers, segmentation and partial checksums correctly.
- **Asynchronous I/O and registered buffers** — evaluate io_uring only where syscall or submission overhead remains material.
- **Zero-copy transmission** — compare MSG_ZEROCOPY and asynchronous completion costs against ordinary buffer reuse.
- **AF_XDP fast path** — explore dedicated high-speed NIC queues only with equivalent routing, filtering and recovery.

## 4. Networking and packet sizing

- **UDP segmentation offload (GSO)** — send compatible, independently sealed datagrams together using UDP_SEGMENT.
- **UDP receive coalescing (GRO)** — restore datagram boundaries before authenticating each record received through UDP_GRO.
- **Dynamic path MTU discovery (DPLPMTUD)** — discover usable packet sizes and recover from silent packet loss on smaller paths.
- **Encapsulation budgeting and fragmentation avoidance** — account for actual headers, tags and address families before sending.
- **Multiqueue networking and CPU steering** — evaluate TUN queues, RSS, RPS, RFS, XPS and IRQ placement while preserving flow order.

## 5. Scheduling and latency

- **Adaptive packet batching and receive drain** — process packets already available without waiting for a batch to fill.
- **Vector packet processing** — perform a bounded operation across a group of packets, measuring latency as well as throughput.
- **Self-clocked round-robin scheduling (SCRR, B)** — test whether short interactive flows finish sooner during bulk transfers.
- **Customer and flow fairness** — share capacity across customers first, then across each customer's flows.
- **Bounded queues and backpressure** — cap memory and waiting time, protect renewal and control deadlines, and count drops accurately.

## 6. Header compression and reconstruction

- **Stateless field reconstruction (C1)** — derive known addresses, lengths and eligible checksum fields from agreed context.
- **Acknowledged per-flow templates (C2)** — omit repeated fields only after both endpoints agree on the template.
- **Checksum derivation and offload** — evaluate as a separate capability with explicit validation and fallback rules.
- **Robust Header Compression (ROHC)** — compare a standardized stateful approach for repetitive small-packet traffic.
- **Multi-packet aggregation** — evaluate whether multiple inner packets should share a record, accounting for loss and MTU costs.

Batching changes when work runs. GSO groups distinct datagrams for transmission. Aggregation changes how many inner packets share a protected record. Reconstruction changes which bytes cross the network. Only the latter two require peers to understand a different representation when introducing a new format.

## 7. Cryptography and session renewal

- **Hardware-aware cipher selection** — verify actual acceleration for supported AEGIS-128L, AES-GCM and ChaCha20-Poly1305 profiles.
- **Traffic-rate-aware renewal** — prepare a replacement epoch before high packet rates exhaust the record budget.
- **Overlapping authenticated sessions** — prepare the next session while the current owner forwards traffic.
- **Replay and nonce safety under batching** — preserve per-record authentication, unique sequences, replay checks and hard expiry.

## 8. Client efficiency and reliability

- **Native adapter efficiency** — reduce Android JNI and Apple packetFlow overhead without moving packet processing into Flutter.
- **Adaptive standby and failure detection** — use measured loss and jitter to limit false switches and unnecessary radio wakeups.
- **Verified gateway switching** — verify the replacement path before transferring ownership when the original path is healthy.
- **Weighted gateway selection and scoped refresh** — prefer eligible responsive gateways and refresh only the relevant region while connected.
- **Event-driven monitoring and dashboard rendering** — limit polling, unnecessary redraws and allocations.

## 9. Measurement and qualification

- **Packet-path profiling** — separate CPU cycles, copies, system calls, wakeups, queue delay and cache misses.
- **Packet-size and client-scale matrices** — compare sparse, bulk, mixed and duplex traffic with idle and active peers counted separately.
- **End-to-end efficiency** — measure delivered throughput, CPU per GiB, memory, wire bytes, latency tails, loss and physical-device energy.
- **Resilience and compatibility** — cover renewal, roaming, failover, old peers, unsupported offloads and safe rollback.

## Where to start

1. Measure the managed gateway and native client separately. Compare single-pass validation and compiler improvements against the existing receive drain.
2. Test batching, GSO/GRO and path sizing under mixed traffic. Add scheduling only where a measurable backlog exists.
3. Evaluate reconstruction with an offline byte model before introducing peer negotiation. Reserve DDIO and AF_XDP for suitable hardware.

## Engineering references

- [Managed VPN performance brief](managed-vpn-performance-brief.md), [gateway batch ABI](gateway-batch-abi.md) and [gateway receive-drain study](../benchmarks/gateway-drain/README.md)
- [ONCache](https://www.usenix.org/conference/nsdi25/presentation/lin-shengkai), [SCRR](https://www.usenix.org/conference/nsdi25/presentation/sharafzadeh), [HTTP Datagram reconstruction draft](https://datatracker.ietf.org/doc/html/draft-ietf-masque-http-datagram-compression-02), [NanoPL](https://www.usenix.org/conference/nsdi26/presentation/dang) and [Sepia](https://www.usenix.org/conference/osdi26/presentation/song)
