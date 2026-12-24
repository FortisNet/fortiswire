# cl-path.sh full|small|blackhole : the path through this guest's router.
#   full       every hop carries 1,500 bytes
#   small      the router's next hops carry 1,300 bytes, and it reports oversized packets
#   blackhole  as small, but the router sends no ICMP at all, so nothing is reported
ip route change 10.9.1.0/24 dev eth0 proto kernel scope link src 10.9.1.1
ip route change 10.9.3.0/24 dev vcn0 proto kernel scope link src 10.9.3.1
sysctl -w net.ipv4.icmp_msgs_per_sec=1000 net.ipv4.icmp_msgs_burst=50 >/dev/null
if [ "$1" != full ]; then
  ip route change 10.9.1.0/24 dev eth0 proto kernel scope link src 10.9.1.1 mtu lock 1300
  ip route change 10.9.3.0/24 dev vcn0 proto kernel scope link src 10.9.3.1 mtu lock 1300
fi
# A routing rule discards every ICMP message this router would send or forward.
# The rate-limit settings alone still let the first reports through.
ip rule del pref 10 2>/dev/null || true
if [ "$1" = blackhole ]; then
  sysctl -w net.ipv4.icmp_msgs_per_sec=0 net.ipv4.icmp_msgs_burst=0 >/dev/null
  ip rule add pref 10 ipproto icmp blackhole
fi
ip route flush cache
ip -n cn route flush cache
echo "path=$1 $(ip route show 10.9.1.0/24 | tr -s ' ')"
