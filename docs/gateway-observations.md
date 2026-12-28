# Coordinated gateway observations

## Ownership

The account publisher knows which type of reservation covers a device. Only the worker knows if the device actually has a live association. A reservation can survive a disconnect. Counting rows in PostgreSQL as online users would overcount. A monitor connection would also make an empty gateway look busy.

The gateway keeps all admission checks on the ordinary packet and registry paths. Reporting is one way. Every five seconds the single coordinated dispatcher checks its current slots. It skips the reserved monitor at zero-based index 31. A candidate in a handshake contributes to pending. It is possible to have both a current association and a pending replacement on one slot.

| Current association | Gauge |
|---|---|
| Absent | No current gauge increments |
| Dedicated | Dedicated |
| Product with signed p | Paid |
| Product with signed f | Free |
| Missing mapping, D2, or signed u | Unknown |

Two independent gateways can have associations for the same customer. A standby cannot reliably be distinguished from an idle active tunnel here. Never sum this field to claim unique users. The worker does no payload sampling.

## Signed positive list

The existing checkpoint still covers the gateway audience, issue time, revision and full authorized ID set. D3 adds exactly one character in front of each 32-character lower-case hexadecimal product ID. Only p, f and u are valid. Strip the tag before checking syntax, uniqueness, capacity and membership. Two differently tagged versions of the same ID are still duplicates. A class has no authority to grant a second slot, bypass expiry or change payment rights. A new checkpoint can reclassify an already connected association at the next sample. D1 and D2 retain their previous meanings.

Deploy readers before enabling D3. A gateway that only understands D2 cannot parse D3. Before downgrading any reader switch the publisher back to D2 and confirm every gateway has accepted the newer revision. Do not copy old checkpoints or disable freshness checks.

## Reporting boundary

[session_counts.hpp](../vpn/include/session_counts.hpp) sends a bounded message over a private nonblocking datagram socket inherited across fork. The parent discards incomplete, impossible, future and stale messages. A full socket drops the measurement. The root parent replaces `session-counts.v1` in the gateway state directory using mode 0600. This transient file is independent of the signed registry and its lock. A monitor that cannot write this file does not change eligibility. The file has no secret keys or association identifiers.

The first 13 fields in order are UTC sample second, paid, free, dedicated, unknown, pending, worker PID, worker CPU percent, opened, replaced, retired, adapter activation failures and session I/O failures. The PID is only a local counter baseline. It is never a public chart field. CPU is calculated from process CPU time divided by elapsed steady time. The first value is unavailable. The last five of these fields are cumulative within a worker.

- A candidate becomes current for an empty adapter. Opened rises.
- An existing association is replaced. Replaced rises and the current count stays level. This can include renewal. A replacement alone cannot establish a purchase.
- A current association ends. Retired rises. The reason can be normal termination, revocation or failure. A session I/O failure can also increment retired. Never add these counters to estimate a user count.
- An adapter completion fails before promotion. Adapter activation failures rise. This metric does not cover every handshake rejection or every operating system error.
- The process restarts. The OS takes a new baseline. Shutdown cannot reliably transmit final retirements. A missed sample does not imply an empty gateway.

## Stage 3.11 worker diagnostics

The root-only report appends 15 numbers in this order. Upgrade the Node OS reader before relying on these values. A reader seeing only the original prefix must leave the extension unknown.

| Zero-based positions | Values | How to use them |
|---|---|---|
| 13–16 | Peak resident KiB, handshake failures, mean handshake ms, publisher age seconds | A rising age warrants checking the publisher and its delivery path. Memory is a high-water mark. |
| 17–21 | Inbound rejects, outbound rejects, oversized packets, revoked associations, peer closes | Compare changes within one worker lifetime. They cover instrumented paths only. |
| 22–27 | Completed handshakes up to 50, 100, 250, 500, 1000 ms and slower | Six disjoint cumulative counters. Subtract consecutive reports before merging across workers. |

Handshake timing starts when the gateway builds a candidate and ends when that candidate becomes current. Phone permission, credential issuance and discovery happen outside this clock. Suppose the six interval counts are 9, 0, 0, 1, 0, 0. The median was at most 50 ms and the 95th percentile was at most 500 ms. A failed handshake adds no successful timing. When the worker changes, start a new baseline. The final events before a crash can be lost.

Use the private Node VPN charts to compare adapter errors, classification, publisher age and kernel counters. A rise in rejects with unchanged client count does not establish an attack. A peer close and retirement can describe the same event. No metric changes the admission limit or the publisher grace period. Leave class reporting disabled until every reader supports D3.

## Reproduce the isolated test

Build the Linux managed shared gateway with the London migration profile and matching ticket client. Keep them side by side. Use the sibling account repository with its test dependencies installed. From the FortisWire root, use an isolated Docker environment that supports the existing point tests.

```sh
export FW_MANAGED_TEST=1 FW_SHARED_GATEWAY=yes FW_MIXED_FULL=1
export FW_LONDON_PIN_MIGRATION=1 VPN_CLASS_METRICS=1
export FW_MIXED_GENERATOR="$PWD/../account-page/tools/mixed-fixture.sh"
sh vpn/point/linux-test.sh "$BUILD/fortis-link"
FW_OBSERVE_64=1 sh vpn/point/linux-test.sh "$BUILD/fortis-link"
```

At 64 channels eight positions are dedicated and one is the monitor. The fixture creates 11 paid and 44 free tickets across the 23 logical app listeners. Physical adapters are assigned independently. It refreshes the signed revisions after handshakes to respect the 30-second install deadline on emulated CPUs. Each live tunnel must carry packets before and during drain. Withdrawing free entries must remove 44 adapters, increment retirements, leave 11 paid associations and preserve traffic. The default 32 profile exercises 5 paid and 18 free streams. No customer keys or live nodes are required.
