#!/usr/bin/env python3
"""Summarise path-size rows from the two-guest lab.

Usage: mtu_report.py FILE [BASE_ARM]

Each MTU row is one boot of a client and a gateway on one path: 5,000 small
and 5,000 full-size paced UDP packets up, a full-size UDP flood down for one
second, then TCP up for two seconds. The table gives, for every arm and path,
how many runs delivered at least 99% of the full-size packets, the medians,
and the paired change against BASE_ARM over the blocks both arms completed.
"""
import math, re, statistics as st, sys
from collections import defaultdict
from math import comb

ROW = re.compile(
    r'^MTU,(?P<arm>[^:,]+):(?P<block>\d+),(?P<path>\w+),.*?'
    r'small_up=c1,(?P<small_send>[^/]*)/(?P<small_sink>[^,]*,[^,]*,[^,]*,[^,]*),'
    r'large_up=c1,(?P<large_send>[^/]*)/(?P<large_sink>[^,]*,[^,]*,[^,]*,[^,]*),'
    r'large_down=c1,(?P<down>.*?),tcp_up=c1,(?P<tcp_send>[^/]*)/(?P<tcp_sink>.*)$')

def first_number(text, index):
    parts = text.strip().split(',')
    try: return float(parts[index])
    except (IndexError, ValueError): return 0.0

def parse(path):
    runs = defaultdict(dict)
    for line in open(path, errors='replace'):
        m = ROW.match(line.strip())
        if not m: continue
        runs[(m['arm'], m['path'])][int(m['block'])] = {
            'small': first_number(m['small_sink'], 1),
            'large': first_number(m['large_sink'], 1),
            'down': first_number(m['down'], 1) if m['down'].startswith('pull') else 0.0,
            'tcp': first_number(m['tcp_sink'], 1) * 8 / 2e6 if m['tcp_sink'].startswith('tsink') else 0.0,
        }
    return runs

def paired(base, cur, q):
    blocks = sorted(set(base) & set(cur))
    pairs = [(base[b][q], cur[b][q]) for b in blocks]
    if any(x <= 0 or y <= 0 for x, y in pairs) or len(pairs) < 3:
        dead = sum(1 for x, _ in pairs if x <= 0)
        return f'base delivered nothing in {dead} of {len(pairs)}' if dead else ''
    logs = [math.log(y / x) for x, y in pairs]
    n = len(logs)
    t = {3: 4.303, 4: 3.182, 5: 2.776, 6: 2.571, 7: 2.447, 8: 2.365, 9: 2.306, 10: 2.262}.get(n, 2.2)
    m = st.mean(logs); h = t * st.stdev(logs) / math.sqrt(n)
    up = sum(1 for x in logs if x > 0)
    p = min(1, 2 * sum(comb(n, i) for i in range(0, min(up, n - up) + 1)) / 2 ** n)
    return (f'{100 * (math.exp(m) - 1):+.1f}% ({100 * (math.exp(m - h) - 1):+.1f} to '
            f'{100 * (math.exp(m + h) - 1):+.1f}), higher in {up} of {n}, sign p {p:.3f}')

def main():
    runs = parse(sys.argv[1])
    arms = sorted({k[0] for k in runs})
    base = sys.argv[2] if len(sys.argv) > 2 else arms[0]
    print(f'runs: {sum(len(v) for v in runs.values())}\n')
    print('| Path | Arm | Runs | Runs with full-size upload delivered | Small up, of 5,000 | Full-size up, of 5,000 |'
          ' Down flood, packets/s | TCP up, Mbit/s | Runs with TCP data | Down change against base | TCP change against base |')
    print('|---|---|---|---|---|---|---|---|---|---|---|')
    for path in ('full', 'small', 'blackhole'):
        for arm in [base] + [a for a in arms if a != base]:
            v = runs.get((arm, path))
            if not v: continue
            rows = list(v.values())
            med = lambda q: st.median(r[q] for r in rows)
            ok = sum(1 for r in rows if r['large'] >= 4950)
            tcp_ok = sum(1 for r in rows if r['tcp'] > 0)
            change = ['', '']
            if arm != base and (base, path) in runs:
                change = [paired(runs[(base, path)], v, 'down'), paired(runs[(base, path)], v, 'tcp')]
            print(f'| {path} | {arm} | {len(rows)} | {ok} of {len(rows)} | {med("small"):.0f} | {med("large"):.0f} |'
                  f' {med("down"):.0f} | {med("tcp"):.0f} | {tcp_ok} of {len(rows)} | {change[0]} | {change[1]} |')

if __name__ == '__main__':
    main()
