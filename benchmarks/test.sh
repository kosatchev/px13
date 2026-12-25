#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build
work=$(mktemp -d "$PWD/build/sample-test.XXXXXX")
echo 'time 10
task 1/1/1 px13-gpud 1000000 1 1' > "$work/first"
echo 'task 2/2/12 px13-dial-menu 1000000 3 12
task 2/2/12 px13-dial-menu 4500000 9 12
task 1/1/1 px13-gpud 3000000 3 1' > "$work/samples"
echo 'time 15
task 1/1/1 px13-gpud 4000000 5 1' > "$work/last"
LC_ALL=C awk -f summary.awk "$work"/{first,samples,last} > "$work/report"
grep -q 'px13-dial-menu cpu_ms=4.500 .* scheduled=9' "$work/report"
grep -q 'px13-gpud cpu_ms=3.000 .* scheduled=4' "$work/report"
grep -q 'lost counter 2/2/12 px13-dial-menu' "$work/report"
echo 'PASS transient menu CPU and persistent process counters'
