rows=60 failed=0

| Direction | Size | Mode | Pairs | Mbit/s | Loss % | CPU s/GiB | us/packet | syscalls/packet | Throughput change % (interval) | CPU per GiB change % (interval) |
|---|---|---|---|---|---|---|---|---|---|---|
| down | 1420 | burst1 | 10 | 4915 | 0.0 | 2.697 | 3.57 | 5.25 |  |  |
| down | 1420 | burst4 | 10 | 4221 | 0.0 | 3.507 | 4.64 | 4.74 | -12.7 (-17.9 to +1.3) | +4.5 (-10.7 to +35.8) |
| up | 1420 | burst1 | 10 | 2625 | 65.3 | 6.431 | 8.50 | 9.49 |  |  |
| up | 1420 | burst4 | 10 | 4316 | 43.8 | 3.671 | 4.85 | 6.43 | +61.2 (+38.9 to +71.9) | -40.0 (-52.0 to -19.2) |
| duplex | 1420 | burst1 | 10 | 3872 | 28.8 | 3.503 | 4.63 | 6.03 |  |  |
| duplex | 1420 | burst4 | 10 | 4223 | 20.8 | 3.269 | 4.32 | 5.08 | +19.9 (-9.1 to +41.4) | -19.0 (-39.7 to +38.0) |
