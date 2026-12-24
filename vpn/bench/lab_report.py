"""Paired report for the Docker gateway lab. Rows: ROW,label,burst,slots,size,flood,sent,refused,secs,sink,packets,bytes,span,"d0 v0","d1 v1",qdisc"""
import math, statistics as st, sys
from collections import defaultdict
from math import comb
d = defaultdict(dict)
bad = 0
for l in open(sys.argv[1]):
    c = l.strip().split(',')
    if c[0] != 'ROW': continue
    if len(c) < 15 or c[5] != 'flood' or c[9] != 'sink': bad += 1; continue
    label, burst, slots, size = c[1], int(c[2]), int(c[3]), int(c[4])
    packets, span = int(c[10]), float(c[12])
    d0, v0 = map(int, c[13].split()); d1, v1 = map(int, c[14].split())
    if not packets or span <= 0: bad += 1; continue
    block = label.split('-block')[1]
    d[(slots, size, burst)][block] = dict(pps=packets / span, mbit=packets * size * 8 / span / 1e6,
        gw_us=(d1 - d0) * 1e4 / packets, vm_us=(v1 - v0) * 1e4 / packets, sent=int(c[6]), delivered=packets,
        gw_busy=(d1 - d0) / 100 / float(c[8]))
def gm(base, cur, q, lower_is_win):
    b = sorted(set(base) & set(cur)); logs = [math.log(cur[x][q] / base[x][q]) for x in b]
    m = st.mean(logs); n = len(logs); h = (2.262 if n == 10 else 2.306) * st.stdev(logs) / math.sqrt(n)
    k = sum(1 for x in logs if (x < 0) == lower_is_win and x != 0)
    p = min(1, 2 * sum(comb(n, i) for i in range(0, min(k, n - k) + 1)) / 2 ** n)
    return f'{100 * (math.exp(m) - 1):+.1f}% ({100 * (math.exp(m - h) - 1):+.1f} to {100 * (math.exp(m + h) - 1):+.1f})', f'{k} of {n}', f'{p:.3f}'
print(f'unusable rows: {bad}\n')
print('| Slots | Inner size | Budget | Delivered, packets/s | Mbit/s | Gateway CPU, us per delivered packet | Gateway busy | Whole-VM CPU, us per delivered packet | Throughput change (95% interval) | Blocks faster | Sign p | Gateway CPU per packet change (95% interval) | Blocks lower | Sign p |')
print('|---|---|---|---|---|---|---|---|---|---|---|---|---|---|')
for k in sorted(d):
    v = list(d[k].values()); med = lambda q: st.median(x[q] for x in v)
    line = f'| {k[0]} | {k[1]} | {k[2]} | {med("pps"):,.0f} | {med("mbit"):.0f} | {med("gw_us"):.2f} | {100 * med("gw_busy"):.0f}% | {med("vm_us"):.2f} |'
    if k[2] != 1:
        base = d[(k[0], k[1], 1)]
        t = gm(base, d[k], 'pps', False); c = gm(base, d[k], 'gw_us', True)
        line += f' {t[0]} | {t[1]} | {t[2]} | {c[0]} | {c[1]} | {c[2]} |'
    else: line += ' | | | | | |'
    print(line)
