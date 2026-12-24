for n in lab_client fortis-link; do killall $n 2>/dev/null; done
killall -q lab_load_run 2>/dev/null
i=0; while ls /sys/class/net | grep -q fwc && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
rm -f /tmp/client*.log /tmp/load*.out
echo stopped
