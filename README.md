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

When records are already waiting, the client and the gateway now read up to four of them per wakeup instead of one. The old loop made three system calls for every received packet, and the first of them only asked whether data was ready. On a gateway with 32 device slots that one question cost about a third of the time spent on each received record.

| Measured on one ARM64 laptop, both ends on the same machine | Change with a budget of four |
|---|---|
| Uploads through the kernel driver, 32 slots | **+48% to +89% throughput**, 26% to 46% less CPU per byte |
| Uploads through the kernel driver, one slot | +21% to +31% throughput, 10% to 25% less CPU per byte |
| Client loop when the client is the slowest stage | +34% to +40% throughput, 26% to 29% less CPU per byte |
| Downloads, gateway side | no measurable change |

The loop never waits for more data, so a single packet is handled as before. Nothing on the wire changed, and old and new peers interoperate. Set `FW_RECEIVE_BURST=1` on the gateway, or `Supervisor::receive_burst = 1` in a client, to restore one record per wakeup. Phones, real networks, x86-64 gateways and battery use have not been measured.

The [receive drain guide](docs/receive-drain.md) explains the change step by step for readers new to networking. The raw data and methods are in the [client loop study](docs/benchmarks/path-drain/README.md) and the [kernel gateway study](docs/benchmarks/gateway-drain/README.md).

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
