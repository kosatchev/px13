#!/bin/bash
set -euo pipefail
tmp=$(mktemp -d "$PWD/bus.XXXXXX")
cd "$tmp"
cat > test.conf <<'XML'
<busconfig>
  <type>session</type>
  <listen>unix:path=./socket</listen>
  <policy context="default">
    <allow own="*"/>
    <allow send_destination="*"/>
    <allow receive_sender="*"/>
  </policy>
</busconfig>
XML
dbus-daemon --nofork --config-file=./test.conf >bus.log 2>&1 &
pid=$!
trap 'kill "$pid" 2>/dev/null || true; wait "$pid" || true' EXIT
for i in {1..100}; do if test -S ./socket; then break; fi; sleep .01; done
if ! test -S ./socket; then cat bus.log; exit 1; fi
"$1" unix:path=./socket
