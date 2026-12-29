# FortisWire VPN laboratory

[Start here for agent handoff, code ownership and tests](../docs/FortisWire-agent-guide.md).

[Hardware-aware DTLS selection](../docs/FortisWire.md#cipher-selection) uses AES-128-GCM when both peers have accelerated AES and GHASH, otherwise ChaCha20-Poly1305. Run `./fortis-link --cipher-info` to inspect the local policy.

[Test concurrent device reservations](point/README.md#concurrent-clients) with independent client pins and private routes. See the [fixed-worker regression check](../docs/benchmarks/pool/README.md).

[Run the Flutter private link lab](point/README.md) for two separately authenticated Linux peers, a private route, DNS and a TCP echo test.

[FortisWire v1 protocol and Linux integration](../docs/FortisWire.md) covers the automatic lab default, controls, lease expiry and queue supervision. [Matched measurements with AEGIS-128L](../docs/benchmarks/aegis-memory/README.md) compare the isolated supervised worker against native Linux WireGuard. [Earlier DTLS measurements](../docs/benchmarks/recheck/README.md) remain available. See [cipher tests](../docs/benchmarks/recheck/ciphers.md) and the [earlier processing policy comparison](../docs/benchmarks/worker/README.md). The [qualification check](../docs/security/fortiswire-qualification.md) checks the [duplex measurements](../docs/benchmarks/duplex/README.md) against the worker hash and the existing 1% budget.

[Build and verify the WireGuard-free Linux lab and native node](../docs/deployment/fortiswire.md).

This C++20 experiment is a separate build. Nothing in the node executable starts a VPN listener, creates devices or changes a production lease. Use [the specification](../docs/protocol/specification.md), [threat model](../docs/security/threat-model.md), [evidence](../docs/benchmarks/results.md) and [project log](../PROJECT_STATE.md) together.

The [shared session engine](include/session_engine.hpp) runs with `sh vpn/lab.sh engine`. See [routing and mixed traffic results](../docs/benchmarks/shared/README.md) and the [debug access policy](fortiswire/README.md#connection-policy).

## Standalone worker defaults

The fixed-route `fortiswire` worker negotiates AEGIS-128L by default when both peers have suitable hardware and pass the library self-test. It uses DTLS record protection if the extension is unavailable. Strict benchmark builds require AEGIS. Adaptive packing can protect up to four queued packets with one tag. The kernel driver supports one packet per record. The managed `fortiswired` and `fortis-link` internet paths retain separate DTLS policies.

Use `sh vpn/build-fortiswire.sh NEW_DIRECTORY` for the standalone package. The build pins libaegis 0.9.1 to the Node OS revision and includes its MIT licence. Set FW_AEGIS_SOURCE to an absolute local Git checkout containing the pin for an offline build. Direct Makefile builds need libaegis headers and library or AEGIS_DIR pointing to the extracted source. Check local eligibility with `fortiswire --cipher-info`. The preferred cipher is a local capability, and a session still needs peer agreement.

## Run

From the FortisWire checkout, use Docker, Python 3 and an OpenSSL 3 CLI. The scripts generate a private temporary CA and disposable test keys and remove them at exit. No server or account credentials are needed. The default local ARM64 images are fortis-kernel-toolchain-qualification:20261202 (GCC 13.3, make, OpenSSL development files), fortis-node-develop-sanitize:ubuntu26 (Clang 18, compiler-rt and make) and the Node OS image in bench/run-kernel.sh. Set BUILDER, SANITIZER or NODE_OS to use equivalent preloaded images. The offline containers do not install packages. For native Linux with GCC, make and OpenSSL 3 development headers use make -C vpn check and make -C vpn benchmarks.

```sh
sh vpn/lab.sh test
sh vpn/lab.sh asan
sh vpn/lab.sh tsan
sh vpn/lab.sh fuzz
sh vpn/lab.sh stress
sh vpn/lab.sh bench /tmp/fortis-new-results
python3 vpn/bench/report.py /tmp/fortis-new-results
python3 vpn/bench/report.py docs/benchmarks/209180a
gzip -dc docs/benchmarks/209180a/synthetic.csv.gz | python3 vpn/bench/classify.py
```

On macOS run `sh vpn/tests/macos.sh` after building the node's OpenSSL dependency. Override OPENSSL_ROOT with the source path if necessary. The script expects the adjacent -build directory. This runs the desktop socket, lease and session tests. It creates no platform network extension.

### Linux integration only

Use these commands **only on a disposable Docker test machine**. The wrappers request namespace NET_ADMIN, an isolated network, and, for TUN only, access to the TUN cloning device. Run the wrappers as written. Do not invoke the internal kernel setup script directly. They create transient interfaces named lab1 and lab2, use documentation addresses and remove the containers on exit. Kernel support is required. No physical NIC, host net namespace, persistent route, external peer or public listener is involved.

```sh
sh vpn/bench/run-kernel.sh > /tmp/kernel.csv
sh vpn/bench/run-tun.sh > /tmp/tun.csv
sh vpn/bench/run-tun.sh tcp
```

## Reusing the interfaces

1. Start with [packet.hpp](fortiswire/include/fortiswire/packet.hpp), [record.hpp](fortiswire/include/fortiswire/record.hpp) and [worker.hpp](fortiswire/include/fortiswire/worker.hpp). These do not require OpenSSL or Linux headers. The codec consumes one session's descriptors and returns the consumed prefix. The receiver validates the complete group before returning borrowed spans. Do not retain views beyond buffer reuse.
2. Give each worker a unique ID, a trusted capacity, credentials and one owner thread. A transport must provide ready, capacity, write and read. The latter accepts 16 KiB of writable scratch and returns an authenticated span. It owns replay prevention, key lifetime and binding. [session.hpp](include/session.hpp) supplies the datagram adapter. [stream.hpp](include/stream.hpp) provides a mutually authenticated TLS 1.3 carrier. Choose Carrier::stream explicitly for a stream lease. The adapter type must agree with the lease. Socket ownership must outlive the adapter. Contexts are per worker. Cross-thread handoffs must transfer ownership and cannot share a live session.
3. Bind the authenticated endpoint to a control-plane-approved source, destination, policy and monotonic deadline. Use only local handles. Dispatch at most one record per ready peer before rotating. Call sweep with a fixed budget during idle turns. Close sessions before destroying sockets. The benchmark does not provide a production event loop.
4. See [the TCP exercise](bench/tcp.cpp) and [worker tests](tests/worker.cpp). [batch.hpp](include/batch.hpp) is an independent Linux mmsg experiment. The DTLS adapter still performs individual record I/O. The unauthenticated measurement controls are separate binaries without any negotiation or fallback path.

Keep changes isolated. Rerun the relevant checks and append the exact revision, flags, workload, raw measurements, failures and unresolved assumptions to the project records. Do not promote an experiment based on a loopback result.

## Matched comparison against native WireGuard

The default runs the FortisWire executable with automatic processing against native WireGuard. Set `FW_COMPARE=legacy` to reproduce the in-process controls. The historical [head-to-head report](../docs/benchmarks/matched/README.md) uses asynchronous Fortis endpoints and a shared application generator. Run the following only on the disposable Docker system described above. The driver uses the same isolation settings as the TUN and kernel tests. Keep other workloads idle throughout.

```sh
sh vpn/bench/run-compare.sh > /tmp/vpn-comparison.csv
python3 -B vpn/bench/compare_report.py < /tmp/vpn-comparison.csv > /tmp/vpn-summary.csv
python3 -B vpn/bench/compare_html.py < /tmp/vpn-comparison.csv > /tmp/vpn-comparison.html
python3 -B vpn/tests/compare_report_test.py
```

### Session scale

Use [the isolated scale runner](../docs/benchmarks/scale/README.md) for a paired memory comparison at 100, 1,000 and 10,000 simultaneous authenticated sessions. It builds pinned OpenSSL 3.5.10 from the local archive. This test needs no TUN device or network capabilities.

### Lifecycle and scheduling

[Verification and remaining release gates](../docs/benchmarks/lifecycle/README.md) cover the pinned Linux receiver, expiry, DTLS retransmission, fair scheduling, churn, resource exhaustion and TCP continuity. Use `sh vpn/lab.sh churn` and `sh vpn/lab.sh dispatch` to produce the two CSV inputs for `vpn/bench/lifecycle_report.py`.

### Receive drain, path counters and pressure tests

The point worker that the mobile clients embed, and the shared gateway dispatcher, read up to four waiting records per socket wakeup. One wakeup is one return from `poll`. The previous loop read one record, delivered it and called `poll` again, which is three system calls per received packet. The [receive drain guide](../docs/receive-drain.md) explains the rules in plain terms: the budget starts at one, doubles only when the last turn was full and the next `poll` returned at once, drops to the observed depth after an empty read, and never waits for a packet.

| Setting | Where | Default | Scalar loop |
|---|---|---|---|
| `FW_RECEIVE_BURST` | environment of `fortiswired` | 4 | `FW_RECEIVE_BURST=1` |
| `FW_RECEIVE_BUFFER` | environment of `fortiswired` | 1 MiB receive queue per admitted session | `FW_RECEIVE_BUFFER=system` |
| `Supervisor::receive_burst` | embedded clients and `fortis-link` | 4 | 1 |
| `Supervisor::renewal_headroom_ms` | embedded clients | 0, the fixed 65,536-record reserve | 0 |

Build with `-DFW_PATH_COUNTERS` to make each worker print one `FWPATH` line when it ends. The line counts waits, adapter reads, sends, consumed sequences, delivered and dropped records, receives, empty reads, deliveries, adapter drops, the packets taken per turn, renewal requests and how late control messages left. It holds no addresses, keys, sequence numbers or packet contents. Without the flag the counters compile to nothing.

A send has three outcomes, not two. `Endpoint::send` returns `Sent::delivered`, `Sent::dropped` or `Sent::failed`. A dropped record met a full socket: its sequence number is spent and must never be reused, but the session continues and the packet must not be counted as sent. `Endpoint::write` still returns true for the first two. `Traffic::sent` counts delivered records only, and `Traffic::send_drops` counts the rest.

New checks, run inside the lab container from `vpn` with `AEGIS_DIR` pointing at the extracted pinned libaegis source and the current directory holding `tests/credentials.sh` output:

```sh
make OUT=/tmp/b AEGIS_DIR=/aegis /tmp/b/pressure && /tmp/b/pressure     # forced descriptor and adapter pressure, drain order and budget
/tmp/b/unit                                                              # drain policy, renewal reserve, path budget
FW_TEST_RECEIVE_BURST=1 /tmp/b/mobile && /tmp/b/mobile                   # supervisor contract, scalar and default
```

`pressure` builds with `FW_GATEWAY_FIXTURE`, which lets a local datagram socket stand in for the kernel session descriptor so that a refused write can be forced without the driver. That flag refuses to compile outside an instrumented gateway test build.

Two benchmarks share one CSV layout and one report tool, [path_report.py](bench/path_report.py):

- [bench/path.cpp](bench/path.cpp) runs the client and exit loops over UDP loopback. [Results](../docs/benchmarks/path-drain/README.md): +34% to +40% throughput in one direction at a budget of four.
- [bench/gateway_path.cpp](bench/gateway_path.cpp) runs as init of a disposable guest against the real `/dev/fortiswire-gateway`. [Results](../docs/benchmarks/gateway-drain/README.md): +48% to +89% upload throughput with 32 slots at a budget of four, no change for downloads.

[bench/drain_model.py](bench/drain_model.py) reads the same rows, fits the cost model *T* = *a* + *w*·*p* (time per packet as a fixed part plus the wait cost times waits per packet), prints the predicted and measured gain per budget and runs an exact sign test on the paired blocks. Give it only the directions in which the worker under test receives: `python3 -B bench/drain_model.py LABEL down,up FILE.csv`.

Later additions, all described in the [two-guest lab report](../docs/benchmarks/two-guest-lab/README.md):

| Setting | Where | Default | Old behaviour |
|---|---|---|---|
| `Supervisor::send_pressure`, `FW_SEND_PRESSURE` | clients, `fortis-link`, gateway dispatcher | on: a refused send loses one packet and gates the adapter | `false`, `fail` |
| `FW_GATEWAY_BATCH` | `fortiswired` | on where the driver offers batch calls | `no` |
| `Supervisor::renewal_headroom_ms` | mobile clients | 3000 | 0 |
| `FW_GATEWAY_WORKERS` | `fortiswired --gateway` | one dispatcher process per online CPU, at most four | `1` |
| `Supervisor::outer_df`, `FW_OUTER_DF` | clients, `fortis-link`, gateway, on Linux and Android | off: outer datagrams may be fragmented | `true`, `on` |
| `Supervisor::socket_batch`, `FW_SOCKET_BATCH` | clients on Linux and Android | 0, off | |
| `Supervisor::socket_segment`, `FW_SOCKET_GSO` | with socket batching | off | |
| `Supervisor::aggregate`, `FW_AGGREGATE` | clients, `fortis-link`, gateway dispatcher. Lab only: both ends or neither | 0, off. `4` lets waiting IPv4 exit packets share a record | |
| `-DFW_CLEAR_ERRORS_PER_RECORD` | compile time, every endpoint | not defined: the OpenSSL error queue is cleared only before an OpenSSL I/O call | defined |

New tests: `aggregate` (shared records: builder, parser and every refusal, no sockets), `send_pressure` and `socket_batch` (build with `-DFW_AEGIS_LOOPBACK -DFW_REQUIRE_AEGIS` and libaegis), and `tests/gateway_batch_guest.cpp`, which runs as root in a guest against the real driver. A "message too long" socket error, which is how a router's path-size report arrives, costs one record and no longer ends a session. This has no switch. New benchmarks: `bench/mtu_report.py` for the path-size runs, `bench/byte_model.py` for header-saving arithmetic, `bench/renewal_load.cpp` for renewal lead time, and `bench/lab_load.cpp` with `bench/lab_client.cpp` for the two-guest lab, reported by `bench/lab2_report.py`.

On this development Mac the default lab image has no OpenSSL headers. Use `BUILDER=fw-core:local sh vpn/lab.sh test`.

### Linux queue experiments

[Queue results and reproduction](../docs/benchmarks/queues/README.md) compare bounded adaptive processing, CPU affinity and one to three TUN queues. The segmented UDP socket experiment runs separately with `sh vpn/lab.sh segments`.

Use `FW_BATCH_TEST=segments sh vpn/tests/fortiswire.sh` to exercise the encrypted path. [Measurements and reproduction](../docs/benchmarks/udp-live/README.md) cover mixed and fixed sizes.

## Paid access qualification

The managed gateway accepts opt-in paid-private and paid-exit modes. Both require a current issuer pin and a matching short-lived signed lease. See include/paid_leases.hpp, include/shared_gateway.hpp and the sibling account-page/docs/architecture.md. Run the isolated gateway test with `FW_PAID_TEST=1 FW_MANAGED_TEST=1 FW_SHARED_GATEWAY=yes FW_POOL_TEST=1 sh vpn/point/linux-test.sh`. Do not switch to an unpaid mode to recover a publisher outage.

### FortisAuth service grants

The paid gateway accepts an opt-in FortisAuth signed snapshot. A root-owned
`lease.pub` with the prefix `fortisauth-v1 ` and a 64-digit lowercase hex
Ed25519 key selects this profile. A plain hex key keeps legacy verification.
The gateway never selects a format from untrusted token data. Keep paid mode,
pin checks and the persistent revision across deployments.

The vendored `include/fortisauth_service_token.hpp` must match
`fortisauth/include/fortisauth/service_token.hpp` byte for byte. Compare
them when updating the dependency. Run `make build/fortisauth` and
`build/fortisauth < tests/fortisauth.fixture`. The fixture contains public
test data from account-page/tools/fortisauth-fixture.ts. It exercises both
formats at full capacity. No real device keys are used.

### Independent device admission

London uses [two signed JWT profiles](../docs/protocol/specification.md#independent-admission-with-two-signed-jwts).
The gateway verifies access and admission locally. It can accept a new grant
before delivery of its corresponding snapshot. A signed checkpoint stream
bounds revocation delay. See the [London test report](../docs/london-dual-jwt.md).

### Single-ticket compatibility profile

For isolated testing, `token-exit` in the managed gateway configuration
requires the existing paid lease and a separate `vpn.admit` ticket. Install
the account publisher's dedicated raw Ed25519 public key as 64 lowercase
hex digits in root-owned `admission.pub` alongside `lease.pub`. Restart the
gateway after changing configuration. Keep every gateway on the same
publisher in the same mode. Use the matching Node OS canary with `--admission` and mount the upgraded
`fortis-link` binary.

The gateway accepts at most 768 extra bytes after the eight-byte encrypted
control header. It checks the certificate pin, slot, gateway audience and
60-second maximum lifetime before granting a route. An established session
continues under the paid lease. A missing or invalid ticket cannot trigger
a fallback. The kernel does not interpret account tokens.

Run `make check-admission` with OpenSSL 3 and the sibling account-page
development dependencies installed. Set `ACCOUNT_PAGE` to override its path.
This generates disposable credentials, signs with the account code and
checks rejection cases plus encrypted IPv4 delivery through loopback UDP
and a socket pair. It changes no routes and does not exercise a Linux TUN.

### Kernel admission qualification

Use a fresh disposable ARM64 Linux guest with no external network interface,
the FortisWire driver, working AES instructions, synchronized time, loopback
up, procfs, sysfs, devtmpfs, Python 3 and a writable temporary root. Never
run the guest fixture on a deployed gateway. The test creates a private
registry, configures a guest-only loopback alias and discards state with
the VM.

* Stage this directory at `/fw`. In a clean build directory run
  `make AEGIS_DIR=/path/to/pinned/libaegis fortiswired fortis-link`.
* Use `tests/credentials.sh` in a disposable directory to generate test
  identities and stage them at `/keys`. In account-page run
  `node_modules/.bin/tsx tools/monitor-fixture.ts /path/to/client.pem`
  and stage stdout as `/managed.json`. The gateway must receive the
  signed snapshot within 30 seconds of issue.
* Inside the guest run `FW_DISPOSABLE_VM=yes python3 /fw/tests/managed_admission.py`.
  The test verifies slot 32, route activation, a local UDP echo through
  the TUN, kernel receive and send confirmations, signed withdrawal and
  rejection of a rolled-back snapshot. The echo is confined to the VM.

### Staged direct access

See [direct product admission and London test evidence](../docs/direct-product-access.md).
Keep `include/fortisauth_product.hpp` byte-identical to
`fortisauth/include/fortisauth/product.hpp`. Run `make check-admission`
with the matching account-page fixture to test the encrypted handshake.

### Isolated worker capacity comparison

From the FortisWire root, prepare the pinned OpenSSL archive with
`sh scripts/fetch-openssl.sh` and run
`FW_SCALE_CAPACITY=1 sh vpn/bench/run-scale.sh /tmp/worker-capacity`
with a fresh output path. This uses the existing qualification builder,
a 436 MiB container limit and isolated local UDP. The report compares
32, 48 and 64 encrypted peers in both buffer modes over three trials.
Each peer sends and receives 12,000 measured 256-byte packets per trial.
Each direction verifies sequence and peer ID. A separate, unloaded ping
test supplies latency. The default larger-fleet benchmark is unchanged.

These are shared worker measurements. The client and server share one
container. No Linux internet forwarding, real point leases, paid traffic,
recovery under node loss or mobile connections are exercised. Do not set
a production gateway limit from this report alone.
