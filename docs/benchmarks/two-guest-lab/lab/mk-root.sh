#!/bin/sh
# mk-root.sh MATRIX_FILE : assemble the guest RAM disk from the built pieces.
set -eu
L=$(cd "$(dirname "$0")/.." && pwd)
R=$L/two/root
K=$L/two/keys
mkdir -p "$R/bin" "$R/lib" "$R/dev" "$R/proc" "$R/sys" "$R/tmp" "$R/run" "$R/var" "$R/work/gw" "$R/work/cl"
if ! test -f "$R/bin/tc"; then
  docker run --rm --network none --user "$(id -u):$(id -g)" -v "$R:/r" fw-core:local sh -ec '
    for b in /sbin/ip /sbin/tc; do b=$(readlink -f $b); cp $b /r/bin/; ldd $b | awk "/=>/ {print \$3}" | while read l; do cp -L "$l" /r/lib/; done; done
    cp /bin/busybox /r/bin/busybox; cp -L /lib/ld-musl-aarch64.so.1 /r/lib/'
  ln -sf busybox "$R/bin/sh"
fi
# Disposable credentials: one CA, one gateway identity, 32 client identities with their grants.
if ! test -f "$K/client-32.pem"; then
  mkdir -p "$K"; cd "$K"
  sh "$L/../../vpn/tests/credentials.sh" >/dev/null 2>&1
  cp client.pem client-1.pem; cp client.key client-1.key
  i=2; while [ $i -le 32 ]; do
    openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -subj "/CN=client.test" -keyout client-$i.key -out extra.csr >/dev/null 2>&1
    printf 'basicConstraints=critical,CA:FALSE\nsubjectAltName=DNS:client.test\nkeyUsage=critical,digitalSignature\n' > ext
    openssl x509 -req -days 1 -in extra.csr -CA ca.pem -CAkey ca.key -CAcreateserial -out client-$i.pem -extfile ext >/dev/null 2>&1
    i=$((i+1)); done
fi
cd "$K"
cp ca.pem server.pem server.key "$R/work/gw/"
# PMTU=1 puts the clients behind a router inside the client guest, on 10.9.3.0/24.
base=10.9.1; rm -f "$R/work/pmtu-mode"
if [ "${PMTU:-0}" = 1 ]; then base=10.9.3; touch "$R/work/pmtu-mode"; fi
conf="exit 10.9.1.2"
i=1; while [ $i -le 32 ]; do
  conf="$conf $base.$((10+i))"
  id=$(openssl x509 -in client-$i.pem -outform DER | shasum -a 256 | cut -d' ' -f1)
  { echo "grant $i $id"; cat client-$i.pem; } > "$R/work/gw/grant-$i"
  mkdir -p "$R/work/cl/$i"
  cp ca.pem server.pem "$R/work/cl/$i/"; cp client-$i.pem "$R/work/cl/$i/client.pem"; cp client-$i.key "$R/work/cl/$i/client.key"
  i=$((i+1)); done
echo "$conf" > "$R/work/gw/gateway.conf"
cp "$L/two/src/init" "$R/init"; chmod 755 "$R/init"
cp "$L/two/src/"*.sh "$R/work/"
cp "${PKG:-$L/pkg}/fortiswired" "${PKG:-$L/pkg}/fortis-link" "$L/out/lab_load" "$L/out/lab_client" "$R/work/"
if ls "$L/out/extra/"* >/dev/null 2>&1; then cp "$L/out/extra/"* "$R/work/"; fi
cp "$1" "$R/work/matrix.sh"
date +%s > "$R/boot-time"
docker run --rm --network none -v "$L/two:/g" fw-lab-cross:local sh -ec 'cd /g/root; find . -print0 | cpio --null -o --owner=0:0 -H newc > /g/ramdisk 2>/dev/null'
ls -la "$L/two/ramdisk" | cut -c24-70
