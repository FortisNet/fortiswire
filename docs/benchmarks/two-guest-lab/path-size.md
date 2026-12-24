runs: 60

| Path | Arm | Runs | Runs with full-size upload delivered | Small up, of 5,000 | Full-size up, of 5,000 | Down flood, packets/s | TCP up, Mbit/s | Runs with TCP data | Down change against base | TCP change against base |
|---|---|---|---|---|---|---|---|---|---|---|
| full | df-on | 10 | 10 of 10 | 5000 | 5000 | 406760 | 2538 | 10 of 10 |  |  |
| full | default | 10 | 10 of 10 | 5000 | 5000 | 378966 | 1644 | 10 of 10 | -16.9% (-46.4 to +28.8), higher in 4 of 10, sign p 0.754 | -13.3% (-38.6 to +22.3), higher in 2 of 10, sign p 0.109 |
| small | df-on | 10 | 10 of 10 | 5000 | 4999 | 282610 | 1674 | 10 of 10 |  |  |
| small | default | 10 | 10 of 10 | 5000 | 5000 | 420460 | 3290 | 10 of 10 | +116.1% (-2.6 to +379.5), higher in 8 of 10, sign p 0.109 | +25.0% (-7.5 to +68.8), higher in 6 of 10, sign p 0.754 |
| blackhole | df-on | 10 | 0 of 10 | 5000 | 0 | 0 | 0 | 0 of 10 |  |  |
| blackhole | default | 10 | 10 of 10 | 5000 | 5000 | 414401 | 2454 | 10 of 10 | base delivered nothing in 10 of 10 | base delivered nothing in 10 of 10 |
