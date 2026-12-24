# Clock ticks (user plus kernel) of every fortiswired process, then busy ticks of the whole VM.
d=$(cat /proc/[0-9]*/stat 2>/dev/null | awk '$2=="(fortiswired)" {s+=$14+$15} END {print s+0}')
v=$(awk '$1=="cpu" {print $2+$3+$4+$7+$8}' /proc/stat)
echo "$d $v"
