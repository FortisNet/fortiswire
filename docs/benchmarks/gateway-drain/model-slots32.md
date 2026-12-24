## kernel gateway upload, 32 slots: 120 one-direction runs

| Direction | Size | Fixed cost a, us | Wait cost w, us (95% interval) | R^2 | Runs | Wait share w/(a+w) | Ceiling 1+w/a |
|---|---|---|---|---|---|---|---|
| up | 64 | 1.32 | 1.93 (1.53 to 2.32) | 0.72 | 40 | 59% | 2.46x |
| up | 512 | 1.50 | 1.62 (1.25 to 2.00) | 0.67 | 40 | 52% | 2.09x |
| up | 1420 | 2.16 | 1.54 (1.04 to 2.05) | 0.50 | 40 | 42% | 1.71x |

wait cost w: 1.54 to 1.93 us, fixed cost a: 1.32 to 2.16 us

| Direction | Size | Budget | Waits per packet | Empty reads per packet | Receiver us per packet | Receiver busy | CPU s per GiB, both workers | Mbit/s | Predicted gain | Measured gain (geometric mean, 95% interval) | Blocks faster | Sign test p |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| up | 64 | 1 | 1.00 | 0.000 | 3.20 | 89% | 107.55 | 145 | 1.00x |  |  |  |
| up | 64 | 2 | 0.50 | 0.000 | 2.53 | 101% | 82.18 | 200 | 1.42x | 1.38x (1.26 to 1.50) | 10 of 10 | 0.0020 |
| up | 64 | 4 | 0.25 | 0.000 | 1.51 | 82% | 52.99 | 272 | 1.80x | 1.86x (1.73 to 2.00) | 10 of 10 | 0.0020 |
| up | 64 | 8 | 0.13 | 0.000 | 1.64 | 100% | 53.93 | 299 | 2.08x | 2.10x (1.95 to 2.26) | 10 of 10 | 0.0020 |
| up | 512 | 1 | 1.00 | 0.000 | 2.95 | 82% | 13.20 | 1120 | 1.00x |  |  |  |
| up | 512 | 2 | 0.51 | 0.000 | 2.06 | 79% | 8.87 | 1550 | 1.34x | 1.39x (1.33 to 1.45) | 10 of 10 | 0.0020 |
| up | 512 | 4 | 0.26 | 0.000 | 1.93 | 82% | 8.62 | 1778 | 1.62x | 1.60x (1.52 to 1.68) | 10 of 10 | 0.0020 |
| up | 512 | 8 | 0.14 | 0.000 | 1.74 | 84% | 7.37 | 2140 | 1.81x | 1.86x (1.72 to 2.02) | 10 of 10 | 0.0020 |
| up | 1420 | 1 | 1.03 | 0.000 | 3.21 | 82% | 5.30 | 2856 | 1.00x |  |  |  |
| up | 1420 | 2 | 0.50 | 0.000 | 3.36 | 101% | 5.00 | 3397 | 1.28x | 1.23x (1.11 to 1.37) | 10 of 10 | 0.0020 |
| up | 1420 | 4 | 0.25 | 0.000 | 2.71 | 101% | 4.06 | 4081 | 1.47x | 1.48x (1.37 to 1.59) | 10 of 10 | 0.0020 |
| up | 1420 | 8 | 0.15 | 0.000 | 2.05 | 79% | 3.46 | 4500 | 1.57x | 1.62x (1.48 to 1.76) | 10 of 10 | 0.0020 |

budget 2: faster in 30 of 30 paired runs
budget 4: faster in 30 of 30 paired runs
budget 8: faster in 30 of 30 paired runs
