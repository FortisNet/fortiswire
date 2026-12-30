# Transport feasibility lab

Branch `research/stage-321-transports` is isolated from shipping code. No service listens beyond localhost. No account data, gateway approval key or production CA is required. All results concern the pinned examples on the development host. There is no benchmark ranking here.

## Reproduce

Use a disposable environment with Python 3.14, OpenSSL, and a C toolchain. From the worktree root run

```sh
mkdir -p build/321
python3 -m venv build/321/env
build/321/env/bin/pip install noiseprotocol==0.3.1 aioquic==1.10.0
build/321/env/bin/python research/321/evaluate.py
```

## Findings

| Path | Executed | Still required |
| --- | --- | --- |
| Noise XX | Three library handshake messages and encrypted request and response with ephemeral test identities | Identity verification against the FortisNet registry, session management, unreliable delivery and mobile keystore integration |
| QUIC DATAGRAM | Verified the temporary localhost certificate and echoed 100 separate 1,000-byte datagrams across a key update request | Mutual client identity, peer migration on physical networks, loss, fairness, CPU, MTU and kernel integration |

The Python QUIC adapter uses aioquic's private connection attribute in this disposable harness. It checks delivery across the request, without validating changed traffic secrets. The Noise fixture does not establish trust in a real account. Neither example carries a production VPN packet.

## Architecture decision

Keep account entitlement and gateway admission independent of the transport adapter. The app first authorizes its device, then presents its existing admission to the gateway. A transport reports readiness only after verification. A candidate never supersedes the incumbent until admission and readiness have both succeeded. Expiry and revocation apply throughout. Keep 0-RTT disabled for access-changing operations.


[Noise](https://noiseprotocol.org/noise.html) could simplify the handshake only after accounting for provisioning, peer authorization and transport responsibilities. [QUIC DATAGRAM](https://www.rfc-editor.org/rfc/rfc9221.html) offers a potential reduction in custom mobility code. Measure connection migration, congestion response and nested TCP goodput before considering it for mobile. Preserve the existing transport as the rollback target. No automatic downgrade after verification failure.
