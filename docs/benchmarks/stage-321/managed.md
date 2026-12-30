# London managed path qualification, 30 December 2026

## Scope

The test opened an independent /dev/fortiswire-gateway factory on each London host running 6.18.66-fortis. The managed client used transfer() and the gateway used Association with its real descriptor, connected UDP on loopback, an authenticated test peer and synthetic inner IPv4 traffic. The K marker is mandatory. A UNIX datagram socket represents each TUN. The dispatcher polls 32 idle listeners plus the test association. This measures one active association. It does not simulate 32 paying users, the Internet, a mobile radio or a full account login.

Only the receiving client switched between the Stage 3.21 implementations at widths 64 and 8,192. The installed kernel kept its current receive logic. Download exercises the change. Upload provides a useful control for host noise. Duplex includes both directions. Neither binary changes the live daemon or its policy. This test does not compare the previous release with all changes in Stage 3.21.

## Reproduction on an authorized isolated test host

Use the Stage 3.21 lab dependencies, Alpine x86-64, the installed FortisWire gateway driver, an unprivileged test account at UID and GID 1000 and a private temporary directory. Build from vpn with the pinned libaegis and matching headers. The ordinary guest benchmark retains its original behavior. FW_ISOLATED_HOST_LAB drops groups and privileges after opening the factory and setting socket buffers and before loading credentials.

```sh
for w in 64 8192; do
  g++ -static -O3 -std=c++20 -Iinclude -Itests -I"$AEGIS_INCLUDE" \
    -DFW_ISOLATED_HOST_LAB -DFW_REPLAY_CANDIDATE="$w" \
    -DFW_AEGIS_MANAGED -DFW_KERNEL_GATEWAY -DFW_PATH_COUNTERS \
    bench/gateway_path.cpp "$AEGIS_LIB" -lssl -lcrypto -pthread -o "path$w"
done
```

Use freshly generated credentials from tests/credentials.sh. The targets require only ca.pem and client and server leaf certificates and keys. Check artifact hashes, disable core dumps and remove temporary files on exit. The local CA key stays off both hosts. Check for fresh idle session counts and unchanged capacity before each bounded trial. Stop on a failed guard. Do not install a different driver on a serving host for this test.

The managed smoke run sent 10,000 download packets at each width per host. The main comparison used six blocks with alternating order. For each block run down, up and duplex in that order. Within each direction compare 64 then 8192 for odd blocks and the reverse for even blocks. Each command has a 12-second timeout followed by a one-second pause.

```sh
doas -n timeout 12 ./path64 w64 down 1400 50000 4 32 4
```

The numbers mean packet bytes, packets per enabled direction, gateway burst, idle slots and client burst. Use the paired_transport.py script from vpn/bench to validate the trial count and order. It reuses path_report.py to interpret the measured rows. Only the managed worker uses the kernel. The separate reference library tests ran before these blocks with the same disposable identities using the research branch at 1f6d6a2. The first launcher attempt stopped before collecting data because the host lacked the nice utility. The managed binary sets its own low priority.

## Reading the results

The rows report delivered IP payload divided by time through the last delivery. Duplex combines directions. CPU time sums the client and gateway worker threads per delivered packet. It excludes the generator and sinks. The harness counts deliveries by length and direction. It does not inspect every payload or locate the exact queue responsible for a missing packet. The reference library program compares each message byte for byte.

The report shows separate sample medians and the median of within-block percentage changes. These need not match. The bracketed range is the minimum and maximum paired change, not a confidence interval. A small mixed-sign difference from six pairs is insufficient to establish an improvement. The test uses synthetic traffic and no deliberately delayed packets. It cannot quantify the value of tolerating real reordering.

## Results and decision

The two London hosts completed 72 managed unpaced trials plus four smoke trials. All 2,400,000 single-direction packets were counted at their sinks. Across 24 duplex trials, upload delivered 871,890 of 1,200,000 packets and download delivered all 1,200,000. The client counted 1,200,000 upload records sent with zero send drops. The gateway receive count was already down to 871,890. That narrows the investigation to the interval between client send and successful gateway receive. It does not prove a kernel queue overflow. The missing direction uses the unchanged kernel receiver.

| Paired median change from 64 to 8,192 | London A | London B |
| --- | ---: | ---: |
| Download Mbps | −3.3% | −8.1% |
| Upload Mbps | −8.1% | +3.5% |
| Duplex combined Mbps | −4.4% | −1.2% |
| Download CPU time per delivered packet | +4.2% | +2.7% |

The download medians lean slower on both nodes. Every throughput comparison included both wins and losses. Even the upload control moved substantially. There is no demonstrated speed gain or dependable estimate of a slowdown. Keep 64 as the default until a controlled reordering experiment quantifies recovered goodput and the CPU trade-off. The unpaced duplex result is a separate qualification failure at saturation.

For the reference library both DTLS versions negotiated successfully in all 24 fresh associations, each carrying 10,000 verified messages. DTLS 1.3 took longer to establish in all 12 matched pairs. Median handshake times went from 12.52 to 19.80 ms on A and from 12.37 to 20.75 ms on B. The corresponding payload medians in Mbps went from 193.22 to 189.62 on A and 171.61 to 188.45 on B. These are localhost timings for the same library at each end. A real WAN handshake may have a different result. Keep the transport experiment isolated until a matching FortisWire adapter and independent peer can verify the full managed flow.

The account-page test/free-gateway.sh suite separately completed locally with 183 passes, one skipped browser test and zero failures. No production customer credentials or live account approvals were exercised.

## Lower-load control

After the unpaced runs finished, repeat duplex with 20,000 packets per direction, 50 microseconds of sleep after each generated packet on each source thread and width order 64, 8192, 8192, 64. The OS adds scheduling time, so the sleep value is not a guaranteed offer rate.

```sh
doas -n env FW_PATH_GAP_US=50 timeout 12 ./path64 w64 duplex 1400 20000 4 32 4
```

All 320,000 packets arrived in the eight paced trials. Median combined rates were 155 and 177 Mbps on A and 174 and 176 Mbps on B for the smaller and larger windows respectively. The source sleep and scheduling dominate this test. Two pairs cannot justify a speed claim or a safe bandwidth ceiling.

## Recompute from the working tree root

```sh
python3 -B vpn/bench/paired_transport.py docs/benchmarks/stage-321/*-paired.txt docs/benchmarks/stage-321/*-paced.txt
```

Both hosts returned to an empty temporary test directory list with the original 32-channel policy and zero counted sessions. No daemon or kernel upgrade was performed. Before any promotion, test a booted candidate kernel in a disposable guest, collect socket and kernel queue drops, sweep offered rates with measured send timestamps and inject controlled reordering. Repeat across a routed link with real phones and managed admission, including replacement and failure during sustained duplex traffic.
