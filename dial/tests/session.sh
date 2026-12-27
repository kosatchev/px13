#!/bin/bash
set -euo pipefail
ulimit -c 0
dir=$(mktemp -d "$3/session.XXXXXX")
cd "$dir"
mkdir config
export XDG_CONFIG_HOME="$dir/config" XDG_CONFIG_DIRS="$dir/config" HOME="$dir" TMPDIR="$dir"
unset PX13_DIAL_CONFIG
export QT_QPA_PLATFORM=offscreen DBUS_SYSTEM_BUS_ADDRESS=disabled:
cat > bus.conf <<BUS
<busconfig>
  <type>session</type>
  <listen>unix:path=$dir/bus</listen>
  <auth>EXTERNAL</auth>
  <policy context="default">
    <allow send_destination="*"/><allow receive_sender="*"/><allow own="*"/>
  </policy>
</busconfig>
BUS
exec dbus-run-session --config-file="$dir/bus.conf" -- "$1" "$2"
