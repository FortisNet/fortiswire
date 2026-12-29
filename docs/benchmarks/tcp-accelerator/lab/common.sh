# Sourced after gw.sh. The gateway runs the Node OS firewall. eth0 carries the
# tunnels and vb0 stands in for the internet uplink, so eth0 is opened by hand.
T=1.1.1.1
export LD_LIBRARY_PATH=/nftlib
nft() { /nftlib/ld-musl-aarch64.so.1 --library-path /nftlib /nftlib/nft "$@"; }
/work/render $state/gateway.conf accelerate >/tmp/rules && nft -f /work/nftables.nft && nft -f /tmp/rules &&
  nft insert rule inet fortis input iifname eth0 accept && echo "RULES loaded"
ulimit -n 8192
B /work/web server cubic 443 & B /work/web server cubic 80 & web80=$!; B /work/web server cubic 8080 &
W() { C "FW_LAB_DEVICE=fwc$1 FW_LAB_SOURCE=$(src $1) /work/web $2"; }
src() { [ $1 = 1 ] && echo 192.0.2.1 || echo 192.0.2.$(($1+1)); }
accel() { # on|off
  if [ $1 = on ]; then /work/fortiswired --accelerate 2>>/tmp/accel.log & sleep 0.4
  else p=$(pgrep -f -- --accelerate); [ -z "$p" ] || kill $p; sleep 0.3; fi
}
apid() { pgrep -f -- --accelerate; }
count() { nft list chain inet fortis vpn_divert | awk -v p="$1" '$0~p {for(i=1;i<NF;i++) if($i=="packets") print $(i+1)}'; }
# shape RTT LOSS SITE_RTT SITE_LOSS : a 100 Mbit/s access link and a 1 Gbit/s site link, 100 ms of queue each.
shape() {
  h=$(($1/2)); s=$(($3/2))
  a="limit $((8333*h/1000+833)) delay ${h}ms loss $2% rate 100mbit"; w="limit $((83333*s/1000+8333)) delay ${s}ms loss $4% rate 1000mbit"
  tc qdisc replace dev eth0 root netem $a; C "tc qdisc replace dev eth0 root netem $a"
  tc qdisc replace dev vb0 root netem $w; tc -n be qdisc replace dev vb1 root netem $w
}
unshape() { tc qdisc del dev eth0 root; C "tc qdisc del dev eth0 root"; tc qdisc del dev vb0 root; tc -n be qdisc del dev vb1 root; } 2>/dev/null
ip link set vb0 gso_max_segs 1; ip -n be link set vb1 gso_max_segs 1
