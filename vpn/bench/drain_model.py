#!/usr/bin/env python3
"""Cost model and significance tests for the receive drain. Offline tool.

Reads rows written by bench/path.cpp or bench/gateway_path.cpp.

Model. The receiving worker spends, per delivered packet,
    T = a + w * p
where p is the number of waits (poll calls) per packet, w the cost of one
wait and a everything else (receive, authenticate, deliver). The drain lowers
p from 1 towards 1/budget. If the receiver is the slowest stage, throughput is
1/T, so the predicted gain at p waits per packet is (a + w) / (a + w * p), and
no budget can gain more than 1 + w / a.

For each direction and size the script fits a and w by least squares over all
runs, then compares the predicted and measured gain per budget and runs an
exact sign test on the paired blocks.
"""
import math
import statistics as st
import sys
from collections import defaultdict
from math import comb

T975 = {8: 2.306, 18: 2.101, 28: 2.048, 38: 2.024, 58: 2.002, 78: 1.991, 118: 1.980}


def t_value(df):
    key = min(T975, key=lambda k: abs(k - df))
    return T975[key] if df < 200 else 1.96


def rows(paths, receiver):
    out = []
    for path in paths:
        for line in open(path):
            c = line.strip().split(",")
            if len(c) < 36 or c[8] != "client" or c[21] != "exit":
                continue
            mode, _, block = c[0].partition("-block")
            direction, size = c[2], int(c[3])
            role = receiver.get(direction)
            if role is None:
                continue
            base = 9 if role == "client" else 22
            got = int(c[5]) + int(c[6])
            if not got:
                continue
            cpu, wake, recv_calls, records = int(c[base]), int(c[base + 1]), int(c[base + 7]), int(c[base + 8])
            out.append(dict(mode=mode, block=block, direction=direction, size=size, got=got,
                            elapsed=int(c[7]), t=cpu / 1e3 / got, p=wake / got,
                            empty=max(0, recv_calls - records) / got, busy=cpu / int(c[7]),
                            mbit=got * size * 8 / int(c[7]) * 1e3,
                            total=(int(c[9]) + int(c[22])) / 1e9 / (got * size / 2**30)))
    return out


def fit(xs, ys):
    n = len(xs)
    mx, my = st.mean(xs), st.mean(ys)
    sxx = sum((x - mx) ** 2 for x in xs)
    sxy = sum((x - mx) * (y - my) for x, y in zip(xs, ys))
    w = sxy / sxx
    a = my - w * mx
    sse = sum((y - a - w * x) ** 2 for x, y in zip(xs, ys))
    sst = sum((y - my) ** 2 for y in ys)
    se = math.sqrt(sse / (n - 2) / sxx)
    return a, w, 1 - sse / sst, se * t_value(n - 2), n


def sign_p(k, n):
    """Two-sided exact sign test: probability of a split at least this uneven."""
    tail = sum(comb(n, i) for i in range(0, min(k, n - k) + 1)) / 2**n
    return min(1.0, 2 * tail)


def main():
    # drain_model.py LABEL DIRECTIONS FILE...   DIRECTIONS is "down,up" or "up".
    # Give only the directions in which the worker under test is the receiver.
    label, wanted, paths = sys.argv[1], sys.argv[2].split(","), sys.argv[3:]
    receiver = {d: r for d, r in {"down": "client", "up": "exit"}.items() if d in wanted}
    data = rows(paths, receiver)
    print(f"## {label}: {len(data)} one-direction runs\n")
    print("| Direction | Size | Fixed cost a, us | Wait cost w, us (95% interval) | R^2 | Runs | Wait share w/(a+w) | Ceiling 1+w/a |")
    print("|---|---|---|---|---|---|---|---|")
    fits = {}
    groups = defaultdict(list)
    for r in data:
        groups[(r["direction"], r["size"])].append(r)
    order = {"down": 0, "up": 1}
    for key in sorted(groups, key=lambda k: (order[k[0]], k[1])):
        g = groups[key]
        a, w, r2, half, n = fit([r["p"] for r in g], [r["t"] for r in g])
        fits[key] = (a, w)
        print(f"| {key[0]} | {key[1]} | {a:.2f} | {w:.2f} ({w - half:.2f} to {w + half:.2f}) | {r2:.2f} | {n} |"
              f" {100 * w / (a + w):.0f}% | {1 + w / a:.2f}x |")
    ws = [w for _, w in fits.values()]
    as_ = [a for a, _ in fits.values()]
    print(f"\nwait cost w: {min(ws):.2f} to {max(ws):.2f} us, fixed cost a: {min(as_):.2f} to {max(as_):.2f} us")
    print("\n| Direction | Size | Budget | Waits per packet | Empty reads per packet | Receiver us per packet | Receiver busy |"
          " CPU s per GiB, both workers | Mbit/s | Predicted gain | Measured gain (geometric mean, 95% interval) |"
          " Blocks faster | Sign test p |")
    print("|---|---|---|---|---|---|---|---|---|---|---|---|---|")
    for key in sorted(groups, key=lambda k: (order[k[0]], k[1])):
        a, w = fits[key]
        by = defaultdict(dict)
        for r in groups[key]:
            by[r["mode"]][r["block"]] = r
        base = by["burst1"]
        for mode in sorted(by, key=lambda m: int(m[5:])):
            v = list(by[mode].values())
            med = lambda f: st.median(x[f] for x in v)
            p = med("p")
            predicted = (a + w * st.median(x["p"] for x in base.values())) / (a + w * p)
            gain = ""
            wins = ""
            pv = ""
            if mode != "burst1":
                blocks = sorted(set(base) & set(by[mode]))
                logs = [math.log(by[mode][b]["mbit"] / base[b]["mbit"]) for b in blocks]
                m, s, n = st.mean(logs), st.stdev(logs), len(logs)
                half = t_value(n - 1) * s / math.sqrt(n) if n != 10 else 2.262 * s / math.sqrt(n)
                gain = f"{math.exp(m):.2f}x ({math.exp(m - half):.2f} to {math.exp(m + half):.2f})"
                k = sum(1 for x in logs if x > 0)
                wins = f"{k} of {n}"
                pv = f"{sign_p(k, n):.4f}"
            print(f"| {key[0]} | {key[1]} | {mode[5:]} | {p:.2f} | {med('empty'):.3f} | {med('t'):.2f} | {100 * med('busy'):.0f}% |"
                  f" {med('total'):.2f} | {med('mbit'):.0f} | {predicted:.2f}x | {gain} | {wins} | {pv} |")
    # Pooled sign test over every paired comparison at each budget.
    print()
    for mode in ("burst2", "burst4", "burst8"):
        k = n = 0
        for key, g in groups.items():
            by = defaultdict(dict)
            for r in g:
                by[r["mode"]][r["block"]] = r
            for b in set(by["burst1"]) & set(by.get(mode, {})):
                n += 1
                k += by[mode][b]["mbit"] > by["burst1"][b]["mbit"]
        if n:
            print(f"budget {mode[5:]}: faster in {k} of {n} paired runs")


if __name__ == "__main__":
    main()
