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

# Include real loopback account issuance, a virtual passkey and the CLI
export FORTISAUTH_AGENT_CLI="$PWD/../fortisauth/build-agent/fortisauth-agent"
export FORTISWIRE_AGENT_LAB="$PWD/vpn/tests/agent_lab.py"
(cd ../account-page && npm test)
```

The first command runs two independent containers per agent. Each pair gets its own Unix socket volume and temporary credentials. Two agents run concurrently. The fixture returns each UDP payload from inside the local gateway. No public destination receives packets. The checks cover byte accounting, explicit disconnect, expiry, byte exhaustion, a wrong-country lease and absent IPv6 egress. The second command exercises one full connection with a local policy, account issuer and database.

## Supervisor contract

Build both C++23 programs with `make -C vpn agent`. The trusted supervisor must supply the following boundaries. The example in [agent_netns.py](../vpn/tests/agent_netns.py) is a test harness.

1. Create a fresh network namespace for every workload with networking disabled. Give it a private filesystem, PID namespace, clean environment and private standard streams. Never mount host credentials, the Docker socket or another workload's bus. Keep controller credentials on a separate filesystem.
2. Listen once on a private /bus/tun Unix socket. In the workload container only, run `fortiswire-isolate TUN_IPV4 /absolute/workload [args...]` with /dev/net/tun and only NET_ADMIN, SETUID and SETGID. Never run this helper in the host namespace. It refuses active non-loopback interfaces, creates an exclusive 1420-byte TUN, sets a /32 and the private default route, and passes the descriptor using SCM_RIGHTS. It drops groups and switches to UID and GID 65534 with no new privileges before exec. Bind the supplied IPv4 address to the expected gateway slot.
3. The supervisor receives one descriptor, closes the listener and unlinks the socket. In a trusted credential directory containing the worker's client certificate, client key, CA and pinned server certificate, launch `fortiswire-agent ISSUER_HEX ID_HEX COUNTRY GATEWAY_IPV4 PORT SLOT`. Use no container capabilities. Provide the nonblocking TUN on descriptor 3 and a one-line product admission token through a private pipe on descriptor 4. Close all other inherited descriptors. The trusted supervisor selects the gateway, pin and country together. A country string alone provides no geographic proof.
4. Read the initial challenge from stdout and return a v2 FortisAuth connect JWT on stdin within 15 seconds. The worker verifies the pinned gateway and confirms its slot. Wait for JSON state connected before releasing application requests. Do not log credentials. The controller cannot turn an agent lease alone into a product entitlement.
5. Send vpn.status or vpn.disconnect on its own line. Answer the resulting challenge with a matching v1 decision within ten seconds. Status returns cumulative admitted bytes in each direction, drops and remaining bytes. Close stdin to stop unconditionally. Process errors are terminal. Destroy the workload and namespace on exit.

## Limits and qualification

One token bucket covers both directions. Its burst holds 100 ms of traffic or at least 1,500 bytes. The controller drops over-rate packets. It counts admitted inner IP bytes before delivery, including any later queue drops. It excludes encryption overhead, retransmissions below the tunnel and IPv6 discovery. The account reserves one simulated credit and one slot until expiry, even after an early disconnect. No real purchases occur.

A lease lasts at most one minute. This client ends the session at expiry and has no automatic renewal, standby gateway or managed DNS yet. It depends on the supervisor for trusted network isolation and credential provisioning. It uses the standalone userspace worker. The local fixture provides no evidence about public internet routing, kernel throughput, mobile battery use, physical secure hardware or London failover. Keep it disabled for public workloads pending those checks and review of the isolation boundary.
