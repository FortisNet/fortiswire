# Sourced by linux-test.sh on its private Docker bridge. Neither gateway
# receives an issuer private key. Tickets stay in disposable directories.
test "${FW_MANAGED_TEST:-0}" = 1
test "${FW_SHARED_GATEWAY:-no}" = yes
c=$(start)
second=$(addr "$c")
install_role "$c" client fortis-link
if test "${FW_FAILOVER_TEST:-0}" = 1; then
  alternate_path=$(start)
  backup=$(addr "$alternate_path")
  install_role "$alternate_path" server fortiswired
fi
"$FW_MIXED_GENERATOR" "$tmp" "$server" "${backup:-}"
configure_gateway() {
if test "${FW_EXPANDED_TEST:-0}" = 1; then
  docker exec "$1" sh -ec 'mkdir -p /var/lib/fortis/fortiswire; echo 256 >/var/lib/fortis/fortiswire/app-channels.v1'
fi
docker exec -i "$1" sh -ec '
  state=/var/lib/fortis/fortiswire
  mkdir -p "$state"; chmod 711 "$state"
  cp ca.pem server.key server.pem "$state/"
  cd "$state"; chmod 600 server.key
  cp ca.pem product-ca.pem; chmod 644 product-ca.pem
  read -r grant; read -r admission
  echo "fortisauth-v1 $grant" >lease.pub
  echo "dual-v1 $admission" >admission.pub
  printf "token-exit %s" "$1" >gateway.conf
  for i in $(seq 1 32); do printf " %s,%s" "$2" "$3" >>gateway.conf; done
' sh "$2" "$client" "$second" <"$tmp/public"
}
configure_gateway "$b" "$server"
apply_checkpoint() {
  reply=$(docker exec -i "$b" ./fortiswired --leases <"$tmp/$1")
  test "$reply" = "ok leases $2" || { echo "Unexpected capacity $reply"; exit 1; }
}
if docker exec -i "$b" ./fortiswired --leases <"$tmp/both" 2>/dev/null; then
  echo "Offline supervisor acknowledged capacity"; exit 1
fi
docker exec -d "$b" sh -ec 'echo $$ >gateway.pid; exec ./fortiswired --gateway 2>daemon.log'
logs() {
  docker exec "$b" cat daemon.log
  for id in "$a" "$c"; do docker exec "$id" cat link.log || :; done
}
connect_peer() {
  (cd "$tmp/$3"; COPYFILE_DISABLE=1 tar $tar_options -cf - .) |
    docker exec -i "$1" tar --no-same-owner -xf -
  docker exec -d "$1" sh -ec 'exec python3 -B /point/mixed.py "$1" "$2" 2>link.log' sh "$2" "$server"
  for i in $(seq 1 100); do
    if docker exec "$1" test -e live; then return; fi
    sleep .1
  done
  logs; exit 1
}
# With the entire pool busy, the last connection also exercises the
# listener's own local route. All clients still request logical slot 29.
first=3
budget=28
last=4
last_paid=3
if test "${FW_MIXED_FULL:-0}" = 1; then last=30; last_paid=14; fi
if test "${FW_LONDON_PIN_MIGRATION:-0}" = 1; then
  # Slots 1..8 remain dedicated even with no connected legacy clients.
  first=8; last_paid=12; budget=23
fi
check_traffic() {
  docker exec "$b" sh -ec '
    for i in $(seq "$2" "$1"); do
      cat "/sys/class/net/fwpoint$i/statistics/rx_packets" >"before$i"
    done
    sleep .6
    for i in $(seq "$2" "$1"); do
      test "$(cat /sys/class/net/fwpoint$i/statistics/rx_packets)" -gt "$(cat before$i)"
    done
  ' sh "$1" "$first" || { logs; exit 1; }
}
if test "${FW_FAILOVER_TEST:-0}" = 1; then
  if test "${FW_EXPANDED_TEST:-0}" = 1; then
    . ./point/expanded.sh
  else
    . ./point/failover.sh
  fi
  exit 0
fi
sleep .6
apply_checkpoint both "$budget"
sleep .4
connect_peer "$a" "$client" paid
connect_peer "$c" "$second" free
check_traffic "$last"
docker exec "$b" ./fortiswired --capacity drain
apply_checkpoint draining 0
check_traffic "$last"
apply_checkpoint paid-only 0
sleep .8
docker exec "$b" sh -ec '
  for i in $(seq "$1" "$2"); do test ! -e "/sys/class/net/fwpoint$i"; done
' sh "$((last_paid+1))" "$last"
check_traffic "$last_paid"
echo "Mixed Linux gateway passed: $((last-first+1)) TUNs, live drain, free withdrawal and $((last_paid-first+1)) paid streams retained"
