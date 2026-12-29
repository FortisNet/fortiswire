. /work/common.sh
start_gateway 4; C sh /work/cl-start.sh 2 | head -1
ip netns exec be ip addr add 10.9.2.9/24 dev vb1
accel on
echo "T identity: $(grep -E '^(Uid|CapEff|CapPrm|NoNewPrivs)' /proc/$(apid)/status | tr '\t\n' '  ')"
echo "T open 443: $(W 1 "open $T 443 3000") diverted=$(count tproxy)"
echo "T open 80: $(W 2 "open $T 80 3000") diverted=$(count tproxy)"
echo "T echo 8 MiB: $(W 1 "echo $T 443 8192")"
shape 40 1 10 0; echo "T echo 4 MiB at 1% loss: $(W 1 "echo $T 443 4096")"; unshape
echo "T unreachable site: $(W 1 "open 9.9.9.9 443 4000")"
kill $(pgrep -f "server cubic 80$"); sleep 0.2; echo "T refused port: $(W 1 "open $T 80 4000")"
# Shaped, because the lab client cannot renew: one key covers 2^20 records.
shape 20 0 10 0; echo "T server answers and resets during an upload: $(for i in 1 2 3 4 5 6 7 8; do C "FW_LAB_DEVICE=fwc1 FW_LAB_SOURCE=192.0.2.1 timeout 8 /work/web rate $T 443 U 3 || echo no answer" | sed 's/^[0-9.]*$/answered/'; done | sort | uniq -c | tr '\n' ' ')"; unshape
echo "T port 8080: $(C "FW_LAB_DEVICE=fwc1 FW_LAB_SOURCE=192.0.2.1 timeout 3 /work/web open $T 8080 1000 || echo blocked")"
before=$(count tproxy)
echo "T private site 10.9.2.9: $(C "FW_LAB_DEVICE=fwc1 FW_LAB_SOURCE=192.0.2.1 timeout 3 /work/web open 10.9.2.9 443 1000 || echo blocked")"
/work/web server cubic 443 & own=$!
echo "T gateway itself: $(C "FW_LAB_DEVICE=fwc1 FW_LAB_SOURCE=192.0.2.1 timeout 3 /work/web open 10.9.1.2 443 1000 || echo blocked") diverted_since=$(($(count tproxy)-before))"
kill $own
echo "T other address in tunnel: $(C "ip addr add 192.0.2.77/32 dev fwc1; FW_LAB_DEVICE=fwc1 FW_LAB_SOURCE=192.0.2.77 timeout 3 /work/web open $T 443 1000 || echo blocked")"
echo "T local process on listener: $(timeout 3 /work/web open 127.0.0.1 19443 1000)"
echo "T its user to a private address: $(timeout 3 /work/asuser 65532 /work/web open 10.9.2.9 443 1000 || echo blocked), root: $(timeout 3 /work/web open 10.9.2.9 443 1000)"
C "FW_LAB_DEVICE=fwc1 FW_LAB_SOURCE=192.0.2.1 /work/web hold $T 443 150 1 >/tmp/hold.out"
echo "T 150 connections, limit 128: $(C cat /tmp/hold.out) over_limit=$(count 'ct count')"
sleep 1; echo "T descriptors after close: $(ls /proc/$(apid)/fd | wc -l)"
C "FW_LAB_DEVICE=fwc1 FW_LAB_SOURCE=192.0.2.1 /work/web hold $T 443 40 30 >/tmp/hold.out 2>&1 &"; sleep 1
echo "T held flows descriptors: $(ls /proc/$(apid)/fd | wc -l)"
C sh /work/cl-stop.sh >/dev/null
for p in $(pgrep -f -- --gateway); do kill $p; done; i=0; while ls /sys/class/net | grep -q fwpoint && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done; sleep 0.5
echo "T after tunnel withdrawal descriptors: $(ls /proc/$(apid)/fd | wc -l)"
C "killall web" >/dev/null 2>&1
start_gateway 4; C sh /work/cl-start.sh 2 | head -1
echo "T next customer: $(W 1 "open $T 443 3000")"
accel off; b=$(count tproxy)
echo "T without the process: $(W 1 "open $T 443 3000") echo: $(W 1 "echo $T 443 1024")"
accel on; echo "T restarted: $(W 1 "open $T 443 3000")"
stop_all; start_gateway 4; C sh /work/cl-start.sh 10 | head -1; accel on
memory() { echo "tcp_pages=$(awk '/^TCP:/ {print $11}' /proc/net/sockstat) rss_kB=$(awk '/VmRSS/ {print $2}' /proc/$(apid)/status) descriptors=$(ls /proc/$(apid)/fd | wc -l)"; }
echo "T idle: $(memory) tcp_mem=$(cat /proc/sys/net/ipv4/tcp_mem | tr '\t' ' ')"
# The budget a 436 MiB host has.
echo "10215 13623 20430" >/proc/sys/net/ipv4/tcp_mem; accel off; accel on
C "FW_LAB_DEVICE=fwc1 FW_LAB_SOURCE=192.0.2.1 /work/web stall $T 443 100 14 >/dev/null 2>&1 &"; sleep 4
echo "T 100 downloads nobody reads, 4 s: $(memory)"; sleep 5; echo "T the same, 9 s: $(memory)"; echo "T another customer meanwhile: $(W 2 "open $T 443 3000")"; sleep 6
C "n=1; while [ \$n -le 10 ]; do s=\$((n+1)); [ \$n = 1 ] && s=1; FW_LAB_DEVICE=fwc\$n FW_LAB_SOURCE=192.0.2.\$s /work/web hold $T 443 120 6 >/tmp/h\$n & n=\$((n+1)); done >/dev/null 2>&1"
sleep 4; echo "T 1200 connections, process limit 1024: $(C 'cat /tmp/h[0-9]*' | awk '{s+=$2} END {print s}') usable, $(memory)"
b=$(count tproxy); echo "T while full: $(W 1 "open $T 443 3000") diverted=$(($(count tproxy)-b))"
sleep 5; b=$(count tproxy); echo "T after it drained: $(W 1 "open $T 443 3000") diverted=$(($(count tproxy)-b)) $(memory)"
accel off
echo "T own traffic dropped: $(nft list chain inet fortis vpn_accelerator_out | grep drop)"
cat /tmp/accel.log
