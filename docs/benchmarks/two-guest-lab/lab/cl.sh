# Client guest. Waits for commands from the gateway guest on the private link.
ip addr add 10.9.1.1/24 dev eth0
ip link set eth0 up
i=1; while [ $i -le 32 ]; do ip addr add 10.9.1.$((10+i))/32 dev eth0; i=$((i+1)); done
echo "CLIENT-GUEST-READY $(uname -r) cpus=$(nproc)"
exec /work/lab_load agent 10.9.1.1 9000
