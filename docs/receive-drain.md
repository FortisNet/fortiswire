# The receive drain: reading several records per wakeup

24 December 2026. This page explains one performance change in FortisWire from the ground up. It assumes you know what a program and a function call are. It does not assume you know networking or operating systems.

**In one sentence:** when network data is waiting, the worker now reads up to four records before it goes back to waiting, instead of one. This is on by default for both the client and the gateway.

**What it bought, where it was measured:**

| Test | Change with a budget of four | Evidence |
|---|---|---|
| Uploads through the gateway's kernel driver, 32 device slots | 48% to 89% more data per second, 26% to 46% less CPU per byte | [gateway-drain](benchmarks/gateway-drain/README.md) |
| Uploads through the gateway's kernel driver, one slot | 21% to 31% more data per second, 10% to 25% less CPU per byte | same |
| Client loop when the client is the slowest part | 34% to 40% more data per second, 26% to 29% less CPU per byte | [path-drain](benchmarks/path-drain/README.md) |
| Downloads through the gateway | no gain from the gateway side | [gateway-drain](benchmarks/gateway-drain/README.md) |

A later run in the Node OS gateway lab, with real network adapters, the Node OS firewall and address translation, confirmed the gain for uploads: 35% to 58% more data per second with 32 slots ([gateway-lab](benchmarks/gateway-lab/README.md)).

These are laboratory results on one arm64 laptop with both ends on the same machine. They are not a promise for a phone on a mobile network. The section "What is not proven" lists what is missing.

## 1. Background

### Packets and records

When your phone loads a web page, the data travels as **packets**: small blocks of bytes, usually at most about 1,400 bytes each, with an address on the front. A VPN takes each packet, encrypts it, and puts it inside another packet addressed to the VPN gateway. FortisWire calls the encrypted unit a **record**. Today the internet path carries one packet per record.

Two programs do the work:

- The **client** runs on the phone or laptop. It takes packets from the operating system's virtual network adapter, turns them into records and sends them to the gateway. It also does the reverse for data coming back.
- The **gateway** runs on a server. It receives records, checks them, and forwards the packets inside to the internet.

### System calls

A normal program cannot touch the network card. It has to ask the operating system **kernel** to do it, through a **system call**. A system call is like a function call, but it crosses a protection boundary, so it costs much more: the processor has to switch into the kernel, do the work, and switch back. On the machine used here one small system call costs a few hundred nanoseconds to a microsecond. That sounds tiny, but on a processor with AES instructions, encrypting a whole 1,400-byte packet is in the same range or cheaper. So **the number of system calls per packet matters at least as much as the encryption**.

Three system calls matter here:

| Call | What it does |
|---|---|
| `poll` | "Put me to sleep until one of these sources has data, then tell me which." |
| `recv` (or `read`) | "Give me the next record that is waiting." |
| `write` | "Hand this packet to the network adapter." |

### Sleeping and waking

When a program has nothing to do it should not spin in a loop burning the battery. It calls `poll` and the kernel puts it to sleep. When data arrives, the kernel wakes it. Waking a sleeping program is not free: the kernel has to find a processor for it and restart it.

### Bottleneck

In a pipeline the slowest stage sets the speed of the whole thing. That stage is the **bottleneck**. Making any other stage faster does not help. Making the bottleneck slower hurts everything. Section 5 shows a case where this mattered.

## 2. The old loop

Before this change, the receiving side worked like this:

```text
repeat forever:
    poll(...)                 # sleep until something is ready
    record = recv(socket)     # take ONE record
    packet = check(record)    # authenticate, decrypt, validate
    write(adapter, packet)    # deliver it
```

That is **three system calls for every packet**, and the first one, `poll`, did no useful work. If ten records were already waiting, the loop still asked "is anything ready?" ten times and was told "yes" ten times.

On the gateway it was worse. One process serves up to 32 device slots, and its single `poll` watches four sources per slot plus one more, so up to 129. The kernel has to look at every one of them each time. With 32 slots, about a third of the gateway's time per received record went into that one call.

The sending side never had this problem. It already took up to four packets from the adapter per wakeup.

## 3. The new loop

```text
budget = 1
repeat forever:
    poll(...)
    if the previous turn used its whole budget AND this poll returned at once:
        budget = min(maximum, budget * 2)        # there is a backlog, take more
    taken = 0
    while taken < budget:
        record = recv(socket)
        if nothing was waiting:
            budget = max(1, taken)               # we overshot, remember the real depth
            break
        deliver(check(record))
        taken = taken + 1
```

The count of records taken per wakeup is the **budget**. The default maximum is four. The rules were chosen so the loop is never worse than the old one in a way that matters:

1. **It never waits for more data.** It only takes what is already there. A single packet is handled exactly as fast as before. This protects interactive traffic such as typing, calls and games.
2. **It starts at one.** For sparse traffic the budget stays at one and the loop is identical to the old one.
3. **It grows only on evidence.** The budget doubles only when two things are true: the last turn used everything it was allowed, and the next `poll` returned in under 50 microseconds, which means data was already queued. A `poll` that had to sleep is not evidence of a backlog.
4. **It shrinks at once.** A `recv` that finds nothing is a wasted system call. When that happens the budget drops to the number of records actually found.
5. **It is bounded.** At most eight records, and at most 500 microseconds, per turn. Then the other direction and the control messages get their turn.
6. **It rechecks permission.** Before every further record the worker checks again that the session has not expired.
7. **It keeps order.** Records are delivered in the order they arrived. A record that fails a check is dropped on its own and does not affect the ones around it.
8. **It stays fair.** In a turn where both directions have work, the worker sends as many packets as it just received, at least one and at most four.

### Worked example

Suppose 21 records are waiting and the maximum is eight. Each line is one wakeup.

| Wakeup | Budget | Records taken | Why |
|---|---|---|---|
| 1 | 1 | 1 | start at one |
| 2 | 2 | 2 | last turn used its budget and `poll` returned at once |
| 3 | 4 | 4 | same again |
| 4 | 8 | 8 | same again, now at the maximum |
| 5 | 8 | 6, then an empty read | only six were left, so the budget falls to 6 |

Twenty-one records took five `poll` calls instead of twenty-one. The price was one empty `recv`. A sequence of this kind, including a refused packet in the middle, is a test case in [pressure.cpp](../vpn/tests/pressure.cpp).

### Why four and not eight

Eight was faster for uploads in the kernel test. But in the client loop test, a budget of eight raised packet loss in two-way traffic from under 1% to between 2% and 4%, and the cause was not found. A budget of four did not show that. Four is the largest value with no unexplained side effect.

## 4. What was measured

Both tests run each configuration ten times in shuffled order and compare each run with the old loop in the same round. Comparing inside a round cancels slow drift of the machine. The ranges below are the middle value (median) of those ten comparisons across packet sizes.

**Client loop, both ends in userspace, 840 runs.** Packet sizes from 64 to 1,420 bytes.

| Direction | Budget 4: data per second | Budget 4: CPU per byte |
|---|---|---|
| one direction | +34% to +40% | −26% to −29% |
| both directions at once | +31% to +38% | −23% to −27% |

**Gateway with the real kernel driver, 860 runs.** Only the gateway's budget was changed.

| Direction | Slots watched | Budget 4: data per second | Budget 4: CPU per byte |
|---|---|---|---|
| upload | 32 | +48% to +89% | −26% to −46% |
| upload | 1 | +21% to +31% | −10% to −25% |
| download | 1 and 32 | no measurable change | no measurable change |
| both directions | 1 and 32 | unclear: results varied more than the effect | unclear |

Upload is where the gateway receives, so that is where the gateway's drain can help. In a download the gateway only receives small control messages, so "no change" is the expected answer.

**Sparse traffic.** With 3,000 packets spaced half a millisecond apart, a budget of eight caused 2 to 5 empty reads per run and no visible change in CPU time. A budget of four was not run in this particular test. It cannot overshoot by more than eight does.

## 4a. The mathematics behind the gain

You can predict the result with two numbers and one line of algebra.

**Step 1. Count the cost per packet.** Call the time of one wait *w*. Call the time of everything else for one packet *a*: reading it, checking and decrypting it, and delivering it. Call the number of waits per packet *p*. The old loop waits once per packet, so *p* = 1. With a budget of four and a backlog, the loop waits once per four packets, so *p* = 0.25. The time per packet is

$$T(p) = a + w\,p$$

**Step 2. Turn time into speed.** If the receiver is the slowest stage, it is busy all the time. A worker that needs *T* seconds per packet delivers 1/*T* packets per second. So the speed-up over the old loop is the old time divided by the new time:

$$g(p) = \frac{T(1)}{T(p)} = \frac{a+w}{a+w\,p}$$

**Step 3. Put in numbers.** In the user-space test at 1,420 bytes the fitted values are *a* = 1.57 µs and *w* = 0.92 µs. Then

$$g(0.25) = \frac{1.57 + 0.92}{1.57 + 0.92 \times 0.25} = \frac{2.49}{1.80} = 1.38$$

The measurement gave 1.37, with a 95% interval of 1.33 to 1.40.

**Step 4. Find the limit.** Even an infinite budget cannot remove *a*. Setting *p* to zero gives the best possible gain:

$$g_{\max} = \frac{a+w}{a} = 1 + \frac{w}{a}$$

Here that is 1 + 0.92/1.57 = 1.59. A budget of four already reaches 1.38 of that 1.59. This is **Amdahl's law**: if a part takes a fraction *f* of the time, making that part infinitely fast speeds the whole up by at most 1/(1 − *f*).

**Step 5. See why a full gateway gains more.** The gateway's wait has to look at every slot. Over 129 descriptors *w* is 1.54 to 1.93 µs, against 0.27 to 0.61 µs over 5. A bigger *w* with the same *a* means a bigger gain, and that is what the kernel test showed: 1.48× to 1.86× with 32 slots, 1.19× to 1.32× with one.

**Step 6. CPU per byte.** The fraction of processor time saved is

$$s(p) = \frac{T(1)-T(p)}{T(1)} = \frac{w\,(1-p)}{a+w}$$

With the numbers of step 3 that is 0.92 × 0.75 / 2.49 = 28%. The measured saving for the receiver was 27% (2.47 µs down to 1.81 µs).

### How *a* and *w* were found

Each run reports its waits per packet and its time per packet. Plot one point per run, with waits per packet across and time per packet up. The points fall close to a straight line. The slope of that line is *w* and its height at zero is *a*. The standard way to draw the best line through points is **least squares**, and the value **R²** says how much of the up-and-down of the points the line explains: 1.00 is perfect. In the user-space test R² was 0.94 to 0.98.

### How we know it was not luck

Run something twice on a computer and you get two different times. So one fast run proves nothing. Three tools deal with that.

- **Pairing.** Each of ten rounds ran every setting once, in shuffled order. The new loop is compared with the old loop from the same round. If the machine was slow in round 7, it was slow for both, and the ratio cancels it.
- **The sign test.** If the drain did nothing, each round would be a coin toss: faster or slower. Ten heads in a row has probability (½)¹⁰, about one in a thousand. Counting "ten tails" as equally surprising doubles it to 0.002. At a budget of four the drain was faster in 140 rounds out of 140 in the user-space test, and 60 out of 60 for uploads through the kernel gateway.
- **Confidence intervals.** "1.37× (1.33 to 1.40)" means the ten rounds averaged 1.37, and that a range built this way contains the true value 95 times out of 100. An interval that contains 1.00 means "no proven change". That is what the gateway download results look like.

The averages are **geometric means**, the right average for ratios: a doubling and a halving average to "no change" instead of 1.25.

### Two cross-checks

- **Capacity.** *T* = 2.47 µs per packet means at most 1/2.47 µs = 404,000 packets per second. The old client delivered 412,000. At a budget of four, 1/1.81 µs = 553,000 predicted and 562,000 delivered.
- **Loss.** A receiver that can take 404,000 packets per second from a sender offering 634,000 must drop 1 − 404/634 = 36%. The measured loss was 34.7%. So the "loss" in these tests is simply the gap between a fast sender and a slower receiver, and the drain narrows the gap.

The fitted tables for every packet size are in [path-drain/model.md](benchmarks/path-drain/model.md), [gateway-drain/model-slots1.md](benchmarks/gateway-drain/model-slots1.md) and [gateway-drain/model-slots32.md](benchmarks/gateway-drain/model-slots32.md). Run `python3 -B vpn/bench/drain_model.py` to recompute them.

## 5. The surprise: a faster client made downloads slower in the test

In the kernel test, turning the **client's** drain on made downloads about 18% slower. That looked like a reason not to enable it. The cause turned out to be the test bench, and it is worth understanding because it is a classic performance trap.

1. In that test the gateway was the bottleneck. It was busy 100% of the time.
2. The old client was, by coincidence, almost exactly as slow as the gateway. So the client was nearly always busy too, and almost never went to sleep.
3. The drain made the client faster. It now finished early, found nothing waiting, and went to sleep, about six times as often as before.
4. Somebody has to wake a sleeping program. In this test both ends ran on the same machine, connected by the kernel's loopback path, where the receive work happens inside the sender's own `write` call. So **the gateway paid for waking the client**, about 5 microseconds each time.
5. The gateway was the bottleneck, so making it 22% more expensive made everything 18% slower.

The same algebra covers it. If each wake costs the sender *c* and the receiver now sleeps on Δ*q* more packets than before, the sender's time per packet rises from *T* to *T* + *c*·Δ*q*. Here *T* = 2.29 µs, *c* ≈ 5 µs and Δ*q* = 0.099, so throughput is multiplied by 2.29 / (2.29 + 0.50) = 0.82. The measured factor was 0.82.

The check: the kernel can be told to keep idle processors spinning instead of sleeping, which makes waking nearly free. With that setting the slowdown disappeared (the result went from −19.5% to +2.5%) while the client still slept just as often. So the wake-up cost was the cause.

On a real network this cannot happen. The gateway's `write` ends at its network card. The phone is woken by its own network hardware, at its own expense. That is why the client drain is enabled: the test that looked bad was measuring the bench, and the test where the client was the slow part showed a clear gain.

Full data: [gateway-drain, "Why the client drain slows downloads here"](benchmarks/gateway-drain/README.md#why-the-client-drain-slows-downloads-here).

## 6. Other changes made in the same work

| Change | What was wrong | What it does now | Default |
|---|---|---|---|
| Send accounting | When the outgoing network buffer was full, a packet was dropped but reported as sent, and counted in the sent-bytes total | The record layer reports one of three outcomes: delivered, dropped or failed. Only delivered packets count as sent | on |
| Renewal under loss | The client decided when to change keys by counting records it received. If packets were being lost, it undercounted how many the gateway had sent. Above 6.25% loss the gateway could use up its key before the client asked for a new one | Every record carries a sequence number. The client now also looks at the highest number it has authenticated, which loss cannot hide | on |
| Path counters | There was no way to see how many system calls, drops or wakeups a worker made | Counters for all of these, printed as one line when a worker ends. They contain no addresses, keys or packet contents | compiled out unless `FW_PATH_COUNTERS` is defined |
| Rate-based renewal reserve | At 1 Gbit/s the fixed safety margin before a key runs out lasts 0.74 seconds | The client can ask for a new key earlier, based on how fast it is using the current one | off. It is tested as arithmetic only, not under load |
| Path budget | The overhead a record adds to a packet was not written down as code | A small tested function: 55 bytes for the current profile, so a 1,420-byte packet becomes a 1,475-byte datagram | not used by any path yet |

Nothing on the wire changed. An old client works with a new gateway and the other way round. No key, limit or lifetime was extended.

## 7. Defaults and switches

| Where | Setting | Default | To restore the old loop |
|---|---|---|---|
| Gateway (`fortiswired`) | environment variable `FW_RECEIVE_BURST` | 4 | `FW_RECEIVE_BURST=1` |
| Client (Android, iOS, macOS, Linux) | `Supervisor::receive_burst` in [point_worker.hpp](../vpn/include/point_worker.hpp) | 4 | set it to 1 |

Valid gateway values are 1, 2, 4 and 8. Any other text selects 1, so a typing mistake falls back to the simplest loop. The two ends are independent: neither can tell what the other uses.

The mobile apps compile this code into their native library, so they get the new default the next time that library is built from this revision.

## 8. What is not proven

- **No physical phone, no battery measurement.** The drain lets a fast client sleep more often for shorter periods. Whether that saves or costs energy on a phone is unknown.
- **No real network.** Every test ran both ends on one machine over loopback.
- **Not the whole gateway.** Local sockets stood in for the real network adapters, so routing, firewall and address translation were left out. The 31 other slots were idle.
- **arm64 only.** Node OS gateways run on x86-64.
- **No latency percentiles, no TCP, no mixed packet sizes, no long runs.**
- **Two-way traffic through the kernel path is unresolved.**

If any of these shows a problem, the switches in section 7 restore the old behaviour without a rebuild on the gateway.

## Glossary

| Term | Meaning |
|---|---|
| Packet | A block of bytes with an address, the unit the internet carries |
| Record | One encrypted, authenticated unit of FortisWire data. Today it holds one packet |
| Kernel | The core of the operating system. It owns the hardware |
| System call | A request from a program to the kernel. Much more expensive than a function call |
| `poll` | A system call that sleeps until one of several sources has data |
| Wakeup | The kernel restarting a sleeping program because its data arrived |
| Budget | The largest number of records the loop takes in one wakeup |
| Bottleneck | The slowest stage of a pipeline. It sets the speed of the whole |
| Loopback | A network path that never leaves the machine. Convenient for tests, but sender and receiver share one kernel |
| Median | The middle value of a sorted list. It is not thrown off by one unusual run |
| Slot | One reserved place for a device on the gateway |
