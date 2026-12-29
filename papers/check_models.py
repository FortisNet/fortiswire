"""Exhaustive small cases for Sections 11 and 12 and the BBR section, independent of the C++ runtime."""
import math
from itertools import product


def replay(trace):
    high = mask = 0
    accepted = set()
    for seq, authentic in trace:
        age = high - seq
        admit = authentic and (age < 0 or (age < 64 and not mask & (1 << age)))
        assert admit == (authentic and seq not in accepted and seq > high - 64)
        if admit:
            accepted.add(seq)
            if age < 0:
                mask = 0 if -age >= 64 else (mask << -age) % (1 << 64)
                high = seq
            mask |= 1 << (high - seq)
        assert high == max(accepted, default=0)
        assert mask == sum(1 << (high - s) for s in accepted if high - s < 64)


def partitions(weights, limit, budget):
    # Dynamic programming finds the fewest records for every prefix.
    best = [0]
    count = used = members = 0
    for end, weight in enumerate(weights, 1):
        if members == limit or used + weight > budget:
            members = used = 0
        if not members:
            count += 1
        members += 1
        used += weight
        best.append(1 + min(best[i] for i in range(max(0, end-limit), end)
                            if sum(weights[i:end]) <= budget))
        assert best[end] == count


def losses(sizes):
    # At p=1/2 each binary pattern has equal weight. Use exact integer moments.
    n = sum(sizes)
    totals = [sum(k*b for k, b in zip(sizes, bits))
              for bits in product((0, 1), repeat=len(sizes))]
    assert 2 * sum(totals) == n * len(totals)
    assert sum((2*x-n)**2 for x in totals) == len(totals) * sum(k*k for k in sizes)


def additive(alpha, beta, p):
    # Step one cycle between two losses. Return the mean window in segments.
    top = math.sqrt(2*alpha / ((1-beta**2)*p))
    window, sent, rounds = beta*top, 0.0, 0.0
    step = 1e-3
    while window < top:
        sent += window * step
        window += alpha * step
        rounds += step
    assert math.isclose(sent, 1/p, rel_tol=0.01)
    assert math.isclose(sent/rounds, math.sqrt(alpha*(1+beta)/(2*(1-beta)*p)), rel_tol=0.01)


def cubic(rtt, p, gamma=0.4, beta=0.7):
    mean = (gamma*(3+beta)/(4*(1-beta)))**0.25 * (rtt/p)**0.75
    top = 4*mean/(3+beta)
    period = ((1-beta)*top/gamma)**(1/3)
    n = 10000
    sent = sum(gamma*((i+0.5)*period/n-period)**3 + top for i in range(n)) * period/n/rtt
    assert math.isclose(sent, 1/p, rel_tol=1e-3)
    assert math.isclose(sent*rtt/period, mean, rel_tol=1e-3)


def probing(p, start, capacity=1.0):
    # Eight rounds per cycle, a queue at the bottleneck and a ten-round maximum.
    recent, queue, estimate = [start], 0.0, start
    gain = 1.25 * (1-p)
    cycles = math.ceil(math.log(capacity/start) / math.log(gain) - 1e-9) if gain > 1 else 200
    for cycle in range(cycles + 20):
        total = 0.0
        for pace in (1.25, 0.75, 1, 1, 1, 1, 1, 1):
            arrived = pace * estimate * (1-p) + queue
            delivered = min(capacity, arrived)
            queue = arrived - delivered
            total += delivered
            recent = (recent + [delivered])[-10:]
            estimate = max(recent)
            assert estimate <= capacity
        if gain > 1 and cycle >= cycles - 1:
            assert math.isclose(estimate, capacity)
        if gain > 1 and cycle >= cycles:
            assert total/8 >= (1-p)*capacity - 1e-9
    assert gain > 1 or estimate <= start * (1 + 1e-9)


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O so assertions are enabled")
    events = list(product((0, 1, 63, 64, 65, 128), (True, False)))
    for trace in product(events, repeat=4):
        replay(trace)
    for weights in product(range(1, 6), repeat=6):
        for limit in range(1, 5):
            partitions(weights, limit, 5)
    for sizes in product(range(1, 5), repeat=4):
        losses(sizes)
    for alpha, beta, p in product((0.53, 1), (0.5, 0.7), (0.001, 0.01, 0.05)):
        additive(alpha, beta, p)
    for rtt, p in product((0.05, 0.16, 0.17), (0.001, 0.01)):
        cubic(rtt, p)
    for percent, start in product(range(0, 31), (0.001, 0.01, 0.1, 0.5)):
        probing(percent/100, start)
    print("Passed 12 additive and 6 CUBIC cycles and 124 BBR probing cases.")
    print("Passed 20,736 replay traces, 62,500 packing cases and 256 loss profiles.")
