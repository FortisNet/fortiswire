# FortisWire private link lab

Use this lab to test connecting and disconnecting from Flutter with real certificate checks and encrypted TCP and UDP. Two Linux network namespaces run on **one Docker host**. The desktop controls the test client. Its traffic never enters this tunnel.

### Node OS memory pressure

The managed broker reads `/run/fortis-memory/level` on capacity checks and grant acknowledgements. After reserving the monitor, normal, moderate, high and critical allow 100%, 75%, 50% and 0% of the client target, rounded down. The pressure limit affects new admissions and reported availability. Connected peers remain in place. Automatic increases pause until normal. An operator drain always wins.

Node OS writes the level and monotonic seconds every five seconds. Stale normal readings become moderate after 20 seconds. Higher restrictions remain in place. An unreadable or absent file retains standalone operation. Inspect `fortis memory status` alongside `fortis vpn status`. See `vpn/tests/capacity.cpp` for the arithmetic and the Node OS guide `docs/adaptive-memory.md` for sizing, thresholds and recovery.

[Point worker memory, latency and cipher measurements](../../docs/benchmarks/point/memory.md)

## Managed gateway qualification

From the Node root, run `FW_MANAGED_TEST=1 FW_SHARED_GATEWAY=yes FW_POOL_TEST=1 sh vpn/point/linux-test.sh`. Two disposable clients exercise live grant, revocation, restart and replacement. The managed mode uses [a persistent certificate registry](../include/gateway_registry.hpp). The privileged broker passes TUN descriptors to an unprivileged [packet worker](../include/shared_gateway.hpp). Changes retire both established and pending sessions for that certificate.

For approved source changes run `FW_ROAM_TEST=1 FW_MANAGED_TEST=1 FW_SHARED_GATEWAY=yes FW_POOL_TEST=1 sh vpn/point/linux-test.sh`. The test uses three isolated outer addresses for a single disposable client identity. Two addresses share one slot and the third must fail with the correct key. It verifies the original inner address after reconnect, revocation on both approved paths and continued connectivity on a separate slot. This is a reconnect test, with no guarantee of stream continuity across the change.

Repeat the managed test with `FW_ROAM_TEST=dynamic` for an unlisted address. Only slot 1 uses the DTLS cookie listener. A peer with a different leaf from the same CA must fail while the active connection keeps passing DNS. The legitimate device reconnects from another address. Revocation must close that tunnel and block both addresses. Run the Linux `roaming` test in `make check` for cookie replay across addresses, ports and slots.

The standalone server reads root-owned state from `/var/lib/fortis/fortiswire` with `--gateway`. A separate `--manage` invocation accepts one operation from a trusted administrator on stdin. Restrict it to the issuer. The [Node OS operator guide](../../../node-os/docs/fortiswire-managed-gateway.md) in the sibling checkout covers permissions, firewall, forced commands and rollback. Never expose the disposable test modes as a service.

## Run

Start in the FortisWire checkout. Use a disposable Docker engine with Linux TUN and the cached lab builder from the [VPN lab](../README.md). The host needs Python 3.10+, OpenSSL, tar and Docker. For the last two commands, keep the Flutter checkout at `../vpn`, with desktop tooling and packages installed. On macOS open the normal preview once to create its sandbox if needed.

```sh
sh vpn/point/linux-test.sh
FW_FLUTTER_TEST=1 sh vpn/point/linux-test.sh
FW_FLUTTER_TEST=run sh vpn/point/linux-test.sh
```

Choose **Connect to peer** and wait for **Private route active**. Disconnect or quit to release it. The interactive lab containers expire after 30 minutes and each association lasts up to four minutes. Start the command again for a new lab. With no binary argument the script compiles against the builder's OpenSSL. To test the pinned package, append the path to its Linux `fortis-link` executable. Keep the matching `fortiswired` alongside it. Use [the package checks](../../docs/deployment/fortiswire.md) to validate its manifest first.

The automated checks verify the selected route, a private DNS A response for `fortis.test`, a random 256 KiB TCP echo, explicit disconnect, loss of the controller, reconnect and peer termination. They check that the transient TUN disappears and the client resolver file is unchanged. The DNS responder supplies one synthetic record with zero TTL. There is no recursive resolver, public egress or host DNS configuration.

## Native Linux server

The launcher starts [fortiswired](../src/fortiswired.cpp) in the server namespace. Its arguments are a literal local IPv4 address, an unprivileged UDP port and the allowed client IPv4 address. It requires the disposable lab marker and the files `server.key`, `server.pem`, `client.pem` and `ca.pem` in its working directory. The client may change source port between connections. Neither the address nor the source port is an identity.

The parent owns one slot. It binds one socket, filters the first datagram, connects the socket to that sender and creates an inactive interface. The child drops Linux capabilities before opening credentials or parsing DTLS. Only a valid protected acknowledgement after certificate and pin verification permits the supervisor to configure the private route. On worker exit the supervisor releases its descriptor and returns to listening. Termination requests a protected close and bounds the wait for child exit. The lab tests a mismatched pin followed by a valid connection on a different source port, plus disconnect and worker cleanup. The guest fixture also stops the server during a session.

Keep this listener inside the lab. It lacks stateless address validation, concurrent admission, isolation across tenants, production key management and continuous renewal. A packet matching the source filter can occupy the single slot during handshake. No device-wide internet service is installed.

## Trust and lifecycle

* [linux-test.sh](linux-test.sh) creates an internal bridge with no published ports. Each container gets a temporary role key, certificates and binary in tmpfs. The controller has namespace network administration and DNS bind privileges. The worker drops Linux capabilities and sets no-new-privileges. No container receives the Docker socket.
* [agent.py](agent.py) fixes the role, credentials, bind and peer IPv4 endpoints before accepting commands. The client listens in an owner-only directory. Anyone controlling that account or the Docker daemon is trusted. The [test relay](relay.py) proxies lifecycle bytes via Docker exec. Neither keys nor IP traffic cross this channel.
* Send ASCII C on a fresh Unix stream. After both pins, reciprocal approval and the encrypted DNS exchange, the agent sends T for a Linux TUN or D for the socket diagnostic. Send X to disconnect. The agent replies X after the worker exits. EOF also requests cleanup. Unexpected replies or EOF clear the UI's active state. The offline preview key policy has no authority here.
* Each worker inherits a nonblocking packet descriptor. The client transfers the final descriptor to its worker. The native server parent retains its own descriptor until the child exits. Exclusive, nonpersistent TUN creation prevents reuse of an existing interface. The Linux agent sets only the peer route. See the [control records and timing](../../docs/FortisWire.md#private-point-profile).

## Portable diagnostic

On macOS with the existing Node OpenSSL 3.5.10 build, run these from the FortisWire checkout.

```sh
sh vpn/point/build-mac.sh
FORTIS_LINK="$PWD/vpn/build/fortis-link" python3 -B vpn/point/test_agent.py
```

This uses a datagram socket pair in place of TUN. Tests cover malformed local commands, reconnect and rejection of a different certificate with the same approved name. It grants no route. All credentials here are disposable lab fixtures. Keep the controllers out of release images.

## Concurrent clients

Run from the FortisWire checkout on the same disposable Docker engine. The second command includes Flutter controller and dashboard tests.

```sh
FW_POOL_TEST=1 sh vpn/point/linux-test.sh
FW_POOL_TEST=1 FW_FLUTTER_TEST=1 sh vpn/point/linux-test.sh
```

The [pool test](pool-test.sh) starts two Linux clients on an internal bridge. The first keeps sending DNS requests during a rejected login on the other slot. Both clients must receive replies on their own interfaces. Disconnecting the first must leave the second running. The test reconnects the first, disconnects the second and checks the first again. Finally, it stops the server while both clients are active and checks all four TUN interfaces disappear.

### Provisioning and limits

The test invokes `fortiswired --pool LOCAL BASE_PORT CLIENT_IP ...`. There are 1 to 32 reservations. Entry number N starts at 1 and uses the following values.

| Resource | Assignment |
|---|---|
| UDP listener | BASE_PORT + N − 1, from 1024 through 65535 |
| Pinned certificate | `client-N.pem` from the server credential directory |
| Source filter | The corresponding CLIENT_IP argument. Multiple entries may share an outer IP |
| Server TUN | `fwpoint0` for entry 1, `fwpoint1` for entry 2, and so on |
| Inner address | 192.0.2.1 for entry 1 and 192.0.2.(N + 1) for subsequent entries |
| Inner peer | 192.0.2.2 |

The server checks for repeated pins and binds every listener before starting supervisors. The server also needs its own `server.pem`, `server.key` and `ca.pem`. Client credential filenames remain unchanged. Use `--pool` with the Linux client agent and set the peer port to the assigned listener. The client learns its address inside the encrypted session. No address or key is supplied by Flutter. The existing single-peer profile stays available without this option.

Reservations stay stable only while the ordered configuration stays fixed. Stop the pool before changing the list or rotating pins. The server creates one supervisor per entry and one additional worker per connecting or active peer. A worker exit releases only that peer's route. An unexpected supervisor exit stops the group. This bounded test design has no shared public listener, live enrollment or production revocation service. The capacity limit is a configuration bound. The integration suite exercises two concurrent devices.

## Separate internet test

Run `FW_FLUTTER_TEST=1 ../vpn/tool/fortiswire-internet.command` on Apple Silicon after preparing the [Node OS test root](../../../node-os/tools/fortiswire/README.md). Omit the variable to launch the interactive Debug app. This mode makes real public DNS queries through 1.1.1.1 and HTTPS requests to example.com. An outage of either dependency fails the test.

The launcher builds static binaries with the cached native build image and pinned OpenSSL archive. The client receives its own key, the CA and server certificate. The server receives its own key, the CA and client certificate. The control socket returns `E` after a successful Linux HTTPS check. A second Unix socket with suffix `.web` carries a single fixed-purpose TCP stream through the Linux TUN. Flutter performs TLS validation independently before showing success. Closing the control socket terminates the session. No host default route or resolver is changed. Automated runs also terminate the disposable gateway to exercise peer loss.

## Controlled loss and backpressure

Run `sh vpn/point/pressure-test.sh PATH_TO_LINUX_FORTIS_LINK` from Node with a Linux executable for the Docker host architecture. This is part of `vpn/qualify.sh`. The disposable container has only loopback and uses temporary test certificates. Two real point workers exchange DTLS using the same packet loop as the exit profile. The test uses a datagram socket pair for each adapter. It does not need TUN, network privileges or public endpoints.

The optional arguments after the executable select individual cases.

* `pressure` pauses reads from a small adapter queue for 400 ms, then verifies that data and a final marker arrive on the same session after packet drops.
* `loss` drops five small server controls while continuing to relay large test datagrams. A marker must arrive after eight seconds without a new handshake.
* `blackout` drops all server controls and continues to relay data. The association must still terminate near the six-second acknowledgement deadline.

These are fault-injection checks, not throughput measurements. They isolate queue and heartbeat behavior from Android scheduling, the emulator and the public network.

### Qualification observations, 13 December 2026

The previous ARM64 worker stopped at packet ten in the blocked-adapter test. When five consecutive controls were lost, its session expired after 2,999 data packets had arrived. In the updated static ARM64 and emulated x86-64 runs, both workers recovered on the original session after the blocked queue drained. Both delivered all 4,000 test data packets during the five-control loss run. With all server controls suppressed, they closed at 6.00 and 6.02 seconds respectively. Counts can vary with scheduling.

On the Android 35 ARM64 emulator and temporary London x86-64 gateway, the independent exit app passed five consecutive checks. The forced outage produced a timeout and the next successful exit check used the same Android interface. An additional post-recovery HTTPS request timed out on that run, without another gateway authentication. A fresh run with timing diagnostics passed the outage test and all five post-recovery checks on one association. The five elapsed times were 1,056, 3,170, 364, 495 and 1,673 ms. The slowest spent 3,063 ms reaching completion of connection setup with TLS. The emulator had a 3,072 kbit/s network cap and background traffic. These observations leave occasional slow HTTPS setup and the cause of the original uncontrolled timeout open for investigation.

### Shared gateway and handover

Set `FW_SHARED_GATEWAY=yes` for an isolated pooled or exit gateway. The [shared loop](../include/shared_gateway.hpp) uses one capability-restricted child and one privileged supervisor per pool. Each of at most 32 slots keeps its own allowed address, UDP port, certificate and TUN. The parent passes a newly activated adapter over a private Unix socket after admission. It does not parse DTLS. The child shares credentials and a 16 KiB scratch area, checks revocation every 200 ms and rotates through all slots. Dispatch handles one inbound record and up to four outbound packets per slot per pass, with one outbound packet on duplex readiness. There is no shared-port discovery. A worker failure affects its pool. The parent configures adapters serially. The child requests an adapter without blocking other devices and receives the descriptor through its poll loop. It allows one outstanding request per slot for up to two seconds. After timeout or revocation it drains and closes the late descriptor before reusing the slot. A stalled parent can still delay all new adapters. An existing session can renew on its own adapter.

Run these from Node with disposable Docker networks.

```sh
FW_STALL_TEST=1 FW_SHARED_GATEWAY=yes FW_POOL_TEST=1 sh vpn/point/linux-test.sh
FW_SHARED_GATEWAY=yes FW_DUAL_TEST=1 sh vpn/point/linux-test.sh
```

The first check stops the privileged broker while a second client joins, requires the first client to keep receiving DNS replies and verifies late descriptor cleanup. It also keeps the same TCP stream across a rejected pin and two valid replacements while another device is connected. The ordinary shared pool test also uses [failure injection](pool_failure.py) to stop the worker and the privileged parent in separate trials. Both clients must lose their control connection and release their routes. The harness checks that the daemon tree has stopped and its UDP ports and TUNs are released. It writes a suspension marker during downtime, restarts the gateway on the same ports, verifies denial for the suspended device and checks DNS for the other device. After removing the marker, both devices must authenticate and exchange DNS. The harness explicitly restarts the service. A production watchdog and service availability during a crash remain separate concerns.

The second checks IPv6 full-MTU UDP, 128 KiB of TCP and removal of the client interface. Use the Node OS routed check for a separate IPv6 backend. Both profiles remain lab-only. Existing nonpooled clients and the original process-per-device pool remain available.

### Direct Linux desktop control

Use the sibling Node OS `FW_DESKTOP_TEST=yes` fixture for this path. The privileged isolated client uses `--desktop-uid UID --internet --tun --control /run/fortiswire/control`. It requires Linux, a positive numeric user ID and a root-owned directory of mode 0711 at the exact path. The agent creates a socket of mode 0600 owned by that user and independently checks SO_PEERCRED on accept. There is no TCP control service.

The desktop sends ASCII L. An L reply means pinned admission, route configuration and the agent's HTTPS check all succeeded. The Flutter client then checks HTTPS separately. A diagnostic C command cannot acquire the desktop route. X requests teardown, acknowledged with X after the worker exits. Closing the channel releases the link. The protocol carries no address, path, flags or credentials. The namespace has a directly connected gateway and no other internet route. It is unsuitable for switching the default route on an existing desktop.

### Repeated admission on the shared daemon

From Node run `FW_SHARED_GATEWAY=yes FW_POOL_TEST=1 FW_CHURN_TEST=1 sh vpn/point/linux-test.sh`. The test keeps one pinned device making DNS requests while a second device creates 32 new authenticated sessions, alternating explicit disconnect and disappearance of its control client. Each cycle requires a distinct client TUN and verified DNS. The server test checks both daemon process IDs and open descriptor counts before and after the sequence. A successful run does not measure sustained throughput, peak memory, or maximum concurrent users. This exercises the actual gateway. The separate `sh vpn/lab.sh churn` fixture uses in-process sessions.

### Exercising all reserved slots

Run `FW_SHARED_GATEWAY=yes FW_CAPACITY_TEST=1 sh vpn/point/linux-test.sh` for the full 32-slot check. The harness creates 32 disposable P-256 signing keys and pins, one isolated Linux client namespace and one gateway namespace. Client workers share the same allowed outer address and use separate ports and datagram adapters. The shared server creates 32 actual TUN interfaces. Each client checks its assigned slot before granting. All 32 must be ready before the first round of DNS. In each of 16 rounds, every slot issues a query before the clients validate all replies. The responder checks the source address against the slot-specific source port. The test requires all 32 server interfaces to disappear after client teardown.

This checks simultaneous admission and delivery at the current reservation limit. The client adapters are socket pairs, so this test does not model the routing tables of 32 separate devices. It supplies no bandwidth or connection-rate guarantee. The smaller two-device fixture tests real TUNs on both sides.

## Stage 2.9 — Live capacity and drain tests

The managed supervisor owns the limit across all packet workers. The
[policy](../include/capacity_policy.hpp) computes the remaining capacity.
The [Linux implementation](../include/gateway_capacity.hpp) counts open
server interfaces, serializes policy changes and hands the result to the
[supervisor](../include/shared_gateway.hpp). No new network management
port is opened. See the sibling Node OS checkout at
`docs/fortiswire-managed-gateway.md` for the operator commands.

Run the following from the FortisWire root with Docker, Linux TUN, the
local test images and OpenSSL 3. Use a fresh shell. Set
`FW_NATIVE_CONTROLLER` to the absolute path of a matching static Linux
Node OS controller to exercise the installed CLI wrappers. With it unset,
tests call the same gateway command directly.

```sh
set -eu
work=$(mktemp -d)
for profile in standard large; do
  flags="-Iinclude -Ibench -Itests"
  if test "$profile" = large; then flags="$flags -DFW_LAB_MAX_DEVICES=128"; fi
  docker run --rm --network none --cap-drop ALL --user "$(id -u):$(id -g)" \
    -v "$PWD/vpn:/lab:ro" -v "$work:/out" -w /lab fw-core:local \
    make -j2 OUT="/out/$profile" CPPFLAGS="$flags" \
    LDLIBS="-static -lssl -lcrypto -ldl" fortis-link fortiswired
done
sh vpn/point/capacity-profiles.sh "$work/standard/fortiswired" "$work/large/fortiswired"
export FW_SHARED_GATEWAY=yes FW_MANAGED_TEST=1
FW_POOL_TEST=1 sh vpn/point/linux-test.sh "$work/standard/fortis-link"
FW_PAID_TEST=1 FW_POOL_TEST=1 sh vpn/point/linux-test.sh "$work/standard/fortis-link"
for n in 32 48 64 96 128; do
  profile=large
  if test "$n" = 32; then profile=standard; fi
  FW_CAPACITY_TEST=1 FW_TEST_SLOTS="$n" sh vpn/point/linux-test.sh "$work/$profile/fortis-link"
done
```

Each profile starts at 32 and provisions a private pool of pinned devices.
The test raises the limit to the pool size, verifies eight DNS exchanges
per device, halves the limit and drains the gateway. Every device must
complete eight more exchanges. After disconnect, both the kernel and the
CLI must report zero open customer tunnels. Resume restores the reduced
limit. At 32 the harness also races 32 authenticated requests for seven
places and checks concurrent writes, invalid commands and unsafe files.

The two-device test exercises fresh tunnel denial, same-tunnel handover
during drain, revocation, crash recovery and resume. The paid test checks
signed snapshots and revocation separately. The profile test runs with
loopback only and checks monitor accounting without a live monitor.

Only disposable private gateways can start above 32. Never distribute the
large build. These tests provide functional evidence for Linux TUNs.
They do not qualify larger public exits, mobile clients or paid capacity.

### Stage 3.3 conditional capacity changes

The automatic controller uses `fortiswired --capacity resize REVISION OLD NEW` on a qualified gateway. Under the existing admission lock, the command compares the revision and old limit, rejects drains and accepts adjacent 16-channel changes between 32 and 256 within the provisioned count. For example, `--capacity resize 7 32 48` succeeds only if revision 7 still describes a running, undrained 32 limit with at least 48 provisioned slots. A repeated command fails. An unexpanded 32-slot profile stays at 32. No additional network endpoint is involved.

The manual CLI remains independent. To test real conditional growth at 16 and 24 live TUNs, run `sh tools/qualify-channels.sh` in the matching account-page checkout. That harness owns the isolated test inputs. The [Stage 3.3 guide](../../../account-page/docs/stage-3.3.md) describes timers, operator precedence, paired reversals, lab-only flags and the production release boundary.

### Stage 3.5 coordinated gateway recovery

A restarted product supervisor remembers its disk revision. A newer signed checkpoint must arrive before product admission resumes. Do not remove the checkpoint to speed up recovery. In the sibling account-page checkout run `FW_FAILOVER_TEST=1 FW_PUBLISHER_EXPIRY=1 sh tools/qualify-mixed.sh`. The [rolling test](failover.sh) starts two isolated Linux supervisors. It uses two disposable clients and real TUN interfaces. B starts with an empty signed grant list and must refuse a valid free ticket. A carries paid and free traffic. After B receives the IDs, stop A and send the same clients to B. Reboot A, check disk and replay rejection, give it a fresh list and stop B. Reuse the original tickets on A. Reboot B, withdraw the free ID on both and check both paths with the paid and free tickets. After 65 seconds of publication silence, verify that an already admitted paid stream on A still carries traffic while B refuses a new connection with the same ticket. Restore publication with a newer revision.

Set `FW_FULL_GRACE_TEST=1` together with both flags above to exercise the real ten-minute cutoff. This fixture requests adaptive transport because the normal four-minute session expires first. The grace policy never overrides transport expiry. It checks an active stream at snapshot age 580 seconds, retirement at age 600 seconds within polling tolerance and fresh recovery. Only established coordinated product associations with a listed ID and unexpired credential can continue. An explicit withdrawal ends coverage immediately upon installation. A silent publisher can delay enforcement of a cancellation until the earlier of credential expiry and ten minutes from the last signed issue time. No new admission, replacement or restart inherits this allowance.

The harness moves clients explicitly. Each printed duration includes the stop command, process checks, scripted client startup and two counter reads 600 ms apart. The Docker network has no public exit. Use the [Stage 3.5 qualification guide](../../../account-page/docs/stage-3.5.md) for the separate phone and internet checks.

### Manual stress runs with 200–300 users

Use the [stress test guide](stress.md) to start multiple isolated managed gateways,
add real tunnel clients while raising the slot limit, and verify graceful draining.
The load generator runs only on explicit invocation. Normal test discovery runs
only the fast driver checks in `test_stress.py`.

## Stage 3.7 product gateway

The root-owned file `app-channels.v1` in the managed gateway registry
contains a single decimal number followed by a newline. Supported ceilings
range from 32 through 256 in steps of 16. A new expanded product profile
starts at 64 when possible. Existing `capacity.v1` state takes precedence.
Omitting the provisioning file preserves the original profile. The 32
listeners and device certificate pins stay in place. The extra channels
exist only for coordinated product devices. Enable them only after preparing
the host's forwarding rules for the entire profile.

For example, two clients can both use listener 9 yet receive separate local
interfaces. The authenticated client still sees its original wire address.
The gateway rewrites the address and updates IPv4 and TCP/UDP checksums in
both directions. Physical slot 128 maps to 192.0.2.129, slot 129 to
198.51.100.1 and slot 256 to 198.51.100.128. The internal descriptor message
uses 16 bits so slot 256 cannot wrap to zero. Slot 32 stays reserved.
Overflow interfaces never own a public socket or an independent pin.

A complete grant list can contain two IDs per device during handover. Large
lists use an FWP1 envelope of up to eight individually authenticated pages.
Each page binds its index, page count and the same full-body digest. The
gateway verifies the audience, issue time, every signature and the complete
body before replacing state. No prefix can authorize a subset of the list.
The verification limit for each token stays at 4096 bytes.

See the [paired controller guide](../../../account-page/docs/stage-3.7.md)
for the failover tests, rollout and rollback. The pin-only stress harness
and the expanded product test exercise different admission paths.
