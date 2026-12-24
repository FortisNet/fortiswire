for p in /proc/[0-9]*; do
  c=$(cat "$p/comm" 2>/dev/null || true)
  case "$c" in fortiswired|fortis-link|python3|lab_load) kill "${p#/proc/}" 2>/dev/null || true ;; esac
done
