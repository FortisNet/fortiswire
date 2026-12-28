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
if test "${FW_OBSERVE_64:-0}" = 1; then
  docker exec "$1" sh -ec 'mkdir -p /var/lib/fortis/fortiswire; echo 64 >/var/lib/fortis/fortiswire/app-channels.v1'
elif test "${FW_EXPANDED_TEST:-0}" = 1; then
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
  docker exec -d -e FW_OBSERVE_64="${FW_OBSERVE_64:-0}" "$1" sh -ec 'exec python3 -B /point/mixed.py "$1" "$2" 2>link.log' sh "$2" "$server"
  for i in $(seq 1 140); do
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
if test "${FW_OBSERVE_64:-0}" = 1; then
  first=8; last_paid=18; last=63; budget=55
fi
check_traffic() {
  docker exec "$b" sh -ec '
    for i in $(seq "$2" "$1"); do
      test "$i" != 31 || continue # reserved monitor
      cat "/sys/class/net/fwpoint$i/statistics/rx_packets" >"before$i"
    done
    sleep .6
    for i in $(seq "$2" "$1"); do
      test "$i" != 31 || continue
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
check_tiers() {
  if test "${VPN_CLASS_METRICS:-0}" != 1; then return; fi
  docker exec "$b" sh -ec '
    for i in $(seq 1 80); do
      if test -f /var/lib/fortis/fortiswire/session-counts.v1; then
        read -r stamp paid free dedicated unknown pending worker cpu opened replaced retired adapters io peak failures timing lag rx tx oversize revoked closed a b c d e f </var/lib/fortis/fortiswire/session-counts.v1
        if test "$paid,$free,$dedicated,$unknown,$pending" = "$1,$2,0,0,0"; then
          echo "Worker CPU=$cpu opened=$opened retired=$retired"
          test "$lag" -ge 0
          test "$((a+b+c+d+e+f))" = "$((opened+replaced))"
          test "$peak" -ge 0
          test "$failures" -ge 0
          test "$opened" -ge $(($1+$2))
          test "$((opened-retired))" = $(($1+$2))
          test "$cpu" -ge 0 && test "$cpu" -le 100
          echo "Verified $paid paid, $free free associations"
          exit 0
        fi
      fi
      sleep .1
    done
    cat /var/lib/fortis/fortiswire/session-counts.v1
    exit 1
  ' sh "$1" "$2"
}
sleep .6
apply_checkpoint both "$budget"
sleep .4
connect_peer "$a" "$client" paid
connect_peer "$c" "$second" free
check_traffic "$last"
monitors=0
if test "$last" -ge 31; then monitors=1; fi
check_tiers "$((last_paid-first+1))" "$((last-last_paid-monitors))"
if test "${FW_OBSERVE_64:-0}" = 1; then
  "$FW_MIXED_GENERATOR" "$tmp" "$server" "" refresh
fi
docker exec "$b" ./fortiswired --capacity drain
apply_checkpoint draining 0
check_traffic "$last"
apply_checkpoint paid-only 0
sleep .8
docker exec "$b" sh -ec '
  # Closing dozens of adapters is asynchronous on the emulated host.
  for attempt in $(seq 1 50); do
    present=0
    for i in $(seq "$1" "$2"); do
      if test -e "/sys/class/net/fwpoint$i"; then present=$i; break; fi
    done
    if test "$present" = 0; then exit 0; fi
    sleep .1
  done
  echo "Adapter $present did not retire"; exit 1
' sh "$((last_paid+1))" "$last"
check_traffic "$last_paid"
check_tiers "$((last_paid-first+1))" 0
echo "Mixed Linux gateway passed: $((last-first+1-monitors)) TUNs, live drain, free withdrawal and $((last_paid-first+1)) paid streams retained"
