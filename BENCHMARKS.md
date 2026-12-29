# VPN measurements

- [TCP accelerator and session receive queue](docs/tcp-accelerator.md) • Two machines, real managed gateway, simulated paths. With the gateway ending web connections and sending with BBR, downloads over a 40 ms link with 1% loss went from 2.2 to 90.6 Mbit/s, and uploads to a far website from 8.4 to 70.8. No change on a good short path. On by default in Node OS. A 1 MiB receive queue per admitted session: TCP uploads +21% on one CPU, no loss through 5 ms pauses. On by default.

- [Two-guest lab: plan phases 0 to 10](docs/benchmarks/two-guest-lab/README.md) • Clearing the OpenSSL error queue only where OpenSSL is called: 7% to 15% less CPU per packet in the client loop. Shared records, off by default: +55% to +114% small packets per second through the gateway. Four dispatcher processes on a managed gateway: +203% to +303% with eight clients uploading, 36% to 39% less CPU per byte. A 1,300-byte hop that filters its reports: nothing full-size delivered in 10 of 10 runs with Don't Fragment kept, everything in 10 of 10 with it cleared, no cost on an ordinary path in 120 runs. A router's report used to end the session: fixed. Earlier phases: Two kernels joined by a private link, managed gateway with kernel records, real TUN devices, up to 32 clients. A client used to end its session at the first refused send (95 packets): fixed. Receive drain on real TCP uploads: +92% to +123%. Kernel batch calls on top of the drain: faster in 53 of 70 paired runs, +22% for TCP from eight clients. Rate-based renewal gives 2.4 to 3.0 s of lead time against 0.3 to 0.66 s. Socket batching gains only where the client is the bottleneck and stays off.

- [Gateway lab: drain with real TUN and firewall, and a queue test](docs/benchmarks/gateway-lab/README.md) • The stock Node OS gateway test passes with the new package. In the lab topology with real TUN devices, the Node OS ruleset and NAT, the drain gives +35% to +58% throughput and 26% to 37% less gateway CPU per packet with 32 slots, 10 of 10 blocks. `fq_codel` and `fq` on the TUN device change nothing: the TUN driver drops before the queue discipline holds a packet.

- [Follow-up experiments A to E](docs/benchmarks/follow-up/README.md) • Five research ideas tested in isolation, none enabled. Single-pass validation saves 17 ns per packet (0.5%) and a flow cache nothing. No compiler variant reaches 5% and link-time optimisation is 10% slower at full-size packets. Kernel time is 65% to 83% of every worker. A stateless compact record saves 18 bytes per UDP packet: 15% on 64-byte datagrams, under 2% on bulk. A fair scheduler helps only in a queue FortisWire does not own.

- [Receive drain with the kernel gateway driver](docs/benchmarks/gateway-drain/README.md) • 860 guest runs, none failed. A gateway budget of four raised upload throughput by 48% to 89% with 32 slots and cut CPU per delivered GiB by 26% to 46%. Downloads were unchanged. Explains why a loopback bench made a faster client look 18% slower.
- [Receive drain in the client loop, send accounting and path counters](docs/benchmarks/path-drain/README.md) • 840 loopback runs, none failed. A budget of four raised throughput by 31% to 40% and cut worker CPU per delivered GiB by 23% to 29%. A budget of eight raised duplex loss and was not chosen.

- [Concurrent client build](docs/benchmarks/pool/README.md) • Two 72-observation matrices for the fixed worker. The initial build missed two comparisons. The retained build passed all four.
- [Supervised worker after profile separation](docs/benchmarks/point/README.md) • 72 observations passed the local mixed budget. The single-packet link still needs independent measurements.

- [Shared routing and direct receive](docs/benchmarks/shared/README.md) • 10,000 peers completed a synthetic exchange. The retained 72-observation matrix missed the one-queue duplex budget by 0.02 percentage points.
- [Supervised worker versus native WireGuard](docs/benchmarks/worker/README.md) • 42 local observations. Mixed 64-packet bursts reached 2.424 versus 0.903 Gb/s. Container memory increased by 7.23 versus 0.87 MiB.
- Local WireGuard control gate passed. No production benchmark has run.
- [Raw UDP and Go benchmarks](docs/benchmarks/baseline.md) with machine-readable measurements.
- [mmsg](docs/benchmarks/batch.csv), 1,024 warmups then 30,720 packets per trial. Sample times cover a complete group. Mixed median 1.13/2.08/2.60/2.79 Mpps for 1/4/16/32 packets. The single-message vector path lost to ordinary send/recv. Keep ordinary sockets for sparse sessions. A 32-wide drain has larger tail latency. Do not hold packets to fill a group.
- [Primitive costs](docs/benchmarks/crypto.csv), OpenSSL 3.0.13, 1,024 warmups then 30,000 seal/open checks per trial. Fresh random key per suite and unique IVs. No wire bytes, handshake or AAD. Mixed median 2.39 M/s AES-128-GCM, 2.30 M/s AES-256-GCM, 0.91 M/s ChaCha20-Poly1305. Modified tags rejected. No claim for x86.
- [LinuxKit kernel WireGuard](docs/benchmarks/kernel.csv) ran with disposable local peers and Node OS userspace tools. Reproduce with sh vpn/bench/run-kernel.sh. The process CPU counter excludes work in kernel threads. See the baseline notes before comparing rates.
- [Session memory](docs/benchmarks/memory.csv) at 2e3f9fa. Three fresh processes per count. Slot size 48 bytes, 100,000 empty slots added 4,833,280 bytes RSS. 1,000 established client/server pairs added 110,231,552 bytes (107.65 KiB per pair). Median setup 716,252 µs total after one warmup pair. Sequential round robin 32 sends per pair took 61,775 µs median. These peers share test identities and credential contexts. No assertion of 100,000 clients or equal client/server memory. Socket buffers in kernel memory, TUN, allocator fragmentation under churn, queues and NAT must also be costed. A slot without a session is not a registered customer.
- Rejected experiment • adding SSL_CTX_set_mode(ctx,SSL_MODE_RELEASE_BUFFERS) after verification depth in Credentials made no difference to the 1,000-pair RSS delta in three runs. [Raw measurements](docs/benchmarks/release-buffers.csv). Left disabled.
- [Summary and A–M coverage](docs/benchmarks/results.md), [privacy](docs/research/privacy.md), [run commands](vpn/README.md). Results labelled final in that report are from b66e043 before the TLS stream experiment. The comparison is local only.
- [Metadata budget](docs/benchmarks/slots.csv). Adding carrier choice initially increased slot size to 56 bytes at 2f6a68a. At 209180a the two compact policy fields reduced this to 40 bytes, or 4,000,000 slot bytes for 100,000 entries. Actual established association memory is far greater.
- [209180a confirmation](docs/benchmarks/209180a/). The grouped mixed TUN result held at +35.8% inner throughput and −26.4% CPU cores per Gb/s versus the same C++ engine with individual AES-128 records. The kernel reference is a different workload.
- [Matched Fortis versus native WireGuard](docs/benchmarks/matched/README.md) • 84 measurements, three trials across four modes and seven workloads. Independent Fortis endpoint threads replace the earlier synchronous pump. Includes raw counters, validation, an interactive offline report and a separate 100 Mb/s CPU check. Treat guest ticks as estimates and memory as a whole-pair container delta.

## Session scale

[Results and reproduction](docs/benchmarks/scale/README.md) for 18 local runs with pinned OpenSSL 3.5.10. Compact buffers reduced median incremental server RSS at 10,000 authenticated peers by 106.9 MiB idle and 55.8 MiB after traffic. The earlier pair measurement combined both endpoints under a different OpenSSL build. Use the within-run controls here.

## Lifecycle and sparse dispatch

[Data and method](docs/benchmarks/lifecycle/README.md). Across 1,000 connected peers the measured epoll receive CPU delta versus poll was −96.2%, −78.6%, −31.7% and +4.8% for 1, 10, 100 and 1,000 ready peers. Three 512-peer trials completed 24,576 renewals in total. Three TCP trials retained the application connection through two renewals each.

## FortisWire v1 package

The [Linux ARM64 lab package](docs/deployment/fortiswire.md) at 814ca6d was 6,120,584 bytes with static OpenSSL 3.5.10. Its ELF shared dependencies were libstdc++, libgcc_s, libc and the ARM64 loader. Three disposable runs each verified one held packet and 256 alternating 64/1,420-byte inner packets after activation. The same-name wrong-certificate test rejected activation on both ends. The separate TCP harness verified 1 MiB per direction across two renewals. The macOS companion node was 14,159,592 bytes versus 14,192,776 for the normal build. Earlier speed results predate this executable and do not establish performance against kernel WireGuard for this revision.

## FortisWire queue trials

[Queue and UDP measurements](docs/benchmarks/queues/README.md). Across 64 flows, adaptive single-queue CPU fell from 3.164 to 2.700 µs per packet. Two unpinned adaptive queues reached 3.056 Gbit/s at 3.407 µs per packet. The independent segmentation benchmark excludes live crypto.

[Encrypted segmentation](docs/benchmarks/udp-live/README.md) increased one-queue throughput by 10.1% and reduced CPU per packet by 27.5% at 1,400 bytes. Mixed bursts were slightly slower.

[Automatic processing](docs/benchmarks/adaptive/README.md) verified 5,996,544 timed packets. Two queues reached 6.422 Gbit/s at 1,400 bytes with 23.5% lower CPU time per packet than --batch. One-queue mixed duplex throughput fell 3.4%.
