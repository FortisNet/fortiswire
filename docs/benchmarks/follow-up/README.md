# Follow-up experiments A to E: results and decisions

24 December 2026. Work against the follow-up engineering brief on five research ideas: removing repeated validation and flow caching (A), fair scheduling (B), reconstructing redundant header fields (C), instruction locality (D) and buffer locality (E). It builds on the [first performance brief](../../research/managed-vpn-performance-brief.md). Everything ran locally with synthetic packets and disposable test credentials: an isolated container with no network, and a disposable arm64 guest with the pinned kernel driver. Nothing was pushed, signed or deployed. No default changed. Every prototype is off unless a switch is set, and none of them changes the wire.

## Decisions

| Experiment | Decision | Why, in one line |
|---|---|---|
| A. Single-pass validation | **Reject as a performance change.** Correct and equivalent, kept off | Saves 17 ns per packet across both ends, about 0.5% of worker time. The threshold was 5% |
| A. Flow cache | **Reject** | The only flow-invariant work is a 0.6 ns address test. A 256-entry table is slower than doing the checks |
| B. Fair scheduler inside FortisWire | **Revise: not integrated yet.** Library and simulator kept | FortisWire owns no queue today. A later [lab test](../gateway-lab/README.md) showed that a Linux fair queue on the TUN device does nothing, so a scheduler in FortisWire is the remaining way to act on that backlog |
| C. Stateless compact record (C1) | **Revise: offline codec only, send to protocol review for small-datagram use** | 18 bytes per eligible packet: 15.1% on 64-byte datagrams, 10.9% DNS-like, 7.4% voice, 1.8% QUIC bulk, 0% TCP |
| C. Stateful templates (C2) | **Not started** | Would add at most 4 bytes of peer address and 4 of ports over C1, against per-flow state and a reliable control exchange FortisWire lacks |
| D0. Where the time goes | Measured | Kernel time is 65% to 70% of the user-space workers and 72% to 83% of the gateway thread |
| D1. Compiler variants | **Reject all.** Keep the `-O2` release build | No variant reaches −5% CPU. Link-time optimisation was 10% to 11% slower at full-size packets in user space |
| D2. NanoPL-style staging | **Not attempted** | Preconditions failed: no measured frontend stall, user code is a fifth to a third of the time, batches are at most four and may never wait |
| E1. Buffer pool, layout, placement | **No change** | No per-packet allocation exists, nothing queues, and one thread writes each structure |
| E2. Sepia page colouring | **Untested.** Hardware checklist below | Needs a bare-metal Intel host with DDIO and control of receive pages. A guest cannot show it |

The existing implementation wins A, D and E1. B and C produced working, tested code that is not wired into any path.

## Source snapshot

FortisWire branch `research/follow-up-experiments`, on top of `e8b7bf8` (`performance/receive-drain`, which is four commits ahead of `756eb93`). Node OS `c018de9`, Node `dbdb558`, Flutter VPN `1d81f73`, all unchanged. The receive drain was at its default budget of four on the gateway in every run. The client budget is stated per table.

## What was read, and what was used

| Source | Read | Adopted | Simplified or rejected |
|---|---|---|---|
| SCRR, NSDI 2025 | §3.1, §3.2, §3.3 and Appendix A.1, text extracted from the PDF | SCRR-basic exactly as Algorithms 1 and 2: start-time version, equal weights | None of §3.3 (sparse flow optimisation, initial advance, no empty) and not §3.2 (no packet metadata). `all_queues.length` is read as the sub-queues still scheduled after the visit. No guarantee of Appendix B or §4 is claimed for this code |
| MASQUE compression draft -02 | §§3 to 4 verbatim, §§5 to 8 from a machine summary. -02 is the latest revision and expires 1 May 2027 | Derived IPv4 total length, UDP length and IPv4 header checksum (§3.3, §6.3, §6.5, §6.6). Sender confirms the receiver would compute the same value | Templates and contexts (§4) not used: C1 is stateless. UDP checksum is carried, not derived. No interoperability with MASQUE is claimed or possible |
| ONCache, NSDI 2025 | Abstract only. The PDF text could not be extracted | The principle of caching only results that repeat for a flow | Everything else. No eBPF. The experiment found nothing invariant worth caching |
| NanoPL, NSDI 2026 | §2.2, §3, §4.1, §6 extracts | Its own control: profile-guided layout gave −5.5% to +7.8% there and "may even harm". Used as the reason to test PGO separately | Staging not attempted. The paper buffers packets until a batch of a set size arrives and peaks at 32. FortisWire may not wait and has at most four |
| Sepia, OSDI 2026 | Abstract and §1 to §3 extracts | The distinction between capacity and conflict misses in DDIO | Not testable here. See the checklist |

## D0. Where the time goes

Thread time split into this program's code and kernel code (`getrusage`, sampled by the kernel's timer, so individual values are coarse).

| Worker | Direction | Size | User, ns per packet | Kernel, ns per packet | Kernel share |
|---|---|---|---|---|---|
| User-space receiver | down | 64 | 513 | 1,041 | 67% |
| User-space receiver | down | 1,420 | 611 | 1,243 | 67% |
| User-space sender | down | 1,420 | 530 | 1,049 | 66% |
| Gateway thread, kernel driver | up, receiving | 64 | 465 | 1,221 | 72% |
| Gateway thread, kernel driver | up, receiving | 1,420 | 451 | 2,130 | 83% |
| Gateway thread, kernel driver | down, sending | 1,420 | 375 | 1,856 | 83% |

User-space rows: three runs per case at a budget of four ([user-kernel-split.csv](user-kernel-split.csv)). Gateway rows: medians of ten runs with 32 slots ([gateway-variants.md](gateway-variants.md)).

**This bounds experiments A and D.** They change only user code. By Amdahl's law, removing a fraction *x* of user time saves at most *x* times the user share. On the gateway, where the cipher runs in the kernel, user code is 17% to 28% of the thread. Even deleting a quarter of all user code would save about 5%.

Hardware counters for instruction fetch, branch misses and frontend stalls were not available in the container or the guest, so frontend behaviour is **unknown**, not measured.

## A. Repeated validation

`exit_route` validates a packet with `Route::permits`. The encoder then calls `permits` again on the same unchanged bytes. On receive, `exit_route` validates and `decode` validates the member again, after zero-filling a 16-entry result.

The prototype issues a `Checked` view from the validator. Only `check()` can create one, it records the exact span and route, and the encoder refuses any other span. `single_member()` keeps the framing check independent. Switches: `Supervisor::single_pass` and `FW_SINGLE_PASS=yes`, both off. The gateway uses it only on the plain path: translated slots, product and trial traffic, restricted sessions and IPv6 keep the two-pass code.

**Equivalence.** [single_pass.cpp](../../../vpn/tests/single_pass.cpp) runs 2,000,000 generated packets through both paths, each damaged in one of eight ways (bit flips, header bytes, lengths, addresses, fragment bits, protocol, checksum, framing). Decisions and output bytes agreed on all 223,190 accepted and 1,776,810 refused cases.

**Cost of the policy work alone**, medians of ten blocks of 4,000,000 packets ([policy-microbench.csv](policy-microbench.csv)):

| Flows | Send, two passes | Send, one pass | One pass plus last-flow memo | One pass plus 256-entry table | Receive, two passes | Receive, one pass |
|---|---|---|---|---|---|---|
| 1 | 7.5 ns | 3.3 ns | 2.7 ns | 7.8 ns | 16.9 ns | 4.0 ns |
| 64 | 7.6 ns | 3.4 ns | 4.0 ns | 7.6 ns | 16.7 ns | 4.0 ns |
| 4,096 | 9.5 ns | 5.1 ns | 5.4 ns | 11.1 ns | 19.7 ns | 6.0 ns |

Packet size makes no difference: the check reads headers only. One pass saves about 4 ns on send and 13 ns on receive. Against roughly 3,200 ns of worker time per packet that is **0.5%**.

**Flow cache.** The brief requires lengths, checksum, fragment bits, transport shape and addresses to be checked on every packet. What is left that is the same for every packet of a flow is the classification of the public address, about 0.6 ns. A last-flow memo wins that 0.6 ns for one flow and loses with 64. A table with a full key compare costs as much as the two passes it would replace. There is nothing to cache.

**End to end**, ten paired blocks, both ends single-pass against both ends two-pass ([userspace-variants.md](userspace-variants.md)):

| Direction | Size | CPU change (95% interval) | Blocks with lower CPU | Sign test p |
|---|---|---|---|---|
| down | 64 | −4.2% (−7.0 to −1.2) | 8 of 10 | 0.109 |
| down | 1,420 | −1.6% (−4.0 to +0.8) | 7 of 10 | 0.344 |
| duplex | 64 | +3.2% (−2.3 to +9.1) | 3 of 10 | 0.344 |
| duplex | 1,420 | +0.9% (−2.0 to +3.8) | 5 of 10 | 1.000 |

One interval of four excludes zero and no sign test does. The microbenchmark bounds the true saving at 17 ns, so the −4.2% is not explained by the change and is treated as noise. On the gateway with the kernel driver all four intervals contain zero ([gateway-variants.md](gateway-variants.md)). No authorization or accounting divergence was found. The change does not meet the 5% threshold.

## D1. Compiler variants

The release script builds `fortiswired` and `fortis-link` with `-O2`, statically. The Makefile default is `-O3`. So `-O2` is the baseline. Variants: `-O3`, `-O2` with failure paths marked cold and out of line (`FW_COLD_FAILURES`), `-O2 -flto` with libaegis also built for LTO, `-O2` with a profile, and both. g++ 15.2.0, same libaegis source and `-O3` for the cipher, OpenSSL unchanged. The profile was trained on 128, 512 and 1,024-byte traffic at budgets 1, 2 and 8 in three directions, and evaluated on 64 and 1,420 bytes at a budget of four. A missing profile fails the build. Text size: 458 kB at `-O2`, 310 kB with LTO, 450 kB with the profile ([build-variants.log](build-variants.log)).

User-space loops, CPU per packet of both workers against `-O2`, ten paired blocks ([userspace-variants.md](userspace-variants.md)):

| Variant | down 64 | down 1,420 | duplex 64 | duplex 1,420 |
|---|---|---|---|---|
| `-O3` | −1.4% (−4.8 to +2.1) | +0.5% (−2.4 to +3.6) | +0.5% (−3.6 to +4.7) | +4.6% (−0.1 to +9.5) |
| cold failures | +0.1% (−2.3 to +2.5) | +1.0% (−2.1 to +4.2) | +1.2% (−3.1 to +5.7) | +1.6% (−2.0 to +5.3) |
| LTO | −2.4% (−4.5 to −0.1) | **+11.4% (+8.6 to +14.3)** | −2.1% (−6.4 to +2.4) | +3.7% (+1.1 to +6.4) |
| PGO | −3.7% (−5.8 to −1.6) | +1.0% (−2.9 to +5.0) | −0.9% (−6.5 to +5.1) | +0.2% (−3.0 to +3.6) |
| LTO and PGO | −2.9% (−4.8 to −0.9) | **+10.3% (+8.0 to +12.7)** | −1.5% (−6.6 to +3.7) | +5.8% (+1.3 to +10.5) |

- The best result is PGO at 64 bytes in one direction: −3.7%, lower in 9 of 10 blocks, p = 0.021. It is below the 5% threshold and absent in the other three cases.
- LTO is slower at full-size packets in one direction in every block (0 of 10, p = 0.002), and throughput falls 9% to 10%. In both directions it is slower in 9 of 10. The cause was not investigated. It breaches the 2% regression limit.
- `-O3` and cold failure paths change nothing measurable.

Gateway thread with the kernel driver, 32 slots, `-O2` against `-O3`, cold failures and LTO: every one of the twelve intervals contains zero ([gateway-variants.md](gateway-variants.md)). PGO was not run for the gateway: collecting a profile inside the guest was not built. The result is **inconclusive on the gateway and negative in user space**, so the release flags stay as they are.

## B. Scheduling under contention

**Where the queue is.** Both loops forward each packet as soon as it is read. Neither holds a packet across a `poll`. Under overload the backlog is in three places FortisWire does not own: the per-slot TUN device queue in the kernel, the UDP socket buffers, and whatever lies downstream. Node OS sets no queue discipline anywhere, and its kernel configuration leaves `CONFIG_NET_SCH_DEFAULT` unset, so by source inspection each TUN device has the kernel's default FIFO. This was not confirmed on a booted image. Across customers the dispatcher already takes at most four packets per slot per turn, which is a packet-count round robin, not byte fairness.

A scheduler inside FortisWire would have to pull packets out of that kernel queue into its own, which adds a copy and an owned buffer pool to every packet. The alternative considered here, a kernel queue discipline one step earlier where the inner flows are still visible, was later tested and found to have no effect.

**What was built.** [flow_scheduler.hpp](../../../vpn/fortiswire/include/fortiswire/flow_scheduler.hpp): bounded FIFO, DRR and SCRR-basic with one interface. They hold handles and lengths, never packet bytes. Fixed capacity, refused arrivals counted, no timers, no allocation after setup. [scheduler.cpp](../../../vpn/tests/scheduler.cpp) checks work conservation, order inside a flow, bounded memory, byte fairness within 2% for 1,420-byte against 64-byte flows, no credit for a returning flow, and a hand-run trace of Algorithms 1 and 2.

**Simulation**, one 20 Mbit/s link, 20 simulated seconds, ten seeds, medians ([scheduler-sim.md](scheduler-sim.md)). Bulk sources are always backlogged. Sparse sources send 50 packets a second each. The FIFO holds 256 packets, the fair schedulers 64 packets in each of 64 sub-queues.

| Scenario | Scheduler | Jain index over bulk flows | Sparse packets refused | Sparse delay p50 | p99 | Longest gap for a bulk flow |
|---|---|---|---|---|---|---|
| 4 bulk at 1,420 B, 4 bulk at 64 B, 4 sparse | FIFO | 0.125 | 4,000 of 4,000 | none delivered | none delivered | 0.6 ms |
| | DRR, quantum 300 | 1.000 | 0 | 1.0 ms | 2.8 ms | 4.9 ms |
| | DRR, quantum 1,500 | 1.000 | 0 | 4.5 ms | 6.9 ms | 6.6 ms |
| | SCRR-basic | 1.000 | 0 | 4.4 ms | 7.3 ms | 7.1 ms |
| 1 download, 2 voice streams | FIFO | 1.000 | 1,997 of 2,000 | none delivered | none delivered | 0.6 ms |
| | DRR, quantum 300 | 1.000 | 0 | 0.4 ms | 0.6 ms | 0.7 ms |
| | DRR, quantum 1,500 | 1.000 | 0 | 0.4 ms | 1.1 ms | 0.7 ms |
| | SCRR-basic | 1.000 | 0 | 0.9 ms | 1.2 ms | 0.7 ms |
| 40 bulk flows, 4 sparse | FIFO | 0.025 | 4,000 of 4,000 | none delivered | none delivered | 0.6 ms |
| | DRR, quantum 300 | 1.000 | 0 | 11.4 ms | 22.6 ms | 23.1 ms |
| | DRR, quantum 1,500 | 1.000 | 0 | 22.5 ms | 43.1 ms | 45.4 ms |
| | SCRR-basic | 1.000 | 0 | 23.0 ms | 31.4 ms | 23.2 ms |
| No saturation | FIFO | 1.000 | 0 | 0.05 ms | 1.06 ms | — |
| | DRR, quantum 300 | 1.000 | 0 | 0.05 ms | 0.60 ms | — |
| | SCRR-basic | 1.000 | 0 | 0.05 ms | 1.06 ms | — |

Goodput was 20.00 Mbit/s for every scheduler under saturation: all are work conserving. Cost per enqueue and dequeue: FIFO 3.3 ns, SCRR-basic 7.0 to 8.8 ns, DRR with quantum 1,500 8.0 to 8.6 ns, DRR with quantum 300 16.0 to 20.9 ns, from 4 to 1,024 flows.

Reading this:

- Under saturation a tail-drop FIFO with greedy senders refuses essentially every sparse packet. Real TCP senders back off, so the real figure is better than this model, but the direction is not in doubt. Any of the fair schedulers fixes it.
- SCRR-basic is not better than DRR for sparse flows here. Its p99 sits beside DRR with a large quantum. The paper's latency gains come from the enhancements in its §3.3, which were not implemented. Its cost advantage over small-quantum DRR does reproduce: about half.
- The Jain index of 0.125 and 0.025 for FIFO is an artefact of sources refilling in a fixed order. It shows that a FIFO guarantees nothing, not a specific share.
- This is a model with no FortisWire code in the path. It says what a scheduler would do **if** FortisWire owned the bottleneck queue. It does not show that it does.

**Decision.** Not integrated. This report first proposed trying `fq_codel` on the per-slot TUN device in Node OS instead. **That was tested afterwards and does nothing**: the TUN driver drops in its own 500-packet ring before the queue discipline ever holds a packet ([gateway lab, section 2](../gateway-lab/README.md)). So the backlog under gateway overload is in a queue only FortisWire drains, and a scheduler here is the option that could act on it. Before building it, show that the dispatcher can read and classify packets faster than it forwards them. The 20% p99 threshold was not tested on a real gateway and nothing is claimed for it.

## C. Compact record

**C0, the byte model.** The current profile adds 20 IP + 8 UDP + 5 prefix + 16 tag + 6 framing = 55 bytes to each inner packet. Of the 6 framing bytes and the 28 bytes of IPv4 and UDP header, the receiver can derive 18 without any per-flow state: the four framing fields (all fixed for one unpadded member, replaced by a 2-byte header), version and header length, total length, fragment offset, protocol, header checksum, the tunnel-side address and the UDP length.

**C1, the codec.** [compact_record.hpp](../../../vpn/fortiswire/include/fortiswire/compact_record.hpp), offline only. Marker 3, one flags byte carrying Don't Fragment, then DSCP and ECN, identification, TTL, peer address, both ports, the UDP checksum unchanged (zero stays zero), and the payload. The encoder refuses a packet unless the bytes the receiver would derive are exactly the bytes present, so a wrong checksum or length is never repaired. The decoder checks the reconstructed size before its first write and leaves the full policy check to the caller.

[compact.cpp](../../../vpn/tests/compact.cpp): 1,000,000 generated packets in both directions. 537,578 round-tripped byte for byte and passed policy again, 165,375 were correctly left as ordinary records (TCP and other ineligible packets), 297,047 were refused by policy before the codec. It also covers another tenant's address, wrong direction, output bounds, a wrong checksum, a wrong UDP length, short and oversized records, reserved flag bits, zero TTL, a private peer address that rebuilds and then fails policy, and a fixed test vector:

```text
packet  45 00 00 20 12 34 40 00 40 11 [checksum] c0 00 02 04 01 01 01 01 c0 01 00 35 00 0c be ef 46 57 43 31
record  03 01 00 12 34 40 01 01 01 01 c0 01 00 35 be ef 46 57 43 31
```

**Savings** from the real codec on stated synthetic size mixes, outer IPv4 bytes, link framing excluded ([compact-model.csv](compact-model.csv)):

| Workload | Bytes per packet, ordinary | Compact | Saving | Packets eligible |
|---|---|---|---|---|
| 64-byte datagrams | 119.0 | 101.0 | **15.1%** | 100% |
| DNS-like, 70 B query and 150 B answer | 165.0 | 147.0 | **10.9%** | 100% |
| Voice, 20 ms frames of 160 B | 243.0 | 225.0 | 7.4% | 100% |
| QUIC download, two 1,350 B per 70 B ack | 978.3 | 960.3 | 1.8% | 100% |
| TCP download | 1,019.0 | 1,019.0 | 0% | 0% |
| Mixed: 40% TCP bulk, 30% QUIC bulk, 15% voice, 15% DNS by packets | 762.3 | 751.5 | 1.4% | 60% |

There is no setup cost per flow, so by the brief's formula with C = 0 the first packet is already profitable. A one-time capability in the handshake would cost a few bytes per session. CPU: encode, decode and the second policy check cost 11 to 13 ns more per packet than ordinary framing at 64 and 188 bytes, and 48 ns more at 1,350 bytes because the payload is copied twice.

**Against the threshold** of 10% on the target small-packet workload: met for datagrams up to about 150 bytes, not met for voice, and irrelevant for bulk. Energy was not measured.

**Found on the way, and blocking any deployment:**

- The record layer treats only a first byte of 1 as data when the socket is full. A compact record starting with 3 would be treated as control, and a refused send would end the session instead of dropping one packet. That rule has to change before a compact record is ever sent.
- An ordinary peer drops a compact record, which is the right failure. The test asserts it.
- The kernel driver needs no change: the compact plaintext is shorter and stays within its limits.

**Decision.** Keep the codec offline. If small UDP datagrams are a target, take the format and the test vector to protocol review with a negotiated, authenticated capability. Extending it to TCP would cover the acknowledgement packets that dominate small-packet counts in a download and deserves its own byte model first. C2 was not started: over C1 it could remove at most the peer address and ports, 8 bytes, in return for per-flow contexts, acknowledgements and loss handling.

## E. Buffers

**E0, the path.** Gateway receive: the network card or virtual interface fills a kernel buffer. `kernel_recvmsg` copies it into the session's `wire` array. The cipher opens it into the session's `plain` array. `copy_to_user` copies it into the dispatcher's 16 KiB scratch. `write` copies it into a TUN buffer. That is three copies and one cipher pass, mirrored on send. The client has two copies and one cipher pass each way. Userspace allocates nothing per packet: the scratch is one array reused for every packet and slot, and the session arrays are allocated once per session.

**E1.** A buffer pool is only useful if packets must be owned across turns. Nothing queues (experiment B), so none is needed. One dispatcher thread writes every structure, so there is no false sharing to remove and no owner for per-core pools. Placement of queues, interrupts and workers could not be varied: the container and guest have no physical card. **No change, and no measurement beyond the copy inventory.**

**E2 checklist.** Before any Sepia-style trial:

1. A disposable bare-metal Intel server with DDIO confirmed on, not a cloud VM.
2. A physical card and driver whose receive page allocation can be changed, with page-pool statistics.
3. A kernel build that is independently reviewed and reversible.
4. Last-level-cache and memory-bandwidth counters that can be attributed to the receive path.
5. An independent traffic generator on a second machine.
6. A baseline of stock page recycling and the best E1 setup at the same ring depth, queue count, packet rate and CPU placement.

None of these exists here. Sepia is **untested**. Nothing in this report is evidence for or against it.

## Tests

All passed on the final tree in the container: the existing suite (`segmented unit receiver renew worker transport roaming mobile stream stress`, `fortisauth`, `pressure`, `aegis`, `gateway_negotiation`, `mobile` at budgets 1 and 4), the three new tests (`single_pass`, `scheduler`, `compact`), `mobile` built with `FW_COLD_FAILURES`, and `-Werror` builds of `fortiswired` and `fortis-link`. The guest run was 200 of 200 with a clean kernel log.

Not run: sanitizers (no runtime in the image), fuzzing, `check-admission`, the Node OS gateway and qdisc lab, anything in the Flutter checkout, old and new endpoint pairs for the single-pass switch (it is local only and changes no bytes).

## Limits

- One arm64 laptop. Both ends on one machine. No physical card, no phone, no x86-64, no energy.
- The guest is noisy: its intervals are three to four times wider than the container's.
- User and kernel time come from the kernel's sampling, not from cycle counters.
- No hardware performance counters. Nothing here supports a claim about instruction cache or branch behaviour.
- The scheduler result is a simulation.
- The compact byte model uses stated synthetic size mixes, not traces.
- TCP, mixed sizes, latency percentiles on a real path, renewals under load and failover were not exercised.

## Reproduce

From `fortiswire/vpn` in the lab container, with `$KEYS` holding `tests/credentials.sh` output:

```sh
make OUT=/tmp/b /tmp/b/single_pass /tmp/b/scheduler /tmp/b/compact /tmp/b/policy
/tmp/b/single_pass && /tmp/b/scheduler && /tmp/b/compact
for s in 64 1420; do for f in 1 64 4096; do /tmp/b/policy $s $f; done; done          # A, microbenchmark
g++ -std=c++20 -O2 -Iinclude -Itests -Ibench bench/scheduler_sim.cpp -o /tmp/b/sim && /tmp/b/sim 10 > sim.csv
python3 -B bench/scheduler_report.py sim.csv                                           # B
g++ -std=c++20 -O2 -Iinclude -Itests -Ibench bench/compact_model.cpp -o /tmp/b/cm && /tmp/b/cm   # C
sh ../docs/benchmarks/follow-up/build-variants.sh                                      # D1 builds, paths as in the script
python3 -B bench/variant_report.py userspace-variants.csv D1 O2 both                   # A and D1, user space
python3 -B bench/variant_report.py gateway-variants.csv GWD1 O2 gateway                # A and D1, kernel gateway
```

The guest run uses the kernel image, launcher and init from the [gateway study](../gateway-drain/README.md), with the static `gateway_path` variants in place of the single binary.

## Rollback

Nothing is enabled. `Supervisor::single_pass`, `FW_SINGLE_PASS` and `FW_COLD_FAILURES` default to off. The scheduler and compact codec are headers that no forwarding path includes. Removing the three headers, three tests and four benchmark files restores the previous tree.
