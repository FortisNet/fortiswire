"""Check every real adapter, including overflow routes, without forking per packet."""
from pathlib import Path
import sys
import time

from linux_check import check

def counters():
    return {int(p.name[7:]): int((p / 'statistics/rx_packets').read_text())
            for p in Path('/sys/class/net').glob('fwpoint*')}

first = int(sys.argv[2])
before = counters()
check(set(before) == set(range(first,int(sys.argv[1])+first+1)) - {31}, "unexpected route allocation")
time.sleep(.4)
after = counters()
check(all(after[i] > old for i,old in before.items()), "silent adapter")
