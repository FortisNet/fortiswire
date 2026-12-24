. /work/runs.sh
/work/gateway_batch_test | tail -n 1
mem default-b1 0
mem default-b1 8
mem default-b1 32
mem one-b1 0 FW_GATEWAY_WORKERS=1
mem one-b1 8 FW_GATEWAY_WORKERS=1
mem one-b1 32 FW_GATEWAY_WORKERS=1
mem default-b2 32
mem one-b2 32 FW_GATEWAY_WORKERS=1
mem default-b3 32
mem one-b3 32 FW_GATEWAY_WORKERS=1
up default 4 8 1420 2 0 0
up one 4 8 1420 2 0 0 FW_GATEWAY_WORKERS=1
tcp default 4 8 2
tcp one 4 8 2 FW_GATEWAY_WORKERS=1
down default 4 8 1420 1 0
up default-32 4 32 1420 1 0 0
