# Signed gateway confirmation for device trials

A successful handshake alone cannot show that an app reached the internet. Flutter first checks the public exit over HTTPS. The account service then challenges the app to prove it can exchange traffic inside an authorized product tunnel. These checks complement each other. A receipt proves that the signing gateway processed a probe on a particular grant. It does not prove that every packet used the VPN, attest the physical device or guarantee future connectivity.

## Exchange

1. The app calls `POST /v1/vpn/trial/challenge` using its VPN session. The account returns 32 random bytes as 64 lowercase hexadecimal characters. Only the hash is stored, scoped to the session and a 60-second deadline.
2. The app sends a 136-byte IPv4 UDP payload to `FW_TRIAL_ACCOUNT_IP` on port 41972. The managed gateway intercepts it after decryption, product admission, route validation and packet decoding, before TUN delivery or local address translation. No public UDP listener is required. If routing changes, an escaped probe contains a random nonce and format marker. It carries no session secret or user identity.
3. The gateway uses a dedicated Ed25519 key and the authenticated association's product grant ID. It returns an equal-size response through the same encrypted association. Its signer is limited to one attempt per association per 500 ms. Flutter tries up to three times with 900 ms per attempt and filters by peer, size, marker, nonce and ID encoding.
4. The app forwards the response as unpadded base64url in the `receipt` field of `POST /v1/vpn/trial/confirm` over HTTPS. The server chooses its own pinned keys using the trusted exit IP. It checks signature, session, device, eligible product proof, setup window and nonce. Nonce consumption and trial activation share a transaction. A replay cannot extend the deadline. Refresh the plan after a lost response. Retry with a fresh challenge after switching exits.

| Payload byte offsets | Request | Response |
|---|---|---|
| 0–7 | ASCII `FWTRIAL1` | Same |
| 8–39 | Raw challenge | Same |
| 40–71 | Zero | 32 lowercase ASCII hex characters of the grant ID |
| 72–135 | Zero | Ed25519 signature over bytes 0–71 |

The signature is separate from JWT issuance, device authentication, traffic keys and software release signing. The grant ID references an existing session-bound proof. It prevents replay through another device's tunnel at the same exit. Traffic through the ordinary forwarding path needs no additional signing operation.

## Qualification and rollout

Set `FW_TRIAL_ENV` to production, tester or review, and set `FW_TRIAL_ACCOUNT_IP` and `FW_TRIAL_DIRECTORY_IP` to distinct dedicated IPv4 destinations accepted by the public exit policy. The isolated tiers also require `FW_TRIAL_LIVE_ACCOUNT_IP` and `FW_TRIAL_LIVE_DIRECTORY_IP` as exclusion values. No lookups or connections to those exclusions are needed. Missing or invalid configuration with a receipt key fails startup. Without configuration, setup forwarding is disabled. Supply the same fleet account address as the app build's `FORTIS_TRIAL_ACCOUNT_IP`. Coordinate changes with DNS, app and gateway versions. A mismatched client cannot complete setup.

The two HTTPS targets and exact DNS questions via 1.1.1.1 remain the only forwarded setup traffic. The local probe is intercepted. Physical tests still required on Android and iPhone include private DNS, a different resolver, IPv6-only networks and captive portals. Check setup timeout, blocked traffic, explicit disconnect, retry and recovery on a supported network. None of these scenarios is qualified.

Use a distinct, protected, unencrypted Ed25519 PEM per exit for the local worker. Set `FW_TRIAL_RECEIPT_KEY` to its file path before starting the managed product gateway. The worker loads the key before dropping privileges. A configured but unreadable key fails startup. An absent key leaves normal tunnels available and declines probes. Keep the dedicated private key out of images, logs and source control. Compromise of this worker could forge receipts for its own exit. A production rollout needs protected provisioning, monitoring and rotation.

Set `VPN_TRIAL_EXITS` and `VPN_TRIAL_RECEIPT_KEYS` on the account API. The latter is a JSON object mapping each exit IPv4 to an array of one or two standard base64 DER SPKI public keys. Reusing a key across exits is rejected. Install both pins before rotating the gateway. After verifying the new signer and allowing outstanding challenges to expire, remove the old pin and restart the API. Remove a compromised key immediately. Never trust forwarding headers sent by a client.

Run `make check-admission` and `sh tests/check-hybrid.sh` in the vpn subdirectory with the sibling repositories configured. These exercise encrypted loopback including reassigned slots and continued IPv4 forwarding. Build `make build/trial_receipt` and set `TRIAL_RECEIPT_FIXTURE` to its absolute path for the account tests. They compare the native bytes to an independent Node.js signing operation. Flutter's socket test uses loopback. None of these tests qualifies an installed Node OS kernel or a physical mobile route.

Before rollout verify the exact gateway build, both mobile routes and macOS, trusted reverse proxy address handling, failover during confirmation, repeated network loss, revoked credentials and key rotation. Disable new offers first during rollback. Keep compatible gateways and account verifiers available for outstanding setup windows.
