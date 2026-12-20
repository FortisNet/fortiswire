# Direct VPN admission in London

This page describes local-v1 for Android, iOS and macOS. London results below cover the earlier build. Existing enrolled clients and monitors keep their original paths. The kernel encrypts and forwards traffic after the userspace gateway admits a device. The kernel never receives a JWT or an account signing key.

Device-first trial activation adds a [signed gateway confirmation](trial-receipts.md) to the first successful exit. The existing admission protocol remains unchanged.

## Device and gateway flow

1. Approve the new device revision with an account passkey. Initial sign-in and issuance need connectivity. Android creates a non-exportable P-256 signing key. The app requests a one-time challenge from the account service and signs the device proof with that key.
2. The app sends the proof, device public key and product name to the account bind endpoint. Under the account lock the API checks the subscription, session, challenge and active device count. A direct device consumes one allowance even with two authenticated paths. It has no assigned gateway, legacy slot or issuer certificate in the devices table.
3. The isolated publisher signs a short-lived product JWT and certifies the proven public key under a dedicated transport CA. The account API returns the JWT and client certificate. The app has a pinned gateway CA and fetches public peer certificates from the VPN catalogue. The public-key certificate enables DTLS authentication. It grants no VPN access by itself.
4. The Android client stores the profile in private no-backup storage with a Keystore HMAC. The cache contains public certificates and a device-bound JWT. The private signing key stays in Keystore. The directory can help selection while online. The two certified endpoints suffice for admission. Direct clients skip the VPN site's enrollment and lease endpoints.
5. Each gateway independently verifies the client certificate and possession of its key during DTLS. The client verifies the gateway certificate. The encrypted control message carries the same JWT to each gateway. The server hashes the authenticated SPKI, verifies the expected issuer, service, audience, signature, time and device limit, then checks its locally verified withdrawals. See [association](../vpn/include/gateway_association.hpp) and [admission](../vpn/include/device_admission.hpp).
6. The app uses virtual slot 29 and UDP 41230. Keep that listener available and configured for roaming. The [dispatcher](../vpn/include/shared_gateway.hpp) waits for authenticated admission, drains the current poll snapshot, then claims an available direct adapter in slots 29–31. It prefers the same device on renewal, excludes pending claims and legacy slots and preserves slot 32 for monitoring. A full gateway drops the candidate. This version has no explicit busy response.
7. Primary and standby use the same tunnel address. Only one reads the Android TUN. Existing failure detection and handover promote an authenticated standby without waiting for either website. A changed exit IP can break existing TCP sessions.
8. Native renewal updates credentials while retaining the installed pins and virtual address. The standby consumes capacity only on its own gateway.

### Local IPv4 mapping and authority

The gateway validates the wire source against the encrypted assignment. If the local route differs, it replaces the source address on ingress and restores the destination on return after local route validation. [Mapping code](../vpn/include/local_routes.hpp) adjusts IPv4 and TCP or UDP checksums using [RFC 1624](https://www.rfc-editor.org/rfc/rfc1624). UDP checksum zero remains disabled. This profile supports unfragmented IPv4 TCP and UDP only. Use IPv4 exit mode. Dual-stack allocation requires a separate mapping design.

The gateway service runs under Node OS. Authorization and adapter selection remain in the C++ dispatcher. The kernel does not parse account assertions. For optional signed rotation, provision authority-root.pub and use `fortiswired --authority-update` with the signed bundle on standard input. See the [FortisAuth operator guide](https://github.com/FortisNet/fortisauth/blob/main/docs/local-gateway.md). Token exits with neither authority file retain the explicitly provisioned legacy public keys. A partial or invalid bundle configuration fails closed.

## Failure boundaries

The [adaptive profile](adaptive-renewal.md) adds a separately selected VPN-only `product.session` JWT lasting up to 3,600 seconds. A `product.access` token lasts up to 900 seconds, bounded by session and subscription expiry. The account publisher includes a D1 marker followed by still-relevant withdrawn proof IDs in each signed gateway snapshot. Repetition tolerates missed checkpoints. Legacy rows are unchanged. Oversize deltas omit the marker and disable direct access. The publisher targets 20-second refreshes. Actual delivery depends on the pull worker.

A gateway requires a signed checkpoint less than 65 seconds old and no more than five seconds ahead. Missing or stale checkpoints deny direct admission and retire active paths. The client can lose both websites while the gateways keep receiving checkpoints. A simultaneous publisher outage is a different failure. It eventually blocks access even with an unexpired JWT. The [checkpoint tests](../vpn/tests/fortisauth.cpp) cover the boundary. No shared service was deliberately stopped in London.

## London staging evidence

On 18 December 2026 UTC the account release was `93f5c98`. Both gateway executables had SHA-256 `f0d448c3dbb4929a0c9d883e529dc4eba1cf84f00de25e722928adafbbddfe4b`. Supervisors restarted sequentially. The hosts did not reboot. Both monitors retained slot 32. A temporary account received a 30-minute test entitlement. One direct proof opened slot 29 on both gateways. The account recorded no legacy slot, certificate or gateway ticket request.

Before approving Android's VPN prompt, the emulator proxy denied HTTPS to both websites. After connection the tunnel could reach them again, so both gateways rejected traffic from the test tunnel to the two web addresses. Connection attempts failed on both exits. The test then dropped only the emulator's active UDP path for seven seconds per direction. An independent Android app checked the public IP over HTTPS. The timer starts before installing the drop and ends after probe completion, including command overhead and an initial 650 ms wait.

| Path interrupted | Confirmed new exit | Dropped packets | Upper bound |
| --- | --- | ---: | ---: |
| London 01 | 157.245.44.97 | 17 | 1,115 ms |
| London 02 | 138.68.172.190 | 10 | 1,509 ms |

One observation per direction cannot establish a percentile or a service guarantee. The initial HTTPS probe also confirmed 138.68.172.190. Revocation removed both test paths with 818 seconds of JWT validity remaining. Android reported blocked traffic and a separate connectivity probe timed out. The operator removed the temporary sessions, passkey, entitlement, firewall rules and emulator. Both monitors verified DNS, forwarding and internet access. Later local changes to the cold-start hint and cache restoration require a repeat run before promotion.

## Rollout and rollback

Deploy compatible parsers on every recipient before enabling D1. Verify the offline binary signature, boot checksum pins and a rollback copy for each host. Keep the product CA private key readable only by the isolated publisher and its administrator. Restrict the staging API with VPN_PRODUCT_TEST_ONLY=1. Do not enable direct access for paid users until independent review and platform qualification are complete.

To roll back, stop new issuance and remove the product environment from the publisher and API. Restore the prior account release and restart both services. Wait for each gateway to receive a newer marker-free snapshot and confirm that direct sessions have retired. Restore the matching supervisor executable, signed files and boot pins on one gateway at a time. Verify registration and monitor health before proceeding to the other. Leave additive database objects intact until all proofs have expired and backups are verified.
