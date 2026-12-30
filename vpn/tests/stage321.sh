#!/bin/sh
# Local loopback only. Use the pinned libaegis archive from the lab build.
set -eu
umask 077
src=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
: "${AEGIS_INCLUDE:?absolute path to libaegis headers}"
: "${AEGIS_LIB:?absolute path to compiled libaegis.a}"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
sh "$src/tests/credentials.sh"
compile() {
  "${CXX:-c++}" -std=c++20 -O2 -I"$src/include" -I"$src/tests" "$@"
}
compile "$src/tests/transport_metrics.cpp" -o metrics
./metrics
# Exercise the actual shipped defaults as well as explicit benchmark widths.
compile "$src/tests/replay_window.cpp" -o replay
./replay | grep "^width=8192 "
for width in 64 1024 4096 8192; do
  compile -DFW_REPLAY_CANDIDATE="$width" "$src/tests/replay_window.cpp" -o replay
  ./replay
done
for width in 64 8192; do
  compile -DFW_REPLAY_CANDIDATE="$width" -DFW_AEGIS_LOOPBACK -DFW_REQUIRE_AEGIS \
    -I"$AEGIS_INCLUDE" "$src/bench/sustained.cpp" "$AEGIS_LIB" -lssl -lcrypto -pthread -o sustained
  if test "$#" = 0; then
    ./sustained 6 0 1400 up
  else
    ./sustained "$@"
  fi
done
