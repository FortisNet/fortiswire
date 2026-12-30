# Manual gateway stress test

Run from the FortisWire repository root. The driver builds the current checkout
and creates a disposable client container and managed gateway for each node.
Each pair has its own internal Docker network with no published ports.
Choose an unused report filename for each run.

```sh
# Smoke test. All 60 tunnels should survive lowering the target to 32.
python3 vpn/point/stress.py --nodes lab1 --users 60 --seconds 2 --report /tmp/smoke.json

# Four independent gateways, 50 users each.
python3 vpn/point/stress.py --nodes a b c d --users 200 --report /tmp/run200.json

# Five independent gateways, 60 users each. Six holds of 10 seconds plus setup,
# transitions and shutdown. Per user, request up to 100 echoes/sec of 1100 bytes.
python3 vpn/point/stress.py --nodes a b c d e --users 300 --seconds 10 \
  --pps 100 --payload 1100 --report /tmp/run300.json
```

No scheduled job, production endpoint, real subscriber account or live slot
configuration is involved. Standard Python test discovery exercises only the
driver logic. Run those checks with `python3 -B -m unittest discover -s vpn/point -p test_stress.py`.

## Equipment and node selection

Use a Linux or macOS driver with Python 3.10+, OpenSSL 3+, Docker CLI, a local
Unix-socket Linux engine with the `fw-core:local` build image, and room for the
load generators. Each target engine needs Linux TUN, cgroup v2 with
`memory.peak`, and the local image `fortis-kernel-toolchain-qualification:20261202`
(or use `BUILDER` to name an equivalent trusted image). The gateway gets a
one-core CPU quota, 436 MiB of RAM, no additional swap and four dispatch workers.
Each client container also uses CPU and RAM on the test host. Check host capacity
before starting. Shared host contention can dominate latency.

A plain name creates a replica on the local engine. To distribute the run,
use `name@context` with existing Docker contexts on dedicated test machines.
The driver checks for a Unix socket or SSH and matching CPU architecture.
It copies the same Linux binaries and temporary fixture to each engine.
The client and its gateway stay on the same machine. Only Docker control traffic
travels between hosts. Use only trusted test engines with spare capacity.

```sh
# Example with two preconfigured test engines and four independent replicas
python3 vpn/point/stress.py --nodes a@lab-east b@lab-east c@lab-west d@lab-west \
  --users 200 --seconds 30 --report /tmp/distributed.json
```

For a sustained run, add `--soak-minutes 60`. The driver verifies a full
minute of traffic 60 times after growth. Every two minutes it reconnects
clients in groups of eight. This preserves the four-minute private session
lifetime. Rotations take extra wall time. They finish before lowering the
limit, since the test could not replace all users during a drain. Set the
per-phase hold below 46 seconds to fit three consecutive drain phases within
one session. The normal run never performs a long soak unless requested.

Use 1–8 unique node labels and at most 300 users. Each replica can hold up to
64 users. The remainder goes to the first names, one each. For example, 201
on four nodes becomes 51, 50, 50 and 50. Asking two nodes to serve 300 exits
before building. Use five or more to measure 300 active clients. Select
1–45 seconds per hold, 1–100 requests per second per client and 64–1100
payload bytes. Defaults are 10 seconds, 25 requests/sec and 900 bytes.

## What happens during a run

Each user has a unique temporary certificate, pinned identity, real encrypted
`fortis-link pool-client` process and gateway TUN. The client injects diagnostic
IPv4 UDP packets through a socket pair. An echo service bound to the inner
gateway address checks the lease. Replies must match the address, user,
sequence and payload. A reply arriving after 500 ms counts as unanswered.

The driver deliberately calls the conditional capacity command with the last
observed revision and limit. Existing clients continue sending through each
change. Every gateway must reach the phase before the common hold starts.

| Phase | Limit | Active per gateway for 300 on five | Draining per gateway |
|---|---:|---:|---:|
| Baseline | 32 | 32 | 0 |
| Grow | 48 | 48 | 0 |
| Grow | 64 | 60 | 0 |
| Lower | 48 | 60 | 12 |
| Lower | 32 | 60 | 28 |
| Drain | 32 with admission closed | 60 | 60 |
| Clients disconnect | 32 with admission closed | 0 | 0 |

Growth is scripted to test resizing under traffic. The test uses independent
managed private gateways with all slots available. Production app gateways can
share a pool and reserve slots. This run does not exercise the policy timer,
paid/free admission, billing, phone radios, internet egress or WAN failover.
Use the [controller and mixed tests](README.md) for the other gateway paths.

## Reading the report

Exit zero means all phases completed and checks passed. Inspect each node.

- `samples` shows capacity, process IDs with start times, CPU percent of one
  core between samples, cumulative CPU throttle events, peak cgroup memory
  in bytes and OOM kills. This includes the gateway container's sampling work.
  A healthy container can still have a dead gateway. The driver checks the
  supervisor and four workers as well as the Docker container state.
- `phases` shows the time for the command and the time until clients and checks
  are ready in milliseconds. Both include Docker overhead. Each hold reports
  verified replies, the least replies by a single user, the upper edge of
  the 95th percentile RTT bucket in milliseconds, and verified reply payload
  Mb/s. Compute achieved requests/sec per user as replies / seconds / connected.
  Each user waits for a reply before sending again. A slow path reduces load.
- `sent`, `lost` and `loss_pct` cover the whole run including transitions.
  A silent client during any hold, an invalid echo, a changed process,
  a capacity mismatch, a nonzero final connection count or over 1% unanswered
  on any node fails the run. Review even small losses and poor achieved rates.
  Passing alone establishes no production throughput guarantee.
- Check `errors` and `diagnostic` on failure. Missing samples or an unknown
  health result cannot prove a crash. A driver timeout or client-side failure
  can also stop a run. The shell fixture removes its containers, network and
  temporary keys on exit. After a lost host connection, check the affected
  engine for leftover `fw-point-` networks and their containers before retrying.

## Local reference run on 28 December 2026

FortisWire base `ff243f8`, Linux ARM64 Docker Desktop engine, eight shared
CPUs and 7.65 GiB total engine memory. All five managed gateways and all
generators shared that engine. These results help check repeatability.

| Phase | Live tunnels | Verified reply Mb/s across five | Worst node p95 upper bound |
|---|---:|---:|---:|
| Baseline | 160 | 124.0 | 3 ms |
| Grow to 48 | 240 | 190.2 | 2 ms |
| Grow to 64 | 300 | 239.2 | 2 ms |
| Lower to 48 | 300 | 236.6 | 3 ms |
| Lower to 32 | 300 | 238.9 | 2 ms |
| Drain | 300 | 239.2 | 2 ms |

With 10-second holds at up to 100 requests/sec and 1100 bytes, two of
1,620,688 requests missed the 500 ms deadline. Their cause is unknown.
At the 64-slot hold the verified rate was about 91 replies/sec per user.
All five gateways completed the rise from 48 to 60 active users in under
1.3 seconds each including control and verification overhead. All retained
the original processes and returned to zero active slots. No OOM kills or
CPU throttling were recorded. The largest gateway peak was under 54 MiB.

A separate 300-user run at up to 50 requests/sec, 900 bytes and 5-second
holds verified all 468,270 replies. In a separate fault check we stopped the
supervisor of an eight-user disposable gateway during the baseline. The run
failed and reported a stopped gateway even though Docker still showed a
running container. The regular stress command never kills a running gateway
to simulate a fault.

## Sustained runs and product failover

For a one-hour hold at the private profile's peak, use the following command
from the fortiswire root. Keep the report outside the source tree.

```sh
python3 vpn/point/stress.py --nodes a b --users 128 --seconds 10 \
  --soak-minutes 60 --pps 8 --payload 900 --report /tmp/private-hour.json
```

Each minute records its own replies, latency and process health. Between
measurement intervals the harness reconnects batches of eight every two
minutes to stay within the private transport lifetime. The gateway stays
running. The total wall time includes setup, transitions and rotations.
Use 0–60 soak minutes and 1–45 seconds per ordinary phase.

This command limits each private pin profile to 64. To test a **single**
expanded product pool with 247 or 252 devices, run the following from the
sibling account-page checkout. The test uses two isolated Linux gateways.
It checks real echo replies, paired growth, failover with the same tickets
and draining below the number of live clients.

```sh
FW_EXPANDED_TEST=1 FW_FAILOVER_TEST=1 sh tools/qualify-mixed.sh
FW_LONDON_PIN_MIGRATION=1 FW_EXPANDED_TEST=1 FW_FAILOVER_TEST=1 sh tools/qualify-mixed.sh
```

### Existing eight-slot gateways

Before upgrading an existing eight-slot installation, drain it and write
exactly `8` followed by a newline to the root-owned registry file
`dedicated-slots.v1`. Check the listener and lease receiver see the same
file and restart both before resuming. Never edit this profile while serving
clients. With 32 slots, slots 1–8 stay dedicated even when empty, slots 9–31
serve apps and slot 32 monitors health. Confirm a fresh coordinated grant
and a reported app budget of 23. Keep the file when rolling back to the
eight-slot migration build. Ordinary installations omit this file and
retain the compiled default. Invalid nonempty values stop startup.
