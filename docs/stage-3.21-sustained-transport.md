# Stage 3.21 — Sustained transport performance

## Decision

Keep the existing 1,048,576-record budget in each direction. Start preparing the next association sooner during fast bursts. Evaluate an 8,192-record receive window behind a build flag. Retain 64 as the shipping default pending integration and operational qualification. Both numbers count outer records. Neither controls how many customers can connect.

The London experiments used private loopback endpoints and disposable credentials. No running gateway, capacity setting, account policy, installed app or kernel was changed. The development branches start at c633142. Use the working trees for review because the implementation is local.

## What a speed number means

For one sender at a constant rate R records per second, time to consume a fresh budget is 1,048,576 / R. For fixed payloads of B bytes, payload throughput is 8 × B × R bits per second. This calculation excludes headers. Do not substitute inner packets per second when several packets share a record, or combined bidirectional throughput for one sender.

| One direction | Seconds to hard stop without replacement | Target reserve at 3 s | Approximate start of replacement |
| --- | ---: | ---: | ---: |
| 24,000 records/s | 43.69 | 72,000 | 40.69 s |
| 90,000 records/s | 11.65 | 270,000 | 8.65 s |
| 544,000 records/s | 1.93 | 524,288 | 0.96 s |

The earlier 1.5-second burst at about 6.092 Gbps in the paper cannot establish sustained replacement behavior. Its traffic alternated directions. A single 1,400-byte stream at that payload rate would be about 544,000 records/s. This explains the concern without claiming the older run used that many records per sender.

## Renewal path

1. A connected point tracks local sends and its estimate of peer use. The busier direction determines pressure. Separate age, authorization and expiry checks remain in force.
2. The existing estimator normally samples every second. This change also samples after at least 100 ms once another 65,536 records have been used since the last mark. It uses the faster of the last two observed rates. A new association starts with fresh state.
3. Multiply that rate by the configured lead time, normally three seconds. Clamp to 65,536 through 524,288 records. A zero lead keeps the fixed minimum. The lead is a scheduling target. At high rates the upper clamp leaves less time than requested.
4. When due, prepare a fresh association while the incumbent is usable. Existing authorization and readiness checks still govern promotion. A pending replacement grants no extension. If the incumbent reaches a limit, it must stop even if the replacement is late.
5. A faster start can increase full handshakes per second. At very high rates this becomes a CPU and latency trade-off. Measure candidate CPU, promotion times and actual client delivery together before changing defaults further.

See [adaptive renewal](adaptive-renewal.md) for the distinct token, certificate and session clocks. The loopback harness uses a 210-second age trigger and a fresh DTLS pair. It intentionally omits the managed account and mobile tunnel state machines. A fast pair swap in the harness does not prove a seamless managed handover.

## Receive window

A receiver with highest authenticated sequence H accepts an unseen valid sequence as far back as H − width + 1. At H = 10,000 and width 8,192, sequence 1,809 is inside and 1,808 is outside. Receiving an invalid record does not move the window. Each direction and association owns its own state.

Each slot stores a sequence block number and a bitmap for 64 records. One extra slot accommodates an unaligned first and last block. Reusing a slot resets its bitmap only on a valid commit. No scan of the entire window is needed for a jump. The C++ receiver and the separate FortisWire kernel lab implementation share a differential test against full history. Linux kernel changes stay outside Node OS.

| Width | Bytes per receiver in test build | Time represented at 500,000 records/s |
| ---: | ---: | ---: |
| 64 | 32 | 0.128 ms |
| 1,024 | 208 | 2.048 ms |
| 4,096 | 784 | 8.192 ms |
| 8,192 | 1,552 | 16.384 ms |

These are sequence distances expressed as time at a constant rate. Uniform delay alone does not reorder packets. At 64 simultaneous receivers the larger structure adds 97,280 bytes over the new 64-record structure, before alignment and overlapping candidates. Confirm actual allocation classes and cache behavior on target machines. The candidate changes local receive tolerance only. Each receiving endpoint needs its own qualification.

## Reproduction

Use a disposable Linux build environment with C++20, OpenSSL development files and the pinned lab libaegis revision fb173f3ea32e16c1c93c43035804ba6daf3adc59. Supply absolute paths to headers and a matching static archive. Run from the FortisWire root.

```sh
export AEGIS_INCLUDE=/aegis/src/include
export AEGIS_LIB=/work/lib/libaegis.a
sh vpn/tests/stage321.sh
sh vpn/tests/stage321.sh 65 24000 1400 up
sh vpn/tests/stage321.sh 65 24000 1400 down
sh vpn/tests/stage321.sh 65 24000 1400 both
sh vpn/tests/stage321.sh 145 30000 512 up
sh vpn/tests/stage321.sh 95 0 1400 up
```

The runner makes temporary credentials, checks histogram boundaries and compares four widths over one million randomized decisions each plus fixed edge cases. It then builds both 64 and 8,192 and runs a local UDP pair for each. Arguments are seconds, combined records/s, payload bytes and direction. Zero means unpaced and belongs on an isolated machine. The both mode alternates individual records. Each write is followed by a read and a comparison including a monotonic identifier. Missing or unexpected data fails the run. It does not queue an internet bandwidth-delay product or inject reordering.

The local comparison used both widths. The longer tests below used the strict 8,192 candidate only. The London runs used a prepared test executable at low priority, fresh session-count guards before each run and every five seconds, a timeout and temporary directories. For a repeat require an idle host, stop on active sessions or stale checks, verify the executable and remove credentials immediately afterward. Never direct this runner at a public VPN listener.

## Measured results

[Raw rows](benchmarks/stage-321/) include the initial smoke tests. London A corresponds to london and B to london02. Times below are milliseconds. The longest gap spans consecutive successful deliveries including scheduling and pacing. A handshake can run in parallel with delivery.

| Host | Seconds | Mode | Records delivered | Payload Mbps | Promotions | Median / max promotion ms | Longest gap ms |
| --- | ---: | --- | ---: | ---: | ---: | --- | ---: |
| A | 65 | up | 1,559,999 | 268.800 | 1 | 8.255 / 8.255 | 40.389 |
| A | 65 | down | 1,559,998 | 268.800 | 1 | 6.707 / 6.707 | 28.325 |
| A | 65 | both | 1,559,998 | 268.799 | 0 | — | 25.419 |
| B | 65 | up | 1,559,999 | 268.799 | 1 | 6.527 / 6.527 | 32.035 |
| B | 65 | down | 1,559,998 | 268.799 | 1 | 10.593 / 10.593 | 21.530 |
| B | 65 | both | 1,559,998 | 268.799 | 0 | — | 68.055 |
| A | 145 | up | 4,349,996 | 122.880 | 4 | 6.865 / 7.303 | 76.826 |
| B | 145 | up | 4,349,997 | 122.880 | 4 | 8.526 / 31.369 | 64.990 |

The 65-second tests used 1,400 bytes and 24,000 records/s. With alternating directions each sender used about 780,000 records, so no replacement was expected. The 145-second runs used 512 bytes and 30,000 records/s. The pacing deadline can leave a handful of records unsent. No comparison failed and no replacement was pending at the end. Four events do not provide a reliable tail estimate. The 68 ms gap without any promotion illustrates why attributing every gap to replacement would be misleading.

The separate 95-second unpaced Linux amd64 container run delivered 52,153,311 records at 6,148.601 Mbps and completed 99 replacements. Observed p50, p95 and p99 were 1.998, 2.199 and 3.236 ms. The 3.043 ms maximum delivery gap is a different measurement. CPU time covers both peers. min_remaining is sampled before a send. The six-second smoke comparison measured 6,128.169 and 6,126.008 Mbps at widths 64 and 8,192 respectively. One run per width cannot rank them.

## Verification and remaining release gates

- Exercised the reference comparison under sanitizers, strict record tests at both widths, the hard budget boundary, policy, transport combinations, pressure and gateway negotiation tests. The candidate kernel driver compiled for Linux 6.18.66 x86. It has not been booted or deployed.
- Node OS C++23 recorder tests and native CLI syntax checks passed. See the sibling node-os/docs/transport-observability.md. No detailed counters are added to the public reporting schema.
- Before rollout run a booted driver with scalar and batch paths, a managed mobile client, real authorization, simultaneous traffic, forced delays, reordering, loss, migration, gateway restart and renewal failure. Test multiple users at the current approved capacity. Verify that revoked or expired access stops, the tunnel does not expose traffic during interruptions, and no replay state crosses associations.
- Compare repeated paired runs at identical rates with warmup, fixed CPU and multiple RTTs. Record client interruption separately from gateway promotion latency. Test sustained traffic long enough to cross age and record triggers. Include both cold and warmed phone CPU, battery, memory and app backgrounding. Stop rollout on correctness failures, unauthorized traffic, missing observations or a reproducible latency regression.
- Rollback uses the existing shipping binaries. To compare experimental builds omit FW_REPLAY_CANDIDATE for the default width. Returning to a fixed reserve does not turn off age or budget enforcement.

## Protocol alternatives and paper

The sibling worktree fortiswire-research-321 contains research/321/README.md and evaluate.py on research/stage-321-transports. Start with wolfSSL DTLS 1.3 interoperability since it can preserve the certificate model. Its standard record updates do not automatically renew a separate exported data channel. Measure a native library record path first. Noise needs an explicit identity and mobility design. QUIC DATAGRAM is worth testing for migration and congestion behavior. All three exchanged test data locally. None is a production replacement yet.

The [paper](../papers/FortisWire.pdf) now links [RFC 10032](https://www.rfc-editor.org/rfc/rfc10032.html) and retains the original draft revision for quoted material. The new lab results here are separate from the historical paper measurements.

## Managed follow-up

See the [London managed path comparison](benchmarks/stage-321/managed.md) for the subsequent installed-driver tests, throughput, duplex losses and the separate wolfSSL comparison.
