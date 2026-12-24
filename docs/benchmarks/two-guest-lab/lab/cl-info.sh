# cl-info.sh : is client 1 still running, what path size its kernel has learned, and its last log lines.
echo "alive=$($(cat /tmp/ns) ip -o link | grep -c fwc) route=$($(cat /tmp/ns) ip route get 10.9.1.2 | tr '\n,' '  ' | tr -s ' ') log=$(tail -n 2 /tmp/client1.log | tr '\n,' '  ')"
