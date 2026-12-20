# Headless FortisWire on Linux

This local IPv4 lab connects a workload through an encrypted tunnel without installing a host VPN. The owner approves the workload in the local account portal. Only the controller has VPN credentials. A compromised workload must have no other way to reach a network.

```mermaid
flowchart LR
    Owner -->|Passkey and limits| Account
    CLI -->|Signed challenge| Account
    Account -->|60 second maximum lease| CLI
    CLI -->|Private command pipe| Controller
    subgraph Dedicated network namespace
        Workload --> TUN
    end
    TUN <-->|Single descriptor| Controller
    Controller <-->|Metered IP packets| Worker
    Worker <-->|Pinned encrypted transport| Gateway
    Gateway --> Echo[Local UDP echo]
```

## Local reproduction

Keep the FortisAuth, FortisWire and account-page checkouts beside one another. Build the [FortisAuth CLI](https://github.com/FortisNet/fortisauth/blob/main/docs/agents.md) and install account-page test dependencies first. Use a locally cached Linux image with a C++23 compiler, Make, Python 3, OpenSSL 3 development files and glibc with close_range. The host needs Docker with TUN support, Python 3, Node and OpenSSL. Set FW_AGENT_IMAGE to the local image name if it differs from fw-adaptive-builder. The harness disables pulls and container networking. Run without Python optimization so assertions remain enabled.

```sh
# From the FortisWire checkout
python3 -B vpn/tests/agent_lab.py
FW_AGENT_SANITIZE=1 python3 -B vpn/tests/agent_lab.py

# Include real loopback account issuance, a virtual passkey and the CLI
export FORTISAUTH_AGENT_CLI="$PWD/../fortisauth/build-agent/fortisauth-agent"
export FORTISWIRE_AGENT_RENEWAL=1
export FORTISWIRE_AGENT_LAB="$PWD/vpn/tests/agent_lab.py"
(cd ../account-page && npm test)
```

The first command runs two independent containers per agent. Each pair gets its own Unix socket volume and temporary credentials. Two agents run concurrently. The fixture returns each UDP payload from inside the local gateway. No public destination receives packets. The checks cover byte accounting, explicit disconnect, expiry, byte exhaustion, a wrong-country lease and absent IPv6 egress. The sanitizer variant compiles the controller, helper, gateway and meter test with AddressSanitizer and UndefinedBehaviorSanitizer. The account test exercises a full 60-second lease and renewal with a local policy, CLI, account issuer and database. Omit the renewal variable for the shorter connection test.

The outage tests pause or terminate a disposable fixture process. Each measurement runs from the injected fault to the first matching application echo, including the time to begin probing. The workload retries with a 25 ms timeout. Both containers share the VM monotonic clock. After recovery the lab pauses the second gateway and verifies the reverse path. DNS resolution must work before the outage and after each promotion. The synthetic issuer dates requests one second before issue to tolerate small VM clock differences. The full account test uses unmodified issuance times and checks the first successful renewal by sending another packet after the original deadline.

## Supervisor contract

Build both C++23 programs with `make -C vpn agent`. The trusted supervisor must supply the following boundaries. The example in [agent_netns.py](../vpn/tests/agent_netns.py) is a test harness.

1. Create a fresh network namespace for every workload with networking disabled. Give it a private filesystem, PID namespace, clean environment and private standard streams. Never mount host credentials, the Docker socket or another workload's bus. Keep controller credentials on a separate filesystem.
2. Listen once on a private /bus/tun Unix socket. In the workload container only, run `fortiswire-isolate TUN_IPV4 /absolute/workload [args...]` with /dev/net/tun and only NET_ADMIN, SETUID and SETGID. Never run this helper in the host namespace. It refuses active non-loopback interfaces, creates an exclusive 1420-byte TUN, sets a /32 and the private default route, and passes the descriptor using SCM_RIGHTS. It drops groups and switches to UID and GID 65534 with no new privileges before exec. Bind the supplied IPv4 address to the expected gateway slot.
3. The supervisor receives one descriptor, closes the listener and unlinks the socket. In a trusted credential directory containing the worker's client certificate, client key, CA and pinned server certificate, launch `fortiswire-agent ISSUER_HEX ID_HEX COUNTRY GATEWAY_IPV4 PORT SLOT [SECOND_IPV4 PORT] [--renew] [--products PRODUCT_ISSUER_HEX DEVICE_DIGEST]`. Use no container capabilities. Provide the nonblocking TUN on descriptor 3 and a one-line product admission token through a private pipe on descriptor 4. Keep descriptors 5 and 6 only for the selected renewal options. Close all other inherited descriptors. The trusted supervisor selects the gateway, pin and country together. A country string alone provides no geographic proof.
4. Read the initial challenge from stdout and return a v2 FortisAuth connect JWT on stdin within 15 seconds. The worker verifies the pinned gateway and confirms its slot. Wait for JSON state connected before releasing application requests. Do not log credentials. The controller cannot turn an agent lease alone into a product entitlement.
5. Send vpn.status or vpn.disconnect on its own line. Answer the resulting challenge with a matching v1 decision within ten seconds. Status returns cumulative admitted bytes in each direction, drops and remaining bytes. Close stdin to stop unconditionally. Process errors are terminal. Destroy the workload and namespace on exit.

## Limits and qualification

One token bucket covers both directions. Its burst holds 100 ms of traffic or at least 1,500 bytes. The controller drops over-rate packets. It counts admitted inner IP bytes before delivery, including any later queue drops. It excludes encryption overhead, retransmissions below the tunnel and IPv6 discovery. The account reserves one slot until expiry. Starting or extending the lease spends one simulated credit even on early disconnect. No real purchases occur.

## Automatic renewal

The trusted supervisor connects controller descriptor 5 to a private duplex Unix stream. Connect its other end to both standard input and output of `fortisauth-agent renew GB ISSUER_HEX PORT`. Supply the signer its own key-service pipe on descriptor 3. Pass `--renew` to the controller. Keep this channel separate from the workload and control streams. Without the flag a single lease ends at expiry.

```mermaid
sequenceDiagram
    participant C as Controller
    participant S as FortisAuth CLI
    participant A as Account
    C->>S: Previous challenge and fresh challenge
    S->>A: Signed renewal request
    A->>A: Verify grant, coverage, budget and current slot
    A-->>S: Signed v3 extension
    S-->>C: Verified JWT
    C->>C: Check signature and both challenges
    C->>C: Apply new limits at the original deadline
```

The controller asks once when one third of the remaining admission lifetime is left, capped at ten seconds before expiry. It continues forwarding under the current budget during the exchange. A missing or invalid reply leaves the original expiry intact. A staged renewal does not rescue an exhausted quota. The next interval receives its own quota and rate with cumulative counters preserved. A 60-second lease normally renews every 50 seconds. There is no automatic increase in the approved spending limit.

## Standby and recovery

With two endpoints, provide two admission tokens on descriptor 4, one per line in endpoint order. Place the second worker's credentials and pin in the trusted standby/ subdirectory. The supervisor must approve both gateways for the same region, device and inner IPv4 slot. Each worker performs its own admission. Only one worker receives application packets. The standby's incoming packets are discarded.

A transport failure permits immediate promotion. Silent failure requires more than 1,550 ms since the active worker's last advancing authenticated acknowledgement and a spare admitted or acknowledged within 1,400 ms. Authenticated replies delivered within 700 ms defer a silent switch while the acknowledgement is at most 4.5 seconds old. This avoids promoting a spare just because a heartbeat was lost during a working transfer. Without a fresh spare a hard failure ends the tunnel. A surviving worker can return to standby after fresh acknowledgements. A stopped worker is rebuilt with a bounded retry delay of 2–30 seconds while its peer carries traffic. Status includes standby readiness, switch count and applied renewal count. Switching preserves the byte budget. Existing TCP connections can break when the external address changes.

## Managed DNS

Set FORTISWIRE_AGENT_DNS to the same IPv4 resolver in both containers. Mount a private read-only /etc/resolv.conf containing just `nameserver RESOLVER_IP` inside the workload. The helper checks the file before exec. The controller filters classic UDP and TCP DNS on port 53 in both directions and rejects fragmented IPv4 and IP options in this profile. The fixture answers agent.test locally and verifies an alternate resolver cannot answer. No DNS configuration is installed on the host. The filter does not identify application-level encrypted DNS. An unset variable leaves resolver policy to the supervisor.

## Long-running jobs

Three independent decisions govern forwarding. Each has its own deadline.

| Decision | How it is refreshed | Status |
| --- | --- | --- |
| May the workload use the tunnel? | `--renew` supplies a signed successor lease over descriptor 5, subject to the owner's limits. | `renewals` counts applied successors. |
| May this device use the VPN? | `--products PRODUCT_ISSUER_HEX DEVICE_DIGEST` obtains a fresh signed VPN JWT and a certificate for the same device over descriptor 6. | `productGeneration` reports the active worker's generation, starting at 1 or 0 without the broker. |
| Are the traffic keys still usable? | The worker requests a fresh handshake before its session budget runs out. Session rotation runs independently of both options. | `rotations` counts admitted replacement workers across both endpoints. A gateway promotion increments `switches` separately. |

For a long job enable both options. Provision the product issuer's verification key and expected device digest independently of the renewal channel. For two gateways write the same initial device grant twice on descriptor 4 and provision matching client keys in both credential directories. Each endpoint retains its own gateway pin.

```mermaid
sequenceDiagram
    participant C as Controller
    participant B as Trusted local broker
    participant A as Account API
    participant G as Pinned gateway
    C->>B: Current product ID
    B->>A: Device-signed renewal request
    A-->>B: Successor JWT and certificate
    B-->>C: Credential pair
    C->>C: Verify issuer, device, expiry and profile
    loop Active then standby, one candidate at a time
        C->>G: New authenticated session
        G-->>C: Confirm slot and readiness
        C->>C: Swap worker and retire old session
    end
```

The broker uses a private connected Unix stream. Requests contain a 32-character lowercase hexadecimal parent ID followed by LF. Replies contain the JWT, one space, the DER certificate encoded as unpadded base64url and LF, at most 5,000 bytes in total. A temporary failure can return `retry` followed by LF. The controller retries after three seconds. It starts renewal with one third of the original remaining lifetime left, capped at 270 seconds. A missing response after 12 seconds, a malformed reply or a denied request ends renewal on that channel. The current grant keeps its original deadline. The controller checks both wall and monotonic time and stops forwarding when authorization expires.

The current session carries packets while the replacement authenticates. The controller checks the expected slot, negotiated suite and readiness before switching descriptors. A failed handshake can be retried while the old session remains usable. The same TUN, byte meter and workload lease survive replacement. Queued datagrams can still be lost. The controller never renews an owner's sign-in session or replaces the device private key.

## Local qualification

From the vpn directory, use the same offline prerequisites as the basic lab.

```sh
python3 -B tests/agent_lab.py --soak
python3 -B tests/agent_lab.py --deny
FW_SOAK_SECONDS=180 FW_AGENT_AEGIS=/absolute/path/to/libaegis python3 -B tests/agent_lab.py --products
FW_SOAK_SECONDS=100 FW_AGENT_CUTOVER=1 python3 -B tests/agent_lab.py --products
```

The workload sends a random 100-byte UDP echo roughly every 50 ms. A seeded proxy impairs encrypted traffic independently in each direction, including handshakes. Round-trip times include only returned probes. The longest gap includes the edges of the test. A reply still in flight at the end counts as missing. The gateway fixture starts a separate association per source port. The product fixture uses a disposable P-256 key and short-lived grants. These tests do not exercise a shared production slot allocator or a hardware signer.

For the combined failure case run the following command. Set FW_AGENT_AEGIS to the libaegis source root containing src/include. The lab requires the AEGIS loopback suite in this build. A managed agent uses a separate build with AEGIS_DIR and without AGENT_LOOPBACK.

```sh
FW_AGENT_RETRY=1 FW_AGENT_CUTOVER=1 FW_SOAK_SECONDS=245 \
  FW_AGENT_AEGIS=/path/to/libaegis python3 -B tests/agent_lab.py --products
```

The harness asks the controller to retry the first renewal, checks the parent ID is unchanged, then pauses the primary proxy for two seconds as it delivers the successor. The test requires one promotion, continued traffic and a gap below two seconds. The denial suite covers a forged JWT, a different device key, a replay and a silent broker. Each case must block the workload by expiry.

### Observations from the isolated Linux lab

The first five-minute run counted 0, 3 and 20 gateway changes in the clean, moderate and heavy profiles. With the data-path check those totals fell to 0, 0 and 1. These counts include startup. The final run records the initial gateway separately because a slow primary handshake can cause the standby to win admission before the workload sends its first packet.

| Per-direction loss and uniform delay | Duration | Echoes received / sent | p95 RTT | Longest reply gap | Promotions after startup |
| --- | ---: | ---: | ---: | ---: | ---: |
| Clean | 300 s | 5,851 / 5,851 | 1 ms | 68 ms | 0 |
| 2%, 10–80 ms | 300 s | 5,618 / 5,853 | 143 ms | 203 ms | 0 |
| 5%, 40–250 ms | 300 s | 5,271 / 5,852 | 438 ms | 382 ms | 0 |
| AEGIS-128L, 1%, 5–35 ms | 180 s | 3,437 / 3,516 | 65 ms | 232 ms | 0 |
| AEGIS-128L, 1%, 5–35 ms, retry and outage | 245 s | 4,648 / 4,785 | 65 ms | 1,302 ms | 1 |

Each five-minute profile renewed six workload leases and replaced two sessions using the normal worker timer. The heavy profile started on the secondary. The two AEGIS runs used accelerated 30-second product lifetimes. They renewed the product 9 and 12 times, replacing 18 and 24 sessions respectively. All five runs ended connected with a ready standby. The largest reply gap is an application observation, not a bound on failover time.

## Release boundary

These measurements cover a local IPv4 userspace controller. Before rollout, validate overlapping admission and withdrawal on a shared gateway, long-duration resource use, protected key storage, broker restart and revocation during cutover. The supervisor still provisions credentials, selects gateways and enforces namespace isolation. No live infrastructure was involved.
