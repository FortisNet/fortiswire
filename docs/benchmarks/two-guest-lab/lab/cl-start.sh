# cl-start.sh COUNT : start clients 1..COUNT, each on its own TUN device and gateway slot.
n=1
while [ $n -le "$1" ]; do
  ( cd /work/cl/$n && env ${CLIENT_ENV:-FW_UNUSED=1} $(cat /tmp/ns) /work/lab_client /work/fortis-link $(cat /tmp/base).$((10+n)) $((41300+n)) 10.9.1.2 $((41201+n)) fwc$n >/tmp/client$n.log 2>&1 & )
  n=$((n+1))
done
i=0
while [ $i -lt 150 ]; do
  ready=$(cat /tmp/client*.log 2>/dev/null | grep -c LAB-CLIENT-READY)
  [ "$ready" -ge "$1" ] && break
  sleep 0.1; i=$((i+1))
done
echo "clients_ready=$ready"
cat /tmp/client*.log 2>/dev/null | grep -o "offer_ms=[0-9.]* ready_ms=[0-9.]*" | tr '\n' ';'
echo
[ "$ready" -ge "$1" ] || tail -n 2 /tmp/client1.log
