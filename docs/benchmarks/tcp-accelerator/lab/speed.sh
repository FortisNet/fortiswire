. /work/common.sh
for r in 1 2 3 4; do
 for s in "nearby 20 0 10 0" "lossy-access 40 1 10 0" "far-gateway 150 0.1 10 0" "far-site 20 0 150 0.1"; do set -- $s
  start_gateway 4; C sh /work/cl-start.sh 1 >/dev/null; shape $2 $3 $4 $5
  [ $((r%2)) = 1 ] && o="off on" || o="on off"
  for a in $o; do accel off; [ $a = off ] || accel on
   echo "ROW $r $1 $a down $(W 1 "rate $T 443 D 7")"; echo "ROW $r $1 $a up $(W 1 "rate $T 443 U 7")"
   for z in 1 2 3; do echo "ROW $r $1 $a fetch256 $(W 1 "fetch $T 443 256")"; done; done
  accel off; unshape; stop_all; done; done
