#!/usr/bin/env python3
"""Offline byte model: what each header-saving idea would put on the wire.

Usage: byte_model.py [csv]

Nothing here is measured. It is arithmetic over the record layouts in
fortiswire/record.hpp and fortiswire/compact_record.hpp and over stated
synthetic packet mixes, the same mixes bench/compact_model.cpp uses. Sizes
are outer IPv4 bytes per inner packet, link framing excluded.

Columns
  ordinary     one packet per record: 20 IP + 8 UDP + 5 prefix + 16 tag + 6 framing + packet
  compact-udp  the offline stateless codec: 18 bytes less for an eligible UDP packet
  compact-all  the same idea extended to TCP: the IPv4 header shrinks from
               6 framing + 20 to 10 bytes (marker, flags, DSCP/ECN, identification,
               TTL, peer address). The TCP header is kept whole. 16 bytes less.
  agg-K        K packets of this mix share one record: 49 outer + 4 record head,
               then 2 length bytes per packet. Limited to 16 members and 1,435
               plaintext bytes, so full-size packets never share.
  stateful     an assumed per-flow context in the style of ROHC: 28 bytes of
               IPv4+UDP become 3, 40 bytes of IPv4+TCP become 8, with the
               ordinary 6 framing bytes replaced by 2. These two figures are
               assumptions taken as typical steady-state values, not results.
"""
import sys

OUTER = 20 + 8 + 5 + 16
SINGLE = 6
MAX_PLAIN = 1435
MAX_MEMBERS = 16

# (inner size, protocol, share of packets)
WORKLOADS = [
    ('dns-like: 70 B query, 150 B answer', [(70, 'udp', .5), (150, 'udp', .5)]),
    ('voice: 20 ms frames, 160 B payload', [(188, 'udp', 1)]),
    ('game or telemetry: 64 B datagrams', [(64, 'udp', 1)]),
    ('quic download: two 1,350 B data per 70 B ack', [(1350, 'udp', 2 / 3), (70, 'udp', 1 / 3)]),
    ('tcp download: two 1,420 B data per 52 B ack', [(1420, 'tcp', 2 / 3), (52, 'tcp', 1 / 3)]),
    ('mixed: 40% tcp bulk, 30% quic bulk, 15% voice, 15% dns by packets',
     [(1420, 'tcp', .4 * 2 / 3), (52, 'tcp', .4 / 3), (1350, 'udp', .3 * 2 / 3), (70, 'udp', .3 / 3),
      (188, 'udp', .15), (70, 'udp', .075), (150, 'udp', .075)]),
]

def ordinary(size, proto): return OUTER + SINGLE + size
def compact_udp(size, proto): return ordinary(size, proto) - (18 if proto == 'udp' else 0)
def compact_all(size, proto): return ordinary(size, proto) - (18 if proto == 'udp' else 16)
def stateful(size, proto): return OUTER + 2 + size - (28 - 3 if proto == 'udp' else 40 - 8)

def aggregated(kinds, k):
    """Mean outer bytes per packet when up to k consecutive packets of the mix share a record.

    Packets are drawn in proportion to their shares. A record takes packets
    while they fit. The expectation is taken exactly over the mix by walking
    a long deterministic sequence built from the shares.
    """
    sequence = []
    credit = [0.0] * len(kinds)
    for _ in range(6000):
        for i, (_, _, share) in enumerate(kinds): credit[i] += share
        i = max(range(len(kinds)), key=lambda j: credit[j])
        credit[i] -= 1
        sequence.append(kinds[i][0])
    total = 0
    members = 0
    used = 4
    for size in sequence:
        if members and (members == min(k, MAX_MEMBERS) or used + 2 + size > MAX_PLAIN):
            total += OUTER + used
            members, used = 0, 4
        members += 1
        used += 2 + size
    total += OUTER + used
    return total / len(sequence)

def main():
    csv = len(sys.argv) > 1 and sys.argv[1] == 'csv'
    names = ['ordinary', 'compact-udp', 'compact-all', 'agg-2', 'agg-4', 'agg-8', 'stateful']
    if csv: print('workload,' + ','.join(names))
    else:
        print('| Workload | Ordinary, bytes per packet | Compact UDP | Compact UDP and TCP | 2 per record | 4 per record | 8 per record | Stateful, assumed |')
        print('|---|---|---|---|---|---|---|---|')
    for name, kinds in WORKLOADS:
        mean = lambda f: sum(share * f(size, proto) for size, proto, share in kinds)
        base = mean(ordinary)
        values = [base, mean(compact_udp), mean(compact_all)] + [aggregated(kinds, k) for k in (2, 4, 8)] + [mean(stateful)]
        if csv: print(f'"{name}",' + ','.join(f'{v:.1f}' for v in values))
        else:
            cells = [f'{base:.1f}'] + [f'{v:.1f} (−{abs(100 * (1 - v / base)):.1f}%)' for v in values[1:]]
            print(f'| {name} | ' + ' | '.join(cells) + ' |')

if __name__ == '__main__':
    main()
