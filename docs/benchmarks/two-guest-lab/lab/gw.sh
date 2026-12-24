# Gateway guest: managed fortiswired with kernel records, real TUN devices,
# ordinary routing to a backend namespace that stands in for the internet.
ip addr add 10.9.1.2/24 dev eth0
ip link set eth0 up
ip netns add be
ip link add vb0 type veth peer name vb1
ip link set vb1 netns be
ip addr add 10.9.2.2/24 dev vb0 && ip link set vb0 up
ip -n be link set lo up && ip -n be addr add 10.9.2.1/24 dev vb1 && ip -n be link set vb1 up
ip -n be addr add 1.1.1.1/32 dev lo
ip -n be route add default via 10.9.2.2
ip route add 1.1.1.1/32 via 10.9.2.1
sysctl -w net.ipv4.ip_forward=1 >/dev/null
[ ! -f /work/pmtu-mode ] || ip route add 10.9.3.0/24 via 10.9.1.1
state=/var/lib/fortis/fortiswire
mkdir -p /var/lib/fortis && mkdir -m 711 $state && chmod 711 $state
cp /work/gw/ca.pem /work/gw/server.pem /work/gw/server.key /work/gw/gateway.conf $state/
chmod 600 $state/server.key; chmod 644 $state/ca.pem $state/server.pem $state/gateway.conf
n=1; while [ $n -le 32 ]; do /work/fortiswired --manage </work/gw/grant-$n >/dev/null || echo "GRANT-FAILED $n"; n=$((n+1)); done
ls -l /dev/fortiswire-gateway
C() { /work/lab_load call 10.9.1.1 9000 "$@"; }
B() { ip netns exec be "$@"; }
cpu() { # ticks of fortiswired processes, busy ticks of this guest, softirq ticks of this guest
  d=$(cat /proc/[0-9]*/stat 2>/dev/null | awk '$2=="(fortiswired)" {s+=$14+$15} END {print s+0}')
  awk -v d="$d" '$1=="cpu" {print d" "$2+$3+$4+$7+$8" "$8}' /proc/stat
}
pss() { cat /proc/[0-9]*/smaps_rollup 2>/dev/null | awk '/^Pss:/ {s+=$2} END {print s+0}'; }
gw_pss() { for p in $(pidof fortiswired); do awk '/^Pss:/ {print $2}' /proc/$p/smaps_rollup; done | awk '{s+=$1} END {print s+0}'; }
start_gateway() { # BURST [extra environment assignments]
  burst=$1; shift
  ( cd / && env FW_RECEIVE_BURST=$burst FORTIS_DOCKER_RX_OFFLOAD=yes "$@" /work/fortiswired --gateway 2>/tmp/daemon.log & )
  i=0; while ! grep -qi ':A0F2 ' /proc/net/udp && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
}
stop_all() {
  C sh /work/cl-stop.sh >/dev/null
  killall fortiswired lab_load 2>/dev/null
  i=0; while ls /sys/class/net | grep -q fwpoint && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
  sleep 0.3
}
kernel_records() { grep -c "kernel .* IP record" /tmp/daemon.log 2>/dev/null; }
echo "GATEWAY-GUEST-READY $(uname -r) cpus=$(nproc) client=$(C echo ok)"
echo LAB-BEGIN
. /work/matrix.sh
echo LAB-END
dmesg | grep -E "BUG:|Oops|WARNING:|Kernel panic" || echo LAB-KERNEL-CLEAN
poweroff -f
