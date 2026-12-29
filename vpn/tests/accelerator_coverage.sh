#!/bin/sh
# Run the accelerator tests built with --coverage in DIR and list every line of
# accelerator.hpp that neither of them reached. Any such line is a failure.
# Run it from the directory the tests were compiled in.
set -eu
"$1/accelerator"
"$1/accelerator_relay"
gcov -t "$1"/*.gcda 2>/dev/null >"$1/report"
awk -F: '
  $3 == "Source" { ours = $0 ~ /\/accelerator\.hpp$/ }
  !ours || $2 + 0 == 0 { next }
  { count = $1; gsub(/[ *]/, "", count); line = $2 + 0 }
  count == "-" { next }
  { seen[line] = 1; text[line] = $0 }
  count !~ /^[#=]/ { hit[line] = 1 }
  END {
    for (line in seen) { ++all; if (!(line in hit)) { ++missed; print text[line] } }
    printf "accelerator.hpp: %d of %d executable lines tested\n", all - missed, all
    exit missed || !all
  }' "$1/report"
