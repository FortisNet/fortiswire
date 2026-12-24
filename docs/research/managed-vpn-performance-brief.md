# FortisWire performance engineering brief

Use this as the implementation prompt for the next engineering model. Work locally in sibling checkouts. Improve the VPN that an Android, iOS or macOS customer actually uses. Optimize useful throughput per CPU second while protecting interactive latency, reliability, memory and mobile energy. A result that disproves an optimization is valuable.

## Scope and baseline

Start by reading each AGENTS.md, the FortisNet operations rules, docs/FortisWire-agent-guide.md, docs/protocol/specification.md, docs/security/fortiswire-qualification.md, docs/adaptive-renewal.md, kernel/README.md, ../node-os/docs/fortiswire-kernel-check.md, ../vpn/docs/connection-flow.md and ../vpn/DEVELOPMENT.md. Read the local app skill if available. Recheck these inspection anchors at HEAD, record local diffs and resolve conflicting historical claims against source and build flags.

| Directory | Inspected commit | Ownership |
|---|---|---|
| fortiswire | 756eb937f309bd5e2aab0fdb8269bdea2db09b56 | C++ protocol, point worker, Linux gateway driver, wire compatibility and benchmarks |
| node-os | c018de9e63b6757237376d1f5cc12edaca4113e9 | Pinned driver, packages, boot, firewall, service, guest tests and system counters |
| node | dbdb558039409f5c1c4a569ef319c94f03370a7d | Signed service registration only for this task |
| vpn | 1d81f73bdc00977e60dea2baa75732173d2e12fe | Flutter app, native transport adapters, diagnostics and lifecycle |

Use C++23 for Node and Node OS production code. Python there is limited to tests and offline tools. Respect approval requirements for exceptions. Keep Linux kernel C upstream in fortiswire. Use existing platform languages elsewhere. Never patch a vendored snapshot by hand. No production services, live credentials, host VPN, host route or DNS changes, publication, signing, pushes or deployment. Use disposable namespaces, guests, simulated services and network-isolated app fixtures. Stop at approval boundaries and continue independent work.

## Establish the real path

Trace both directions and record build flags, negotiated profile and the owner of each buffer, key, socket, queue and sequence. Confirm this map before implementing.

```mermaid
flowchart LR
  A[Android TUN or Apple packetFlow] --> B[Native point worker]
  B --> C[One authenticated UDP record per inner packet]
  C --> D[Linux gateway session descriptor]
  D --> E[Userspace lease and route validation]
  E --> F[Per-slot TUN]
  F --> G[Node OS firewall and forwarding]
  G --> H[Internet test sink]
```

The diagram shows inbound data after admission. Trace the reverse path independently. Identify the DTLS control phase and direct AEGIS handoff. Keep the following paths separate.

- vpn/src/fortiswired.cpp:38–62,173–190 opens an exclusive TUN and starts a worker. Check FW_KERNEL_GATEWAY and FW_AEGIS_LONDON. vpn/include/point_worker.hpp:149–204,285–399 uses a bounded nonblocking drain. One busy direction can read up to four adapter packets. It still transmits records separately. Internet IPv4 explicitly checks a single member. Verify the IPv6 framing separately.
- vpn/include/session.hpp:259–305 and aegis_lab.hpp:117–244 dispatch to socket or descriptor. kernel/gateway.h:14–191 owns the connected IPv4 UDP socket after bind, protects both directions with one mutex and reuses one scratch pair. Each descriptor read or write handles a single record. Policy and TUN remain in userspace. kernel/driver.c also has a separate virtual interface. A change there alone does not optimize the managed gateway.
- vpn/src/fortiswire.cpp:51–98, vpn/include/segmented_io.hpp and adaptive.hpp implement separate benchmark policies. batch.hpp is an mmsg experiment. vpn/bench/tun_fixture.hpp demonstrates multiqueue. Check actual adapter selection before citing any results.
- docs/benchmarks/udp-live/README.md reports a one-queue change from 3.888 to 4.282 Gbit/s and 4.390 to 3.183 microseconds of worker CPU per packet at 1,400 bytes. Mixed bursts lost 1.1% with one queue and 1.7% with two. Three trials per case on arm64 Docker loopback with DTLS provide motivation only. Do not project these numbers onto AEGIS, mobile devices or physical links.

## Implementation order and gates

### 1. Add observability and a repeatable baseline

Add low-cost aggregate counters behind a test switch. Separate inner packets, records, datagrams, bytes, syscalls, driver entries, copy bytes, poll wakeups, ready counts, queue depth, partial progress, discarded packets by reason, socket errors, rekeys, control delays and CPU time. Distinguish accepted, dropped and delivered. In particular review aegis_lab.hpp handling of EAGAIN and ENOBUFS against point_worker.hpp traffic accounting. Preserve the distinction between a tolerated data drop and successful transmission. Avoid per-packet logs and sensitive values. Test accounting under forced backpressure before optimizing.

Measure the time between renewals under sustained load. At one packet per record, 1,420 inner bytes and 1 Gbit/s inner throughput, 2^20 records last about 11.91 seconds. The nominal 65,536-record reserve lasts about 0.74 seconds. Smaller packets or higher rates shorten this further. Check both directions including loss, where received counts can lag the sender. Measure handshake and installation tails. If needed, schedule renewal earlier using observed record rate and time to complete renewal with bounded headroom. Preserve all existing hard limits and authorization deadlines. Never increase a key lifetime to improve a benchmark.

### 2. Batch complete records without changing the wire format

Optimize the measured bottleneck first. Implement separate opt-in paths with independent rollback. Preserve latency for a single packet and immediate control traffic. Start with 1, 2, 4 and 8 already-ready packets, bounded by bytes and elapsed processing time. Never sleep waiting for another packet. Preserve duplex fairness, cancellation and standby ownership. Use small reusable buffers with a bounded overflow pool allocated only on actual bursts. Measure idle PSS before increasing per-peer storage.

- Userspace Linux UDP owner only — evaluate sendmmsg and recvmmsg with nonblocking semantics. Use the existing helper where appropriate. Do not bypass DTLS framing or take a socket back from the kernel.
- Managed kernel path — prototype a versioned, capability-probed batch operation on the session descriptor with a scalar fallback for old drivers. Specify stable fixed-width layout, bounds, per-record lengths and outcomes, validation before processing, partial completion and compatibility across ABIs. Count consumed sequences separately from sent packets. No ambiguous retry. Never restore an already consumed nonce. Validate replay and authentication independently for each record. Never expose unauthenticated plaintext. Recheck expiry during long turns and preserve key erasure.
- Test a new worker with an old kernel, old worker with new kernel and new pair. Unsupported optional batching may fall back to the existing scalar descriptor. Failure of mandatory kernel installation must still close the session.

### 3. Add adaptive UDP offload after batching works

First group consecutive same-length, already sealed records for the same socket, peer and epoch using UDP_SEGMENT. Each datagram retains its own prefix, sequence and tag. Cap total bytes, segment count and path size. Send mixed traffic normally. Never reorder to improve grouping. Only retry a definitively unsent datagram using the original ciphertext and the same epoch. Keep segmentation independent of receive coalescing.

Implement UDP_GRO only on a receive path that parses ancillary data, checks truncation, validates stride and tail length, and restores boundaries before authentication. Bound work per turn, preserve pending segments without waiting for another socket wakeup, and handle a bad member independently. Current scalar recv and kernel_recvmsg buffers are insufficient. Keep GRO off during the handshake and transition unless fully supported. Test unsupported options, mixed peers, malformed metadata, short final segments, partial sends and queue saturation.

Treat TUN offloads as a separate Linux experiment. Require negotiated virtio headers, correct segmentation and partial-checksum handling before validation and encryption. Do not pass a superpacket into the existing single-packet parser. No change to mobile TUN assumptions.

### 4. Make path sizing reliable

Start with a unit-tested packet budget and local error reporting. vpn/fortiswire/include/fortiswire/record.hpp limits inner packets to 1,420 and plaintext to 1,435 bytes. For the current single IPv4 packet in AEGIS over ordinary outer IPv4, overhead is 20 + 8 + 5 + 6 + 16 = 55 bytes before link framing. A 1,420-byte packet uses 1,475 bytes. Compute different profiles from their actual headers. Distinguish inner and outer address families. Do not raise the cap without end-to-end compatibility tests.

Handle EMSGSIZE, validated packet-too-big indications, and black holes. Separately design authenticated, rate-limited probe and acknowledgement messages per RFC 8899 with explicit capability negotiation, padding bounds and no amplification. Keep path state per validated route and direction. Reset on network change, roaming or gateway switch. Reject stale replies. Specify conservative startup, search, decrease, recovery, and safe behavior when IPv6 minimums cannot be supported. Do not assume a 1,280-byte inner packet fits a 1,280-byte outer path. Prevent probe loss from falsely triggering gateway failure. Preserve legacy behavior until a new extension is negotiated. Submit wire changes for review separately.

### 5. Scale only where profiles justify it

- SIMD — kernel/crypto.c already uses AES instructions on x86 and arm64. Verify the selected backend with known-answer and interoperability tests. Profile per-record FPU boundaries, copies and lock contention before considering library-supported multi-buffer operations. Keep crypto construction, tags, replay window and key schedule unchanged.
- Multiqueue — measure distribution across existing per-slot workers and NIC queues first. Compare RSS, RPS and XPS on one versus multiple vCPUs. Preserve per-flow ordering, per-epoch state ownership and fairness. Try multiqueue TUN only if a single adapter saturates. Never assign one concurrent sequence owner per queue for the same key.
- Zero-copy — prefer buffer reuse and safe in-place encoding. Require evidence of copy costs before studying MSG_ZEROCOPY or io_uring. Include completion, buffer lifetime, pinning, cancellation, error queue and idle-power costs.
- AF_XDP and ROHC — defer. Require a dedicated hardware benchmark and equivalent routing, firewall and observability before an AF_XDP pilot. Require a demonstrated small-packet use case, negotiated context recovery and privacy review before header compression. No payload compression.

### 6. Integrate across repositories

Node OS owns tools/fortiswire/vendor.py, image/kernel/fortiswire/source.lock, image/kernel-release.json and tools/fortiswire/kernel-lab. Verify the pinned upstream source and resulting kernel package, runtime root and image provenance together. Check the final kernel configuration and NIC capabilities. CONFIG_IO_URING, CONFIG_XDP_SOCKETS, CONFIG_RPS, CONFIG_XPS, CONFIG_TUN and CONFIG_VIRTIO_NET already appear in image/kernel/config.x86_64. A configuration flag alone proves no runtime acceleration. Preserve provider boot modes and both state layouts. Avoid global tuning defaults.

Node should normally need no change. Keep service-registration/record.cpp and ../vpn-page/directory/record.go compatible. Only propose optional signed coarse capacity metadata if measured scheduling needs it. Negotiate transport capabilities on the authenticated connection. Never use catalogue data as authorization or run packet processing in Node HTTP.

Android uses ../vpn/android/app/src/main/cpp/wire.cpp and Kotlin GatewaySession.kt and FortisService.kt. Apple platforms share ../vpn/ios/PacketTunnel/Wire.cpp, PacketTunnelProvider.swift and Shared/TunnelPolicy.swift. Check the macOS Xcode source references. Both currently use a link-MTU heuristic with 80 bytes of margin and a 1,280–1,420 clamp. Profile JNI calls and packetFlow batches before changing adapters. Keep native data off the Dart UI thread. Preserve one packet owner across first connect, renewal, standby promotion and cancellation. Keep the original gateway active until its replacement is verified when possible. Preserve leak protection on hard failure. Do not wake an idle radio solely to tune throughput.

## Evidence required before enabling any default

1. Run the relevant current Makefile targets including make -C vpn check, segmented, mobile, renewal and worker tests, isolated managed gateway tests, kernel guest tests and negative compatibility cases. Exercise replay, truncation, error paths, lease withdrawal, sequence exhaustion, renewal overlap, restricted trials, disconnect and a second failure during standby rebuild. Add regression tests first. Use sanitizers and kernel diagnostics in disposable debug guests.
2. Compare scalar, current default, batch-only, GSO-only where supported, GRO-only and combined modes. Use fixed-offered-load and saturation tests. Cover 64, 128, 256, 512, 1024, 1400 and 1420 inner bytes, realistic mixed sizes, sparse interactive packets during bulk load, TCP and UDP, both directions and duplex. Include idle and active populations up to configured capacity. Separate simulated scale from actual admitted clients.
3. Include reduced MTU, blocked ICMP, loss, reorder, jitter, handover and CPU contention. Measure detection, verified internet recovery and standby rebuild separately in both directions. Include failed trials. Keep the existing sub-two-second active failover target with a ready standby and report tails. Use physical phones for energy claims.
4. Record commits, flags, topology, NIC and driver, CPU model, offload state, byte accounting and warmup. Use at least ten paired randomized runs per decision case and report raw samples, median paired changes and 95% confidence intervals. Capture wire bytes on a separate receiver. Distinguish worker CPU from total host CPU and softirq. Report CPU seconds per delivered GiB, packets/s, useful throughput, loss, p50/p95/p99 latency, idle memory and energy. Include repeated rekeys and a sustained soak.
5. Proposed promotion gates for review are at least 10% throughput improvement or 15% lower CPU per delivered GiB on the target workload, no more than 2% mixed-throughput regression or 5% p99 latency regression, no unexplained loss, no security regressions and no unbounded memory growth. Reject inconclusive defaults. Retain an independent off switch per experiment.
6. Deliver a source map, baseline, small reviewable patches, tests with exact results, raw benchmark files, reproduction commands, compatibility matrix, rollback steps and remaining unknowns. Separate measured results from projections. Stop before live rollout.

## Technical references

- [Linux UDP socket semantics](https://man7.org/linux/man-pages/man7/udp.7.html) and [TUN/TAP multiqueue](https://docs.kernel.org/networking/tuntap.html)
- [Linux receive and transmit scaling](https://docs.kernel.org/networking/scaling.html), [zero-copy send](https://docs.kernel.org/networking/msg_zerocopy.html) and [AF_XDP](https://docs.kernel.org/networking/af_xdp.html)
- [Datagram path MTU discovery](https://www.rfc-editor.org/rfc/rfc8899.html), [UDP usage guidelines](https://www.rfc-editor.org/rfc/rfc8085) and [ROHC framework](https://www.rfc-editor.org/rfc/rfc5795.html)
