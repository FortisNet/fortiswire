. /work/runs.sh
/work/gateway_batch_test | tail -n 1
mtu df-on:1 small FW_OUTER_DF=on
mtu df-on:1 blackhole FW_OUTER_DF=on
mtu default:1 small
mtu default:1 blackhole
up kasan 4 8 1420 1 20000 0
tcp kasan 4 8 2
down kasan 4 8 1420 1 0
