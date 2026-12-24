rows=60 failed=0

| Direction | Size | Mode | Pairs | Mbit/s | Loss % | CPU s/GiB | us/packet | syscalls/packet | Throughput change % (interval) | CPU per GiB change % (interval) |
|---|---|---|---|---|---|---|---|---|---|---|
| down | 1420 | burst1 | 10 | 5433 | 5.9 | 2.928 | 3.87 | 5.43 |  |  |
| down | 1420 | burst4 | 10 | 5243 | 0.0 | 2.991 | 3.95 | 4.63 | -3.1 (-4.0 to +11.1) | -0.8 (-28.0 to +22.3) |
| up | 1420 | burst1 | 10 | 4207 | 47.1 | 3.449 | 4.56 | 7.55 |  |  |
| up | 1420 | burst4 | 10 | 4991 | 38.9 | 3.225 | 4.26 | 6.45 | +14.9 (-0.5 to +27.1) | -8.1 (-17.0 to -3.4) |
| duplex | 1420 | burst1 | 10 | 4569 | 19.5 | 2.887 | 3.82 | 5.65 |  |  |
| duplex | 1420 | burst4 | 10 | 4839 | 17.4 | 2.683 | 3.55 | 4.93 | +9.4 (-18.1 to +72.4) | -11.6 (-56.4 to +60.6) |
