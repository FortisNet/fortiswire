#!/usr/bin/env python3
"""Paired report for the error-queue change (plan phase 7). Offline tool.

Rows are bench/path.cpp rows labelled old-blockN (the OpenSSL error queue is cleared for
every record, built with -DFW_CLEAR_ERRORS_PER_RECORD) and new-blockN (only before an
OpenSSL I/O call). The last four columns are user and kernel thread time of the client
and of the exit worker in nanoseconds.
usage: err_queue_report.py FILE
"""
import math, statistics as st, sys
from collections import defaultdict
from math import comb

T = {3: 4.303, 4: 3.182, 5: 2.776, 6: 2.571, 7: 2.447, 8: 2.365, 9: 2.306, 10: 2.262}

def paired(old, new):
    logs = [math.log(new[b] / old[b]) for b in sorted(set(old) & set(new)) if old[b] > 0 and new[b] > 0]
    n = len(logs); m = st.mean(logs); h = T.get(n, 2.2) * st.stdev(logs) / math.sqrt(n)
    low = sum(1 for x in logs if x < 0)
    p = min(1, 2 * sum(comb(n, i) for i in range(0, min(low, n - low) + 1)) / 2 ** n)
    return f'{100 * (math.exp(m) - 1):+.1f}% ({100 * (math.exp(m - h) - 1):+.1f} to {100 * (math.exp(m + h) - 1):+.1f})', low, n, p

def main():
    d = defaultdict(lambda: defaultdict(dict)); failed = 0
    for line in open(sys.argv[1]):
        c = line.strip().split(',')
        if c[0] == 'FAILED': failed += 1; continue
        if len(c) < 46: continue
        mode, block = c[0].split('-block')
        delivered = int(c[5]) + int(c[6])
        user = int(c[-4]) + int(c[-2]); kernel = int(c[-3]) + int(c[-1])
        d[(c[2], int(c[3]))][mode][block] = dict(user=user / delivered, cpu=(user + kernel) / delivered,
                                                 kpps=delivered / (int(c[7]) / 1e9) / 1e3)
    print(f'failed runs: {failed}')
    print('| Direction | Inner bytes | Pairs | User time per packet, both workers, ns: before → after | Change (95% interval) | Lower in | User and kernel time per packet, ns: before → after | Change (95% interval) | Lower in | Packets/s change (95% interval) |')
    print('|---|---|---|---|---|---|---|---|---|---|')
    for key in sorted(d, key=lambda k: (k[0], k[1])):
        a = d[key]
        q = lambda mode, name: {b: r[name] for b, r in a[mode].items()}
        med = lambda mode, name: st.median(r[name] for r in a[mode].values())
        u = paired(q('old', 'user'), q('new', 'user')); c = paired(q('old', 'cpu'), q('new', 'cpu')); k = paired(q('old', 'kpps'), q('new', 'kpps'))
        print(f"| {key[0]} | {key[1]} | {u[2]} | {med('old', 'user'):.0f} → {med('new', 'user'):.0f} | {u[0]} | {u[1]} of {u[2]}, p {u[3]:.3f} |"
              f" {med('old', 'cpu'):.0f} → {med('new', 'cpu'):.0f} | {c[0]} | {c[1]} of {c[2]}, p {c[3]:.3f} | {k[0]} |")

if __name__ == '__main__':
    main()
