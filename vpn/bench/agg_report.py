#!/usr/bin/env python3
"""Paired report for the shared-record experiment (plan phase 8). Offline tool.

Run labels are ARM.CASE-blockN with ARM "off" (one packet per record, as shipped) or
"agg" (waiting packets share a record, both ends). NET,label,"rxp rxb txp txb","rxp rxb txp txb"
are the gateway guest's counters on the link to the clients before and after the load,
Ethernet header included: 14 bytes a frame are subtracted to get outer IPv4 bytes.
usage: agg_report.py FILE
"""
import math, statistics as st, sys
from collections import defaultdict
from math import comb
from lab2_report import parse

T = {3: 4.303, 4: 3.182, 5: 2.776, 6: 2.571, 7: 2.447, 8: 2.365, 9: 2.306, 10: 2.262, 11: 2.228, 12: 2.201}

def paired(a, key):
    base = {b: r[key] for b, r in a['off'].items() if key in r}
    cur = {b: r[key] for b, r in a['agg'].items() if key in r}
    logs = [math.log(cur[b] / base[b]) for b in sorted(set(base) & set(cur)) if cur[b] > 0 and base[b] > 0]
    n = len(logs)
    if n < 3: return '', ''
    m = st.mean(logs); h = T.get(n, 2.1) * st.stdev(logs) / math.sqrt(n)
    up = sum(1 for x in logs if x > 0)
    p = min(1, 2 * sum(comb(n, i) for i in range(0, min(up, n - up) + 1)) / 2 ** n)
    return (f'{100 * (math.exp(m) - 1):+.1f}% ({100 * (math.exp(m - h) - 1):+.1f} to {100 * (math.exp(m + h) - 1):+.1f})',
            f'{up} of {n}, p {p:.3f}')

def main():
    path = sys.argv[1]
    net = {}
    for raw in open(path, errors='replace'):
        l = raw.strip().replace('\r', '')
        if not l.startswith('NET,'): continue
        c = l.split(',')
        before, after = [list(map(int, x.split())) for x in c[2:4]]
        net[c[1]] = [y - x for x, y in zip(before, after)]
    rows, bad, _ = parse(path)
    print(f'usable runs: {len(rows)}, left out: {len(bad)}')
    for b in bad: print('  left out:', b)
    by = defaultdict(lambda: defaultdict(dict))
    for r in rows:
        arm, case = r['variant'].split('.', 1)
        label = f"{r['variant']}-block{r['block']}"
        if label in net:
            rxp, rxb, txp, txb = net[label]
            # The loaded direction: from the clients for uploads, to them for downloads.
            frames, octets = (txp, txb) if r['kind'].startswith('DOWN') else (rxp, rxb)
            if r['kind'] == 'TCP':
                r['wire_per_byte'] = (rxb + txb - 14 * (rxp + txp)) / r['bytes']
                r['ack_records'] = txp
                r['data_records'] = rxp
            elif r['packets']:
                r['records_per_packet'] = frames / r['packets']
                r['wire_per_packet'] = (octets - 14 * frames) / r['packets']
        if r['packets']:
            r['vm_ns_packet'] = r['vm_us'] * 1000
        by[case][arm][r['block']] = r
    med = lambda a, arm, key: st.median(r[key] for r in a[arm].values() if key in r) if any(key in r for r in a[arm].values()) else float('nan')
    print('\n| Case | Runs | Packets/s, off | Packets/s, shared | Change (95% interval) | Faster in | Datagrams per packet, off → shared | Outer IPv4 bytes per packet, off → shared | Change | Whole gateway guest CPU per packet | Probe p99 ms, off → shared |')
    print('|---|---|---|---|---|---|---|---|---|---|---|')
    for case in sorted(by):
        a = by[case]
        if 'off' not in a or 'agg' not in a or case.startswith('tcp'): continue
        t = paired(a, 'pps'); w = paired(a, 'wire_per_packet'); c = paired(a, 'vm_ns_packet')
        n = len(set(a['off']) & set(a['agg']))
        print(f"| {case} | {n} | {med(a, 'off', 'pps'):.0f} | {med(a, 'agg', 'pps'):.0f} | {t[0]} | {t[1]} |"
              f" {med(a, 'off', 'records_per_packet'):.2f} → {med(a, 'agg', 'records_per_packet'):.2f} |"
              f" {med(a, 'off', 'wire_per_packet'):.1f} → {med(a, 'agg', 'wire_per_packet'):.1f} | {w[0]} | {c[0]} |"
              f" {med(a, 'off', 'p99'):.2f} → {med(a, 'agg', 'p99'):.2f} |")
    print('\n| Case | Runs | Mbit/s, off | Mbit/s, shared | Change (95% interval) | Faster in | Datagrams towards the client (acknowledgements), off → shared | Change | Outer IPv4 bytes both ways per delivered byte | Change | Whole gateway guest CPU per byte |')
    print('|---|---|---|---|---|---|---|---|---|---|---|')
    for case in sorted(by):
        a = by[case]
        if 'off' not in a or 'agg' not in a or not case.startswith('tcp'): continue
        t = paired(a, 'mbit'); k = paired(a, 'ack_records'); w = paired(a, 'wire_per_byte'); c = paired(a, 'vm_ns_byte')
        n = len(set(a['off']) & set(a['agg']))
        print(f"| {case} | {n} | {med(a, 'off', 'mbit'):.0f} | {med(a, 'agg', 'mbit'):.0f} | {t[0]} | {t[1]} |"
              f" {med(a, 'off', 'ack_records'):.0f} → {med(a, 'agg', 'ack_records'):.0f} | {k[0]} |"
              f" {med(a, 'off', 'wire_per_byte'):.4f} → {med(a, 'agg', 'wire_per_byte'):.4f} | {w[0]} | {c[0]} |")

if __name__ == '__main__':
    main()
