set -e
export HOME=/tmp
cd /lab
B=/out/d1
I="-std=c++20 -Wall -Wextra -Werror -pthread -Iinclude -Itests -Ibench -I/aegis/src/include -DFW_AEGIS_LOOPBACK -DFW_REQUIRE_AEGIS -DFW_PATH_COUNTERS"
L="-lssl -lcrypto"
# libaegis once without and once with link-time optimisation, same -O3
if ! test -f $B/aegis-lto.a; then
  mkdir -p $B/o $B/olto
  (cd $B/o && cc -O3 -I/aegis/src/include -c /aegis/src/aegis*/*.c /aegis/src/common/*.c && ar rcs $B/aegis.a *.o)
  (cd $B/olto && cc -O3 -flto -ffat-lto-objects -I/aegis/src/include -c /aegis/src/aegis*/*.c /aegis/src/common/*.c && gcc-ar rcs $B/aegis-lto.a *.o)
fi
t() { s=$(date +%s); "$@"; e=$(date +%s); echo "BUILD,$BN,$(( e-s )) s"; }
BN=O2;       t g++ $I -O2 bench/path.cpp $B/aegis.a $L -o $B/path-O2
BN=O3;       t g++ $I -O3 bench/path.cpp $B/aegis.a $L -o $B/path-O3
BN=O2-cold;  t g++ $I -O2 -DFW_COLD_FAILURES bench/path.cpp $B/aegis.a $L -o $B/path-O2-cold
BN=O2-lto;   t g++ $I -O2 -flto bench/path.cpp $B/aegis-lto.a $L -o $B/path-O2-lto
# Profile-guided: instrument, train on sizes and budgets the evaluation does not use, rebuild.
# gcc names the profile after the output file, so training and use share one output path.
rm -rf $B/prof $B/pgo; mkdir -p $B/prof $B/pgo
g++ $I -O2 -fprofile-generate -fprofile-update=atomic -fprofile-dir=$B/prof bench/path.cpp $B/aegis.a $L -o $B/pgo/path
cp $B/pgo/path $B/path-train
cd /keys
for d in down up duplex; do for s in 128 512 1024; do for b in 1 2 8; do $B/path-train train $d $s 60000 $b >/dev/null; done; done; done
cd /lab
G=$(find $B/prof -name "*.gcda" | head -1); test -s "$G"
P="-fprofile-use -fprofile-dir=$B/prof -fprofile-correction -Werror=missing-profile"
BN=O2-pgo;      t g++ $I -O2 $P bench/path.cpp $B/aegis.a $L -o $B/pgo/path; mv $B/pgo/path $B/path-O2-pgo
BN=O2-lto-pgo;  t g++ $I -O2 -flto $P bench/path.cpp $B/aegis-lto.a $L -o $B/pgo/path; mv $B/pgo/path $B/path-O2-lto-pgo
for f in O2 O3 O2-cold O2-lto O2-pgo O2-lto-pgo; do echo "TEXT,$f,$(size -A $B/path-$f | awk '$1==".text"{print $2}')"; done
sha256sum "$G" | cut -c1-16 | sed 's/^/PROFILE,/'
g++ --version | head -1
