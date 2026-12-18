# London dual-JWT staging test

18 December 2026 UTC. Account service revision `143b940`, FortisWire
revision `13e8fdc`, Flutter Android ARM64 release build from `6dcb52a`.
The production client transport required no change. The test used a
disposable Android emulator, a temporary account with a 20-minute maximum
entitlement and the existing London kernel gateways. No payment was made.

Both gateways ran the signed executable with SHA-256
`edf6ecf0548af5201d2d4dee6d508508aca8b40378035dd405bc82261cc59b8b`.
Boot pins were updated and verified on disk. The services restarted without
a host reboot. Slot 1 held the device. Slot 32 remained reserved for each
gateway's monitor. Both gateways logged kernel traffic in both directions.

## Authentication and routing

The client paired through a browser passkey and enrolled the device. The
account service issued separate proofs for both gateways. The two admission
strings were 555 and 554 bytes. A separate Android application checked the VPN
transport and the public IP over HTTPS using the Cloudflare trace endpoint.
The first public IP matched London 01. No manual switch occurred after that.

| Interruption | Observed public exit | Dropped packets | Time to verify exit |
|---|---|---:|---:|
| London 01 | 157.245.44.97 | 11 | 1,936 ms |
| London 02 | 138.68.172.190 | 16 | 2,241 ms |
| London 01 | 157.245.44.97 | 14 | 2,238 ms |
| London 02 | 138.68.172.190 | 15 | 1,580 ms |

The interruption affected only the emulator source and slot 1 UDP port.
The first pair includes SSH setup. For the second pair the control channel
was open before timing started. Each interval includes installing the rule,
waiting to launch the probe, Android activity startup, TLS and reading the
result. These are upper bounds on recovery under these test conditions.
The sample does not establish a sub-two-second guarantee.

## Revocation and cleanup

Outbox event 528 revoked the test access. From the start of the remote
revocation command to observing the missing tunnel interfaces, London 01
took 1,298 ms and London 02 took 1,305 ms. Both acknowledged the event.
The next HTTPS request timed out. This checks one destination during
revocation and cannot establish leak protection for every application.
The temporary sessions, passkeys and enrollment certificate were revoked
or removed. The issuer recycled the slot. Both nodes returned HTTP 204 for
registration and advertised 28 free slots. No test firewall tables remained.

## Scope

The local account integration test exercised issuance without delivery
acknowledgements. A separate offline Linux guest used the London kernel and
an empty initial checkpoint to prove independent admission, encrypted UDP
exchange, withdrawal and rollback rejection. The live London test kept
publication enabled. No shared control-plane outage was induced.
