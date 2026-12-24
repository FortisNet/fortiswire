# Batch operation on the gateway session descriptor

**Status: implemented in `kernel/gateway.h` and in the gateway worker, on by default where the driver offers it.** `FW_GATEWAY_BATCH=no` forces the scalar calls in `fortiswired`. Node OS still vendors the earlier driver, so a Node OS image does not offer it until the driver is vendored through the maintained tool. Tests and measurements are in the [two-guest lab report](../benchmarks/two-guest-lab/README.md).

## Why

The managed gateway enters the driver once per record: `read()` or `write()` on the session descriptor, each taking the session mutex, one `kernel_fpu_begin()` section, one user copy and one `kernel_recvmsg()` or `kernel_sendmsg()` ([gateway.h](../../kernel/gateway.h)). The shared dispatcher adds one `poll()` over four descriptors per slot for every inbound record. The opt-in receive drain removes most of those waits without any ABI change. A batch operation would remove the remaining per-record driver entries. Whether that is worth a new ABI is unmeasured. Measure the drain in a guest first.

## Capability probe

A new ioctl on the session descriptor. An old driver returns `ENOTTY`, and the worker keeps the scalar `read()` and `write()` for that descriptor. The scalar calls stay supported by a new driver, so every pairing works:

| Worker | Driver | Result |
|---|---|---|
| old | old | scalar, as today |
| old | new | scalar, the new ioctls are never called |
| new | old | probe returns `ENOTTY`, scalar |
| new | new | batch if the probe reports a supported version, otherwise scalar |

`GW_BIND` is unchanged. A failed bind still ends the connection. Batching is optional, so its absence never ends a session.

```c
#define GW_BATCH_VERSION 1
struct gw_caps {            /* 16 bytes, no padding */
	__u32 version;      /* out: highest batch version supported */
	__u32 max_records;  /* out: 8 */
	__u32 max_plain;    /* out: 1435 */
	__u32 reserved;     /* out: 0 */
};
#define GW_CAPS _IOR('F', 0x73, struct gw_caps)
```

## Layout

Fixed-width little-endian fields, identical for 32-bit and 64-bit callers, no pointers. One contiguous buffer per call: a header, then `count` slots.

```c
struct gw_record {          /* 8 bytes */
	__u16 length;       /* in for send: 1..1435. out for receive */
	__u16 outcome;      /* out: see below */
	__u32 reserved;     /* in: 0. out: 0 */
};
struct gw_batch_head {      /* 80 bytes: the only part copied in and out as a block */
	__u32 version;      /* in: 1 */
	__u32 count;        /* in: 1..8 slots offered */
	__u32 done;         /* out: slots the driver processed */
	__u32 reserved;     /* in: 0 */
	struct gw_record record[8];
};
struct gw_batch {
	struct gw_batch_head head;
	__u8 data[8][1436]; /* slot i starts at a fixed offset. 1,436 keeps slots aligned */
};
#define GW_SEND _IOWR('F', 0x74, struct gw_batch)
#define GW_RECV _IOWR('F', 0x75, struct gw_batch)
```

Validation happens before any record is processed: `version`, `count`, every `reserved` field and every send `length`. A request that fails validation returns `EINVAL` and consumes nothing.

## Outcomes

| `outcome` | Send | Receive |
|---|---|---|
| 0 `GW_DELIVERED` | datagram queued on the socket | authenticated plaintext in the slot, `length` set |
| 1 `GW_DROPPED` | sequence consumed, socket refused the datagram (`EAGAIN`, `ENOBUFS`, or `EMSGSIZE` when the path is known to carry less) | not used |
| 2 `GW_REJECTED` | not used | datagram consumed and discarded: malformed, replayed or unauthenticated. The slot holds no data |
| 3 `GW_EMPTY` | not used | socket had nothing. Always the last processed slot |
| 4 `GW_FAILED` | sequence consumed, then a hard error: sealing failed, the session expired mid-record, or the socket returned an error other than "full". The worker ends the session | not used |

## Rules

- **One sequence per processed send slot.** Slots `0..done-1` have each consumed exactly one sequence, whatever their outcome. Slots from `done` on have consumed none and may be offered again in a later call. There is no state in which the caller cannot tell.
- **No retry of a consumed sequence.** The driver never rewinds `next`. A dropped slot is lost. The caller reports it as a drop, not as sent traffic.
- **Stop on a hard error.** Expiry or sequence exhaustion before a slot is touched stops the batch without consuming anything for that slot. If no slot was processed the ioctl returns the error (`EKEYEXPIRED`). Otherwise it returns 0 with `done` short, and the next call returns the error. A hard error after the sequence was spent marks that slot `GW_FAILED`, which the design first lacked: without it the invariant "every slot below `done` consumed one sequence" could not be reported together with a failure. A control record that gets `GW_DROPPED` is treated by the worker as a failure, as today. The worker sends controls with the scalar call.
- **Expiry and limit are rechecked for every record**, before and after sealing, as the scalar path does.
- **Each received record is checked on its own.** Replay and authentication are evaluated per record against the same window. Only an authenticated record advances the window. A rejected record does not affect the records before or after it.
- **No unauthenticated plaintext leaves the kernel.** The driver opens into its own scratch and copies to the slot only after the tag verifies. A rejected slot is left as the caller supplied it.
- **Erasure.** The scratch is cleared after every record, as now. No new per-session storage: the batch is processed one record at a time through the existing `plain` and `wire` buffers, so idle memory per session does not grow.
- **Bounded work.** At most eight records and one mutex hold per call. The mutex is released between calls, so the other direction is not starved for more than one batch.
- **Nonblocking.** The call never waits for a record or for socket space.
- **Order.** Send slots go to the socket in slot order. Receive slots are filled in arrival order.

## What it would save

Per record, one syscall entry and one mutex round trip. It keeps one FPU section per record unless the driver is also changed to hold the FPU across a bounded batch, which needs a preemption-latency measurement of its own. It does not remove the two copies per record or the per-record TUN call in userspace.

## As built

- The driver copies only the 80-byte head in and out as a block. Each record's bytes are copied on their own, straight between the caller's slot and the session scratch.
- The worker uses one batch buffer of 11,568 bytes for the whole dispatcher, so the feature adds no memory per session.
- On receive the worker always asks for its maximum (`FW_RECEIVE_BURST`, four by default). One call returns what is queued and says when the socket is empty, so the adaptive budget of the scalar drain is not needed.
- On transmit the worker reads the turn's packets from the TUN device straight into the slots, applies the same policy and framing as the scalar path, and seals and sends them with one call.

## Tests required before it is built into an image

Old and new worker against old and new driver. Invalid version, count and reserved fields. A full socket in the middle of a send batch. Expiry and sequence exhaustion in the middle of a batch. A replayed, a truncated and a tampered record in the middle of a receive batch. Close and renewal during a batch. KASAN and UBSAN boots. Then the paired throughput and CPU comparison against the scalar path and against the receive drain.
