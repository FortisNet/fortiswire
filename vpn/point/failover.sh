# Two isolated real product supervisors. Explicitly move the test client
# after a process failure. No host routes, DNS traffic or production keys.
primary=$b
original=$server
configure_gateway "$alternate_path" "$backup"
boot_peer() {
  docker exec -d "$b" sh -ec 'echo $$ >gateway.pid; exec ./fortiswired --gateway 2>daemon.log'
  for i in $(seq 1 40); do
    if docker exec "$b" ./fortiswired --capacity status >/dev/null 2>&1; then return; fi
    sleep .1
  done
  logs; exit 1
}
clear_clients() {
  for id in "$a" "$c"; do
    docker exec "$id" sh -ec 'for file in [0-9]*/link.pid; do kill -TERM "$(cat "$file")" 2>/dev/null || :; done; sleep .3; rm -f live [0-9]*/live'
  done
}
b=$alternate_path
boot_peer
apply_checkpoint secondary-both "$budget"
b=$primary
apply_checkpoint both "$budget"
sleep .4
connect_peer "$a" "$client" paid
connect_peer "$c" "$second" free
check_traffic "$last"
echo "Primary passes encrypted paid and free traffic"
docker exec "$primary" sh -ec 'kill -TERM "$(cat gateway.pid)"'
sleep .6
if docker exec "$primary" ./fortiswired --capacity status >/dev/null 2>&1; then exit 1; fi
clear_clients
b=$alternate_path
server=$backup
apply_checkpoint secondary-draining "$budget"
connect_peer "$a" "$client" paid
connect_peer "$c" "$second" free
check_traffic "$last"
echo "Primary offline, same paid and free credentials verified on standby"
apply_checkpoint secondary-paid-only "$budget"
sleep .8
check_traffic "$last_paid"
docker exec "$b" test ! -e "/sys/class/net/fwpoint$last"
b=$primary
server=$original
boot_peer
clear_clients
# A disk checkpoint from before the outage still lists both credentials.
# The recovered worker must not use it, even inside the 65 second window.
reject_client() {
  docker exec "$1" sh -ec 'cd "$1"; rm -f live link.pid; python3 -B /point/mixed.py "$2" "$3" "$1" 2>reject.log && exit 1; test -s link.pid; ! grep -q "(endpoint)" reject.log; test ! -e live' sh "$2" "$3" "$server"
  docker exec "$b" ./fortiswired --capacity status | grep '"connected":0,'
}
reject_client "$a" 0 "$client"
if docker exec -i "$b" ./fortiswired --leases <"$tmp/both" 2>/dev/null; then exit 1; fi
apply_checkpoint paid-only "$budget"
sleep .6
reject_client "$c" 1 "$second"
connect_peer "$a" "$client" paid
check_traffic "$last_paid"
echo "Recovered primary refused stale state and revoked free credential, paid traffic resumed"
if test "${FW_PUBLISHER_EXPIRY:-0}" = 1; then
  # Keep the client alive longer than the signed snapshot freshness bound.
  for i in $(seq 1 75); do
    if docker exec "$b" test ! -e "/sys/class/net/fwpoint$first"; then break; fi
    sleep 1
  done
  docker exec "$b" test ! -e "/sys/class/net/fwpoint$first"
  docker exec "$b" grep -q "Admission ended" daemon.log
  echo "Publisher silence stopped the long-lived product tunnel"
  clear_clients
  "$FW_MIXED_GENERATOR" "$tmp" "$server" "$backup" recover
  apply_checkpoint recovered "$budget"
  sleep .6
  connect_peer "$a" "$client" paid
  check_traffic "$last_paid"
  echo "Fresh publication restored paid traffic"
fi
