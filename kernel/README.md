# FortisWire in the Node OS kernel

The normal [x86-64 build](https://github.com/FortisNet/node-os/blob/experiment/fortiswire-kernel/image/kernel/build-kernel.sh) links this directory into Linux with Kbuild. No module loader, external source checkout or opt-in flag is needed. The optional boot argument `fortiswire=off` suppresses registration. CPU AES support and the AEGIS-128L known-answer test must succeed before `/dev/fortiswire` is registered. The check compares encryption and decryption with the pinned 16-byte-tag test vector.

The original /dev/fortiswire control device is restricted to PID 1 with CAP_NET_ADMIN. No listener, default route or VPN interface is created at startup. A diagnostic init can supply a fresh authenticated loopback socket, directional secrets and an absolute deadline. The driver accepts one unfragmented IPv4 UDP packet per record on a fixed address pair. Its queues and session slots are bounded. See the [test harness and control contract](https://github.com/FortisNet/node-os/tree/experiment/fortiswire-kernel/tools/fortiswire/kernel-lab). This interface is for isolated testing. It cannot serve the managed internet gateway.

## Internet gateway

The same hardware and known-answer tests gate a separate root-only device, `/dev/fortiswire-gateway`. The managed dispatcher opens it with CAP_NET_ADMIN before dropping privileges. It negotiates a dedicated AEGIS-128L extension for internet profiles. After mutual DTLS authentication and peer pinning, each connection gets a separate descriptor, including during renewal. The worker binds the connected IPv4 UDP socket and fresh directional keys exactly once. It clears exported key material on both success and failure.

The kernel handles UDP record I/O, AEGIS-128L, nonce assignment and the 64-record replay window. A mutex serializes each session. Records carry 1–1435 plaintext bytes, a 5-byte authenticated prefix and a 16-byte tag. Only authenticated sequences advance the window. Writes consume their sequence even if the socket is congested. The gateway hands off a four-minute lifetime and the kernel also limits each direction to 2²⁰ records. Closing the last descriptor releases the socket and clears session memory.

The daemon still authenticates clients, checks lease status, validates inner IP routes and moves packets through TUN. The standalone four-packet aggregation benchmark does not describe this path. There is no automatic listener. Peers that do not negotiate the gateway extension use the existing DTLS transport. Once selected, a failed installation ends the connection. This path needs independent review before release.

### Batch calls

The session descriptor also accepts three optional ioctls. `GW_CAPS` reports the batch version, eight records per call and the 1,435-byte plaintext limit. `GW_SEND` seals and sends up to eight records in one entry, and `GW_RECV` receives and opens up to eight. A worker probes with `GW_CAPS` and keeps `read()` and `write()` when the probe fails, so workers and drivers of either age interoperate. The layout is fixed width with no pointers: an 80-byte head with a count, a done count and eight records of length and outcome, then eight 1,436-byte slots.

Records are processed one at a time through the session's existing scratch, under the same mutex hold. Each gets its own sequence and tag, its own replay and authentication decision and its own expiry check, and the scratch is cleared after each. Slots below `done` have each consumed exactly one sequence whatever their outcome, and slots from `done` on have consumed none. A request is validated whole before any record is touched. A rejected datagram leaves its slot unwritten, so no unauthenticated plaintext reaches userspace. The [design note](../docs/research/gateway-batch-abi.md) gives the rules and the [lab report](../docs/benchmarks/two-guest-lab/README.md) the tests, including sequence exhaustion and expiry in the middle of a batch and a KASAN and UBSAN boot. Node OS does not vendor this revision yet.

A send the socket refuses because it is full, or because the datagram is larger than the path is known to carry, is reported as dropped: its sequence is spent, the batch continues and the session stays up.

## Source integrity

The kernel build includes only Makefile, crypto.c, crypto.h, driver.c, gateway.h and upstream.h. It hashes the SHA-256 manifest of those six inputs into kernel.provenance. CI independently checks the manifest and keys its cache on the inputs. The implementation and integration glue are GPL-2.0-only. The one-shot implementation in upstream.h retains the upstream MIT licence.

To verify the imported header, use a local [libaegis checkout](https://github.com/aegis-aead/libaegis/tree/fb173f3ea32e16c1c93c43035804ba6daf3adc59) containing that commit. From node-os run

```sh
stage=$(mktemp -d)
python3 tools/fortiswire/kernel-lab/prepare.py "$FW_AEGIS_SOURCE" "$stage"
cmp "$stage/upstream.h" image/kernel/fortiswire/upstream.h
```

The importer reads the committed update routine, common one-shot functions and licence directly from Git. Keep its pin in sync with the Node OS runtime library and the standalone worker. SIMD instructions are confined to crypto.c with explicit kernel FPU ownership at its call sites.

### Stage 3.22 receive window

The default managed AEGIS receiver keeps the most recent 8,192 record
numbers per direction. This is a receive-side ordering tolerance, independent
of the account's channel limit and the per-key record ceiling. The Linux and
user-space implementations each use 1,552 bytes per window on the tested
64-bit build. Run vpn/tests/stage321.sh to check the shipped setting against
the reference model and compare the explicit test widths. Existing running
kernels keep their original setting until an updated image boots.
