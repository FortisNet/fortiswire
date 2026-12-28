#!/bin/sh
# Run from the FortisWire root. Both arguments are absolute paths to
# static Linux binaries. No released configuration or host state is mounted.
set -eu
test "$#" = 2
docker run --rm --network none --cap-drop ALL --cap-add SETUID --cap-add SETGID \
  -v "$1:/standard:ro" -v "$2:/large:ro" -v "$PWD/vpn/tests:/tests:ro" \
  "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" sh -ec '
  mkdir -p /var/lib/fortis/fortiswire
  cd /var/lib/fortis/fortiswire
  chmod 711 .
  sh /tests/credentials.sh
  config() {
    printf "%s 127.0.0.1" "$1" >gateway.conf
    for i in $(seq 1 "$2"); do printf " 127.0.0.2" >>gateway.conf; done
  }
  refuse() {
    if timeout 3 "$1" --gateway 2>error; then exit 1; fi
    grep -F "$2" error
  }
  config private 64
  refuse /standard "gateway configuration"
  refuse /large "larger profiles require a disposable private gateway"
  for mode in exit paid-private paid-exit; do
    config "$mode" 64
    FORTIS_DISPOSABLE_LAB=yes refuse /large "larger profiles require a disposable private gateway"
  done

  # Public-key descriptors only. No live issuer, credentials or forwarding.
  config token-exit 32
  printf "dual-v1 %064d\n" 1 >admission.pub
  printf "fortisauth-v1 %064d\n" 2 >lease.pub
  /standard --gateway &
  pid=$!
  for i in $(seq 1 50); do
    if /standard --capacity status 2>/dev/null | grep "\"reserved\":1"; then break; fi
    sleep .05
  done
  test "$(/standard --capacity available)" = 31
  if /standard --capacity slots set 64; then exit 1; fi
  if /standard --capacity resize 0 32 48; then exit 1; fi
  /standard --capacity slots set 1 | grep "\"clientTarget\":0"
  /standard --capacity drain | grep "\"drain\":true"
  /standard --capacity slots set 32 | grep "\"available\":0"
  /standard --capacity resume | grep "\"available\":31"
  kill -TERM "$pid"
  wait "$pid"
  if /standard --capacity resume; then exit 1; fi
  echo "Profile guards and reserved monitor accounting passed"
'
