set -eu
cd /keys
N=40000
echo "mode,sessions,size,packets,Ir,I1mr,ILmr,Dr,D1mr,DLmr,Dw,D1mw,DLmw,Bc,Bcm,Bi,Bim"
for c in "in 1 1420" "in 1 64" "in 32 1420" "in 32 64" "out 1 1420" "out 1 64" "out 32 1420" "out 32 64" "records 1 1420" "records 1 64"; do
  set -- $c
  f=/out/p7/cg-$1-$2-$3.out
  valgrind -q --tool=cachegrind --instr-at-start=no --cache-sim=yes --branch-sim=yes \
    --I1=32768,8,64 --D1=32768,8,64 --LL=1048576,16,64 --cachegrind-out-file=$f \
    /out/p7/gateway_cache $1 $2 $3 $N >/dev/null 2>/out/p7/cg.err || { tail -5 /out/p7/cg.err; exit 1; }
  echo "$1,$2,$3,$N,$(grep '^summary:' $f | cut -d' ' -f2- | tr ' ' ',')"
done
