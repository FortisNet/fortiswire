# Two-guest lab: plan phases 0 to 4

24 December 2026. Work through the first phases of the plan for the items in the [optimization index](../../research/optimization-index.md) that had not been tested. Everything ran locally in disposable guests and containers with synthetic traffic and throwaway credentials. Nothing was pushed, signed or deployed. Node OS, Node and the Flutter app are unchanged.

## What changed in the code

| Change | Where | Default | Evidence |
|---|---|---|---|
| A refused send no longer ends a client session | userspace record owner and the client loop | **on** | old client dies after 95 packets on a real device, new one carries the flood |
| Backpressure gate: stop reading the adapter while the socket is full | client loop and gateway dispatcher | **on** | forced-pressure tests, lab runs |
| Batched gateway operations (kernel ioctl) | `kernel/gateway.h`, gateway worker | **on** where the driver offers it, `FW_GATEWAY_BATCH=no` turns it off | driver test, old and new kernels, KASAN, 280 paired runs |
| Socket batching, `sendmmsg` and `recvmmsg` | userspace record owner, Linux and Android | off | unit test. Gains on loopback, nothing conclusive in this lab |
| UDP segmentation offload for equal-length records | userspace send path | off | unit test, loopback runs only |
| Rate-based renewal reserve | client | **on**, 3,000 ms | lead-time benchmark, both directions |

## The lab

Earlier benches ran client and gateway on one kernel. That hid two things: a sender never met a full network device, and the sender paid for the receiver's wake-ups. This lab removes both.

- **Two guests, two kernels.** Apple Virtualization, arm64 Linux 6.18.66, four vCPUs and 2 GiB each. They are joined by one virtio network link that exists only as a datagram socket pair inside the launcher process ([lab2.swift](lab/lab2.swift)). Neither guest has any other network device, disk or share, so nothing can reach the host network.
- **Managed gateway.** The gateway guest runs `fortiswired --gateway` with a state directory, 32 configured slots and one grant per client, as a Node OS gateway does. It opens `/dev/fortiswire-gateway`, so records are sealed and opened by the kernel driver. Every run checked that kernel records were in use.
- **Real adapters.** Each session has a real TUN device on both sides. The gateway forwards by ordinary routing to a backend network namespace that stands in for the internet. There is no firewall or NAT in the guest: the [Docker gateway lab](../gateway-lab/README.md) covers those.
- **Several active clients.** Up to 32 clients, each with its own identity, slot, source address and TUN device.
- **Load.** [lab_load.cpp](../../../vpn/bench/lab_load.cpp): UDP floods of fixed or mixed size (64, 576 and 1,420 bytes in ratio 7:4:1), paced UDP, TCP, and timed request and reply probes.

Limits that apply to every number below: arm64, not x86-64. A virtual link, not a physical card or a radio. For downloads the load generators share the gateway guest's four vCPUs. The lab client does not renew its key, so every run is kept inside one key.

## Found first: a client ended its session at the first refused send

On loopback a UDP send is never refused, so this never showed. Across a real device it shows at once.

| Client | Packets delivered before the tunnel ended | Client log |
|---|---|---|
| before | 95, in 2.5 ms | `FortisWire link stopped (packet send)` |
| after | 582,967 in 2.0 s, tunnel still up | none |

The client reads packets from its adapter faster than the network device accepts them. The socket buffer fills, the next send returns "try again", and the old code treated that as fatal. A bulk upload on any link slower than the device could end the VPN session.

Now, for the userspace record owner, a send the socket refuses is a lost record: nothing was queued, its sequence is spent, and it is never sent again. The session continues. Then the loop stops reading the adapter until the socket reports room, so the backlog waits in the adapter queue instead of burning sequence numbers on records that will be refused. A control message that falls due while the socket is full waits for room, for at most three seconds. `Supervisor::send_pressure = false` restores the old rule. The gateway dispatcher got the same gate for its kernel-owned socket. DTLS records keep the old rule.

Tests: [send_pressure.cpp](../../../vpn/tests/send_pressure.cpp) forces a refusal on a userspace endpoint under both rules. [pressure.cpp](../../../vpn/tests/pressure.cpp) checks that a gated gateway turn stops at the first refusal and reads nothing more.

## Phase 0. Measurement foundation

182 runs in one boot, none left out. Ten shuffled blocks for uploads, five for downloads, TCP and paced load, three for memory. Raw rows: [phase0.csv](phase0.csv). Full table: [phase0.md](phase0.md).

**The receive drain, measured where it could not be before.** Gateway budget of four against one, 32 slots configured, kernel records, real TUN devices.

| Traffic | Active clients | Throughput, budget 1 → 4 | Change (95% interval) | Faster in | Gateway CPU per byte |
|---|---|---|---|---|---|
| TCP upload | 1 | 1,361 → 2,466 Mbit/s | **+91.5%** (+33 to +176) | 5 of 5 | −48% |
| TCP upload | 8 | 1,203 → 2,613 Mbit/s | **+123%** (+76 to +183) | 5 of 5 | −56% |
| UDP flood, 64 B | 1 | 63 → 114 Mbit/s | +108% (+34 to +223) | 10 of 10 | −52% |
| UDP flood, mixed sizes | 1 | 545 → 927 Mbit/s | +100% (+5 to +280) | 9 of 10 | −50% |
| UDP flood, 1,420 B | 1 | 2,101 → 3,298 Mbit/s | +22% (−29 to +111) | 8 of 10 | −18% |
| UDP flood, 64 B | 8 | 57 → 102 Mbit/s | +64% (+39 to +95) | 9 of 10 | −40% |
| UDP flood, mixed sizes | 8 | 488 → 826 Mbit/s | +60% (+9 to +134) | 9 of 10 | −40% |
| UDP flood, 1,420 B | 8 | 1,885 → 3,070 Mbit/s | +41% (−11 to +125) | 8 of 10 | −30% |
| Paced UDP, 60,000 packets/s | 1 | 668 → 668 Mbit/s | none, by design | | **−27%** (−37 to −16) |

- This is the first measurement with real TCP, mixed sizes and several active clients, and the first where the sender and receiver do not share a kernel. The drain holds up, and TCP gains most.
- At a fixed load below capacity the drain does not change throughput. It lowers gateway CPU by 27%, and the probe delay does not get worse: p99 0.28 ms with a budget of one, 0.26 ms with four.
- The intervals are wide. Runs in this lab fall into fast and slow groups, probably from how the hypervisor places eight busy vCPUs. The sign counts are the firmer evidence.

**Other baseline figures.**

| Measure | Result |
|---|---|
| Fairness across 8 flooding clients, Jain index | 0.94 to 0.98 |
| Download, 1 client, 1,420 B | 3,995 Mbit/s |
| Probe delay at 60,000 packets/s | p50 0.15 ms, p99 0.26 to 0.28 ms |
| Probe replies answered during a flood | 8% to 34% |
| Gateway memory, 32 slots, no sessions | 6.8 MB |
| Gateway memory per established idle session | about 100 kB (101 kB averaged over 32, 132 kB over 8) |
| Session setup on this link, 580 samples | median 210 ms, maximum 220 ms |

The setup figure includes a 200 ms control interval and no network round-trip time. A real link adds its round trips.

**Still open from phase 0.** x86-64 was not run: there is no x86-64 test host, and emulation here would give meaningless timings. Latency percentiles come from a 5 ms probe, not per-packet timestamps. Energy needs a phone.

## Phase 1. Sessions under load

**Key lifetime is short at these rates.** One key allows 2²⁰ records. In this lab a flooding client spent that in 1.5 to 1.7 seconds, and a single TCP upload at 2.9 Gbit/s spends it in about 3. A session that cannot be replaced that fast ends.

**How much warning does a renewing client get?** [renewal_load.cpp](../../../vpn/bench/renewal_load.cpp) runs a client in the mobile mode, which asks for renewal and keeps forwarding, and measures the time between that request and the moment the key runs out. Ten shuffled blocks, 80 runs, none failed. Raw rows: [renewal.csv](renewal.csv).

| Direction | Offered load | Reserve | Request at | Key ran out at | Lead time (min to max) |
|---|---|---|---|---|---|
| up | maximum, about 211,000 records/s | fixed 65,536 records | 4.65 s | 4.96 s | **0.30 s** (0.30 to 0.31) |
| up | maximum | rate-based, 3,000 ms | 2.49 s | 4.90 s | **2.44 s** (2.40 to 2.46) |
| up | 100,000 packets/s | fixed | 9.83 s | 10.49 s | 0.66 s (0.66 to 0.66) |
| up | 100,000 packets/s | rate-based, 3,000 ms | 7.49 s | 10.49 s | 3.00 s (3.00 to 3.00) |
| down | maximum | fixed | 4.67 s | 4.97 s | 0.30 s (0.30 to 0.31) |
| down | maximum | rate-based, 3,000 ms | 2.46 s | 4.88 s | 2.43 s (2.40 to 2.46) |
| down | 100,000 packets/s | fixed | 9.83 s | 10.49 s | 0.66 s (0.65 to 0.66) |
| down | 100,000 packets/s | rate-based, 3,000 ms | 7.49 s | 10.49 s | 3.00 s (3.00 to 3.00) |

The arithmetic is simple. With the fixed reserve the lead is 65,536 divided by the record rate: 0.31 s at 211,000 records a second, 0.66 s at 100,000. With the rate-based reserve it is the requested 3 seconds, limited to half a key: 2²⁰ / 2 / 211,000 = 2.48 s. The measurements match both to within 0.05 s.

- The fixed reserve leaves 0.30 s at full rate. Setup alone takes 0.21 s on a link with no delay. On any real link the replacement cannot be ready in time.
- The rate-based reserve gives the full three seconds where the key is long enough, and half the key otherwise.
- **Downloads work too.** There the client is the receiver, and it must judge the gateway's spent sequences. It does so from the highest authenticated sequence, which loss cannot hide. The download rows match the upload rows.
- Beyond about 2.5 million records a second even half a key lasts under 0.21 s. No reserve can help there: the record budget itself is the limit.

**Not done in phase 1.** No replacement session was actually built under load: that needs the app's controller or the headless agent, and neither was driven here. Roaming, failover and a second failure during standby rebuild were not exercised. Cipher selection was checked only as far as every lab session negotiating kernel AEGIS records and every boot passing the known-answer test.

## Phase 2. Batched gateway operations

The design in [gateway-batch-abi.md](../../research/gateway-batch-abi.md) is implemented: a capability probe, a batch send and a batch receive on the session descriptor, up to eight records per call.

**Driver-level test**, [gateway_batch_guest.cpp](../../../vpn/tests/gateway_batch_guest.cpp), run as root in the guest with fixed test keys. It sends ciphertext to a plain socket so it can replay, damage and reorder it.

| Check | Result |
|---|---|
| Capability probe, layout sizes | pass |
| Wrong version, zero count, count above eight, reserved fields, zero and oversized lengths, outcome set by caller | each refused whole with `EINVAL`, nothing sent, no sequence spent |
| Eight records of 1 to 1,435 bytes in one call | sequences 0 to 7 in slot order, sizes exact |
| One receive call over: valid, damaged, valid, replayed, truncated, valid, garbage, valid | delivered, rejected, delivered, rejected, rejected, delivered, rejected, delivered. Rejected slots untouched |
| Empty socket | `GW_EMPTY` as the last processed slot |
| Replay of records accepted in an earlier batch | rejected |
| Scalar and batch calls mixed | one sequence space, one replay window |
| Sequence exhaustion in the middle of a batch | exactly 2²⁰ sequences spent, last batch processed 7 of 8, next call `EKEYEXPIRED` |
| Expiry during use, 40 ms lifetime | `EKEYEXPIRED` on send and receive |
| Batch call on the factory descriptor | refused |

**Compatibility**, each with paced upload, a download flood and TCP through the managed gateway:

| Worker | Kernel | Result |
|---|---|---|
| new, batching on | new | batch calls in use on every session, traffic correct |
| new, batching on | old (as pinned by Node OS) | probe refused with `ENOTTY`, scalar calls used, traffic correct |
| new, batching off | new | scalar calls, traffic correct |
| old release build | new | scalar calls, traffic correct |
| new, batching on | new with KASAN and UBSAN | driver test and traffic pass, no sanitizer report |

The kernel log was free of warnings in every boot. Logs: [compat-batch.txt](compat-batch.txt), [compat-base.txt](compat-base.txt), [compat-kasan.txt](compat-kasan.txt), [compat-old-worker.txt](compat-old-worker.txt).

**Performance against the receive drain.** Both arms have the drain at its default of four. One arm uses the scalar descriptor calls, the other the batch calls. Ten shuffled blocks, 280 runs with the socket-batching arms below, none left out, kernel log clean. Raw rows: [batch.csv](batch.csv). Full table: [batch.md](batch.md).

| Traffic | Active clients | Throughput, scalar → batch | Change (95% interval) | Faster in | Gateway CPU per byte | Whole gateway guest CPU per byte |
|---|---|---|---|---|---|---|
| Download, 64 B | 1 | 122 → 155 Mbit/s | **+26.1%** (+13 to +41) | 9 of 10 | −20.7% (−29 to −12) | −11.1% (−17 to −5) |
| Download, 1,420 B | 1 | 4,018 → 3,790 Mbit/s | 0.0% (−21 to +26) | 4 of 10 | +0.2% (−20 to +26) | +2.5% (−19 to +30) |
| TCP upload | 1 | 2,361 → 2,658 Mbit/s | +12.7% (−13 to +46) | 7 of 10 | −12.3% (−34 to +16) | −11.3% (−17 to −5) |
| TCP upload | 8 | 2,446 → 2,719 Mbit/s | **+22.1%** (+4 to +44) | 9 of 10 | −18.6% (−33 to −1) | −7.1% (−11 to −3) |
| Upload flood, 1,420 B | 1 | 3,289 → 4,054 Mbit/s | **+52.7%** (+1 to +131) | 9 of 10 | −35.2% (−57 to −2) | −25.3% (−42 to −5) |
| Upload flood, 64 B | 1 | 112 → 137 Mbit/s | +25.3% (−44 to +179) | 8 of 10 | −20.1% (−64 to +78) | −17.3% (−49 to +33) |
| Upload flood, 1,420 B | 8 | 2,768 → 3,024 Mbit/s | +8.2% (−25 to +57) | 7 of 10 | −9.7% (−40 to +37) | −11.8% (−26 to +5) |

- Batch was faster in 53 of the 70 paired blocks. Under "no effect" a split that uneven has a probability of about 2 in 100,000.
- Three cases clear the gate on their own with an interval above zero: small-packet downloads, TCP with eight clients and the single-client full-size upload. Whole-guest CPU per byte, which includes kernel forwarding and softirq, is significantly lower in four.
- No case shows a significant loss. Full-size downloads are unchanged: there the gateway guest is busy with the load generators as well.
- The intervals are wide for the reason given under phase 0.

**Decision: on by default.** The worker uses the batch calls whenever the driver offers them and the scalar calls otherwise, so the default is safe with the driver Node OS vendors today. Node OS gateways get the gain only after the new driver is vendored, which is a separate, reviewed step. Checked after the switch: [defaults-batch.txt](defaults-batch.txt) and [defaults-base.txt](defaults-base.txt).

## Phase 3 and 4. Socket batching and segmentation on the client

On Linux and Android the userspace record owner can now receive up to four datagrams per `recvmmsg` and send a turn's records with one `sendmmsg`. With segmentation on, records of equal length leave as one send with `UDP_SEGMENT`. Every record keeps its own sequence and tag, order is never changed, and a batched receive authenticates and replay-checks each datagram on its own. [socket_batch.cpp](../../../vpn/tests/socket_batch.cpp) covers order, counts, a damaged, an oversized and a replayed datagram inside one batch, mixed scalar and queued sends, and segmented sends with a short last record and with mixed lengths.

**Where the client is the bottleneck**: both ends in userspace over loopback, ten shuffled blocks, 180 runs. Raw rows: [socket-batch.csv](socket-batch.csv). Full table: [socket-batch.md](socket-batch.md).

| Direction | Size | Socket batching: throughput | CPU per packet | Batching and segmentation: throughput | CPU per packet |
|---|---|---|---|---|---|
| down | 64 | +14.8% (+8 to +22) | −13.0% (−18 to −8) | +19.0% (+10 to +29) | −15.2% (−22 to −8) |
| down | 1,420 | +13.8% (+10 to +18) | −11.9% (−15 to −9) | +5.9% (−1 to +13) | −5.0% (−11 to +1) |
| up | 64 | +15.2% (+6 to +25) | −13.0% (−20 to −6) | +23.2% (+14 to +33) | −17.7% (−24 to −11) |
| up | 1,420 | +11.9% (+3 to +21) | −10.7% (−17 to −4) | +12.6% (+8 to +18) | −10.4% (−14 to −6) |
| both ways | 64 | +6.9% (−3 to +18) | −6.4% (−15 to +3) | +27.1% (+15 to +41) | −21.2% (−29 to −13) |
| both ways | 1,420 | +8.0% (+1 to +15) | −7.3% (−13 to −1) | +24.4% (+13 to +37) | −19.6% (−27 to −12) |

**In the two-guest lab**, with the client batching and the gateway scalar, every interval contains zero and the client was faster in 37 of 70 blocks, which is what chance gives ([batch.md](batch.md), variant `sock`). There the client is not the slowest stage.

**Decision: off by default.** The gain is real where the client limits the rate, but the only evidence is loopback, where segmentation in particular costs nothing it would cost on a real device. This repeats the pattern of the client receive drain. A phone is where the client is most likely to be the bottleneck, and that is the test it needs. `Supervisor::socket_batch = 4` and `socket_segment = true` turn them on.

Receive coalescing (`UDP_GRO`) and TUN offloads were not started.

## Not started

Path MTU discovery, TUN offloads, receive coalescing (UDP_GRO), multiqueue and CPU steering, NanoPL stages and vector processing, cache-line layout, NUMA placement, per-flow templates, checksum offload, ROHC, multi-packet aggregation on the exit profile, everything in the client section of the index, io_uring, zero-copy, AF_XDP and Sepia. The reasons are in the plan: several need hardware that is not here, the wire changes need review first, and the locality items are gated on counters this machine cannot provide.

## Reproduce

All lab scripts are in [lab/](lab). From the directory holding `fortiswire` and `node-os`, on Apple silicon with Docker Desktop and the Xcode command-line tools:

```sh
# kernel with the driver from fortiswire/kernel (add -e SANITIZE=1 for KASAN and UBSAN)
docker run --rm --network none -e SANITIZE=0 -v "$PWD/node-os/.deps/linux-6.18.66.tar.xz:/src.tar.xz:ro" \
  -v "$PWD/fortiswire/docs/benchmarks/two-guest-lab/lab:/lab:ro" -v "$PWD/fortiswire/kernel:/driver:ro" \
  -v "$OUT/kernel:/out" fw-lab-cross:local sh /lab/arm-kernel.sh
# binaries, RAM disk, launcher, boot: see lab/build-pkg.sh, lab/mk-root.sh and lab/lab2.swift
swiftc -O lab/lab2.swift -o lab2 && codesign --sign - --entitlements node-os/tools/fortiswire/kernel-lab/guest.entitlements lab2
./lab2 kernel/Image ramdisk gateway.log client.log 3300
grep -a -E '^(UP|DOWN|TCP|MEM),' gateway.log | tr -d '\r' > rows.csv
python3 -B fortiswire/vpn/bench/lab2_report.py rows.csv burst 1
```
