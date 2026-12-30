# Transport feasibility lab

Branch `research/stage-321-transports` is isolated from shipping code. No service listens beyond localhost. No account data, gateway approval key or production CA is required. All results concern the pinned examples on the development host. There is no benchmark ranking here.

## Reproduce

Use a disposable environment with Python 3.14, OpenSSL, a C toolchain, autotools and make. From the worktree root run

```sh
mkdir -p build/321
python3 -m venv build/321/env
build/321/env/bin/pip install noiseprotocol==0.3.1 aioquic==1.10.0
git clone --depth 1 --branch v5.9.6-stable https://github.com/wolfSSL/wolfssl.git build/321/wolf
(
 cd build/321/wolf
 test "$(git rev-parse HEAD)" = e45c9bb894c69176b7c1b8c45aa04fbe258a3370
 ./autogen.sh
 ./configure --enable-dtls --enable-dtls13 --enable-tls13 --enable-keygen --disable-shared --disable-crypttests
 make -j6
)
build/321/env/bin/python research/321/evaluate.py
```

The wolfSSL build above deliberately compiles example applications for evaluation. It does not qualify wolfSSL's full test suite or constitute a release configuration. The examples use the upstream public test identities. Never install them on a gateway.

## Findings

| Path | Executed | Still required |
| --- | --- | --- |
| wolfSSL DTLS 1.3 | Client and server examples exchanged application data, both reported DTLSv1.3. Client certificate checking remained enabled. | FortisNet device identity callbacks, trust policy, pin validation, account admission, timers, interoperability, mobile builds and license review |
| Noise XX | Three library handshake messages and encrypted request and response with ephemeral test identities | Identity verification against the FortisNet registry, session management, unreliable delivery and mobile keystore integration |
| QUIC DATAGRAM | Verified the temporary localhost certificate and echoed 100 separate 1,000-byte datagrams across a key update request | Mutual client identity, peer migration on physical networks, loss, fairness, CPU, MTU and kernel integration |

The Python QUIC adapter uses aioquic's private connection attribute in this disposable harness. It checks delivery across the request, without validating changed traffic secrets. The Noise fixture does not establish trust in a real account. Neither example carries a production VPN packet.

## Architecture decision

Keep account entitlement and gateway admission independent of the transport adapter. The app first authorizes its device, then presents its existing admission to the gateway. A transport reports readiness only after verification. A candidate never supersedes the incumbent until admission and readiness have both succeeded. Expiry and revocation apply throughout. Keep 0-RTT disabled for access-changing operations.

Start with [wolfSSL](https://www.wolfssl.com/documentation/manuals/wolfssl/appendix04.html) and [DTLS 1.3](https://www.rfc-editor.org/rfc/rfc9147.html) in a separate interoperability test target. A standard DTLS record path could delegate more maintenance to the library. The separately exported FortisWire data channel is outside standard DTLS KeyUpdate. Do not assume a control handshake upgrade changes that lifetime. Compare a full native record path against today's measured baseline before deciding.

[Noise](https://noiseprotocol.org/noise.html) could simplify the handshake only after accounting for provisioning, peer authorization and transport responsibilities. [QUIC DATAGRAM](https://www.rfc-editor.org/rfc/rfc9221.html) offers a potential reduction in custom mobility code. Measure connection migration, congestion response and nested TCP goodput before considering it for mobile. Preserve the existing transport as the rollback target. No automatic downgrade after verification failure.

## London comparison with the gateway lab certificate format

The paired test in wolf_pair.cpp uses the same disposable P-256 client.test and server.test identities as the managed gateway fixture. Build wolfSSL at the revision above in an isolated Linux environment. For this test use a clean generated configure tree, a static library and these options.

```sh
./configure --enable-dtls --enable-dtls13 --enable-tls13 --disable-shared --disable-examples --disable-crypttests --disable-dependency-tracking
make -j6 src/libwolfssl.la
g++ -static -std=c++20 -O3 -I. /research/wolf_pair.cpp src/.libs/libwolfssl.a -pthread -o /tmp/wolfpair
```

Run the executable as an ordinary user from a private temporary directory populated by the FortisWire vpn/tests/credentials.sh fixture. Only the public CA and the two test leaf certificate/key pairs are needed. Never copy a CA private key. No listener uses an external IP address. A 30-second alarm bounds a failed run.

Each pair uses fresh contexts, loopback UDP sockets, peer certificate validation and expected names. Six pairs alternate which version runs first. Handshake timing starts after constructing the contexts and sockets, includes thread startup and ends when both peers finish. Each run then exchanges 5,000 pairs of 1,000-byte messages with exact payload checks. Throughput combines both directions in sequence. Output columns are negotiated protocol, cipher, handshake milliseconds and payload Mbps.

This is same-library interoperability with the managed fixture certificate format. Neither side uses FortisWire admission, private extensions, a kernel session or account proof. A current DTLS 1.2-only listener cannot negotiate 1.3. The results do not measure an upgraded FortisWire implementation. For a local negative check using the server certificate and its matching key in place of the client identity, the first DTLS 1.2 handshake failed at accept as expected.
