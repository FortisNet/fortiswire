# Run definitions for the gateway guest. Sourced by matrix.sh.
# up LABEL BURST ACTIVE SIZE SECONDS [PPS] [PROBE_COUNT] [gateway environment...]
# Every active client floods UDP to the backend through its own tunnel.
# wire: packets and bytes this guest has received from and sent to the client guest, Ethernet header included.
wire() { cat /sys/class/net/eth0/statistics/rx_packets /sys/class/net/eth0/statistics/rx_bytes /sys/class/net/eth0/statistics/tx_packets /sys/class/net/eth0/statistics/tx_bytes | tr '\n' ' '; }
up() {
  label=$1; burst=$2; active=$3; size=$4; secs=$5; pps=${6:-0}; probe=${7:-0}
  shift 7 2>/dev/null || shift $#
  start_gateway "$burst" "$@"
  started=$(C ${CLIENT_ENV:+CLIENT_ENV=$CLIENT_ENV} sh /work/cl-start.sh "$active")
  ready=$(echo "$started" | grep clients_ready | tr '\n' ' ')
  setup=$(echo "$started" | grep offer_ms | tr '\n' ' ')
  n=1; while [ $n -le "$active" ]; do B /work/lab_load sink 1.1.1.1 $((18000+n)) $((secs+3)) >/tmp/sink$n.out & n=$((n+1)); done
  [ "$probe" = 0 ] || B /work/lab_load echo 1.1.1.1 18444 $((secs+3)) >/dev/null &
  sleep 0.5
  mem=$(gw_pss); before=$(cpu)
  payload=$([ "$size" = mix ] && echo mix || echo $((size-28)))
  rate=$([ "$pps" = 0 ] || echo "$pps")
  pre=$([ "$probe" = 0 ] || echo "PROBE=$probe")
  w0=$(wire)
  floods=$(C $pre sh /work/cl-load.sh "$active" flood "$payload" "$secs" $rate | tr '\n' ';')
  after=$(cpu)
  sleep 3.6
  sinks=""; n=1; while [ $n -le "$active" ]; do sinks="$sinks$(cat /tmp/sink$n.out);"; n=$((n+1)); done
  echo "UP,$label,$burst,$active,$size,$secs,$pps,$ready,kern=$(kernel_records),$before,$after,$mem|$floods|$sinks"
  echo "INFO,$label,batch_sessions=$(grep -c "kernel batch" /tmp/daemon.log),$setup"
  echo "NET,$label,$w0,$(wire)"
  [ -z "${SHOW_LOGS:-}" ] || echo "LOGS,$label,client=$(C tail -n 2 /tmp/client1.log | tr '\n' ' '),daemon=$(grep -v "IP record\|batch calls\|Private point" /tmp/daemon.log | tail -n 3 | tr '\n' ' ')"
  stop_all
}

# down LABEL BURST ACTIVE SIZE SECONDS [PROBE_COUNT]
# The backend floods every active client. The gateway seals, the clients receive.
down() {
  label=$1; burst=$2; active=$3; size=$4; secs=$5; probe=${6:-0}
  shift 6 2>/dev/null || shift $#
  start_gateway "$burst" "$@"
  started=$(C ${CLIENT_ENV:+CLIENT_ENV=$CLIENT_ENV} sh /work/cl-start.sh "$active")
  ready=$(echo "$started" | grep clients_ready | tr '\n' ' ')
  setup=$(echo "$started" | grep offer_ms | tr '\n' ' ')
  n=1; while [ $n -le "$active" ]; do B /work/lab_load serve 1.1.1.1 $((18000+n)) $((size-28)) "$secs" >/tmp/serve$n.out & n=$((n+1)); done
  [ "$probe" = 0 ] || B /work/lab_load echo 1.1.1.1 18444 $((secs+3)) >/dev/null &
  sleep 0.5
  mem=$(gw_pss); before=$(cpu)
  pre=$([ "$probe" = 0 ] || echo "PROBE=$probe")
  w0=$(wire)
  pulls=$(C $pre sh /work/cl-load.sh "$active" pull $((secs+1)) | tr '\n' ';')
  after=$(cpu)
  sleep 0.5
  serves=""; n=1; while [ $n -le "$active" ]; do serves="$serves$(cat /tmp/serve$n.out);"; n=$((n+1)); done
  echo "DOWN,$label,$burst,$active,$size,$secs,0,$ready,kern=$(kernel_records),$before,$after,$mem|$pulls|$serves"
  echo "INFO,$label,batch_sessions=$(grep -c "kernel batch" /tmp/daemon.log),$setup"
  echo "NET,$label,$w0,$(wire)"
  [ -z "${SHOW_LOGS:-}" ] || echo "LOGS,$label,client=$(C tail -n 2 /tmp/client1.log | tr '\n' ' '),daemon=$(grep -v "IP record\|batch calls\|Private point" /tmp/daemon.log | tail -n 3 | tr '\n' ' ')"
  stop_all
}

# tcp LABEL BURST ACTIVE SECONDS : one TCP upload per active client.
tcp() {
  label=$1; burst=$2; active=$3; secs=$4
  shift 4
  start_gateway "$burst" "$@"
  started=$(C ${CLIENT_ENV:+CLIENT_ENV=$CLIENT_ENV} sh /work/cl-start.sh "$active")
  ready=$(echo "$started" | grep clients_ready | tr '\n' ' ')
  setup=$(echo "$started" | grep offer_ms | tr '\n' ' ')
  n=1; while [ $n -le "$active" ]; do B /work/lab_load tsink 1.1.1.1 $((18000+n)) $((secs+3)) >/tmp/sink$n.out & n=$((n+1)); done
  sleep 0.5
  mem=$(gw_pss); before=$(cpu)
  w0=$(wire)
  sends=$(C sh /work/cl-load.sh "$active" tsend "$secs" | tr '\n' ';')
  after=$(cpu)
  sleep 3.6
  sinks=""; n=1; while [ $n -le "$active" ]; do sinks="$sinks$(cat /tmp/sink$n.out);"; n=$((n+1)); done
  echo "TCP,$label,$burst,$active,tcp,$secs,0,$ready,kern=$(kernel_records),$before,$after,$mem|$sends|$sinks"
  echo "INFO,$label,batch_sessions=$(grep -c "kernel batch" /tmp/daemon.log),$setup"
  echo "NET,$label,$w0,$(wire)"
  [ -z "${SHOW_LOGS:-}" ] || echo "LOGS,$label,client=$(C tail -n 2 /tmp/client1.log | tr '\n' ' '),daemon=$(grep -v "IP record\|batch calls\|Private point" /tmp/daemon.log | tail -n 3 | tr '\n' ' ')"
  stop_all
}

# mem LABEL ACTIVE : gateway memory with 32 slots configured and ACTIVE idle sessions.
mem() {
  label=$1; count=$2; shift 2
  start_gateway 4 "$@"
  sleep 0.5
  idle=$(gw_pss)
  ready=$(C sh /work/cl-start.sh "$count" | tr '\n' ' ')
  sleep 1
  echo "MEM,$label,$count,$ready,$idle,$(gw_pss),$(pidof fortiswired | wc -w)"
  stop_all
}

# mtu LABEL SCENARIO [environment for both ends...]
# One client. Small and full-size paced UDP up, a full-size flood down, then TCP up.
mtu() {
  label=$1; scenario=$2; shift 2
  path=$(C sh /work/cl-path.sh "$scenario" | tr '\n' ' ')
  ip route flush cache
  start_gateway 4 "$@"
  started=$(C CLIENT_ENV="$*" sh /work/cl-start.sh 1)
  ready=$(echo "$started" | grep clients_ready | tr '\n' ' ')
  B /work/lab_load sink 1.1.1.1 18001 2 >/tmp/s1.out &
  sleep 0.3
  small=$(C sh /work/cl-load.sh 1 flood 36 1 5000 | tr '\n' ' ')
  sleep 1.2
  B /work/lab_load sink 1.1.1.1 18001 2 >/tmp/s2.out &
  sleep 0.3
  large=$(C sh /work/cl-load.sh 1 flood 1392 1 5000 | tr '\n' ' ')
  sleep 1.2
  info=$(C sh /work/cl-info.sh | tr '\n' ' ')
  gwseen=$(ip route get $(C cat /tmp/base).11 | tr '\n,' '  ' | tr -s ' ')
  gwlog=$(grep -v "IP record\|batch calls\|Private point" /tmp/daemon.log | tail -n 2 | tr '\n,' '  ')
  B /work/lab_load serve 1.1.1.1 18001 1392 1 >/dev/null &
  down=$(C sh /work/cl-load.sh 1 pull 2 | tr '\n' ' ')
  B /work/lab_load tsink 1.1.1.1 18001 5 >/tmp/s3.out &
  sleep 0.3
  tcpup=$(C sh /work/cl-load.sh 1 tsend 2 | tr '\n' ' ')
  sleep 3
  echo "MTU,$label,$scenario,$*,$ready,small_up=$small/$(cat /tmp/s1.out),large_up=$large/$(cat /tmp/s2.out),large_down=$down,tcp_up=$tcpup/$(cat /tmp/s3.out)"
  echo "MTUINFO,$label,$scenario,$info,gateway_route=$gwseen,gateway_log=$gwlog"
  stop_all
}
