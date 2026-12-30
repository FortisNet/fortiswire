#!/bin/sh
# Assemble all offline inputs without copying a Git checkout, binaries or credentials.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/evidence/docs/benchmarks/tcp-accelerator" "$tmp/matrix" "$tmp/evidence/vpn/bench" "$tmp/evidence/docs/benchmarks/aegis-memory"
cp ./*.tex ./*.cls ./fortisnet.pdf ./fortisshield.pdf ./*.py ./README.md ./quotation-audit.csv "$tmp/"
cp matrix/*.csv matrix/*.tex matrix/*.py matrix/*.sh matrix/README.md "$tmp/matrix/"
cp -R ../docs/benchmarks/native-dtls13 "$tmp/evidence/docs/benchmarks/"
cp ../vpn/bench/native_dtls.cpp "$tmp/evidence/vpn/bench/"
cp ../vpn/bench/compare_report.py "$tmp/evidence/vpn/bench/"
cp ../docs/benchmarks/aegis-memory/*.csv "$tmp/evidence/docs/benchmarks/aegis-memory/"
cp ../docs/benchmarks/tcp-accelerator/*.csv "$tmp/evidence/docs/benchmarks/tcp-accelerator/"
if test -f ../LICENSE; then cp ../LICENSE "$tmp/evidence/"; fi
(
  cd "$tmp"
  python3 -B - <<'PY'
from hashlib import sha256
from pathlib import Path
files = sorted(p for p in Path(".").rglob("*") if p.is_file() and p.name != "SHA256SUMS")
Path("SHA256SUMS").write_text("".join(f"{sha256(p.read_bytes()).hexdigest()}  {p}\n" for p in files))
PY
  python3 -B verify.py
)
COPYFILE_DISABLE=1 tar -czf "$tmp/out.tar.gz" -C "$tmp" SHA256SUMS README.md evidence matrix \
  FortisWire.tex managed.tex source-index.tex algorithm-sources.tex architecture.tex experiments.tex measurements.tex \
  performance.tex proofs.tex wireguard-studies.tex crossover.tex receive-drain.tex later-changes.tex bbr.tex analyse.py check_models.py \
  verify.py quotation-audit.csv fortisnet.pdf fortisshield.pdf fortispreprint.cls googledeepmind.cls
cp "$tmp/out.tar.gz" FortisWire-source.tar.gz
