# Client guest. Waits for commands from the gateway guest on the private link.
ip addr add 10.9.1.1/24 dev eth0
ip link set eth0 up
if [ -f /work/pmtu-mode ]; then
  # This guest's root namespace is a router. The clients live behind it.
  ip netns add cn
  ip link add vcn0 type veth peer name vcn1
  ip link set vcn1 netns cn
  ip addr add 10.9.3.1/24 dev vcn0 && ip link set vcn0 up
  ip -n cn link set lo up && ip -n cn addr add 10.9.3.2/24 dev vcn1 && ip -n cn link set vcn1 up
  i=1; while [ $i -le 32 ]; do ip -n cn addr add 10.9.3.$((10+i))/32 dev vcn1; i=$((i+1)); done
  ip -n cn route add default via 10.9.3.1
  sysctl -w net.ipv4.ip_forward=1 >/dev/null
  echo "ip netns exec cn" >/tmp/ns; echo 10.9.3 >/tmp/base
else
  i=1; while [ $i -le 32 ]; do ip addr add 10.9.1.$((10+i))/32 dev eth0; i=$((i+1)); done
  echo "" >/tmp/ns; echo 10.9.1 >/tmp/base
fi
echo "CLIENT-GUEST-READY $(uname -r) cpus=$(nproc)"
exec /work/lab_load agent 10.9.1.1 9000
