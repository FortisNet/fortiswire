# Run definitions for the gateway guest. Sourced by matrix.sh.
# up LABEL BURST ACTIVE SIZE SECONDS [PPS] [PROBE_COUNT] [gateway environment...]
# Every active client floods UDP to the backend through its own tunnel.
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
  floods=$(C $pre sh /work/cl-load.sh "$active" flood "$payload" "$secs" $rate | tr '\n' ';')
  after=$(cpu)
  sleep 3.6
  sinks=""; n=1; while [ $n -le "$active" ]; do sinks="$sinks$(cat /tmp/sink$n.out);"; n=$((n+1)); done
  echo "UP,$label,$burst,$active,$size,$secs,$pps,$ready,kern=$(kernel_records),$before,$after,$mem|$floods|$sinks"
  echo "INFO,$label,batch_sessions=$(grep -c "kernel batch" /tmp/daemon.log),$setup"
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
  pulls=$(C $pre sh /work/cl-load.sh "$active" pull $((secs+1)) | tr '\n' ';')
  after=$(cpu)
  sleep 0.5
  serves=""; n=1; while [ $n -le "$active" ]; do serves="$serves$(cat /tmp/serve$n.out);"; n=$((n+1)); done
  echo "DOWN,$label,$burst,$active,$size,$secs,0,$ready,kern=$(kernel_records),$before,$after,$mem|$pulls|$serves"
  echo "INFO,$label,batch_sessions=$(grep -c "kernel batch" /tmp/daemon.log),$setup"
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
  sends=$(C sh /work/cl-load.sh "$active" tsend "$secs" | tr '\n' ';')
  after=$(cpu)
  sleep 3.6
  sinks=""; n=1; while [ $n -le "$active" ]; do sinks="$sinks$(cat /tmp/sink$n.out);"; n=$((n+1)); done
  echo "TCP,$label,$burst,$active,tcp,$secs,0,$ready,kern=$(kernel_records),$before,$after,$mem|$sends|$sinks"
  echo "INFO,$label,batch_sessions=$(grep -c "kernel batch" /tmp/daemon.log),$setup"
  [ -z "${SHOW_LOGS:-}" ] || echo "LOGS,$label,client=$(C tail -n 2 /tmp/client1.log | tr '\n' ' '),daemon=$(grep -v "IP record\|batch calls\|Private point" /tmp/daemon.log | tail -n 3 | tr '\n' ' ')"
  stop_all
}

# mem LABEL ACTIVE : gateway memory with 32 slots configured and ACTIVE idle sessions.
mem() {
  start_gateway 4
  sleep 0.5
  idle=$(gw_pss)
  ready=$(C sh /work/cl-start.sh "$2" | tr '\n' ' ')
  sleep 1
  echo "MEM,$1,$2,$ready,$idle,$(gw_pss),$(pidof fortiswired | wc -w)"
  stop_all
}
