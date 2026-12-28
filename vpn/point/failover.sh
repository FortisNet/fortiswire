# Two isolated real product supervisors. Explicitly move the test client
# after a process failure. No host routes, DNS traffic or production keys.
primary=$b
# Helpers use b as the current target. Restore the original before the
# parent cleanup runs, even when a check aborts while testing the standby.
trap 'b=$primary; cleanup' EXIT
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
clock_ms() { python3 -c 'import time; print(time.monotonic_ns()//1000000)'; }
stop_peer() {
  docker exec "$1" sh -ec 'kill -TERM "$(cat gateway.pid)"'
  for i in $(seq 1 40); do
    if ! docker exec "$1" ./fortiswired --capacity status >/dev/null 2>&1; then return; fi
    sleep .1
  done
  echo "Gateway failed to stop"; exit 1
}
reject_client() {
  docker exec "$1" sh -ec 'cd "$1"; rm -f live link.pid; python3 -B /point/mixed.py "$2" "$3" "$1" 2>reject.log && exit 1; test -s link.pid; ! grep -q "(endpoint)" reject.log; test ! -e live' sh "$2" "$3" "$server"
  docker exec "$b" ./fortiswired --capacity status | grep '"connected":0,'
}
b=$alternate_path
boot_peer
apply_checkpoint secondary-empty "$budget"
# Before publication B must refuse the same valid free ticket it will
# later admit. No API calls or changes to ticket files between attempts.
server=$backup
(cd "$tmp/free"; COPYFILE_DISABLE=1 tar $tar_options -cf - .) |
  docker exec -i "$c" tar --no-same-owner -xf -
reject_client "$c" 1 "$second"
echo "Standby refused the ticket before receiving its ID"
server=$original
b=$primary
apply_checkpoint both "$budget"
sleep .4
connect_peer "$a" "$client" paid
connect_peer "$c" "$second" free
check_traffic "$last"
echo "Primary passes encrypted paid and free traffic"
# B learns the existing IDs after initial issue. The clients never fetch
# replacements. Test both directions of a rolling restart.
b=$alternate_path
apply_checkpoint secondary-installed "$budget"
start_ms=$(clock_ms)
stop_peer "$primary"
clear_clients
b=$alternate_path
server=$backup
connect_peer "$a" "$client" paid
connect_peer "$c" "$second" free
check_traffic "$last"
echo "Primary offline, same paid and free credentials verified on standby"
echo "A stop to verified B TUN counters: $(($(clock_ms)-start_ms)) ms"
b=$primary
server=$original
boot_peer
clear_clients
# A disk checkpoint from before the outage still lists both credentials.
# The recovered worker must not use it, even inside the 65 second window.
reject_client "$a" 0 "$client"
if docker exec -i "$b" ./fortiswired --leases <"$tmp/both" 2>/dev/null; then exit 1; fi
"$FW_MIXED_GENERATOR" "$tmp" "$server" "$backup" roll
apply_checkpoint roll "$budget"
sleep .6
start_ms=$(clock_ms)
stop_peer "$alternate_path"
connect_peer "$a" "$client" paid
connect_peer "$c" "$second" free
check_traffic "$last"
echo "B stop to verified A TUN counters: $(($(clock_ms)-start_ms)) ms"
b=$alternate_path
boot_peer
# Re-sign after the restart so slow CI cannot age the installation packet.
"$FW_MIXED_GENERATOR" "$tmp" "$server" "$backup" recover
apply_checkpoint secondary-recover "$budget"
b=$primary
apply_checkpoint recover "$budget"
issued=$(docker exec "$b" awk 'NR==1 {print $4}' /var/lib/fortis/fortiswire/leases)
sleep .8
check_traffic "$last_paid"
docker exec "$b" test ! -e "/sys/class/net/fwpoint$last"
clear_clients
sleep .6
# Exercise the restarted B as a data plane too. A successful checkpoint
# command alone cannot prove that B enforces the new set of IDs.
b=$alternate_path
server=$backup
reject_client "$c" 1 "$second"
connect_peer "$a" "$client" paid
check_traffic "$last_paid"
echo "Recovered standby refused revoked free credential and passed paid traffic"
clear_clients
sleep .6
b=$primary
server=$original
reject_client "$c" 1 "$second"
connect_peer "$a" "$client" paid
check_traffic "$last_paid"
echo "Recovered primary refused stale state and revoked free credential, paid traffic resumed"
if test "${FW_PUBLISHER_EXPIRY:-0}" = 1; then
  # A and B received their last snapshot together. Wait for admission
  # to close on both. The paid session on A must keep moving packets.
  sleep 66
  check_traffic "$last_paid"
  b=$alternate_path
  server=$backup
  (cd "$tmp/paid"; COPYFILE_DISABLE=1 tar $tar_options -cf - .) |
    docker exec -i "$c" tar --no-same-owner -xf -
  reject_client "$c" 0 "$second"
  b=$primary
  server=$original
  check_traffic "$last_paid"
  echo "Publisher silence blocked new admission and retained the paid stream"
  if test "${FW_FULL_GRACE_TEST:-0}" = 1; then
    # The regular suite checks the boundary with a virtual clock. This
    # optional real-clock run verifies retirement without another packet.
    remaining=$((issued+580-$(date +%s)))
    test "$remaining" -gt 0
    sleep "$remaining"
    check_traffic "$last_paid"
    echo "Paid traffic verified after 580 seconds of silence"
    for i in $(seq 1 30); do
      if docker exec "$b" test ! -e "/sys/class/net/fwpoint$first"; then break; fi
      sleep 1
    done
    docker exec "$b" test ! -e "/sys/class/net/fwpoint$first"
    age=$(($(date +%s)-issued))
    test "$age" -ge 600 && test "$age" -le 610 || exit 1
    echo "Publisher grace expired at snapshot age ${age}s"
  fi
  clear_clients
  "$FW_MIXED_GENERATOR" "$tmp" "$server" "$backup" resume
  apply_checkpoint resume "$budget"
  sleep .6
  connect_peer "$a" "$client" paid
  check_traffic "$last_paid"
  echo "Fresh publication restored paid traffic"
fi
