[![FortisNet](assets/fortisnet-lockup-black.svg)](https://fortisnet.io)

> *People and AI agents will work across borders, services and networks.
> They need a shared foundation for identity, resources, value and
> verifiable results. FortisNet is building toward that foundation.*

# FortisWire

FortisWire is a VPN protocol for people and AI agents. It carries authenticated IP packets over UDP. This repository contains the portable C++ library, standalone workers, Linux driver and the experiments behind the [research paper](papers/FortisWire.pdf).

[FortisNet Node OS](https://github.com/FortisNet/node-os) builds the driver into its x86-64 VM kernel. [FortisNet VPN](https://github.com/FortisNet/vpn) uses the native protocol code in its Flutter clients. [FortisNet Node](https://github.com/FortisNet/node) runs the blockchain services independently.

[![Build](https://github.com/FortisNet/fortiswire/actions/workflows/build.yml/badge.svg)](https://github.com/FortisNet/fortiswire/actions/workflows/build.yml)
[![Userspace](https://img.shields.io/badge/userspace-Apache--2.0-blue.svg)](LICENSE)
[![Linux driver](https://img.shields.io/badge/kernel-GPL--2.0--only-blue.svg)](kernel/driver.c)

![FortisWire VPN Protocol](assets/readme-banner.png)

## What you get

| Component | Use it for |
| --- | --- |
| [Portable library](vpn/fortiswire) | Encode and validate records through the C ABI or C++20 headers |
| [Standalone worker](vpn/src/fortiswire.cpp) | Move packets between Linux TUN and UDP, grouping up to four queued packets under one AEGIS-128L tag on eligible peers |
| [Managed gateway](vpn/point/README.md) | Authenticate devices, enforce time-limited routes and handle roaming in userspace |
| [Linux driver](kernel) | Protect managed gateway UDP records and isolated loopback sessions with AEGIS-128L |
| [Research archive](papers/README.md) | Inspect the paper, source data, benchmark methods and verification scripts |

**Development status.** The kernel driver requires AES instructions and a successful cryptographic self-test. It opens no tunnel at boot. The managed gateway negotiates kernel record protection by default with eligible clients. Userspace still handles authentication, route policy and TUN. The loopback results below measure a separate path. See the [qualification checklist](docs/security/fortiswire-qualification.md) before planning a deployment.

## Performance

On ARM64 Linux loopback, kernel FortisWire delivered **up to 39.5% higher burst throughput** and **44.9% lower median round-trip latency** than standalone FortisWire. The first result used 1,400-byte packets. The second measured one 64-byte packet out and one back.

| Median of three boots | Kernel FortisWire | Standalone FortisWire | Linux WireGuard | Kernel vs standalone FortisWire | Kernel FortisWire vs Linux WireGuard |
|---|---:|---:|---:|---:|---:|
| Mixed bursts, Gbit/s | 3.018 | 2.497 | 1.624 | +20.9% | +85.9% |
| 64-byte bursts, Gbit/s | 0.372 | 0.348 | 0.182 | +6.8% | +104.0% |
| 1,400-byte bursts, Gbit/s | 6.092 | 4.368 | 3.881 | +39.5% | +57.0% |
| Mixed bursts, busy cores | 1.53 | 1.95 | 2.45 | -21.8% | -37.6% |
| Mixed bursts, cores per Gbit/s | 0.505 | 0.778 | 1.507 | -35.1% | -66.5% |
| 64-byte round trip, median µs | 39.46 | 71.58 | 70.38 | -44.9% | -43.9% |
| 64-byte round trip, p99 µs | 60.67 | 109.58 | 107.54 | -44.6% | -43.6% |
| Mixed bursts, p99 µs | 122.75 | 202.33 | 331.92 | -39.3% | -63.0% |
| 64-byte bursts, p99 µs | 131.29 | 113.42 | 362.00 | +15.8% | -63.7% |
| Mixed bursts, available RAM decrease, MiB | 12.08 | 5.85 | 3.69 | +106.6% | +227.6% |

Both comparison columns use unrounded medians. Positive values mean more throughput, CPU use, latency or RAM consumed, depending on the row. Lower values are better for every metric except throughput.

**Compared with Linux WireGuard**, kernel FortisWire delivered **85.9% more mixed throughput** while using **37.6% fewer busy cores**. Median round-trip time for a single 64-byte packet fell by **43.9%**. Available guest RAM fell by an extra 8.39 MiB on mixed bursts. This measurement includes setup and caches across the guest.

**Compared with standalone FortisWire**, the kernel moved **20.9% more data per second with 21.8% fewer busy cores** on mixed traffic. It avoids transfers through the app’s TUN interface and uses different packet grouping. Available guest RAM fell by an extra 6.23 MiB. For 64-byte bursts, the time to finish 99% of bursts (p99) rose by 15.8%.

The [36-boot comparison](papers/matrix/README.md#native-arm64-three-way-comparison) ran on an Apple M3 Max using hardware virtualisation, four virtual CPUs and 1 GiB of RAM per guest. Both tunnel endpoints ran in one guest. Internet performance and phone battery life require separate measurements.

### Receive drain, on by default

When records are already waiting, the client and the gateway now read up to four of them per wakeup instead of one. The old loop made three system calls for every received packet: a wait (`poll`), a read and a write to the network adapter. The wait did no work on the packet. The loop never waits for more data, so a single packet is handled exactly as before. Nothing on the wire changed, and old and new peers interoperate.

**Headline results at a budget of four, against one record per wakeup**

| Where the receiver was measured | Packet size | Throughput before → after | Gain (95% interval) | CPU seconds per GiB before → after (paired change) |
|---|---|---|---|---|
| Gateway with kernel driver, 32 slots, upload | 64 B | 145 → 272 Mbit/s | **1.86×** (1.73 to 2.00) | 107.6 → 53.0 (**−46%**) |
| Gateway with kernel driver, 32 slots, upload | 512 B | 1,120 → 1,778 Mbit/s | **1.60×** (1.52 to 1.68) | 13.20 → 8.62 (−36%) |
| Gateway with kernel driver, 32 slots, upload | 1,420 B | 2,856 → 4,081 Mbit/s | **1.48×** (1.37 to 1.59) | 5.30 → 4.06 (−26%) |
| Gateway with kernel driver, 1 slot, upload | 64 B | 256 → 344 Mbit/s | 1.32× (1.24 to 1.41) | 65.7 → 43.4 (−25%) |
| Gateway with kernel driver, 1 slot, upload | 1,420 B | 3,961 → 4,749 Mbit/s | 1.19× (1.11 to 1.28) | 3.82 → 3.27 (−12%) |
| Client loop in user space, download | 64 B | 237 → 332 Mbit/s | 1.39× (1.36 to 1.41) | 73.8 → 52.8 (−28%) |
| Client loop in user space, download | 1,420 B | 4,683 → 6,382 Mbit/s | 1.37× (1.33 to 1.40) | 3.73 → 2.74 (−27%) |
| Client loop in user space, both directions at once | 1,420 B | 3,123 → 4,112 Mbit/s | 1.31× | 5.52 → 4.20 (−23%) |
| Gateway with kernel driver, download | all | unchanged | 0.98× to 1.03×, every interval contains 1 | no consistent change |

Throughput and CPU figures are medians of ten runs. The gain is the geometric mean of ten paired ratios, with a 95% *t* interval. CPU is the thread time of both workers per GiB delivered, and the percentage beside it is the median of the ten paired changes, which can differ slightly from the ratio of the two medians. Everything ran on one ARM64 laptop with both ends on the same machine.

#### Why it works: a two-term cost model

Let *p* be the number of waits per delivered packet. The old loop has *p* = 1. With a budget of *k* and a backlog, *p* = 1/*k*. Let *w* be the processor time of one wait and *a* the time of everything else done for one packet (read, authenticate, deliver). The time a receiving worker spends per packet is

$$T(p) = a + w\,p$$

If the receiver is the slowest stage, it is always busy and delivers 1/*T* packets per second. So the throughput gain and the fraction of CPU saved per byte are

$$g(p) = \frac{a+w}{a+w\,p} \qquad\qquad s(p) = \frac{w\,(1-p)}{a+w}$$

Writing *f* = *w*/(*a*+*w*) for the share of the old loop spent waiting gives *g* = 1/(1 − *f*(1 − *p*)). That is Amdahl's law: you can only speed up the part you change. The best any budget can do is

$$g_{\max} = 1 + \frac{w}{a} = \frac{1}{1-f}$$

Budgets of 2, 4 and 8 remove 50%, 75% and 87.5% of the wait. Doubling from 4 to 8 can add at most one eighth of *w*, which is why 8 buys little over 4.

#### Fitting the model to the measurements

Every run records its waits and its thread time, so *a* and *w* can be estimated with a least-squares line through the 40 runs at each packet size.

| Receiver | Descriptors one wait watches | Wait cost *w* | Other cost *a* | R² | Wait share *f* | Ceiling 1 + *w*/*a* |
|---|---|---|---|---|---|---|
| Client loop in user space | 3 | 0.80 to 0.92 µs | 1.32 to 1.59 µs | 0.94 to 0.98 | 34% to 39% | 1.53× to 1.65× |
| Kernel gateway, 1 slot | 5 | 0.27 to 0.61 µs | 1.18 to 2.10 µs | 0.11 to 0.46 | 11% to 34% | 1.13× to 1.52× |
| Kernel gateway, 32 slots | 129 | 1.54 to 1.93 µs | 1.32 to 2.16 µs | 0.50 to 0.72 | 42% to 59% | 1.71× to 2.46× |

Three things follow.

- **The wait was a third to more than half of the work.** On a full gateway it was 42% to 59% of the time spent per received packet.
- **The wait grows with the slot table.** It costs about 1.3 µs more over 129 descriptors than over 5, roughly 10 ns per descriptor the kernel inspects. That is why a busy gateway gains most.
- **Small packets gain most.** *w* does not depend on packet size, but *a* does, so the wait is a larger share of a small packet.

In the user-space study the line explains 94% to 98% of the variation. In the guest the fit is looser because the virtual machine is noisier, and with one slot the wait is cheap enough that its slope is close to the noise.

#### Does the model predict what was measured?

| Receiver, size | Predicted gain *g*(*p*) | Measured gain (95% interval) |
|---|---|---|
| User space, download, 64 B | 1.41× | 1.39× (1.36 to 1.41) |
| User space, download, 1,420 B | 1.38× | 1.37× (1.33 to 1.40) |
| User space, upload, 64 B | 1.39× | 1.35× (1.32 to 1.39) |
| User space, upload, 1,420 B | 1.35× | 1.37× (1.34 to 1.41) |
| Kernel, 32 slots, upload, 64 B | 1.80× | 1.86× (1.73 to 2.00) |
| Kernel, 32 slots, upload, 512 B | 1.62× | 1.60× (1.52 to 1.68) |
| Kernel, 32 slots, upload, 1,420 B | 1.47× | 1.48× (1.37 to 1.59) |
| Kernel, 1 slot, upload, 64 B | 1.34× | 1.32× (1.24 to 1.41) |
| Kernel, 1 slot, upload, 512 B | 1.19× | 1.23× (1.15 to 1.33) |
| Kernel, 1 slot, upload, 1,420 B | 1.11× | 1.19× (1.11 to 1.28) |

In all ten rows the prediction lies inside the measured interval, twice at its edge. Two more checks hold:

- **Capacity.** A saturated receiver should deliver 1/*T* packets per second. At 1,420 bytes the old client has *T* = 2.47 µs, which predicts 404,000 packets per second. It delivered 412,000. At a budget of four, *T* = 1.81 µs predicts 553,000 against 562,000 measured.
- **Loss.** If the sender offers *S* packets per second, the loss is 1 − 1/(*S*·*T*). The sender offered 629,000 to 638,000 packets per second at every budget. That gives 36% loss for the old loop, against 34.7% measured. The drain did not change the sender. It raised the receiver's capacity, and loss fell because the two rates moved closer.

#### Is the difference real, or luck?

Each setting ran once in each of ten shuffled rounds, so every comparison has ten paired ratios. If the drain did nothing, each ratio would be above 1 with probability ½, and all ten would be above 1 with probability 2 × 2⁻¹⁰ ≈ 0.002 (a two-sided sign test).

| Comparison at a budget of four | Paired runs where the drain was faster | Sign test, per case |
|---|---|---|
| User space, one direction, 14 cases | 140 of 140 | p = 0.002 in every case |
| Kernel gateway, upload, 6 cases | 60 of 60 | p = 0.002 in every case |
| Kernel gateway, download, 6 cases | 3 to 7 of 10 per case | p ≥ 0.34, no evidence of any effect |

Multiplying 0.002 by all 20 one-direction cases still gives less than 0.05. The download result is what the model predicts: the gateway's budget does not change *p* for a gateway that is sending.

#### What it means in practice

- **A busy gateway handles more upload per core.** With 32 slots and full-size packets, the gateway thread accepted 4.1 Gbit/s from one fast client instead of 2.9 Gbit/s.
- **The same transfer costs less CPU.** Moving 1 TiB of full-size packets cost about 90 minutes of processor time in this bench before and 69 minutes after. For 64-byte packets the cost per GiB halved.
- **Where the receiver is not the limit, you get idle time instead of speed.** If the link, the sender or the application is slower, throughput cannot rise. In a download limited by the gateway, the client was busy 94% of the time with the old loop and 72% with the drain.
- **A quiet connection is unchanged.** The budget starts at one and grows only when a backlog is proven. With 3,000 packets spaced half a millisecond apart, a budget of eight cost 2 to 5 extra empty reads per run and no visible CPU.
- **Why four and not eight.** Eight removes 87.5% of the wait instead of 75%, but in user-space two-way traffic it raised loss from under 1% to between 2% and 4%, and the cause was not found.

Set `FW_RECEIVE_BURST=1` on the gateway, or `Supervisor::receive_burst = 1` in a client, to restore one record per wakeup.

**Limits.** No phone, real network link, x86-64 gateway or battery measurement. Local sockets stood in for the network adapters, so routing and firewall cost are excluded, and the other 31 slots were idle. Two-way traffic through the kernel path varied more between runs than the effect. No latency percentiles, TCP or mixed packet sizes.

The [receive drain guide](docs/receive-drain.md) explains all of this step by step for readers new to networking. Raw data, methods and the fitted tables are in the [client loop study](docs/benchmarks/path-drain/README.md) and the [kernel gateway study](docs/benchmarks/gateway-drain/README.md). `python3 -B vpn/bench/drain_model.py` recomputes the model and the tests from the raw rows.

### Sessions that survive a full socket, fewer driver entries, small paths and more CPUs

Seven further changes are on by default. They were tested in a lab of two separate guests joined by a private virtual link, with a managed gateway, kernel records and real TUN devices. The full account is in the [two-guest lab report](docs/benchmarks/two-guest-lab/README.md).

- **A refused send no longer ends a client session.** Across a real network device a client that read packets faster than the device took them ended its own session at the first refused send: 95 packets into a flood. A refused send is now a lost packet, and the client stops reading its adapter until the socket has room. The same client then carried the whole flood. `Supervisor::send_pressure = false` restores the old rule.
- **Batched gateway calls into the kernel driver.** The gateway seals and opens up to eight records per driver entry instead of one. Against the receive drain alone it was faster in 53 of 70 paired runs: +22% for TCP uploads from eight clients, +26% for small-packet downloads, and 7% to 25% less CPU per byte for the whole gateway where the difference was significant. An older driver refuses the capability probe and the gateway keeps the single-record calls, so old and new pair in every combination. Node OS vendors the earlier driver today, so its gateways gain this only once the new driver is vendored. `FW_GATEWAY_BATCH=no` turns it off.
- **A gateway that uses more than one CPU.** A managed gateway ran every session on one process. It now runs one dispatcher process per online CPU, at most four, and each owns its own share of the slots, with nothing shared between them. With eight clients uploading, two workers gave +84% to +111% and four gave +203% to +303% (10 of 10 paired runs for each), and the whole gateway used 36% to 39% less CPU per byte. It costs about 0.76 MB of memory per extra worker. One client alone gains nothing. `FW_GATEWAY_WORKERS=1` restores one.
- **Paths that carry less than a full packet.** Linux marks UDP as "do not fragment". On a path with a smaller hop, a router then drops full-size records and reports it, and where that report is filtered nothing full-size arrives at all: small packets pass, the tunnel looks healthy and every transfer stalls. That happened in 10 of 10 lab runs. FortisWire now clears the mark on Linux and Android, so the router splits the record and the peer's kernel joins it: 10 of 10 runs delivered everything. On an ordinary path 120 paired runs found no cost. `FW_OUTER_DF=on` restores the mark.
- **A router's report no longer ends a session.** The report that a packet was too big arrives as a socket error, and both the client and the gateway treated any socket error as the end of the session, 12 to 15 packets into a full-size upload. That one error now costs one packet. Every other socket error still ends the session.
- **Less work per record in every client.** A profile of the code a phone runs showed that a quarter to a half of its instructions per packet were OpenSSL clearing its error queue, a step only needed before an OpenSSL I/O call, which the AEGIS record path never makes. Doing it only where it is needed cut CPU per packet by 7% to 15% and raised loopback throughput by 7% to 16%, in 10 of 10 paired runs for four of five traffic shapes.
- **Renewal that keeps up with fast transfers.** One key allows 2²⁰ records, which a fast upload can spend in under two seconds. A client used to ask for a new session when 65,536 records were left, which is 0.3 s at full lab speed, less than the 0.21 s a session takes to set up plus any network delay. It now asks early enough for three seconds of traffic at the measured rate, up to half a key: 2.4 s at full lab speed, exactly 3.0 s at 100,000 packets a second.

One further change is implemented and off: **shared records**. Small packets that are waiting together travel in one record, up to four. In the lab this roughly doubled the small packets a gateway carries per second (+55% to +114%) and cut the bytes on the wire for a 64-byte packet by 28%. Both ends must understand it and an older peer drops such records, so it stays off until the protocol has a negotiated name for it.

## Build and test

Run these commands from the repository root with CMake 3.16 or later and a C++20 compiler.

```sh
cmake -S vpn/fortiswire -B build/core -DCMAKE_BUILD_TYPE=Release
cmake --build build/core
ctest --test-dir build/core --output-on-failure
cmake --install build/core --prefix "$PWD/build/stage"
```

CMake consumers can use `find_package(FortisWire CONFIG REQUIRED)` and link `FortisWire::fortiswire` with the install prefix on CMAKE_PREFIX_PATH. The portable library supplies record handling. For the Linux workers, use the [lab guide](vpn/README.md). On Linux with GNU Make, OpenSSL 3 development headers and the OpenSSL CLI, run `make -C vpn -j2 check`. To verify the published results, run `python3 -B papers/verify.py`.

## How Node OS uses FortisWire

Keep the fortiswire, node-os and vpn repositories side by side for cross-project tests. The [kernel directory](kernel) is the source of truth. Node OS vendors the five build inputs at a reviewed Git revision and verifies their SHA-256 manifest offline. An OS update can advance the pin without fetching code during kernel compilation. The [gateway service](https://github.com/FortisNet/node-os/tree/experiment/fortiswire-kernel/tools/fortiswire) stays in Node OS.

## Default direct VPN profile

**New direct VPN enrollments use SQIsign-V by default.** The app signs its P-256 public key once with SQIsign-V. The account owner approves the binding with a passkey. The gateway verifies the binding and matches it to the signed account token. This adds a post-quantum signature to enrollment without a SQIsign operation on every packet.

The online account signature and live P-256 proof still matter. Copying a reusable binding does not prove that the sender currently holds the SQIsign key. The UDP tunnel still uses classical ephemeral key exchange, so this profile does not provide post-quantum confidentiality for recorded VPN traffic.

[Adaptive renewal](docs/adaptive-renewal.md) is enabled by default for compatible direct clients and gateways. Quiet sessions can target 870–900 seconds between handshakes. Busy sessions renew earlier. The record budget and 65-second revocation freshness limit stay in force. This profile requires coordinated client, account, gateway and kernel updates.

## Documentation

The [local-v1 gateway guide](docs/direct-product-access.md) covers independent IPv4 route allocation, admission, signed authority updates and staging limits.

[Receive drain guide](docs/receive-drain.md) · [Headless agents and network isolation](docs/headless-agents.md) · [Protocol manual](docs/FortisWire.md) · [Wire format](docs/protocol/specification.md) · [Threat model](docs/security/threat-model.md) · [Engineering guide](docs/FortisWire-agent-guide.md) · [Third-party notices](THIRD_PARTY_NOTICES.md)
