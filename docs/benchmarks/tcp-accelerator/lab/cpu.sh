. /work/common.sh
busy() { awk '$1=="cpu" {print $2+$3+$4+$7+$8}' /proc/stat; }
# No shaping: the guest's CPU is the limit. A new session each time, because one key covers 2^20 records.
for r in 1 2 3 4 5; do for d in D U; do
 [ $((r%2)) = 1 ] && o="off on" || o="on off"
 for a in $o; do start_gateway 4; C sh /work/cl-start.sh 1 >/dev/null; accel off; [ $a = off ] || accel on
  c=$(busy); m=$(W 1 "rate $T 443 $d 4"); echo "CPU $r $a $d $m $(($(busy)-c))"; accel off; stop_all; done; done; done
[ ! -x /work/vpn_firewall_test ] || { nft -f /work/nftables.nft; mkdir -p /usr/sbin
 printf '#!/bin/sh\nexec /nftlib/ld-musl-aarch64.so.1 --library-path /nftlib /nftlib/nft "$@"\n' >/usr/sbin/nft; chmod 755 /usr/sbin/nft
 /work/vpn_firewall_test accelerator; echo "FIREWALL-TEST exit $?"; }
