# Gateway lab: receive drain with real TUN and firewall, and a queue test

24 December 2026. Two checks that the earlier studies left open. Both ran locally in disposable containers and a disposable guest. No host route, firewall or resolver was touched, nothing was published, and Node OS was not modified. The lab left no containers or networks behind.

## Results

| Question | Answer |
|---|---|
| Does the new gateway package pass the stock Node OS gateway test? | **Yes.** `gateway-test.sh` passed: TCP and UDP translation, restricted forwarding, protected input and cleanup |
| Does the receive drain still help with real TUN devices, the Node OS firewall and NAT? | **Yes.** With 32 slots: +35% to +58% throughput and 26% to 37% less gateway CPU per packet. With one slot: +9% to +11% and 8% to 10% less |
| Does a fair queue discipline on the per-slot TUN device protect interactive traffic? | **No.** `fq_codel` and `fq` made no measurable difference. The TUN driver drops before the queue discipline ever holds a packet |

The third result withdraws a suggestion made in the [follow-up report](../follow-up/README.md).

## 1. The drain in the Node OS gateway lab

**Package.** Built from the working tree with the project's release script, `vpn/point/build-static.sh aarch64`: static, `-O2`, OpenSSL 3.5.10. `fortiswired` SHA-256 `b3bcdc21…111fc2`, `fortis-link` `db310c0d…4e0323`. Source: branch `research/follow-up-experiments` on `e8b7bf8`, with the uncommitted follow-up experiments, all of which are off.

**Functional test.** `sh tools/fortiswire/gateway-test.sh PACKAGE fortis-node-os:fortiswire-exit-aarch64` from Node OS, unmodified, passed in 10 seconds.

**Load test.** [load-lab.sh](load-lab.sh) is derived from that script: the same three containers on two internal Docker networks, the same Node OS `nftables.nft` with the same temporary rules, a real TUN device, kernel forwarding, destination and source NAT, and a backend on a separate network. Three things differ. The gateway runs the shared dispatcher (`FW_SHARED_GATEWAY=yes`, pool profile) with 1 or 32 slots. Both translated UDP ports are forwarded. A load tool, [lab_load.cpp](../../../vpn/bench/lab_load.cpp), sends UDP from the client through the tunnel to the backend as fast as the socket accepts.

Each run starts a fresh gateway and client, floods for 2 seconds and counts what reaches the backend. Gateway CPU is the user and kernel time of the `fortiswired` processes from `/proc`. Ten blocks, each running all eight cases once in shuffled order: 80 runs, none failed. The only difference between the two arms is `FW_RECEIVE_BURST=1` against the default of four.

| Slots | Inner size | Budget | Delivered, packets/s | Mbit/s | Gateway CPU per delivered packet | Throughput change (95% interval) | Gateway CPU change (95% interval) |
|---|---|---|---|---|---|---|---|
| 1 | 64 | 1 | 259,381 | 133 | 3.86 µs | | |
| 1 | 64 | 4 | 277,748 | 142 | 3.60 µs | +8.5% (+5.8 to +11.3) | −7.7% (−10.0 to −5.4) |
| 1 | 1,400 | 1 | 227,511 | 2,548 | 4.38 µs | | |
| 1 | 1,400 | 4 | 254,530 | 2,851 | 3.91 µs | +10.7% (+6.9 to +14.7) | −9.7% (−12.9 to −6.5) |
| 32 | 64 | 1 | 161,537 | 83 | 6.18 µs | | |
| 32 | 64 | 4 | 253,498 | 130 | 3.94 µs | **+58.0% (+54.0 to +62.2)** | **−36.8% (−38.4 to −35.1)** |
| 32 | 1,400 | 1 | 162,795 | 1,823 | 6.12 µs | | |
| 32 | 1,400 | 4 | 224,197 | 2,511 | 4.46 µs | **+35.3% (+28.6 to +42.3)** | **−26.1% (−29.7 to −22.3)** |

In all four comparisons the drain was faster and cheaper in 10 of 10 blocks, two-sided sign test p = 0.002 each. The gateway was at 100% of one core in every run, so it was the bottleneck. Full table: [load.md](load.md). Raw rows: [load.csv](load.csv).

What this adds to the earlier studies:

- **Real adapters and the real firewall.** The earlier kernel-driver study used local sockets in place of TUN devices. Here every packet crosses a TUN device, the Node OS ruleset, connection tracking and NAT. The gain is still there. It is smaller in proportion because each packet now carries more fixed work: 3.9 to 6.2 µs of gateway time against 1.9 to 3.2 µs before.
- **The full slot table matters even more than the cost model said.** Going from 1 to 32 slots raises the scalar gateway's cost from 3.86 to 6.18 µs per packet at 64 bytes. With the drain it rises only from 3.60 to 3.94 µs. A full gateway with the drain costs about the same per packet as a one-slot gateway without it.
- **The fallback record path.** The lab kernel has no FortisWire driver, so these runs use DTLS records in userspace. The drain helps on this path too.

**Limits.** arm64 in the Docker Desktop VM, both ends and the backend on one machine. x86-64 was not run: it would be emulated here and its timings would mean nothing. DTLS records only, not kernel records. One active client: the other 31 slots are idle listeners. Upload only. Softirq time for forwarding and NAT is not in the gateway figure.

**Found on the way.** At this rate a client sends 2²⁰ records in about 2.5 seconds. The lab client does not renew, so the tunnel simply ended 2.5 seconds into the first trial floods. Runs were shortened to 2 seconds to stay inside one key. A real client at this rate would have to renew every two seconds, which is the renewal limit described in the first brief.

## 2. Fair queueing on the TUN device

**Setup.** A disposable arm64 guest (Apple Virtualization, 8 vCPUs) running Linux 6.18.66 with the pinned driver plus `CONFIG_VETH`, `CONFIG_NET_SCH_FQ_CODEL` and `CONFIG_NET_SCH_FQ` ([arm-kernel.sh](arm-kernel.sh), image SHA-256 `57379f55…1f5178`). The Docker lab could not be used: its kernel has no `fq_codel`. Three network namespaces joined by virtual ethernet pairs act as client, gateway and an internet host whose address exists only inside the guest. The gateway runs the same static `fortiswired` as above in exit mode with the shared dispatcher, forwards by ordinary routing, and creates a real `fwpoint0` TUN device. [qdisc-guest-init](qdisc-guest-init) sets the queue discipline on `fwpoint0` after the tunnel is up.

**Workload.** A download: the internet host floods 1,420-byte UDP packets to the client for one second, about 1.5 million packets a second against a gateway that forwards about 500,000. At the same time the client sends a 64-byte request every 5 ms on a second flow and waits for the reply, 130 requests per run. Twelve blocks, each with three queue settings under load and one idle run, in shuffled order: 48 runs, none failed, kernel log clean.

| Queue on `fwpoint0` | Bulk download | Probe replies received (range over runs) | Probe delay p50 | p99 | Bulk delivered, packets/s | Dropped by the queue discipline | Dropped by the TUN driver |
|---|---|---|---|---|---|---|---|
| `pfifo_fast`, the kernel default | no | 100% (100 to 100) | 0.48 ms | 1.65 ms | 0 | 0 | 0 |
| `pfifo_fast`, the kernel default | yes | 31.9% (28 to 42) | 1.04 ms | 1.16 ms | 504,008 | **0** | 1,201,263 |
| `fq_codel` | yes | 32.7% (28 to 37) | 1.04 ms | 1.35 ms | 497,333 | **0** | 1,091,896 |
| `fq` | yes | 35.4% (27 to 43) | 1.03 ms | 1.23 ms | 508,056 | **0** | 678,550 |

Paired against the default: `fq_codel` −0.9 percentage points of replies received (−4.2 to +2.4), better in 7 of 12 blocks, sign test p = 0.77. `fq` +3.0 points (−0.7 to +6.8), better in 8 of 12, p = 0.39. Neither differs from the default. Raw rows: [qdisc.csv](qdisc.csv).

**Why it does nothing.** Under a download that exceeds the gateway's capacity, two thirds of the interactive replies are lost whatever the queue discipline. The counters show where: the queue discipline dropped **zero** packets in every run, and the TUN driver dropped about a million. A queue discipline only shapes traffic when the device below it pushes back. The TUN driver never does. It accepts every packet from the queue discipline at once and puts it in its own ring of 500 packets, which is a plain first-in-first-out queue. When that ring is full it drops the new packet. So the queue discipline is always empty and its fairness never comes into play.

**What follows.**

- Setting `fq_codel` or `fq` on the per-slot TUN device in Node OS would change nothing. That suggestion is withdrawn.
- The queue that matters under gateway overload is the TUN driver's ring, which only FortisWire drains. That makes a scheduler inside FortisWire, experiment B of the follow-up report, the option that could actually act on it. It still has to be shown that the dispatcher can afford to read and classify packets faster than it can forward them.
- A fair queue could also be placed where download traffic enters the gateway, on the uplink interface, with a rate limit below the gateway's capacity. That was not tested and needs a known capacity to shape to.
- This is an extreme overload: three times the gateway's capacity of traffic that does not back off. Real TCP senders slow down when packets are lost, so real interactive loss under load would be lower than 68%. The mechanism does not depend on the numbers.

**Limits.** One guest, DTLS records (lab mode does not use the kernel driver), no firewall or NAT in the guest, synthetic UDP only.

## Reproduce

```sh
# Package and stock functional test
sh fortiswire/vpn/point/build-static.sh aarch64 "$PKG"
(cd node-os && sh tools/fortiswire/gateway-test.sh "$PKG" fortis-node-os:fortiswire-exit-aarch64)
# Load test: put a static lab_load, driver.py, cpu.sh and stop.sh beside load-lab.sh
FORTISNET_ROOT=$PWD SECONDS_PER_RUN=2 sh load-lab.sh "$PKG" fortis-node-os:fortiswire-exit-aarch64 matrix.txt > load.csv
python3 -B fortiswire/vpn/bench/lab_report.py load.csv
# Queue test: kernel from arm-kernel.sh, a RAM disk with qdisc-guest-init as /init, iproute2 ip and tc,
# static fortiswired, fortis-link, lab_load and lab_client under /work, and qdisc-matrix.sh as /work/matrix.sh.
# Boot it with the launcher from ../gateway-drain.
```
