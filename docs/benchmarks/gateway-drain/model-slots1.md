## kernel gateway upload, 1 slots: 120 one-direction runs

| Direction | Size | Fixed cost a, us | Wait cost w, us (95% interval) | R^2 | Runs | Wait share w/(a+w) | Ceiling 1+w/a |
|---|---|---|---|---|---|---|---|
| up | 64 | 1.18 | 0.61 (0.40 to 0.83) | 0.46 | 40 | 34% | 1.52x |
| up | 512 | 1.56 | 0.37 (0.17 to 0.57) | 0.26 | 40 | 19% | 1.24x |
| up | 1420 | 2.10 | 0.27 (0.02 to 0.51) | 0.11 | 40 | 11% | 1.13x |

wait cost w: 0.27 to 0.61 us, fixed cost a: 1.18 to 2.10 us

| Direction | Size | Budget | Waits per packet | Empty reads per packet | Receiver us per packet | Receiver busy | CPU s per GiB, both workers | Mbit/s | Predicted gain | Measured gain (geometric mean, 95% interval) | Blocks faster | Sign test p |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| up | 64 | 1 | 1.00 | 0.000 | 2.00 | 100% | 65.69 | 256 | 1.00x |  |  |  |
| up | 64 | 2 | 0.53 | 0.000 | 1.40 | 80% | 49.75 | 308 | 1.19x | 1.16x (1.07 to 1.26) | 9 of 10 | 0.0215 |
| up | 64 | 4 | 0.26 | 0.000 | 1.19 | 85% | 43.41 | 344 | 1.34x | 1.32x (1.24 to 1.41) | 10 of 10 | 0.0020 |
| up | 64 | 8 | 0.13 | 0.001 | 1.33 | 99% | 44.89 | 345 | 1.43x | 1.31x (1.18 to 1.45) | 9 of 10 | 0.0215 |
| up | 512 | 1 | 1.12 | 0.000 | 1.86 | 81% | 7.97 | 1764 | 1.00x |  |  |  |
| up | 512 | 2 | 0.59 | 0.000 | 1.76 | 81% | 7.58 | 1929 | 1.11x | 1.12x (1.05 to 1.19) | 9 of 10 | 0.0215 |
| up | 512 | 4 | 0.25 | 0.000 | 1.82 | 100% | 7.51 | 2206 | 1.19x | 1.23x (1.15 to 1.33) | 10 of 10 | 0.0020 |
| up | 512 | 8 | 0.15 | 0.000 | 1.45 | 79% | 6.39 | 2242 | 1.22x | 1.30x (1.22 to 1.39) | 10 of 10 | 0.0020 |
| up | 1420 | 1 | 1.14 | 0.000 | 2.29 | 77% | 3.82 | 3961 | 1.00x |  |  |  |
| up | 1420 | 2 | 0.56 | 0.000 | 2.30 | 89% | 3.51 | 4224 | 1.07x | 1.09x (1.04 to 1.15) | 9 of 10 | 0.0215 |
| up | 1420 | 4 | 0.25 | 0.000 | 2.18 | 101% | 3.27 | 4749 | 1.11x | 1.19x (1.11 to 1.28) | 10 of 10 | 0.0020 |
| up | 1420 | 8 | 0.15 | 0.000 | 1.92 | 79% | 3.16 | 4674 | 1.12x | 1.21x (1.15 to 1.27) | 10 of 10 | 0.0020 |

budget 2: faster in 27 of 30 paired runs
budget 4: faster in 30 of 30 paired runs
budget 8: faster in 29 of 30 paired runs
