#!/bin/sh
# Before-and-after load through the Node OS gateway lab topology. Derived from
# node-os/tools/fortiswire/gateway-test.sh: the same three containers on two
# internal Docker networks, the same Node OS nftables file with the same
# temporary rules, real TUN devices, forwarding and NAT. Differences: the
# gateway runs the shared dispatcher in pool mode with 1 or 32 slots, both
# translated ports are forwarded, and a load tool replaces the functional check.
# Nothing is published and the host's routes, firewall and resolver are untouched.
# usage: load-lab.sh PACKAGE NODE_OS_IMAGE RUNS_FILE   (lines: label burst slots inner_size)
set -eu
package=$(cd "$1" && pwd); os_image=$2; runs=$3
lab=$(cd "$(dirname "$0")" && pwd)
root=${FORTISNET_ROOT:?set to the directory holding fortiswire and node-os}
vpn=$root/fortiswire/vpn
image=fortis-kernel-toolchain-qualification:20261202
tmp=$(mktemp -d)
a= b= c= front= back=
cleanup() {
  for id in "$a" "$b" "$c"; do if test -n "$id"; then docker rm -f "$id" >/dev/null || true; fi; done
  for net in "$front" "$back"; do if test -n "$net"; then docker network rm "$net" >/dev/null || true; fi; done
  rm -rf "$tmp"
}
trap cleanup EXIT
(cd "$tmp"; sh "$vpn/tests/credentials.sh" >/dev/null 2>&1
 cp client.pem client-1.pem
 for i in $(seq 2 32); do
   openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -subj "/CN=client.test" -keyout extra.key -out extra.csr >/dev/null 2>&1
   printf 'basicConstraints=critical,CA:FALSE\nsubjectAltName=DNS:client.test\nkeyUsage=critical,digitalSignature\n' > ext
   openssl x509 -req -days 1 -in extra.csr -CA ca.pem -CAkey ca.key -CAcreateserial -out "client-$i.pem" -extfile ext >/dev/null 2>&1
 done)
prefix=fw-load-$(basename "$tmp" | tr . -)
front=$(docker network create --internal "$prefix-front")
back=$(docker network create --internal "$prefix-back")
start() {
  net=$1; shift
  docker run -d --network "$net" --cap-drop ALL --security-opt no-new-privileges "$@" \
    --tmpfs /run/fw:rw,exec,nosuid,mode=0700 -w /run/fw -e FORTIS_DISPOSABLE_LAB=yes \
    -v "$lab:/lab:ro" -v "$vpn/point:/point:ro" -e PYTHONPATH=/point "$image" sleep 7200
}
a=$(start "$front" --cap-add NET_ADMIN --device /dev/net/tun:/dev/net/tun:rw)
b=$(start "$front" --cap-add NET_ADMIN --device /dev/net/tun:/dev/net/tun:rw --sysctl net.ipv4.ip_forward=1)
c=$(start "$back")
docker network connect "$back" "$b"
addr() { docker network inspect --format "{{(index .Containers \"$2\").IPv4Address}}" "$1" | cut -d/ -f1; }
client=$(addr "$front" "$a"); server=$(addr "$front" "$b"); exit_ip=$(addr "$back" "$b"); target=$(addr "$back" "$c")
for ip in "$client" "$server" "$exit_ip" "$target"; do case "$ip" in ''|*[!0-9.]*) exit 1;; esac; done
put() { docker exec -i "$1" sh -ec 'umask 077; cat > "$1"' sh "$3" <"$2"; }
for f in ca.pem server.pem client.pem client.key; do put "$a" "$tmp/$f" "$f"; done
for f in ca.pem server.pem server.key; do put "$b" "$tmp/$f" "$f"; done
for i in $(seq 1 32); do put "$b" "$tmp/client-$i.pem" "client-$i.pem"; done
put "$a" "$package/fortis-link" fortis-link; docker exec "$a" chmod 700 fortis-link
put "$b" "$package/fortiswired" fortiswired; docker exec "$b" chmod 700 fortiswired
nft() {
  docker run --rm -i --network "container:$b" --cap-drop ALL --cap-add NET_ADMIN \
    --security-opt no-new-privileges --entrypoint /usr/sbin/nft "$os_image" "$@"
}
sed '/^include /d' "$root/node-os/image/files/nftables.nft" > "$tmp/gateway.nft"
cat >>"$tmp/gateway.nft" <<RULES
insert rule inet fortis input iifname "fwpoint0" drop
insert rule inet fortis input iifname "fwpoint0" ip saddr 192.0.2.1 ip daddr 192.0.2.2 udp dport 53 accept
add rule inet fortis input ip saddr $client ip daddr $server udp dport 41202 accept
add rule inet fortis forward iifname "fwpoint0" ip saddr 192.0.2.1 ip daddr $target meta l4proto udp th dport 18443-18444 ct status dnat accept
add rule inet fortis forward iifname "fwpoint0" drop
add rule inet fortis forward oifname "fwpoint0" ip saddr $target ip daddr 192.0.2.1 ct state established accept
table ip point_gateway {
  chain inbound {
    type nat hook prerouting priority dstnat; policy accept;
    iifname "fwpoint0" ip saddr 192.0.2.1 ip daddr 192.0.2.2 meta l4proto udp th dport 18443-18444 dnat to $target
  }
  chain outbound {
    type nat hook postrouting priority srcnat; policy accept;
    ip saddr 192.0.2.1 ip daddr $target ct status dnat snat to $exit_ip
  }
}
RULES
nft -f - <"$tmp/gateway.nft"
echo "LAB kernel=$(docker exec "$b" uname -r) qdisc_default=$(docker exec "$b" cat /proc/sys/net/core/default_qdisc 2>/dev/null || echo unavailable)"
seconds=${SECONDS_PER_RUN:-5}
while read -r label burst slots size; do
  test -n "$label" || continue
  peers=""; i=0; while test $i -lt "$slots"; do peers="$peers $client"; i=$((i+1)); done
  docker exec -d -e FW_SHARED_GATEWAY=yes -e FW_RECEIVE_BURST="$burst" "$b" sh -ec "exec ./fortiswired --pool $server 41202 $peers 2>daemon.log"
  docker exec -d "$b" python3 -B /point/pool_check.py dns 0 192.0.2.1
  docker exec -d "$a" sh -ec "exec python3 -B /point/agent.py client --pool --binary ./fortis-link --credentials . --local $client 41207 --peer $server 41202 --tun --control /run/fw/control 2>agent.log"
  docker exec -d "$c" sh -ec "/lab/lab_load sink $target 18443 $((seconds+6)) > sink.out 2>&1"
  sleep 1
  before=$(docker exec "$b" sh /lab/cpu.sh)
  flood=$(docker exec "$a" python3 -B /lab/driver.py /lab/lab_load flood 192.0.2.2 18443 $((size-28)) "$seconds" 2>&1 | tail -n 1) || flood="flood,failed"
  after=$(docker exec "$b" sh /lab/cpu.sh)
  sleep 7
  sink=$(docker exec "$c" cat sink.out 2>/dev/null || echo "sink,missing")
  qdisc=$(docker exec "$b" sh -c 'ip -o link show fwpoint0 2>/dev/null | sed -n "s/.*qdisc \([a-z_]*\).*qlen \([0-9]*\).*/\1:\2/p"' || true)
  echo "ROW,$label,$burst,$slots,$size,$flood,$sink,$before,$after,$qdisc"
  if test "${SHOW_LOGS:-0}" = 1; then
    echo "--- agent.log"; docker exec "$a" tail -n 5 agent.log 2>&1 | cut -c1-300
    echo "--- daemon.log"; docker exec "$b" tail -n 5 daemon.log 2>&1 | cut -c1-300
  fi
  for id in "$a" "$b" "$c"; do docker exec "$id" sh /lab/stop.sh; done
  i=0; while docker exec "$b" test -e /sys/class/net/fwpoint0 && test $i -lt 50; do sleep .1; i=$((i+1)); done
  sleep .5
done < "$runs"
