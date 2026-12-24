| Scenario | Scheduler | Goodput, Mbit/s | Jain index, bulk flows | Sparse delay p50, ms | p99, ms | max, ms | Longest gap for a bulk flow, ms | Sparse packets refused | Peak queue, KiB |
|---|---|---|---|---|---|---|---|---|---|
| mixed | fifo | 20.00 | 0.1250 | 0.00 | 0.00 | 0.00 | 0.57 | 4000 | 355 |
| mixed | drr-300 | 20.00 | 1.0000 | 1.01 | 2.82 | 2.88 | 4.92 | 0 | 371 |
| mixed | drr-1500 | 20.00 | 1.0000 | 4.50 | 6.85 | 7.08 | 6.63 | 0 | 371 |
| mixed | scrr-basic | 20.00 | 1.0000 | 4.40 | 7.33 | 7.55 | 7.07 | 0 | 371 |
| voice | fifo | 20.00 | 1.0000 | 0.00 | 0.00 | 0.00 | 0.57 | 1997 | 355 |
| voice | drr-300 | 20.00 | 1.0000 | 0.36 | 0.64 | 0.72 | 0.73 | 0 | 89 |
| voice | drr-1500 | 20.00 | 1.0000 | 0.38 | 1.11 | 1.28 | 0.73 | 0 | 89 |
| voice | scrr-basic | 20.00 | 1.0000 | 0.93 | 1.21 | 1.29 | 0.73 | 0 | 89 |
| many | fifo | 20.00 | 0.0250 | 0.00 | 0.00 | 0.00 | 0.57 | 4000 | 355 |
| many | drr-300 | 20.00 | 1.0000 | 11.43 | 22.55 | 22.78 | 23.10 | 0 | 3551 |
| many | drr-1500 | 20.00 | 1.0000 | 22.47 | 43.12 | 45.56 | 45.40 | 0 | 3551 |
| many | scrr-basic | 20.00 | 1.0000 | 23.04 | 31.40 | 36.23 | 23.15 | 0 | 3551 |
| light | fifo | 4.75 | 1.0000 | 0.05 | 1.06 | 1.72 | 0.00 | 0 | 4 |
| light | drr-300 | 4.75 | 1.0000 | 0.05 | 0.60 | 1.15 | 0.00 | 0 | 4 |
| light | drr-1500 | 4.75 | 1.0000 | 0.05 | 1.06 | 1.72 | 0.00 | 0 | 4 |
| light | scrr-basic | 4.75 | 1.0000 | 0.05 | 1.06 | 1.72 | 0.00 | 0 | 4 |

light drr-300: sparse p99 against fifo, median -43.4% (range -46.8 to -40.8) over 10 seeds; goodput +0.00%
light drr-1500: sparse p99 against fifo, median +0.0% (range +0.0 to +0.0) over 10 seeds; goodput +0.00%
light scrr-basic: sparse p99 against fifo, median +0.0% (range +0.0 to +0.0) over 10 seeds; goodput +0.00%

cost drr-1500 with 4 flows: 8.0 ns per enqueue and dequeue
cost drr-300 with 4 flows: 16.0 ns per enqueue and dequeue
cost fifo with 4 flows: 3.3 ns per enqueue and dequeue
cost scrr-basic with 4 flows: 7.0 ns per enqueue and dequeue
cost drr-1500 with 64 flows: 8.0 ns per enqueue and dequeue
cost drr-300 with 64 flows: 17.7 ns per enqueue and dequeue
cost fifo with 64 flows: 3.3 ns per enqueue and dequeue
cost scrr-basic with 64 flows: 7.1 ns per enqueue and dequeue
cost drr-1500 with 1024 flows: 8.6 ns per enqueue and dequeue
cost drr-300 with 1024 flows: 20.9 ns per enqueue and dequeue
cost fifo with 1024 flows: 3.3 ns per enqueue and dequeue
cost scrr-basic with 1024 flows: 8.8 ns per enqueue and dequeue
