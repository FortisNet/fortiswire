. /work/runs.sh
/work/gateway_batch_test
up compat-scalar 4 2 1420 1 20000 0
up compat-batch 4 2 1420 1 20000 0 FW_GATEWAY_BATCH=yes
down compat-scalar 4 2 1420 1 0
down compat-batch 4 2 1420 1 0 FW_GATEWAY_BATCH=yes
tcp compat-batch 4 2 2 FW_GATEWAY_BATCH=yes
tail -n 3 /tmp/daemon.log
