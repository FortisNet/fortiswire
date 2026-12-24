import statistics as st, sys
from collections import defaultdict
sim=defaultdict(list); cost=defaultdict(list)
for l in open(sys.argv[1]):
    c=l.strip().split(',')
    if c[0]=='SIM': sim[(c[1],c[2])].append([float(x) for x in c[4:]])
    if c[0]=='COST': cost[(c[1],int(c[2]))].append(float(c[3]))
print('| Scenario | Scheduler | Goodput, Mbit/s | Jain index, bulk flows | Sparse delay p50, ms | p99, ms | max, ms | Longest gap for a bulk flow, ms | Sparse packets refused | Peak queue, KiB |')
print('|---|---|---|---|---|---|---|---|---|---|')
for k in sim:
    v=sim[k]; m=[st.median(x[i] for x in v) for i in range(9)]
    print(f'| {k[0]} | {k[1]} | {m[0]:.2f} | {m[1]:.4f} | {m[2]/1e3:.2f} | {m[3]/1e3:.2f} | {m[4]/1e3:.2f} | {m[5]:.2f} | {m[6]:.0f} | {m[8]/1024:.0f} |')
print()
for sc in ('mixed','voice','many','light'):
    base=sim[(sc,'fifo')]
    for s in ('drr-300','drr-1500','scrr-basic'):
        cur=sim[(sc,s)]
        ch=sorted(100*(c[3]/b[3]-1) for b,c in zip(base,cur) if b[3]); g=sorted(100*(c[0]/b[0]-1) for b,c in zip(base,cur))
        if ch: print(f'{sc} {s}: sparse p99 against fifo, median {st.median(ch):+.1f}% (range {ch[0]:+.1f} to {ch[-1]:+.1f}) over {len(ch)} seeds; goodput {st.median(g):+.2f}%')
print()
for k in sorted(cost, key=lambda k:(k[1],k[0])): print(f'cost {k[0]} with {k[1]} flows: {st.median(cost[k]):.1f} ns per enqueue and dequeue')
