#!/usr/bin/env python3
"""Paired report for the two-guest gateway lab. Offline tool.

Row: KIND,label,burst,active,size,secs,pps,clients_ready=N ,kern=K,"d0 v0 s0","d1 v1 s1",pss|client lines;|backend lines;
  d = clock ticks of the fortiswired processes, v = busy ticks of the gateway guest, s = its softirq ticks.
Rows where a client did not come up, or where kernel records were not used, are listed and left out.
usage: lab2_report.py FILE [COMPARE_FIELD [BASE]]   COMPARE_FIELD is "burst" (default) or "variant".
BASE names the value every other one is compared with. Default: the first in sorted order.
"""
import math, statistics as st, sys
from collections import defaultdict
from math import comb

def parse(path):
    rows, bad, mem = [], [], []
    for raw in open(path, errors='replace'):
        l = raw.strip().replace('\r', '')
        kind = l.split(',', 1)[0]
        if kind == 'MEM':
            c = l.split(',')
            mem.append((int(c[2]), int(c[4]), int(c[5]), c[3].strip()))
            continue
        if kind not in ('UP', 'DOWN', 'TCP'): continue
        head, clients, backend = (l.split('|') + ['', ''])[:3]
        c = head.split(',')
        label, burst, active, size, secs, pps = c[1], int(c[2]), int(c[3]), c[4], float(c[5]), float(c[6])
        ready = int(c[7].split('=')[1]); kern = int(c[8].split('=')[1])
        d0, v0, s0 = map(int, c[9].split()); d1, v1, s1 = map(int, c[10].split())
        if ready != active or kern < 1:
            bad.append(l[:80]); continue
        cl = [x.split(',') for x in clients.split(';') if x]
        be = [x.split(',') for x in backend.split(';') if x]
        probe = next((x for x in cl if x[0] == 'p'), None)
        per = []
        if kind == 'UP':   # delivered at the backend sinks
            per = [(int(x[1]), int(x[2]), float(x[3])) for x in be if x[0] == 'sink']
        elif kind == 'DOWN':  # delivered at the clients
            per = [(int(x[2]), int(x[3]), float(x[4])) for x in cl if x[1] == 'pull']
        else:  # TCP bytes at the backend
            per = [(0, int(x[1]), float(x[2])) for x in be if x[0] == 'tsink']
        if len(per) != active or any(p[2] <= 0 for p in per):
            bad.append(l[:80]); continue
        packets = sum(p[0] for p in per); bytes_ = sum(p[1] for p in per)
        span = max(p[2] for p in per)
        rates = [p[1] / p[2] for p in per]
        jain = sum(rates) ** 2 / (len(rates) * sum(r * r for r in rates))
        block = label.split('block')[-1]
        variant = label.split('-block')[0]
        r = dict(kind=kind + ('-paced' if pps else ''), burst=burst, variant=variant, active=active, size=size, block=block,
                 mbit=sum(rates) * 8 / 1e6, pps=sum(p[0] / p[2] for p in per) if packets else 0,
                 gw_ns_byte=(d1 - d0) * 1e7 / bytes_, vm_ns_byte=(v1 - v0) * 1e7 / bytes_,
                 gw_us=(d1 - d0) * 1e4 / packets if packets else 0, vm_us=(v1 - v0) * 1e4 / packets if packets else 0,
                 gw_s_gib=(d1 - d0) / 100 / (bytes_ / 2**30), vm_s_gib=(v1 - v0) / 100 / (bytes_ / 2**30),
                 jain=jain, pss=int(c[11]), packets=packets, bytes=bytes_)
        if probe and len(probe) >= 8 and int(probe[3]):
            r.update(answered=100 * int(probe[3]) / int(probe[2]), p50=float(probe[4]), p95=float(probe[5]), p99=float(probe[6]))
        rows.append(r)
    return rows, bad, mem

def paired(base, cur, q):
    b = sorted(set(base) & set(cur))
    logs = [math.log(cur[x][q] / base[x][q]) for x in b if q in cur[x] and q in base[x] and cur[x][q] > 0 and base[x][q] > 0]
    n = len(logs)
    if n < 3: return '', '', ''
    t = {3: 4.303, 4: 3.182, 5: 2.776, 6: 2.571, 7: 2.447, 8: 2.365, 9: 2.306, 10: 2.262}.get(n, 2.2)
    m = st.mean(logs); h = t * st.stdev(logs) / math.sqrt(n)
    up = sum(1 for x in logs if x > 0)
    p = min(1, 2 * sum(comb(n, i) for i in range(0, min(up, n - up) + 1)) / 2 ** n)
    return f'{100 * (math.exp(m) - 1):+.1f}% ({100 * (math.exp(m - h) - 1):+.1f} to {100 * (math.exp(m + h) - 1):+.1f})', f'{up} of {n}', f'{p:.3f}'

def main():
    rows, bad, mem = parse(sys.argv[1])
    field = sys.argv[2] if len(sys.argv) > 2 else 'burst'
    print(f'usable runs: {len(rows)}, left out: {len(bad)}')
    for b in bad: print('  left out:', b)
    d = defaultdict(dict)
    for r in rows: d[(r['kind'], r['active'], r['size'], r[field])][r['block']] = r
    values = sorted({k[3] for k in d}, key=str)
    base_value = values[0] if values else None
    if len(sys.argv) > 3:
        base_value = type(values[0])(sys.argv[3]) if values else None
    print(f'\n| Run | Active clients | Inner size | {field} | Runs | Mbit/s | Gateway CPU s/GiB | Whole gateway guest CPU s/GiB | Jain across clients | Probe p50 ms | Probe p99 ms | Probes answered | Throughput change (95% interval) | Faster in | Sign p | Gateway CPU per byte change | Guest CPU per byte change | Probe p99 change |')
    print('|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|')
    for k in sorted(d, key=lambda k: (k[0], k[1], str(k[2]), k[3] != base_value, str(k[3]))):
        v = list(d[k].values())
        med = lambda q: st.median(x[q] for x in v if q in x) if any(q in x for x in v) else float('nan')
        line = (f'| {k[0]} | {k[1]} | {k[2]} | {k[3]} | {len(v)} | {med("mbit"):.0f} | {med("gw_s_gib"):.2f} | {med("vm_s_gib"):.2f} |'
                f' {med("jain"):.3f} | {med("p50"):.2f} | {med("p99"):.2f} | {med("answered"):.0f}% |')
        if k[3] != base_value and (k[0], k[1], k[2], base_value) in d:
            base = d[(k[0], k[1], k[2], base_value)]
            t = paired(base, d[k], 'mbit'); g = paired(base, d[k], 'gw_ns_byte'); w = paired(base, d[k], 'vm_ns_byte'); l = paired(base, d[k], 'p99')
            line += f' {t[0]} | {t[1]} | {t[2]} | {g[0]} | {w[0]} | {l[0]} |'
        else: line += ' | | | | | |'
        print(line)
    if mem:
        print('\n| Established idle sessions | Runs | Gateway memory before, kB PSS | After, kB PSS | Added per session, kB |')
        print('|---|---|---|---|---|')
        by = defaultdict(list)
        for a, idle, after, _ in mem: by[a].append((idle, after))
        for a in sorted(by):
            i = st.median(x[0] for x in by[a]); f = st.median(x[1] for x in by[a])
            print(f'| {a} | {len(by[a])} | {i:.0f} | {f:.0f} | {((f - i) / a if a else 0):.0f} |')

if __name__ == '__main__':
    main()
