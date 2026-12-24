#!/usr/bin/env python3
"""Offline report for bench/path.cpp. Reads its CSV rows from files or stdin.

Rows are paired by block: the label is MODE-blockN and every block runs each
case once in random order. The reference mode is burst1. For n pairs the
interval is the distribution-free order-statistic interval for the median
(ranks 2 and 9 of 10 cover 97.9%). Failed rows are listed, never dropped
silently.
"""
import statistics
import sys
from collections import defaultdict

FIELDS = ("cpu", "wakeups", "adapter_reads", "inner_read", "send_calls", "records_sent", "send_dropped",
          "receive_calls", "records_received", "deliver_calls", "delivered", "adapter_drops")


def parse(lines):
    rows, failed = [], []
    for line in lines:
        cell = line.strip().split(",")
        if cell[0] == "FAILED":
            failed.append(cell[1:])
            continue
        if len(cell) not in (36, 38, 42, 46) or cell[8] != "client" or cell[21] != "exit":
            continue
        mode, _, block = cell[0].partition("-block")
        row = {"mode": mode, "block": block, "suite": cell[1], "direction": cell[2], "size": int(cell[3]),
               "offered": int(cell[4]) * (2 if cell[2] == "duplex" else 1),
               "delivered": int(cell[5]) + int(cell[6]), "elapsed": int(cell[7])}
        for role, base in (("client", 9), ("exit", 22)):
            for i, name in enumerate(FIELDS):
                row[f"{role}_{name}"] = int(cell[base + i])
        rows.append(row)
    return rows, failed


def metrics(r):
    if not r["delivered"] or not r["elapsed"]:
        return None
    cpu = r["client_cpu"] + r["exit_cpu"]
    calls = sum(r[f"{role}_{name}"] for role in ("client", "exit")
                for name in ("wakeups", "adapter_reads", "send_calls", "receive_calls", "deliver_calls"))
    return {
        "mbit": r["delivered"] * r["size"] * 8 / (r["elapsed"] / 1e9) / 1e6,
        "kpps": r["delivered"] / (r["elapsed"] / 1e9) / 1e3,
        "loss": 1 - r["delivered"] / r["offered"],
        "cpu_s_per_gib": cpu / 1e9 / (r["delivered"] * r["size"] / 2**30),
        "cpu_us_per_packet": cpu / 1e3 / r["delivered"],
        "syscalls_per_packet": calls / r["delivered"],
    }


def interval(values):
    ordered = sorted(values)
    n = len(ordered)
    if n < 6:
        return ordered[0], ordered[-1]
    k = {10: 1}.get(n, max(0, int(n / 2 - 0.98 * n ** 0.5)))
    return ordered[k], ordered[n - 1 - k]


def main():
    lines = []
    for path in sys.argv[1:] or ["-"]:
        lines += (sys.stdin if path == "-" else open(path)).read().splitlines()
    rows, failed = parse(lines)
    cases = defaultdict(dict)
    for r in rows:
        m = metrics(r)
        if m:
            cases[(r["direction"], r["size"])].setdefault(r["mode"], {})[r["block"]] = m
    print(f"rows={len(rows)} failed={len(failed)}")
    for item in failed:
        print("failed run:", ",".join(item))
    print("\n| Direction | Size | Mode | Pairs | Mbit/s | Loss % | CPU s/GiB | us/packet | syscalls/packet |"
          " Throughput change % (interval) | CPU per GiB change % (interval) |")
    print("|---|---|---|---|---|---|---|---|---|---|---|")
    order = {"down": 0, "up": 1, "duplex": 2}
    for (direction, size), modes in sorted(cases.items(), key=lambda c: (order[c[0][0]], c[0][1])):
        base = modes.get("burst1", {})
        for mode in sorted(modes, key=lambda m: int(m.removeprefix("burst"))):
            runs = modes[mode]
            med = {k: statistics.median(m[k] for m in runs.values()) for k in next(iter(runs.values()))}
            pairs = sorted(set(runs) & set(base))
            change = ""
            cpu_change = ""
            if mode != "burst1" and pairs:
                t = [100 * (runs[b]["mbit"] / base[b]["mbit"] - 1) for b in pairs]
                c = [100 * (runs[b]["cpu_s_per_gib"] / base[b]["cpu_s_per_gib"] - 1) for b in pairs]
                lo, hi = interval(t)
                change = f"{statistics.median(t):+.1f} ({lo:+.1f} to {hi:+.1f})"
                lo, hi = interval(c)
                cpu_change = f"{statistics.median(c):+.1f} ({lo:+.1f} to {hi:+.1f})"
            print(f"| {direction} | {size} | {mode} | {len(pairs) if mode != 'burst1' else len(runs)} |"
                  f" {med['mbit']:.0f} | {100 * med['loss']:.1f} | {med['cpu_s_per_gib']:.3f} |"
                  f" {med['cpu_us_per_packet']:.2f} | {med['syscalls_per_packet']:.2f} | {change} | {cpu_change} |")


if __name__ == "__main__":
    main()
