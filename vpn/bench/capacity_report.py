"""Summarize only complete three-trial worker capacity fixtures."""
import csv
from statistics import median
import sys


def summarize(rows):
    groups = {(mode, peers): [] for mode in ("library", "compact") for peers in (32,48,64)}
    for row in rows:
        peers = int(row["peers"])
        rounds, size, wall, cpu, rss, ping = (int(row[key]) for key in (
            "rounds","packet_bytes","wall_us","server_cpu_us","active_rss","p99_ns"))
        if (rounds, size) != (12000,256) or min(wall,cpu,rss,ping) <= 0:
            raise ValueError("unexpected scale fixture or missing timing")
        # Count one direction only. The worker verifies replies separately.
        groups[row["mode"],peers].append((peers*rounds*size*8/wall,100*cpu/wall,rss/2**20,ping/1000))
    if any(len(values) != 3 for values in groups.values()):
        raise ValueError("expected three complete trials for each mode and peer count")
    return ["| {} | {} | {:.2f} | {:.2f} | {:.2f} | {:.2f} |".format(
            mode,count,*(median(series) for series in zip(*trials)))
            for (mode,count),trials in groups.items()]


if __name__ == "__main__":
    with open(sys.argv[1], newline="") as stream:
        lines = summarize(csv.DictReader(stream))
    print("# Isolated FortisWire worker test\n")
    print("Three trials per row. Medians for 12,000 rounds of 256-byte packets per peer.")
    print("The final column uses a separate unloaded ping test. CPU is server process time as a percentage of one core.")
    print("Loopback sockets bypass internet routing, the issuer, point slots and real gateway admission.\n")
    print("| Buffer | Peers | One-way Mbps | CPU % | Active RSS MiB | Median trial p99 µs |")
    print("|---|---:|---:|---:|---:|---:|")
    print(*lines, sep="\n")
