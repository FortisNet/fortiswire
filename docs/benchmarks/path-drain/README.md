# Path counters, send accounting and receive drain

**Update, same day.** After the kernel gateway measurement the receive drain was enabled by default with a budget of four on both ends. The tables below still describe the tree as measured, where the default was one. See the [receive drain guide](../../receive-drain.md).

24 December 2026. Work against the [performance brief](../../research/managed-vpn-performance-brief.md), steps 1 and 2 and the start of step 4. Everything ran locally in a container with no network and no capabilities. Nothing was pushed, signed, deployed or run against a live service. No default changed except the renewal bound described under "Renewal".

**What was measured:** the point worker loop that Android, iOS and macOS embed, both ends in userspace, over UDP loopback with AEGIS-128L records. **What was not:** the managed kernel gateway. No guest with `/dev/fortiswire-gateway` was booted, so the gateway change is tested for behaviour only and has no performance number.

## The real path

Checked at fortiswire `756eb93`, node-os `c018de9`, node `dbdb558`, vpn `1d81f73`. All four matched the brief. The only local change beforehand was the untracked brief itself. Node OS pins driver source `9933afb`, and `kernel/` is unchanged between that commit and HEAD.

| Hop | Code | Owner and cost per inner packet |
|---|---|---|
| Phone adapter to record | `transfer()` in [point_worker.hpp](../../vpn/include/point_worker.hpp), built with `FW_AEGIS_MANAGED` | One thread owns the adapter, the UDP socket, the keys and both sequence spaces. `read` on the adapter, seal in userspace ([aegis_lab.hpp](../../vpn/include/aegis_lab.hpp)), `send`. Up to four adapter packets per wakeup when the socket is quiet, one when it is not. |
| Record to phone adapter | same loop | `poll`, `recv`, open, `write` to the adapter. **One record per wakeup.** |
| Gateway, record in | `Association::advance` in [gateway_association.hpp](../../vpn/include/gateway_association.hpp), driven by `dispatch` in [shared_gateway.hpp](../../vpn/include/shared_gateway.hpp) | One process and one `poll` over four descriptors per slot plus one, so up to 129. `read` on the session descriptor: the kernel owns the UDP socket, both keys, the send sequence and the replay window ([gateway.h](../../kernel/gateway.h)). Lease, route and trial policy in userspace, then `write` to the per-slot TUN. **One record per slot per wakeup.** |
| Gateway, record out | `Association::transmit` | `read` on the TUN, policy, `write` on the session descriptor. Up to four per wakeup when the slot's socket is quiet, one when it is not. |

Three corrections to the brief's map:

- The managed gateway does not run `transfer()` or one worker per slot. `fortiswired --gateway` always takes the shared dispatcher. The per-slot `serve()` path opens the kernel device only under `FW_AEGIS_LONDON`.
- A managed build has AEGIS on the server only when the kernel device exists. Without it the gateway does not offer the extension and the phone falls back to DTLS AES-GCM or ChaCha20.
- IPv6 members use the same 6-byte single-member header as IPv4 (`encode_v6` in exit_route.hpp).

The DTLS handshake runs through OpenSSL on the connected socket. After `Finished`, both sides export directional keys. The gateway erases its copy and binds socket and keys to a new session descriptor. From then on DTLS application data is refused.

## Findings

1. **A refused send was reported as success.** On the kernel path a data record that met `EAGAIN` or `ENOBUFS` returned `true`. The sequence was spent, which is correct, but callers could not tell a drop from a delivery, and `transfer()` added the bytes to `Traffic::sent`. The shared gateway had no counters at all.
2. **The receive side is the bottleneck.** Scalar baseline, 1,400 bytes, one direction: the sender saturates at about 1.5 µs of CPU per packet, the receiver needs about 2.4 µs and loses about 35% on loopback. The receiver makes three calls per packet (`poll`, `recv`, adapter `write`).
3. **The mobile client ends the session on a refused send.** With userspace records, `send()` returning `EAGAIN` or `ENOBUFS` retires the endpoint, where the kernel gateway only drops the packet. Not changed here: it could not be forced on loopback, so there is no test. It needs a veth with a queue limit or a device.
4. **Loss could hide the gateway's spent sequences from the client.** The client asks for renewal at 983,040 received records. With more than 6.25% downlink loss the gateway reaches its 2²⁰ limit before the client has counted that many. Fixed, see "Renewal".
5. **The mobile MTU heuristic has two gaps.** Link MTU minus 80, held between 1,280 and 1,420, exceeds the path for outer links below 1,335 bytes (AEGIS over IPv4), and for DTLS AES-GCM over outer IPv6 at any size (overhead 91). Recorded as a unit test, not changed.
6. **`sh vpn/lab.sh test` fails on this machine with its default image.** `fortis-kernel-toolchain-qualification:20261202` has no OpenSSL headers. `BUILDER=fw-core:local` works.

## Changes

All in the fortiswire working tree, uncommitted. Each is separable.

| Patch | Files | Default |
|---|---|---|
| Path counters behind `FW_PATH_COUNTERS` | [path_counters.hpp](../../vpn/include/path_counters.hpp), call sites in session, record, worker and gateway headers | compiled out |
| `Sent::delivered`, `dropped`, `failed` from the record layer. `Endpoint::send()` returns it, `write()` keeps its meaning. `Traffic::send_drops` added, `Traffic::sent` counts delivered records only | aegis_lab.hpp, session.hpp, point_worker.hpp, gateway_association.hpp | accounting fix, on |
| Descriptor fixture `FW_GATEWAY_FIXTURE`: a local datagram socket stands in for the session descriptor | aegis_lab.hpp. Refuses to compile without `FW_KERNEL_GATEWAY` and `FW_PATH_COUNTERS` | test builds only |
| Receive drain, 1 to 8 records per wakeup | `ReceiveDrain` in packet.hpp, `Supervisor::receive_burst` for clients, `FW_RECEIVE_BURST` for the gateway | 1, the scalar loop |
| Renewal uses the peer's highest authenticated sequence | aegis_lab.hpp, session.hpp, point_worker.hpp | on |
| Rate-based renewal reserve | `RenewalReserve` in point_state.hpp, `Supervisor::renewal_headroom_ms` | 0, the fixed reserve |
| Path budget arithmetic | [path_budget.hpp](../../vpn/fortiswire/include/fortiswire/path_budget.hpp) | not used by any path yet |
| Batch ioctl for the session descriptor | [design note](../../research/gateway-batch-abi.md) | not implemented |

No wire format, key, tag, replay window, lifetime or limit changed. The vpn, node-os and node checkouts are untouched.

### Receive drain

On a socket wakeup the worker may take more than one record. The budget starts at one. It doubles only when the previous turn used its whole budget and this wakeup returned within 50 µs, which means data was already queued. It falls to the observed depth at the first empty read. A turn stops after 500 µs. The lease is rechecked before every further record. Nothing waits for a packet. In a duplex turn the worker sends as many adapter packets as it received, at least one and at most four. With the budget fixed at one the loop is the previous one, including its early return after an unusable record.

### Renewal

At one packet per record, 1,420 bytes and 1 Gbit/s, a key lasts 11.91 s and the fixed 65,536-record reserve lasts 0.74 s. Both figures are arithmetic and are asserted in the unit test. Handshake and installation time on a real link were not measured.

- Always on: the client compares its budget against the larger of records counted and the peer's highest authenticated sequence plus one. Under loss this can only bring renewal forward.
- Opt-in: `renewal_headroom_ms` asks for renewal while that much traffic at the observed rate still fits. The rate is the faster of the last two one-second windows. The reserve stays between 65,536 and 524,288 records. At 1 Gbit/s and 3,000 ms it is 264,084 records, so renewal is requested about 8.9 s into the key.

## Results

Apple M3 Max, Docker Desktop 27.5.1, Linux 6.12.5-linuxkit, 8 vCPUs, aarch64. Image `fw-core:local`: g++ 15.2.0 on Alpine, OpenSSL 3.5.10, libaegis `fb173f3`. Flags `-O3 -DFW_AEGIS_LOOPBACK -DFW_REQUIRE_AEGIS -DFW_PATH_COUNTERS`. Client and exit `transfer()` on two threads, real UDP loopback sockets with 4 MiB buffers, local datagram sockets in place of both TUNs, generators that block when the adapter is full. 200,000 packets per direction per run, no warmup beyond the handshake. Ten blocks, each running all 84 cases once in a shuffled order (seed 20261224). 840 runs, none failed. The benchmark binary was built before the renewal patches.

Change against the scalar loop, paired by block. Each cell is the range of the per-size medians across the seven sizes. Full table with intervals: [report.md](report.md). Raw rows: [matrix.csv](matrix.csv).

| Direction | Budget | Useful throughput | Worker CPU per delivered GiB | Loss, scalar → budget |
|---|---|---|---|---|
| down | 2 | +24% to +34% | −19% to −25% | 34–37% → 17–21% |
| down | 4 | +34% to +40% | −26% to −29% | 34–37% → 7–15% |
| down | 8 | +44% to +54% | −31% to −36% | 34–37% → 3–6% |
| up | 2 | +21% to +33% | −17% to −25% | similar to down |
| up | 4 | +35% to +39% | −26% to −29% | similar to down |
| up | 8 | +40% to +52% | −29% to −35% | similar to down |
| duplex | 2 | +13% to +16% | −11% to −14% | 0.2–0.9% → 0.3–0.8% |
| duplex | 4 | +31% to +38% | −23% to −27% | 0.2–0.9% → 0.0–0.5% |
| duplex | 8 | +44% to +63% | −31% to −38% | 0.2–0.9% → **2.1–4.3%** |

The weakest lower interval bound for a budget of four is +26.8% throughput, and the weakest upper bound is −21.1% CPU per GiB.

**Sparse traffic** ([sparse.csv](sparse.csv)): 3,000 packets of 1,200 bytes spaced 500 µs apart, three runs per setting and direction. With a budget of eight the receiver made 3 to 5 empty reads per run, against none for the scalar loop. Receiver CPU per packet was 36 to 40 µs in both, inside the run-to-run spread. Three runs do not support a claim either way.

### Cost model and significance

[model.md](model.md) fits *T* = *a* + *w*·*p* per packet size, where *p* is waits per delivered packet, and compares the predicted gain (*a*+*w*)/(*a*+*w*·*p*) with the measured one. Over the 14 one-direction cases the wait costs 0.80 to 0.92 µs and everything else 1.32 to 1.59 µs, with R² from 0.94 to 0.98. At a budget of four the predicted gains are 1.35× to 1.42× and the measured geometric means 1.35× to 1.40×. The drain was faster in 140 of 140 paired runs at every budget, and each case has a two-sided sign-test p of 0.002. Recompute with `python3 -B vpn/bench/drain_model.py "user-space loops" down,up matrix.csv`.

### Reading these numbers

- They describe this loop on an arm64 laptop over loopback. They are not a forecast for a phone, a radio link or the kernel gateway.
- "Loss" in the one-direction cases is the receiver's UDP socket overflowing because the sender is faster. The drain raises throughput mostly by closing that gap.
- **A budget of eight raises duplex loss** from under 1% to 2–4%. The cause was not found. A budget of four does not show it. Eight should not be proposed until that is explained.
- Worker CPU is thread CPU of the two workers. Generators, sinks and softirq are excluded. Total host CPU was not recorded.
- Latency was not measured. There is no p50, p95 or p99 here, and no interactive-under-bulk case.
- Only the AEGIS record path was measured. The DTLS fallback takes the same loop but was not in the matrix.

Against the brief's proposed gates, a budget of four clears the throughput and CPU thresholds in every measured case. It does not qualify as a default: mixed sizes, latency tails, TCP, memory, a physical device, energy and the kernel gateway are all unmeasured.

## Tests

Run on the final tree in the same container. All passed.

| Test | What it covers |
|---|---|
| `segmented unit receiver renew worker transport roaming mobile stream stress`, `fortisauth` | the existing suite, unchanged in behaviour |
| `unit`, new cases | drain policy, renewal reserve bounds and the 1 Gbit/s figures, path budget and the heuristic gaps |
| `pressure`, new | full session descriptor: data records are dropped, each spends one sequence, delivered equals what reached the descriptor, the association survives. A refused control ends the endpoint. Full adapter: delivered plus dropped equals received. Drain: scalar reads one, the budget grows 2, 4, 8 only across immediate wakeups, order is kept, a refused packet in the middle does not affect its neighbours, an empty read is not a rejected record |
| `mobile` with `FW_TEST_RECEIVE_BURST=8`, with and without counters | the supervisor contract with the drain on |
| `aegis`, `aegis` with `FW_REQUIRE_AEGIS`, `gateway_negotiation` | record protection, sequence exhaustion, failed installation |
| builds | `fortiswired` (`FW_AEGIS_MANAGED`, `FW_KERNEL_GATEWAY`) and `fortis-link` with `-Werror` |

Not run: sanitizers (the Alpine image has no ASan runtime), fuzzing, `check-admission`, the node-os guest and gateway tests, anything in the vpn checkout, and the `renewal` long test.

## Compatibility

| Client | Gateway | Result |
|---|---|---|
| old | old | unchanged |
| new, defaults | old | same bytes on the wire. Renewal may be requested earlier under loss |
| old | new, `FW_RECEIVE_BURST` unset | unchanged |
| new with `receive_burst` | any | local change only. The peer cannot observe it |
| any | new with `FW_RECEIVE_BURST=2`, `4` or `8` | local change only. Any other value means 1 |
| new | old kernel driver | unchanged. The driver is not modified |

The mobile apps compile the worker from source, so they pick up `Traffic::send_drops` and the new `Supervisor` fields on their next native build. Both adapters use named or leading positional fields. Neither was rebuilt here.

## Rollback

- Receive drain: leave `receive_burst` at 1 and `FW_RECEIVE_BURST` unset.
- Rate-based reserve: leave `renewal_headroom_ms` at 0.
- Counters: do not define `FW_PATH_COUNTERS`.
- Peer-sequence renewal bound and send accounting have no switch. Revert their hunks in point_worker.hpp, session.hpp and aegis_lab.hpp.

## Reproduce

From `fortiswire/vpn`, with Docker running, `.deps/libaegis-fb173f3….tar.gz` unpacked to `$AEGIS`, a directory `$KEYS` holding the output of `tests/credentials.sh`, and an empty `$OUT`:

```sh
run() { docker run --rm --network none --cap-drop ALL --security-opt no-new-privileges \
  --user "$(id -u):$(id -g)" -v "$PWD:/lab:ro" -v "$AEGIS:/aegis:ro" -v "$KEYS:/keys:ro" \
  -v "$OUT:/out" -w /lab fw-core:local sh -ec "$1"; }
run 'export HOME=/tmp; make -sj8 OUT=/out/b all
     make -s OUT=/out/b AEGIS_DIR=/aegis /out/b/pressure
     cd /keys; for t in segmented unit receiver renew worker transport roaming mobile stream stress pressure
     do /out/b/$t; done; FW_TEST_RECEIVE_BURST=8 /out/b/mobile'
run 'g++ -std=c++20 -O3 -Wall -Wextra -Werror -pthread -Iinclude -Itests -Ibench \
       -DFW_AEGIS_LOOPBACK -DFW_REQUIRE_AEGIS -DFW_PATH_COUNTERS bench/path.cpp \
       -I/aegis/src/include /out/b/libaegis.a -lssl -lcrypto -o /out/b/path'
cp ../docs/benchmarks/path-drain/matrix.sh "$OUT/"
run 'sh /out/matrix.sh' > matrix.csv
python3 -B bench/path_report.py matrix.csv
```

## Not done

- Kernel gateway: measured afterwards in a guest with the real driver, see [gateway-drain](../gateway-drain/README.md). No driver change. The batch ioctl is a design only.
- `sendmmsg`, `recvmmsg`, `UDP_SEGMENT`, `UDP_GRO`, TUN offloads, multiqueue, zero-copy: not started.
- Path MTU probing and its wire extension: not designed. Only the arithmetic exists.
- Handshake and installation tails, time between renewals under real load, failover timing: not measured.
- Mixed sizes, TCP, fixed offered load, latency percentiles, idle memory, populations, impairment, soak: not measured.
- Phones, energy, the Flutter apps, Node OS images and Node: untouched.
