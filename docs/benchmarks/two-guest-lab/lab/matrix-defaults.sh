. /work/runs.sh
/work/gateway_batch_test | tail -n 1
up default 4 2 1420 1 20000 0
up batch-off 4 2 1420 1 20000 0 FW_GATEWAY_BATCH=no
down default 4 2 1420 1 0
tcp default 4 2 2
