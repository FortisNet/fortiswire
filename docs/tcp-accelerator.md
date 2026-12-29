# TCP accelerator and session receive queue

Two changes to the managed gateway, December 2026. Both concern packets that get lost.

| Change | Default | Where |
|---|---|---|
| TCP accelerator: the gateway ends web connections itself and uses BBR | **on** in Node OS, `/etc/fortis/fortiswire.accelerator-off` turns it off | `fortiswired --accelerate`, [accelerator.hpp](../vpn/include/accelerator.hpp), firewall rules in Node OS |
| Larger receive queue for an admitted session, 1 MiB instead of 208 KiB | **on**, `FW_RECEIVE_BUFFER=system` turns it off | [gateway_association.hpp](../vpn/include/gateway_association.hpp) |

Nothing here has run with real customers or on a public network. All results come from two virtual machines on one computer, with simulated delay and loss.

## Why web traffic gets faster

A TCP sender does not know how fast a path is. It sends some data, waits for the receiver's confirmation and then sends more. Two things hold it back.

1. **Packet loss.** Most servers use a method called CUBIC. It reads every lost packet as "the path is full" and slows down. On Wi-Fi and mobile links packets also get lost because of radio noise. CUBIC slows down for those too, again and again, and never reaches the real speed of the link.
2. **Distance.** Speeding up and repairing a loss both take round trips. The longer the round trip, the longer each step takes.

Without the accelerator the gateway only passes packets along. The website is the sender, and it has to cope with the whole path, including the customer's radio link.

```text
off   customer <------------- one TCP connection -------------> website
on    customer <--- TCP, BBR ---> gateway <--- TCP ---> website
```

With the accelerator the gateway is the sender on the customer's side, which changes both things.

- **BBR replaces CUBIC on the difficult half.** BBR measures how much data actually arrives per second and the shortest round trip, and sends at that rate. A few lost packets do not change the measurement, so it keeps going. **This is where most of the gain comes from.**
- **Losses are repaired from nearby.** The gateway already holds the data. It resends over the short half, and the website never notices.

For uploads the same applies to the half between gateway and website. On the first half the customer's own device is the sender, and we cannot change its method.

An earlier trial without a tunnel separated the two effects. Over a 40 ms link with 1% loss, downloads reached 2.5 Mbit/s directly, 2.5 with a split and CUBIC on both halves, and 94 with a split and BBR. Splitting alone did nothing there.

### When it does not help

- On a good, short connection there is nothing to repair.
- Sites that already send with BBR gain almost nothing. In the same trial they reached 94 Mbit/s directly.
- QUIC (HTTP/3) and other UDP traffic is not touched. A lot of phone traffic uses QUIC.
- Uploads over a lossy first half stay slow, because the customer's device is the sender.
- Small files finish before the sending method matters much.

## Measurements

The real gateway with kernel encryption, a TUN device and the Node OS firewall, between two virtual machines. The customer's link is 100 Mbit/s. The website sends with CUBIC. Four rounds, off and on in alternating order, median Mbit/s with the range in brackets. 160 transfers, none failed. [Raw rows](benchmarks/tcp-accelerator/speed.csv)

| Path (round trip and loss: customer side, website side) | Direction | Off | On |
|---|---|---:|---:|
| Lossy link: 40 ms 1%, 10 ms 0% | download | 2.2 (1.8 to 2.4) | **90.6** (90.4 to 90.9) |
| Far gateway: 150 ms 0.1%, 10 ms 0% | download | 8.5 (4.6 to 15.7) | **67.4** (64.5 to 68.7) |
| Far website: 20 ms 0%, 150 ms 0.1% | upload | 8.4 (2.8 to 11.7) | **70.8** (67.7 to 75.2) |
| Far website | download | 18.0 (11.8 to 23.1) | 12.1 (4.7 to 21.6) |
| Lossy link | upload | 2.4 (2.2 to 2.7) | 2.6 (2.0 to 3.7) |
| Far gateway | upload | 5.9 (3.3 to 18.7) | 10.6 (7.2 to 17.7) |
| Nearby: 20 ms 0%, 10 ms 0% | download | 91.9 | 91.9 |
| Nearby | upload | 94.3 | 94.1 |

The three rows with a clear gain are the ones where the gateway sends over the difficult half. In the far website download the website still sends over the difficult half with CUBIC, so nothing improves: the ranges overlap and the lower median is within the noise.

Fetching a 256 KiB file, median of 12, in milliseconds:

| Path | Off | On |
|---|---:|---:|
| Nearby | 209 | 164 |
| Lossy link | 409 | 323 |
| Far gateway | 989 | 1,025 |
| Far website | 1,052 | 1,108 |

Small files gain a little on short paths and lose about 4% to 5% on long ones, where BBR starts more carefully than CUBIC.

### Cost on one CPU

No simulated delay, one virtual CPU per machine, five runs each. The CPU was the limit in every run.

| Direction | Off | On | Change |
|---|---:|---:|---|
| Download | 1,158 Mbit/s | 1,353 Mbit/s | +17%, faster in 5 of 5 |
| Upload | 1,734 Mbit/s | 2,124 Mbit/s | +22%, faster in 5 of 5, once by only 0.1% |

[Raw rows](benchmarks/tcp-accelerator/cpu.csv)

So the extra copy does not cost throughput here. The likely reason is that the kernel can handle the accelerator's own connections in larger pieces than single packets. That was not measured separately.

## How it works

1. Node OS marks new TCP connections from a tunnel to port 80 or 443 at a public address and hands them to a local listener (`tproxy`).
2. The accelerator accepts the connection and dials the same address and port from the host.
3. It copies bytes both ways on one thread. It stops reading from one side while more than 128 KiB for the other side is unsent, so a slow customer slows the website down instead of filling memory.
4. A half close is passed on after the data before it. If one half is reset, what it had already sent is delivered first, and then the reset is passed on.

**It fails open.** `tproxy` only matches while something listens. If the process is stopped, new connections are forwarded as before. The process also closes its listener when it holds 1,024 connections or when TCP memory on the host reaches the kernel's low mark (`tcp_mem`), and opens it again at three quarters of either. Above 128 connections per tunnel address the firewall forwards the rest.

**Limits on what it can do.** It drops to UID 65532 without capabilities before the first connection. Its connections leave from the host, which skips the forward policy, so the firewall limits that user to web ports at public addresses. The program checks the same itself.

**One customer cannot get another's data.** A slot's next customer gets the same tunnel address. Every accelerated connection is bound to its adapter by index, and all connections of an adapter end when it disappears.

**TLS is untouched.** Only TCP ends at the gateway. Plain HTTP passes through this process's memory. No address, name or per-customer figure is logged.

## Safety checks

Real managed gateway, kernel records, TUN devices and the exact Node OS rules. [checks.sh](benchmarks/tcp-accelerator/lab/checks.sh), [output](benchmarks/tcp-accelerator/checks.txt)

| Check | Result |
|---|---|
| 8 MiB there and back with half close, and 4 MiB at 1% loss | every byte correct |
| Refused port, unreachable site | reset within 1 ms |
| Server answers and resets during an upload, 8 times | answer delivered 8 of 8 |
| Private address, the gateway itself, port 8080, a tunnel address of another slot | blocked |
| The accelerator's user dials a private address | blocked by the firewall |
| Capabilities of the running process | none |
| 150 connections from one customer | all work, 22 of them forwarded |
| 1,200 connections from ten customers | 1,193 to 1,200 work, the process holds about 1,024 |
| Afterwards | accelerates again by itself |
| Tunnel withdrawn with 40 open connections | all closed |
| Process stopped | new connections are forwarded |
| 100 downloads that nobody reads, with the memory budget of a 436 MiB host | cleared within 9 s, another customer is served meanwhile |

Two faults were found and fixed on the way. A reset from the server discarded the answer it had just sent, which broke 4 of 5 fast uploads. And downloads that nobody read could hold the host's whole TCP memory budget: stuck connections are now ended after 5 seconds when memory is short, and a website may send at most 2 MiB ahead.

## Unit tests

[accelerator_relay.cpp](../vpn/tests/accelerator_relay.cpp) runs the real relay over loopback and provokes each failure. CI runs it on x86-64 with the kernel's BBR and checks that both halves use it, then again with the address and undefined behaviour checks.

```sh
make -C vpn accelerator-coverage   # fails unless every line of accelerator.hpp is reached
make -C vpn accelerator-sanitize
```

Run them in the host's network namespace. `FW_REQUIRE_BBR=1` refuses a kernel without BBR. Reaching every line does not prove every input. Node OS tests its rules and the switch in the same way.

The [research paper](../papers/FortisWire.pdf) derives why the usual sender cannot fill a lossy link and BBR can, and compares the prediction with these measurements.

## Session receive queue

A record that arrives while the gateway process is busy waits in the socket's receive queue. The kernel's default holds 93 full-size records. At 300 Mbit/s that is about 4 ms. If the process is held up for longer, for instance because the virtual machine did not get CPU time, records that already reached the host are lost, and TCP slows down for each loss.

The queue is now 1 MiB. Only an admitted session gets it. Listeners and unfinished handshakes keep the default, so strangers cannot make the host hold more.

Same two machines, four runs each, default against 1 MiB, median values. UDP is paced at 284 Mbit/s. In the paused rows every gateway process was stopped ten times a second. [Raw rows](benchmarks/tcp-accelerator/receive-queue.csv)

| Load | Pause | Lost at the socket | Result |
|---|---|---|---|
| UDP upload | none | 0 → 0 | no loss either way |
| UDP upload | 5 ms | 930 → **0** | 1.9% → **0%** lost |
| UDP upload | 20 ms | 8,405 → 858 | 16.7% → 1.7% lost |
| TCP upload, one CPU | none | 3,264 → 42 | 1,875 → **2,276 Mbit/s** (+21%), faster in 4 of 4 |
| TCP upload, four CPUs | none, 5 and 20 ms | 3,458 to 4,014 → 39 to 68 | no clear change in speed, runs vary by a factor of two |

It only affects traffic **from** the customer. A larger queue would not be faster: once nothing is lost, more room only adds waiting time. A full 8 MiB queue would hold about 430 ms of traffic at 100 Mbit/s.

## Limits of the evidence

- Two arm64 virtual machines on one computer. Real networks lose packets in bursts and share links with other traffic. Independent random loss flatters BBR, so expect smaller gains.
- BBR version 1, as in Linux 6.18. It can take more than its share from CUBIC traffic on the same link.
- The customer's connection is accepted before the website has answered. An unreachable site shows up as a reset instead of a refusal or a timeout.
- Up to seven of 1,200 connections were reset when the process closed its listener because it was full.
- One tunnel at a time in the speed runs. Not tested: many active customers, real phones, roaming and failover with accelerated connections, and the speed on x86-64.

Before a wider trial: one qualification host, a real phone on a mobile network, off and on in turns.

## Turn it on or off

Node OS starts it with every exit gateway unless `/etc/fortis/fortiswire.accelerator-off` exists. See [the Node OS guide](https://github.com/FortisNet/node-os/blob/main/docs/fortiswire-managed-gateway.md#tcp-accelerator). It needs a gateway package built from this version, and a kernel with BBR, `nft_tproxy`, `nft_socket` and `nft_connlimit`. The Node OS x86-64 kernel has them.

## Repeat the tests

The tools and scripts are in [benchmarks/tcp-accelerator/lab](benchmarks/tcp-accelerator/lab). They extend the [two-guest lab](benchmarks/two-guest-lab/README.md): build its kernel with `arm-kernel.sh` from this directory, add `web`, `render`, `asuser`, `common.sh`, the Node OS `nftables.nft` and an `nft` binary under `/nftlib` to the guest, and use `checks.sh`, `speed.sh` or `cpu.sh` as the matrix.
