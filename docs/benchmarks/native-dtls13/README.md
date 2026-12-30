# Managed DTLS 1.3

Managed IPv4 and dual-stack gateways and clients use OpenSSL 4.1.1 in userspace. Both protocol bounds are DTLS 1.3. There is no downgrade on a failed handshake. Legacy test profiles remain separate. Update peers together before routing users to this build. Node OS package pins and deployed images are unchanged.

The gateway validates the return address with a cookie bound to the address, port, slot and time period. A listener processes one datagram per dispatch so that a second client can also make progress. Each slot allows four pending handshakes with a ten second lifetime. The peers authenticate certificates, verify the negotiated profile and derive managed record keys. The kernel data path is unchanged.

## Regression checks

From the FortisWire root on Linux, after preparing the OpenSSL and AEGIS build directories as in [gateway CI](../../../.github/workflows/gateway.yml), run

```sh
make -C vpn -j3 AEGIS_DIR="$PWD/build/aegis" \
  CPPFLAGS="-I$PWD/build/openssl/include" \
  LDLIBS="-static -L$PWD/build/openssl -lssl -lcrypto" \
  check-native fortis-link fortiswired
```

The tests cover managed encrypted records, peer pins, incompatible profiles, legacy rejection and roaming cookies. Use the full CI command for device authentication builds.

## Local comparison

Each row in [candidate.csv](candidate.csv) and [reference.csv](reference.csv) contains protocol, negotiated cipher, handshake milliseconds and combined application payload megabits per second. Two batches of twelve fresh connections per library ran in candidate, reference, reference, candidate order under Linux amd64 emulation on Apple Silicon. The temporary reference library was used only for comparison and removed. Its CSV is historical evidence.

| Measurement | OpenSSL | Reference |
|---|---:|---:|
| Median handshake | 1.89 ms | 7.91 ms |
| Slowest handshake | 37.97 ms | 31.26 ms |
| Median raw DTLS payload | 2,338 Mbps | 516 Mbps |
| Verified messages | 240,000 | 240,000 |

Both used temporary P-256 credentials with mutual authentication and AES-256-GCM. The candidate explicitly selects P-256 for key agreement. The reference used its default group policy. Thread startup is timed, context setup is excluded. Each pair alternates 5,000 messages of 1,000 bytes in each direction over local UDP and checks every payload. Build flags and hardware acceleration can differ.

The candidate had a lower median and a slower worst observation. This short run cannot establish better reliability. Raw DTLS application payload speed does not predict VPN throughput because the managed VPN uses a separate record path. Repeat on physical clients and gateways under sustained traffic, loss, restarts and roaming before rollout.

To repeat one candidate batch in a disposable directory, use

```sh
set -eu
root=$PWD
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
c++ -O2 -std=c++20 -pthread -Ivpn/include -Ibuild/openssl/include \
  vpn/bench/native_dtls.cpp -Lbuild/openssl -lssl -lcrypto -o "$tmp/bench"
(cd "$tmp" && sh "$root/vpn/tests/credentials.sh" && ./bench)
```
