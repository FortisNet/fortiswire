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
