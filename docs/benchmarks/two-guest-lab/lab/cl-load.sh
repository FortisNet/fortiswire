# cl-load.sh COUNT MODE ARGS... : run one load command per client in parallel and print each result.
# The lease address is 192.0.2.1 for slot 1, otherwise 192.0.2.(slot + 1). Port 18000+slot.
count=$1; mode=$2; shift 2
n=1
while [ $n -le "$count" ]; do
  src=192.0.2.$([ $n = 1 ] && echo 1 || echo $((n+1)))
  FW_LAB_DEVICE=fwc$n FW_LAB_SOURCE=$src $(cat /tmp/ns) /work/lab_load "$mode" 1.1.1.1 $((18000+n)) "$@" >/tmp/load$n.out 2>&1 &
  n=$((n+1))
done
# PROBE=COUNT also runs a timed request and reply on client 1 while the load is on.
if [ -n "${PROBE:-}" ]; then
  FW_LAB_DEVICE=fwc1 FW_LAB_SOURCE=192.0.2.1 $(cat /tmp/ns) /work/lab_load probe 1.1.1.1 18444 5 "$PROBE" >/tmp/loadprobe.out 2>&1 &
fi
wait
[ -z "${PROBE:-}" ] || echo "p,$(cat /tmp/loadprobe.out)"
n=1; while [ $n -le "$count" ]; do echo "c$n,$(cat /tmp/load$n.out)"; n=$((n+1)); done
