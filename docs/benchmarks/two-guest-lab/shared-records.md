usable runs: 180, left out: 0

| Case | Runs | Packets/s, off | Packets/s, shared | Change (95% interval) | Faster in | Datagrams per packet, off → shared | Outer IPv4 bytes per packet, off → shared | Change | Whole gateway guest CPU per packet | Probe p99 ms, off → shared |
|---|---|---|---|---|---|---|---|---|---|---|
| down1420x1 | 10 | 274333 | 392732 | +22.9% (-20.8 to +90.8) | 8 of 10, p 0.109 | 1.82 → 1.16 | 2684.5 → 1705.4 | -14.5% (-49.7 to +45.5) | -17.0% (-49.8 to +37.2) | nan → nan |
| down64x1 | 10 | 428289 | 792592 | +114.0% (+53.9 to +197.5) | 10 of 10, p 0.002 | 1.27 → 0.25 | 150.6 → 79.4 | -58.3% (-71.5 to -39.0) | -52.8% (-67.1 to -32.2) | nan → nan |
| paced64x1 | 10 | 20003 | 20003 | -0.0% (-0.0 to +0.0) | 6 of 10, p 0.754 | 1.01 → 0.38 | 119.8 → 86.7 | -27.7% (-28.3 to -27.1) | +0.4% (-5.0 to +6.2) | 0.39 → 0.27 |
| up1420x1 | 10 | 393018 | 391364 | +15.9% (-21.3 to +70.7) | 6 of 10, p 0.754 | 1.48 → 1.48 | 2181.2 → 2183.9 | -14.6% (-43.3 to +28.6) | -6.8% (-21.6 to +10.9) | nan → nan |
| up64x1 | 10 | 521713 | 845610 | +55.2% (+0.2 to +140.2) | 8 of 10, p 0.109 | 1.28 → 0.34 | 151.9 → 108.4 | -24.6% (-54.7 to +25.3) | -33.3% (-46.3 to -17.2) | nan → nan |
| up64x8 | 10 | 555235 | 1007966 | +80.5% (+67.3 to +94.8) | 10 of 10, p 0.002 | 1.36 → 0.37 | 162.2 → 105.7 | -34.5% (-36.7 to -32.3) | -37.6% (-39.3 to -35.8) | nan → nan |
| upmixx1 | 10 | 450758 | 633840 | +69.8% (+11.5 to +158.4) | 9 of 10, p 0.021 | 1.49 → 0.63 | 604.0 → 538.3 | -27.2% (-49.8 to +5.6) | -33.1% (-43.5 to -20.8) | nan → nan |

| Case | Runs | Mbit/s, off | Mbit/s, shared | Change (95% interval) | Faster in | Datagrams towards the client (acknowledgements), off → shared | Change | Outer IPv4 bytes both ways per delivered byte | Change | Whole gateway guest CPU per byte |
|---|---|---|---|---|---|---|---|---|---|---|
| tcpx1 | 10 | 2138 | 2787 | +3.9% (-21.5 to +37.6) | 6 of 10, p 0.754 | 102549 → 68916 | -39.2% (-52.2 to -22.7) | 1.1038 → 1.1000 | -0.3% (-0.6 to +0.1) | -2.5% (-17.6 to +15.3) |
| tcpx8 | 10 | 7347 | 7734 | +4.2% (+1.9 to +6.5) | 9 of 10, p 0.021 | 364011 → 167598 | -54.1% (-57.5 to -50.6) | 1.1111 → 1.1056 | -0.5% (-0.7 to -0.3) | -3.5% (-5.7 to -1.2) |
