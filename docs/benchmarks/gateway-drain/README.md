# Gateway receive drain with the kernel driver

24 December 2026. Follow-up to the [loopback study](../path-drain/README.md), which could not reach the managed kernel path. Here a disposable arm64 guest boots a kernel with the pinned driver, and a gateway association bound to a real `/dev/fortiswire-gateway` session exchanges AEGIS-128L records with the mobile client loop. Everything ran locally: RAM disk and serial console only, no network device, no disk, no shares. Nothing was pushed, signed or deployed, and node-os was not modified.

**Update, same day.** On the strength of these results the drain is now enabled by default with a budget of four on the gateway and the client. `FW_RECEIVE_BURST=1` and `Supervisor::receive_burst = 1` restore one record per wakeup. "Opt-in" below describes the tree as measured.

## Result

**The opt-in gateway drain raises upload throughput through the kernel path and lowers CPU per byte. It has no measurable effect on downloads. Duplex is inconclusive on this setup.**

Gateway budget varied alone, client left on the scalar loop. Change against the scalar gateway, paired by block. Each cell is the range of the per-size medians over 64, 512 and 1,420 bytes. Full tables with intervals: [one slot](report-gateway-slots1.md), [32 slots](report-gateway-slots32.md).

| Direction | Slots in the poll set | Budget | Useful throughput | Worker CPU per delivered GiB |
|---|---|---|---|---|
| up (gateway receives) | 32 | 2 | +18% to +45% | −12% to −28% |
| up | 32 | 4 | **+48% to +89%** | **−26% to −46%** |
| up | 32 | 8 | +59% to +111% | −39% to −49% |
| up | 1 | 2 | +11% to +18% | −10% to −20% |
| up | 1 | 4 | +21% to +31% | −10% to −25% |
| up | 1 | 8 | +19% to +37% | −13% to −26% |
| down (gateway sends) | 1 and 32 | any | −4% to +4%, every interval spans zero | no consistent change |
| duplex | 1 and 32 | any | medians from −43% to +46%, most intervals span zero | inconclusive |

For uploads with 32 slots and a budget of four or eight, every throughput interval lies above +36% and every CPU interval below −18%.

Gateway thread alone, upload, 32 slots, medians:

| Inner size | Budget | Gateway CPU per delivered packet | Gateway calls per packet | `poll` calls per packet |
|---|---|---|---|---|
| 64 | 1 | 3.20 µs | 3.00 | 1.00 |
| 64 | 4 | 1.51 µs | 2.28 | 0.25 |
| 64 | 8 | 1.64 µs | 2.13 | 0.13 |
| 1,420 | 1 | 3.21 µs | 3.08 | 1.03 |
| 1,420 | 4 | 2.71 µs | 2.25 | 0.25 |
| 1,420 | 8 | 2.05 µs | 2.56 | 0.15 |

The saving is the `poll` over the whole slot table. With one slot the scalar gateway spends 1.9 to 2.3 µs per packet, with 32 slots 3.0 to 3.2 µs, so about a third of the scalar cost at full slot count is that wait. The drain removes three quarters or more of those waits. It does not touch the per-record driver entry, which a batch ioctl would ([proposal](../../research/gateway-batch-abi.md)).

**Cost model and significance.** [model-slots1.md](model-slots1.md) and [model-slots32.md](model-slots32.md) fit *T* = *a* + *w*·*p* for the gateway thread on uploads, where *p* is waits per delivered packet. One wait costs 0.27 to 0.61 µs with one slot and 1.54 to 1.93 µs with 32, about 10 ns per watched descriptor, and is 42% to 59% of the per-packet time at 32 slots. R² is 0.50 to 0.72 with 32 slots and 0.11 to 0.46 with one, where the slope is close to the noise. At a budget of four the predicted gains with 32 slots are 1.80×, 1.62× and 1.47× for 64, 512 and 1,420 bytes, and the measured geometric means 1.86× (1.73 to 2.00), 1.60× (1.52 to 1.68) and 1.48× (1.37 to 1.59). The drain was faster in 30 of 30 paired upload runs at each slot count, two-sided sign-test p of 0.002 per case. Recompute with `python3 -B vpn/bench/drain_model.py LABEL up gateway-slots32.csv`.

**Both ends at four** against both scalar, 1,420 bytes ([one slot](report-both-slots1.md), [32 slots](report-both-slots32.md)): upload +61% (+39 to +72) with 32 slots and +15% (−0.5 to +27) with one. Download **−13% (−18 to +1) with 32 slots** and −3% with one, explained below.

**Sparse traffic**, 3,000 packets of 1,200 bytes at 500 µs spacing, five runs per setting, 32 slots: a budget of eight on both ends cost 2 to 4 empty reads per run, against none. Receiver CPU per packet was 26 to 44 µs scalar and 26 to 29 µs with the drain on the gateway side, 14 to 29 µs and 14 to 15 µs on the client side. No added cost is visible, and the spread is too wide to claim a gain.

## What this does and does not show

- **Uploads are where the gateway drain applies.** In a download the gateway only receives control records, so no change is the expected result.
- **The client drain slows downloads on this bench, and the cause is the bench.** See "Why the client drain slows downloads here". It says nothing either way about a phone on a real link.
- **Duplex is unresolved.** Medians are mostly positive, but the same case swings between runs by more than the effect. The loopback study had tight intervals because both workers were CPU bound on a quiet container. In the guest five to six busy threads share eight unpinned vCPUs.
- **"Loss" in the upload rows is the kernel-owned UDP socket overflowing** because the userspace client sends faster than the gateway takes records. The drain narrows the gap. It is loopback saturation, not link loss.
- **Not the full gateway.** The association is driven by the same calls as an established slot in `GatewaySlot::run`, but local sockets stand in for both TUNs, so adapter writes, routing, nftables and NAT are excluded. Registry polling, admission tickets and the privilege drop are not exercised. The 31 other slots are idle listeners: they add `poll` cost, not traffic. Per-packet figures therefore understate real gateway cost and may overstate the relative gain.
- **arm64 under Apple Virtualization, not x86-64.** Node OS ships x86-64. The AES path, syscall cost and `poll` cost differ.
- **No latency percentiles, no TCP, no mixed sizes, no real NIC, no multi-client load, no soak, no sanitizer boot.** The promotion gates in the brief are not met by this alone.

## Why the client drain slows downloads here

Download, 1,420 bytes, 32 slots, gateway on the scalar loop, every thread pinned to its own vCPU, 20 paired blocks ([download-client-drain.csv](download-client-drain.csv)):

| Client budget | Throughput | Gateway CPU per sent packet | Client busy | Client sleeps per packet | Client empty reads per packet |
|---|---|---|---|---|---|
| 1 | 4,982 Mbit/s | 2.29 µs | 94% | 0.019 | 0 |
| 4 | 4,090 Mbit/s, **−18% (−20 to −16)** | 2.79 µs, **+22% (+19 to +25)** | 72% | 0.118 | 0.109 |
| 8 | 4,071 Mbit/s, −18% (−21 to −16) | 2.80 µs, +22% (+18 to +27) | 71% | 0.121 | 0.140 |

At 64 bytes the result is the same: −15% and −17%.

1. The gateway is the bottleneck, at 100% of one CPU. Its own work per packet is identical in all three rows: 0.25 waits and one adapter read per packet.
2. The scalar client happens to cost almost as much per packet as the gateway, 2.1 µs against 2.3 µs. It is busy 94% of the time, its wait almost always finds a record, and it sleeps on about 2% of packets.
3. The drain makes the client cheaper, 0.38 waits per packet instead of one. It now outruns the gateway, empties the socket, pays an empty read and blocks. It sleeps on about 12% of packets, six times as often.
4. Every sleep has to be ended by the next datagram. On loopback the receive path runs inside the sender's `write`, so **the gateway thread performs the wake** of a thread on another, idle vCPU. Dividing the added gateway time by the added sleeps gives about 5 µs per wake.
5. That is 0.5 µs more on a 2.3 µs packet for a thread that was already saturated, so throughput falls by the same fraction. The drain did not slow the client. It moved cost onto the bottleneck.

**Test.** Booting the same kernel with `nohlt` keeps idle CPUs polling, which makes a remote wake nearly free. Ten paired blocks per boot ([download-idle.csv](download-idle.csv)):

| Idle CPUs | Throughput, budget 4 against 1 | Gateway CPU per packet, budget 4 against 1 | Client sleeps per packet at budget 4 |
|---|---|---|---|
| halt (default) | **−19.5% (−22 to −16)** | +24% (+19 to +28) | 0.120 |
| poll (`nohlt`) | **+2.5% (−0.2 to +7.8)** | +6% (+1 to +8) | 0.075 |

The slowdown goes away while the client still sleeps and still makes empty reads. So the cost is the wake of a halted CPU, not the extra reads or contention on the socket. Supporting evidence from the unpinned runs with the drain on: across 40 runs gateway cost per packet tracks client sleeps per packet with r = 0.97 and a slope of 6.7 µs per sleep. Without pinning the effect is smaller and noisier (−5% and −12% at 1,420 bytes, intervals reaching zero) because the scheduler often puts the client on a CPU that is already busy, where it is preempted instead of sleeping.

Not confirmed directly: there is no profiler in the guest, and interrupt counts did not isolate these wakes from those of the generator and sink threads. The 5 µs figure is a quotient, and waking a halted vCPU under a hypervisor is dearer than on hardware.

**What follows.**

- On a real path the gateway's send ends at its network card. A phone's wake is paid on the phone, by its own receive interrupt. The gateway cannot be charged for it, so this slowdown does not carry over.
- For the same reason this bench cannot show whether the client drain helps real downloads. The loopback study showed it helps when the client is the bottleneck. When it is not, the drain cannot raise throughput at all. What it does is let the client sleep: CPU busy falls from 94% to 72% for six times as many wakes. Whether that saves energy on a phone needs a device.
- Any loopback test where the receiver is not the bottleneck has this bias against making the receiver faster. The upload results above are not affected: there the gateway is the receiver and the bottleneck and never sleeps.

## Runs

| Run | Rows | Failed | Notes |
|---|---|---|---|
| First matrix, both ends share one budget | 684 of 720 | 36 | Not kept as data |
| Second matrix, same, with error text | 688 of 720 | 32 | Not kept as data |
| **Final matrix, this report** | **860 of 860** | **0** | Gateway budget alone, then both at four, then sparse |

All 68 failures in the first two runs had one cause, in the benchmark and not in the data path: the client's closing control ended the association before the harness had marked the run finished, and the harness reported that as a failed gateway. The measured interval had already ended. The harness was fixed and the final run has none. The first two runs are not used for any number above except the stated download medians. The kernel log was free of `BUG`, `Oops`, `WARNING` and panic lines in every boot, and the driver's AEGIS-128L known-answer test passed each time.

## Setup

- Host: Apple M3 Max (Mac15,9), macOS 27.2.1. Guest: Apple Virtualization framework, 8 vCPUs, 2 GiB, Linux 6.18.66 aarch64, `NR_CPUS=8`, no KASAN.
- Kernel: built from the Node OS source archive with [arm-kernel.sh](arm-kernel.sh), which is the kernel-lab script with eight CPUs and without the libaegis header comparison. The driver is `node-os/image/kernel/fortiswire`, verified by `tools/fortiswire/vendor.py` against pin `9933afb`. Image SHA-256 `d4b820dc599060781aa0c0fcd93a851ddee5a453c4b9cbaaef2308c0c745799d`.
- Benchmark: [gateway_path.cpp](../../../vpn/bench/gateway_path.cpp), static, `-O3 -DFW_AEGIS_MANAGED -DFW_KERNEL_GATEWAY -DFW_PATH_COUNTERS`, g++ 15.2.0, OpenSSL 3.5.10, libaegis `fb173f3`. SHA-256 `b6eb660176640cbca47853f30690ce61a02a9b8f7590779a6dd049c4bff038a2`. Working tree at fortiswire `756eb93` plus the uncommitted patches from the loopback study.
- Every run negotiated the managed extension and reported suite `K`: the gateway's records were sealed and opened by the driver, the client's in userspace.
- 200,000 packets per direction per run, UDP loopback with 4 MiB socket buffers, generators that block when the adapter is full. Ten blocks, each running every case once in shuffled order ([matrix.sh](matrix.sh), seed 20261226).
- Raw rows: [gateway-slots1.csv](gateway-slots1.csv), [gateway-slots32.csv](gateway-slots32.csv), [both-slots1.csv](both-slots1.csv), [both-slots32.csv](both-slots32.csv), [sparse-slots32.csv](sparse-slots32.csv). Columns as in `bench/path.cpp`.

## Reproduce

On Apple silicon with Docker Desktop and the Xcode command-line tools. `$G` is an empty work directory, `$KEYS` holds `tests/credentials.sh` output, `$AEGIS` the unpacked pinned libaegis source with `libaegis.a` built.

```sh
# 1. Kernel with the pinned driver
python3 -B node-os/tools/fortiswire/vendor.py
docker run --rm --network none -e SANITIZE=0 -v "$PWD/node-os/.deps/linux-6.18.66.tar.xz:/src.tar.xz:ro" \
  -v "$PWD/fortiswire/docs/benchmarks/gateway-drain:/lab:ro" -v "$PWD/node-os/image/kernel/fortiswire:/driver:ro" \
  -v "$G/out:/out" fw-lab-cross:local sh /lab/arm-kernel.sh
# 2. Static benchmark (in fw-core:local, from fortiswire/vpn)
g++ -static -std=c++20 -O3 -Wall -Wextra -Werror -pthread -Iinclude -Itests -Ibench \
  -DFW_AEGIS_MANAGED -DFW_KERNEL_GATEWAY -DFW_PATH_COUNTERS bench/gateway_path.cpp \
  -I"$AEGIS/src/include" libaegis.a -lssl -lcrypto -o gateway_path
# 3. RAM disk: busybox and its musl loader, guest-init as /init, a boot-time file with `date +%s`,
#    and /work holding gateway_path, matrix.sh, ca.pem, client.pem, client.key, server.pem, server.key
( cd "$G/root" && find . -print0 | cpio --null -o --owner=0:0 -H newc ) > "$G/ramdisk"   # run as root in a container
# 4. Launcher and boot
swiftc -O fortiswire/docs/benchmarks/gateway-drain/guest.swift -o "$G/native"
codesign --sign - --entitlements node-os/tools/fortiswire/kernel-lab/guest.entitlements "$G/native"
"$G/native" "$G/out/Image" "$G/ramdisk" matrix > matrix.log
# 5. Report
grep -a '^GWROW,32,' matrix.log | tr -d '\r' | sed 's/^GWROW,32,//' > gateway-slots32.csv
python3 -B fortiswire/vpn/bench/path_report.py gateway-slots32.csv
```

## Next

1. Measure the client drain where it can be judged: client and gateway on separate machines or guests, and CPU, wakes and energy on a phone.
2. Repeat on x86-64 with real TUN devices, forwarding and several active slots, and record latency percentiles and total host CPU.
3. Then decide whether the batch ioctl is still worth an ABI: after the drain, the remaining gateway cost per record is the driver entry and the adapter write.
