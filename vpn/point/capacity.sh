# Sourced from linux-test.sh. Both namespaces are on the internal bridge.
test "${FW_SHARED_GATEWAY:-no}" = yes
size=${FW_TEST_SLOTS:-32}
case "$size" in
  32) ;;
  48|64|96|128) test "${FW_MANAGED_TEST:-0}" = 1 ;;
  *) exit 2 ;;
esac
(
  cd "$tmp"
  umask 077
  mkdir pins peers
  printf '%s\n' 'basicConstraints=critical,CA:FALSE' 'subjectAltName=DNS:client.test' \
    'keyUsage=critical,digitalSignature' >client.ext
  for slot in $(seq 1 "$size"); do
    mkdir "peers/$slot"
    openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
      -subj /CN=client.test -keyout "peers/$slot/client.key" -out request.csr
    openssl x509 -req -days 1 -in request.csr -CA ca.pem -CAkey ca.key -CAcreateserial \
      -out "pins/client-$slot.pem" -extfile client.ext
    cp "pins/client-$slot.pem" "peers/$slot/client.pem"
    cp ca.pem server.pem "peers/$slot/"
  done
)
for group in peers pins; do
  id=$a
  if test "$group" = pins; then id=$b; fi
  (cd "$tmp/$group"; COPYFILE_DISABLE=1 tar $tar_options -cf - .) |
    docker exec -i "$id" tar --no-same-owner -xf -
done
if test "${FW_MANAGED_TEST:-0}" = 1; then
  . ./point/slots.sh
  docker exec "$b" sh -ec '
    state=/var/lib/fortis/fortiswire
    mkdir -p "$state"
    chmod 711 "$state"
    cp ca.pem server.key server.pem "$state/"
    chmod 600 "$state/server.key"
    printf "private %s" "$1" >"$state/gateway.conf"
    for i in $(seq 1 "$3"); do
      printf " %s" "$2" >>"$state/gateway.conf"
    done
  ' sh "$server" "$client" "$size"
  (
    for i in $(seq 1 "$size"); do
      openssl x509 -in "$tmp/pins/client-$i.pem" -outform DER | openssl dgst -sha256 -r | cut -d' ' -f1
    done
  ) | docker exec -i "$b" sh -ec '
    i=0
    while read -r id; do
      i=$((i+1))
      { echo "grant $i $id"; cat "client-$i.pem"; } | ./fortiswired --manage >/dev/null
    done
    test "$i" = "$1"
  ' sh "$size"
  docker exec -d "$b" sh -ec 'echo $$ >daemon.pid; export FW_GATEWAY_WORKERS=4; exec ./fortiswired --gateway 2>daemon.log'
  for i in $(seq 1 30); do
    if vpn status 2>/dev/null | grep '"limit":32'; then break; fi
    sleep .1
  done
  vpn status | grep '"limit":32'
  if test "${FW_STRESS_TEST:-0}" = 1; then
    # Keep the cleanup trap in linux-test.sh alive until the driver closes stdin.
    test "$size" = 64
    printf 'READY %s %s %s %s\n' "$a" "$b" "$client" "$server"
    read -r result && test "$result" = finished
    exit $?
  fi
  if vpn slots set "$((size+1))"; then exit 1; fi
  if test -n "${FW_CHANNEL_DRIVER:-}"; then
    test "$size" = 64
    test -n "${FW_CHANNEL_STANDBY:-}"
    export FW_CHANNEL_TEST=1
  elif test "$size" = 64; then
    # Exercise the controller's conditional update on a disposable profile.
    conditional() { docker exec "$b" ./fortiswired --capacity resize "$@"; }
    if conditional 0 32 64; then exit 1; fi
    conditional 0 32 48 | grep '"revision":1'
    if conditional 0 48 64 || conditional 1 32 48; then exit 1; fi
    vpn drain | grep '"revision":2'
    if conditional 2 48 64; then exit 1; fi
    vpn resume | grep '"revision":3'
    if conditional 1 48 64; then exit 1; fi
    conditional 3 48 64 | grep '"revision":4'
  fi
  if test -z "${FW_CHANNEL_DRIVER:-}"; then
    vpn slots set "$size" | grep -F '"available":'"$size,"
    test "$(vpn available)" = "$size"
  fi
else
  docker exec -d "$b" sh -ec '
    echo $$ >daemon.pid
    addr=$1
    client=$2
    set --
    for i in $(seq 1 32); do set -- "$@" "$client"; done
    exec ./fortiswired --pool "$addr" 41202 "$@" 2>daemon.log
  ' sh "$server" "$client"
fi
docker exec -d -e FW_TEST_SLOTS="$size" "$b" sh -ec 'exec python3 -B /point/capacity.py dns 2>dns.log'
docker exec "$b" sh -ec '
  for i in $(seq 1 100); do
    if test -e dns-ready; then exit 0; fi
    sleep .05
  done
  cat dns.log
  exit 1'
exercise_capacity() {
  docker exec -e FW_CHANNEL_TEST="${FW_CHANNEL_TEST:-0}" -e FW_TEST_SLOTS="$size" -e FW_MANAGED_TEST="${FW_MANAGED_TEST:-0}" "$a" \
    python3 -B /point/capacity.py "$client" "$server" || {
    docker exec "$b" cat daemon.log dns.log
    exit 1
  }
}
if test "${FW_MANAGED_TEST:-0}" = 1; then
  exercise_capacity &
  traffic=$!
  if test -n "${FW_CHANNEL_DRIVER:-}"; then
    node "$FW_CHANNEL_DRIVER" "$b" "$FW_CHANNEL_STANDBY" "$a"
  fi
  docker exec "$a" sh -ec '
    for i in $(seq 1 200); do
      if test -f halfway; then exit 0; fi
      sleep .1
    done
    exit 1'
  if test -n "${FW_CHANNEL_DRIVER:-}"; then
    docker exec "$b" ./fortiswired --capacity resize 2 64 48 | grep '"draining":16,'
    docker exec "$b" ./fortiswired --capacity resize 3 48 32 | grep '"draining":32,'
  elif test "$size" = 64; then
    conditional 4 64 48 | grep '"draining":16,'
    conditional 5 48 32 | grep '"draining":32,'
  fi
  vpn slots set "$((size/2))" | grep -F '"draining":'"$((size/2)),"
  vpn drain | grep -F '"draining":'"$size,"
  test "$(vpn available)" = 0
  docker exec "$a" touch draining
  wait "$traffic"
else
  exercise_capacity
fi
docker exec -e FW_TEST_SLOTS="$size" "$b" sh -ec '
  actual=$(grep -c "^Private point active" daemon.log)
  if test "$actual" != "$FW_TEST_SLOTS"; then
    echo "Expected $FW_TEST_SLOTS activations, observed $actual" >&2
    cat daemon.log >&2
    exit 1
  fi
  for i in $(seq 1 80); do
    # Listing many sysfs directories can fail as soon as one vanishes.
    # Read a single kernel inventory and require zero remaining adapters.
    count=$(awk "/fwpoint[0-9]+:/ {n++} END {print n+0}" /proc/net/dev)
    if test "$count" = 0; then exit 0; fi
    sleep .1
  done
  echo "Adapters still present after 8 seconds" >&2
  ls -d /sys/class/net/fwpoint* >&2
  exit 1'
if test "${FW_MANAGED_TEST:-0}" = 1; then
  state=$(vpn status)
  echo "$state"
  echo "$state" | grep -q '"connected":0,"available":0,"draining":0'
  vpn resume | grep -F '"available":'"$((size/2)),"
  vpn slots set 32 | grep '"available":32'
  if test "$size" = 32; then
    vpn slots set 7 | grep '"available":7'
    docker exec -e FW_RACE_TEST=1 "$a" python3 -B /point/capacity.py "$client" "$server"
    docker exec "$b" sh -ec 'test "$(grep -c "^Private point active" daemon.log)" = 39'
    vpn slots set 32 | grep '"available":32'
    docker exec "$b" python3 -B /point/capacity_admin.py
    if test -n "${FW_NATIVE_CONTROLLER:-}"; then
      if docker exec -u 65533 "$b" /usr/bin/fortis vpn drain; then exit 1; fi
      test "$(vpn available)" = 32
    fi
  fi
fi
echo "All $size server adapters removed"
