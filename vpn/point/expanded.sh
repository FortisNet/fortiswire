# Sourced by mixed.sh. Neither bridge has an uplink. Real receipts, signed
# product tickets and server TUN counters are used on both gateway processes.
test "${FW_FAILOVER_TEST:-0}" = 1
dedicated=3
if test "${FW_LONDON_PIN_MIGRATION:-0}" = 1; then dedicated=8; fi
initial=$((63-dedicated))
peak=$((255-dedicated))
primary=$b
trap 'b=$primary; cleanup' EXIT
configure_gateway "$alternate_path" "$backup"
docker exec -d "$alternate_path" sh -ec 'echo $$ >gateway.pid; exec ./fortiswired --gateway 2>daemon.log'
# All diagnostic datagrams terminate inside the gateway namespace.
for gateway in "$primary" "$alternate_path"; do
  docker exec "$gateway" ip address add 1.1.1.1/32 dev lo
  docker exec -d "$gateway" python3 -B /point/expanded_echo.py
done
sleep .6
for gateway in "$primary" "$alternate_path"; do docker exec "$gateway" test -f echo.ready; done
capacity() { docker exec "$b" ./fortiswired --capacity "$@"; }
set_goal() {
  docker exec "$1" sh -ec 'echo "$1" >next; mv next goal' sh "$2"
}
launch() {
  for kind in paid free; do
    (cd "$tmp/$kind"; COPYFILE_DISABLE=1 tar $tar_options -cf - .) |
      docker exec -i "$1" tar --no-same-owner -xf -
  done
  set_goal "$1" "$2"
  docker exec -d "$1" sh -ec 'exec python3 -B /point/expanded_clients.py "$1" "$2" "$3" 2>link.log' sh "$3" "$server" "$dedicated"
}
verify() {
  docker exec "$1" sh -ec '
    for i in $(seq 1 400); do
      test ! -e "ready-$1" || exit 0
      if test -e runner.pid; then kill -0 "$(cat runner.pid)" || exit 1; fi
      sleep .08
    done
    exit 1
  ' sh "$2" || { logs; exit 1; }
  docker exec "$1" sh -ec 'old=$(cat progress)
    for i in $(seq 1 30); do
      sleep .1
      test "$(cat progress)" = "$old" || exit 0
    done
    exit 1'
  capacity status | grep -F "\"connected\":$2,"
  docker exec "$b" python3 -B /point/expanded_verify.py "$2" "$dedicated" || { logs; exit 1; }
}
# Missing, duplicated or reordered pages may never publish a prefix.
for bad in missing duplicate reversed; do
  python3 - "$bad" "$tmp/both" >"$tmp/invalid" <<'PY'
from pathlib import Path
import sys
header, *pages = Path(sys.argv[2]).read_text().splitlines()
assert header == "FWP1" and len(pages) == 8
print("\n".join([header]+{"missing":pages[:-1], "duplicate":[pages[0]]+pages[:-1],
                         "reversed":pages[::-1]}[sys.argv[1]]),end="")
PY
  if docker exec -i "$b" ./fortiswired --leases <"$tmp/invalid" 2>/dev/null; then exit 1; fi
done
apply_checkpoint both "$initial"
(b=$alternate_path; apply_checkpoint secondary-empty "$initial")
sleep .4
launch "$a" "$initial" "$client"
verify "$a" "$initial"
revision=0
for limit in $(seq 80 16 256); do
  node "$FW_PRODUCT_DRIVER" "$primary" "$alternate_path" "$dedicated" "$limit"
  revision=$((revision+1))
  set_goal "$a" "$((limit-1-dedicated))"
  verify "$a" "$((limit-1-dedicated))"
done
"$FW_MIXED_GENERATOR" "$tmp" "$server" "$backup" roll
apply_checkpoint roll "$peak"
# Standby has the same positive list and capacity, but no clients yet.
b=$alternate_path
server=$backup
apply_checkpoint secondary-roll "$peak"
docker exec "$primary" sh -ec 'kill -TERM "$(cat gateway.pid)"'
set_goal "$a" 0
launch "$c" "$peak" "$second"
verify "$c" "$peak"
for limit in $(seq 240 -16 32); do
  capacity resize "$revision" "$((limit+16))" "$limit" | grep -F "\"connected\":$peak,\"available\":0,"
  revision=$((revision+1))
done
capacity drain | grep -F "\"draining\":$peak,"
verify "$c" "$peak"
docker exec "$c" sh -ec 'grep "Handshake retry" link.log || :'
set_goal "$c" 0
echo "Expanded product pool passed. $peak device credentials moved to standby and survived reductions and drain."
