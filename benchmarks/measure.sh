#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Read-only snapshots. Never monitor input events or write to hardware.
set -euo pipefail
cd "$(dirname "$0")"
export LC_ALL=C
tag=${1:-sample}
duration=${2:-60}
[[ $tag =~ ^[[:alnum:]_-]+$ && $duration =~ ^[1-9][0-9]{0,3}$ ]] || exit 2
mkdir -p build
out=$(mktemp -d "$PWD/build/$tag.XXXXXX")
echo "$out"
export TMPDIR="$out"
dpkg-query -W -f='${Package} ${Version}\n' px13-battery px13-gpu px13-keyboard px13-driver px13-dial > "$out/versions" || true
snapshot() {
    local d tick bat=/sys/class/power_supply/BAT0
    read -r tick _ < /proc/uptime
    echo "time $tick"
    local status=$(<"$bat/status")
    echo "battery ${status/ /_} $(<"$bat/capacity") $(<"$bat/energy_now") $(<"$bat/power_now")"
    for d in /sys/devices/system/cpu/cpu[0-9]*/cpuidle/state*; do
        [[ -r "$d/usage" && -r "$d/time" ]] || continue
        echo "idle $d $(<"$d/name") $(<"$d/usage") $(<"$d/time")"
    done
    tasks
}
hz=$(getconf CLK_TCK)
tasks() {
    local f tid pid name cpu state stat fields born
    while read -r pid name; do
        [[ $pid =~ ^[0-9]+$ && $name == px13-* ]] || continue
        for f in /proc/"$pid"/task/*/schedstat; do
            tid=${f%/*}; tid=${tid##*/}
            if read -r stat 2>/dev/null < "${f%/*}/stat" && read -r cpu _ state 2>/dev/null < "$f"; then
                read -ra fields <<< "${stat##*) }"
                born=${fields[19]:-0}
                echo "task $pid/$tid/$born $name $cpu $state $((born/hz))"
            fi
        done
    done < <(ps -C px13-dial-menu,px13-dial-session,px13-dial-worker,px13-gpud,px13-battery,px13-keyboard-control -o pid=,comm=)
}
mode=${3:-idle}
[[ $mode == idle || $mode == interactive ]] || exit 2
snapshot >"$out/first"
: >"$out/samples"
if [[ $mode == interactive ]]; then
    for ((i=1;i<duration;i++)); do
        sleep 1
        tasks >>"$out/samples"
    done
    sleep 1
else
    sleep "$duration"
fi
snapshot >"$out/last"
awk -f summary.awk "$out/first" "$out/samples" "$out/last" | tee "$out/summary"
systemctl show -p Id -p ActiveState -p MainPID -p MemoryCurrent -p CPUUsageNSec px13-battery-watch.service px13-gpud.service px13-dial.socket >"$out/services" || true
