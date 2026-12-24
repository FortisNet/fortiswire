"""Paired report for build and code variants. Rows: TAG,variant,<bench row>.
usage: variant_report.py FILE TAG BASE ROLE   ROLE is both|gateway"""
import math, statistics as st, sys
from collections import defaultdict
from math import comb
path, tag, base_name, role = sys.argv[1:5]
d = defaultdict(dict)
for l in open(path):
    c = l.strip().split(',')
    if c[0] != tag or len(c) != 48: continue
    v, r = c[1], c[2:]
    block = r[0].split('-block')[1]; got = int(r[5]) + int(r[6]); size = int(r[3])
    if role == 'gateway':
        n = got if r[2] == 'up' else int(r[27])           # delivered by, or sent by, the gateway thread
        cpu, user, ker = int(r[22]) / n, int(r[44]) / n, int(r[45]) / n
    else:
        cpu = (int(r[9]) + int(r[22])) / got; user = (int(r[42]) + int(r[44])) / got; ker = (int(r[43]) + int(r[45])) / got
    d[(r[2], size, v)][block] = dict(cpu=cpu, mbit=got * size * 8 / int(r[7]) * 1e3, user=user, ker=ker)
def gm(base, cur, q):
    b = sorted(set(base) & set(cur)); logs = [math.log(cur[x][q] / base[x][q]) for x in b]
    m = st.mean(logs); h = 2.262 * st.stdev(logs) / math.sqrt(len(logs)); k = sum(1 for x in logs if x < 0); n = len(logs)
    p = min(1, 2 * sum(comb(n, i) for i in range(0, min(k, n - k) + 1)) / 2 ** n)
    return 100 * (math.exp(m) - 1), 100 * (math.exp(m - h) - 1), 100 * (math.exp(m + h) - 1), k, n, p
unit = 'gateway thread' if role == 'gateway' else 'both workers'
print(f'| Direction | Size | Variant | CPU ns per packet, {unit} | of which user | kernel | Mbit/s | CPU change against {base_name} (95% interval) | Blocks with lower CPU | Sign test p | Throughput change (95% interval) |')
print('|---|---|---|---|---|---|---|---|---|---|---|')
for k in sorted(d, key=lambda k: (k[0], k[1], k[2] != base_name, k[2])):
    v = list(d[k].values()); med = lambda q: st.median(x[q] for x in v)
    line = f'| {k[0]} | {k[1]} | {k[2]} | {med("cpu"):.0f} | {med("user"):.0f} | {med("ker"):.0f} | {med("mbit"):.0f} |'
    if k[2] != base_name:
        c = gm(d[(k[0], k[1], base_name)], d[k], 'cpu'); t = gm(d[(k[0], k[1], base_name)], d[k], 'mbit')
        line += f' {c[0]:+.1f}% ({c[1]:+.1f} to {c[2]:+.1f}) | {c[3]} of {c[4]} | {c[5]:.3f} | {t[0]:+.1f}% ({t[1]:+.1f} to {t[2]:+.1f}) |'
    else: line += ' | | | |'
    print(line)
