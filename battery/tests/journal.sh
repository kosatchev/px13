#!/bin/bash
set -euo pipefail
ulimit -c 0
dir=$(mktemp -d "$PWD/journal.XXXXXX")
cd "$dir"
export HOME="$dir" TMPDIR="$dir" XDG_CONFIG_HOME="$dir" DBUS_SESSION_BUS_ADDRESS=disabled:
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=./socket
# Use the shipped destination restrictions on a private bus. Allow this unprivileged test server to own its names.
cat > test.conf <<'XML'
<busconfig>
  <type>session</type>
  <listen>unix:path=./socket</listen>
  <policy context="default">
    <allow own="*"/><allow send_destination="*"/><allow receive_sender="*"/>
  </policy>
XML
for policy in "$2" "$3"; do
    sed -n '/<policy context="default">/,/<\/policy>/ { /deny own=/!p; }' "$policy" >> test.conf
done
echo '</busconfig>' >> test.conf
dbus-daemon --nofork --config-file=./test.conf >bus.log 2>&1 &
pid=$!
trap 'kill "$pid" 2>/dev/null || true; wait "$pid" || true' EXIT
for i in {1..100}; do test ! -S ./socket || break; sleep .01; done
if [[ ! -S ./socket ]]; then cat bus.log; exit 1; fi
"$1"
