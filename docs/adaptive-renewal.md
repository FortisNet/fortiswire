# Adaptive session renewal

Adaptive renewal is the default for compatible direct VPN builds. Deploy the updated kernel and gateway before enabling new client builds. Legacy clients retain the shorter policy.

## Four different clocks

A certificate tells the gateway which device key to expect. A signed account token says whether that device may use VPN. A recent signed checkpoint can withdraw that permission. A traffic session holds the short-lived symmetric keys that protect packets. Extending any one of these clocks leaves the other checks in force.

| Item | Existing profile | New profile |
| --- | --- | --- |
| Direct client certificate at issuance | 1 day | 10 days from the updated issuer |
| Device P-256 key | Until replaced or removed | Same |
| VPN JWT ceiling | 900 s for `product.access` | 3,600 s for `product.session` |
| Target lead time for credential renewal | 290 s | 290 s |
| Traffic renewal by age | 210 s | 420, 660 or 900 s minus 0–30 s |
| Point session and kernel maximum | 240 s | 1,200 s |
| Record budget per direction | 1,048,576 | Same |
| Signed withdrawal checkpoint age | Under 65 s | Same |
| Point acknowledgement timeout | 6 s | Same |

Earlier account or subscription expiry takes precedence. Certificate reissuance can happen before day ten. A longer validity period alone does not cut the number of signing operations. A stolen device key remains a serious risk. Revoke the device immediately and confirm that gateways consume the withdrawal.

## How a session starts and ends

1. The account checks the approved device registry, subscription and account session. New clients request the longer VPN JWT by default. The API honors that request unless explicitly disabled. Other products retain their existing lifetime.
2. A managed mobile client sees the session profile and offers private DTLS 1.2 extension `0xff73` with bytes `46 57 52 01`. The product listener can echo it inside the authenticated handshake. Without mutual negotiation the point worker keeps the 210-second policy. An older JWT verifier may reject the new service entirely.
3. The client uses the token expiry as a scheduling hint. The gateway verifies the certificate, proof of key possession, signed token, device digest and withdrawal state independently. The extension grants no access.
4. During the session, take the larger of records sent and records received. Below 262,144 the age target is 900 seconds. From 262,144 it is 660 seconds. From 524,288 it is 420 seconds. The target is measured from session start. Subtract a per-handshake offset of up to 30 seconds to spread renewals. Crossing a threshold can trigger immediate renewal.
5. The client also targets 45 seconds before proof expiry, with a minimum scheduled age of 30 seconds. Renew immediately at 65,536 remaining writes or 983,040 received records. Lost packets make receives a lower bound. Hard expiry and authorization checks always win.
6. A replacement handshake derives fresh directional keys. With overlap available, keep forwarding on the old association until the new one is ready and valid. A sequential restart can interrupt traffic. A warm standby has independent keys, counters and timers. Never extend a failed association to mask a missed deadline.

## What can improve

For a quiet connection limited solely by its timer, the estimated reduction in handshake rate is `1 − 210 / interval`, or 75.9–76.7% for intervals of 870–900 seconds. For a continuously eligible account, scheduled JWT renewal intervals rise from 610 to 3,310 seconds. That implies 81.6% fewer scheduled renewal calls. Neither calculation measures packet throughput, total API traffic or battery use. Early expiration, standby creation, loss and record limits change both estimates.

## Staging and rollback

* Update the Node OS kernel pin and verify that the driver accepts the exact 1,200,000 ms lifetime. Deploy matching product verifiers to every gateway before issuing longer tokens. The listener negotiates by default. Set `FW_ADAPTIVE_SESSION=0` to disable negotiation.
* Apply the account schema and update both API and publisher. To opt out, set `VPN_ADAPTIVE_SESSION=0` on the API or build the client with `--dart-define=FORTIS_ADAPTIVE_SESSION=false`. Start with a new binding. A legacy proof can continue renewing on the old profile.
* In isolation, test both negotiation outcomes, record thresholds, short subscriptions, checkpoint loss and revocation. On real hardware run sustained idle and saturated transfers across multiple renewals. Record interruption, dropped packets, CPU, energy and both directions of standby failover. Sub-two-second failover and lossless renewal remain release criteria.
* To roll back, disable new session issuance first. Retain compatible verifiers while existing tokens expire or are withdrawn. Drain extended sessions before reverting the kernel. Keep checkpoint enforcement active throughout.

## Independent security options

By default, direct enrollment adds a reusable SQIsign-V signature over the device P-256 public key and a fixed domain. The account owner approves that binding. The gateway checks it against the certificate and JWT. Only successful binding checks can be cached, for five minutes and up to 128 entries per thread. A cache hit still requires fresh admission checks. The device proves live possession of P-256 during DTLS. The reusable binding alone cannot prove current possession of the SQIsign secret.

The optional authority v2 profile requires Ed25519 and ML-DSA-87 signatures on offline key distribution. Online tokens still use Ed25519. A separate TLS 1.3 stream test requires X25519MLKEM768 and rejects classical-only negotiation. The UDP tunnel still uses DTLS 1.2 with classical ephemeral key exchange. The stream experiment provides no post-quantum confidentiality for UDP traffic.

## Qualification record for the London staging build

The test build used FortisAuth `4363fda`, FortisWire gateway `c76d946`, kernel input `9933afb` and the Node OS pin in `52d2c96`. A matching FortisAuth checkout is required before building the gateway or native app. Publish the dependency commits before running hosted workflows that check out these revisions.

| Artifact | SHA-256 |
| --- | --- |
| Signed `fortis-linux-6.18.66-r3.apk` | `805d705e3b9bb10da11fd357d88af533838a313567a6bfa85f28db60546751ad` |
| Extracted x86-64 kernel | `67e6453214ec9ec80d185e300d6c0db8a73bbfd50ac1ca7caa441b74f470a1a0` |
| Static Linux gateway | `7e2e292520374e625d2b81fb8e8f4e0df240b6607f15989db49c2cebec47cbf6` |

The extracted kernel matched the build byte for byte. The kernel version string stays at `6.18.66-fortis`, so check the boot menu, kernel digest and boot ID after activation. Both staging hosts use an APK-free image. They consume the verified kernel payload directly.

* A disposable QEMU guest tested the 240-second and 1,200-second gateway handoffs, bidirectional records, replay refusal and teardown. The first extended test shared its DTLS context with the short-lived diagnostic interface and failed at that separate handoff. Independent contexts passed. With AES disabled or the driver explicitly disabled the expected device stayed absent.
* A copy of the single-disk image at `3669ce2` reached serving status under both BIOS and UEFI and preserved identity through reboot with JSON metadata. A first attempt using YAML failed provisioning on this JSON-only image.
* The local issuer and gateway exercised a hybrid certificate, adaptive JWT negotiation and encrypted IPv4. The Apple loopback test now uses two distinct server certificates and rejects duplicate pins. It passed overlap and promotion with AES-GCM, AEGIS-128L and ChaCha20-Poly1305.
* The Flutter Android ARM64 emulator paired through the live account service using a passkey-approved registry entry. The initial API role lacked read access to `product_eligible`. After applying the grant in `deploy/london.sql`, activation succeeded with a 3,600-second JWT. The temporary identity was revoked and withdrawal event 531 was delivered. Check both publisher and API roles in any future migration.

These checks do not establish live gateway cutover, renewal under sustained traffic or end-to-end failover latency. Record those outcomes separately from simulated timing.

## London rolling upgrade and live qualification, 19 December 2026 UTC

London 02 (157.245.44.97) rebooted first. London 01 (138.68.172.190) stayed online until the directory listed both nodes as ready and the London 02 monitor confirmed forwarding, DNS and internet egress. Then London 01 rebooted. On each host the new boot ID, kernel command line marker `fortiswire.revision=r3`, on-disk kernel hash and running gateway executable matched the deployment plan. Both hosts retained their prior boot menu entries, kernel and worker backups. The recovery path was preserved but no live rollback was attempted.

### Renewal

The Flutter release build ran on an isolated Android 35 ARM64 emulator with a temporary passkey-approved identity. The UI reported AEGIS-128L. An independent Android app checked the VPN route and used HTTPS to read the source IP observed by Cloudflare. Between 00:51:02 and 01:07:08, all 68 checks returned London 01. Median request time was 221 ms, range 198–321 ms. Sampling was about every 28 seconds initially and every 3–4 seconds near renewal.

After recovery at approximately 00:50:57, the active UDP socket changed at 01:05:41.5 on the emulator clock, about 885 seconds later. Both old and replacement sockets were visible together before the old socket closed. The VPN interface index stayed at 18. London 02 standby verification completed at 01:05:43.7. These observations support adaptive traffic-session renewal. They cannot rule out loss between samples. The separate hourly JWT renewal was outside this run.

### Two distinct failure modes

For silent loss, the test dropped inbound UDP from the active gateway on port 41230 inside the emulator. The timer started just before rule insertion. Promotion time ends at the Android standby promotion event. HTTPS recovery ends when the independent app wrote the expected new exit IP result. Rebuild time runs from promotion to verification of a new standby. The logs do not isolate the failure detector alone. No gateway was stopped during fault injection.

| Direction | Trial | Promotion (ms) | HTTPS recovery (ms) | Standby rebuild (ms) |
| --- | ---: | ---: | ---: | ---: |
| 01 → 02 | 1 | 539 | 736 | 1,667 |
| 01 → 02 | 2 | 1,027 | 1,400 | 2,770 |
| 01 → 02 | 3 | 727 | 1,054 | 3,476 |
| 01 → 02 | 4 | 135 | 494 | 3,475 |
| 02 → 01 | 1 | 358 | 718 | 3,469 |
| 02 → 01 | 2 | 738 | 1,092 | 3,673 |
| 02 → 01 | 3 | 737 | 1,093 | 3,677 |
| 02 → 01 | 4 | 863 | 1,122 | 1,669 |

Two earlier outbound UDP drop tests caused the Android worker to report a DTLS write failure. The previous standby socket did not survive. Internet recovery succeeded in both directions. Host-side elapsed times were 1,998 ms forward and 2,340 ms reverse, including ADB orchestration. The HTTPS probe itself reported 1,622 ms and 2,001 ms. The sub-two-second goal remains open for that failure mode. These trials do not qualify physical cellular handovers.

The initial build needed three attempts to install a fresh client credential. The emulator was approximately 757 ms behind the host. Trial 4 in each direction used a build that retries local validation on a certificate that is not yet valid. Two reactivations succeeded on the first request with that build. Clock offset is a plausible cause of the earlier failures. The original app did not report the exact validation exception.

The temporary account was deactivated, sessions and passkey removed and device revoked. Both gateways acknowledged withdrawal event 532. The subsequent HTTPS probe timed out and the app showed traffic blocked. The test removed its packet filters, disconnected the VPN, cleared the emulator app data and stopped the emulator.

### Android hourly renewal and terminal write errors, 19 December 2026

A Flutter Android ARM64 release build ran on FortisLab against both London
gateways. The account issued an adaptive product proof at 01:14:50 UTC
for 3,600 seconds. The final build reused this credential following an
app update. At 02:10:05 UTC the issuer linked a successor to the original
proof and the same device, with 284.6 seconds left. The device file changed
at 02:10:06. The successor ended at 02:44:45, capped by the test contract.
This tests one real hourly renewal, without advancing clocks.

From 01:18:12 through 02:15:25, all 165 sampled HTTPS requests returned a
London IP. The first 116 matched London 01. The other 49 were flagged by
the fixed London 01 expectation because they returned London 02. At
02:07:38 the controller promoted London 02 without an injected fault or
logged terminal write. That preceded JWT renewal by about 127 seconds.
The release logs cannot distinguish real transient loss from a false
promotion. No switch back was forced during sampling. Ten checks ran
after the original proof expired. Periodic checks cannot rule out gaps
between samples.

After expiry we ran two more round trips with outbound UDP drops and one
with inbound drops. Each promotion was followed by fresh standby admission.
The second round trip therefore exercised replacements admitted after
expiry at both gateways. The following ranges include four earlier hard
and two earlier silent trials per direction on the same final build.

| Fault and direction | Trials | Write log (ms) | Promotion (ms) | Verified HTTPS (ms) | Rebuild (ms) |
|---|---:|---:|---:|---:|---:|
| Outbound 01 → 02 | 6 | 6–43 | 30–79 | 438–619 | 4,079–4,333 |
| Outbound 02 → 01 | 6 | 8–20 | 29–66 | 515–560 | 4,119–4,336 |
| Inbound 01 → 02 | 3 | — | 652–939 | 1,036–1,195 | 1,463–3,472 |
| Inbound 02 → 01 | 3 | — | 506–666 | 1,022–1,099 | 2,564–3,674 |

Times start immediately before emulator firewall insertion, except rebuild
which starts at promotion and ends at the next standby verification.
The terminal write log approximates detection. Silent detection was not
separately instrumented. HTTPS includes starting the independent probe
and checking the expected exit IP. Earlier host-side timings included
ADB overhead, so direct percentage comparisons would be misleading.

In a separate pair, the first fault recovered in 540 ms. A second
outbound fault 1,629 ms after promotion hit before rebuild and recovered
in 959 ms through fresh admission. This is one observation. Physical
cellular handovers and sustained repeated faults remain unqualified.

Both gateways acknowledged withdrawal 533. The probe timed out and the
app reported traffic blocked. No eligible test grants, active devices,
account sessions or passkeys remained. Test filters and app data were
cleared and the emulator was stopped.
