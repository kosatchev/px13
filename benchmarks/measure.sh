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
    local d f tid pid name tick cpu state bat=/sys/class/power_supply/BAT0
    read -r tick _ < /proc/uptime
    echo "time $tick"
    local status=$(<"$bat/status")
    echo "battery ${status/ /_} $(<"$bat/capacity") $(<"$bat/energy_now") $(<"$bat/power_now")"
    for d in /sys/devices/system/cpu/cpu[0-9]*/cpuidle/state*; do
        [[ -r "$d/usage" && -r "$d/time" ]] || continue
        echo "idle $d $(<"$d/name") $(<"$d/usage") $(<"$d/time")"
    done
    while read -r pid name; do
        [[ $pid =~ ^[0-9]+$ && $name == px13-* ]] || continue
        for f in /proc/"$pid"/task/*/schedstat; do
            tid=${f%/*}; tid=${tid##*/}
            if read -r cpu _ state < "$f"; then
                echo "task $pid/$tid $name $cpu $state"
            fi
        done
    done < <(ps -C px13-dial-session,px13-dial-worker,px13-gpud,px13-battery,px13-keyboard-control -o pid=,comm=)
}
snapshot >"$out/first"
sleep "$duration"
snapshot >"$out/last"
awk '
NR==FNR {
    if ($1=="time") start=$2
    if ($1=="idle" || $1=="task") {a[$2]=$4;b[$2]=$5;key[$2]=$3}
    if ($1=="battery") {mode=$2; level=$3; energy=$4; power=$5}
    next
}
$1=="time" {t=$2-start; printf "seconds %.2f\n", t}
$1=="battery" {
    printf "BAT0 %s %d%% %.3f W -> %s %d%% %.3f W\n",mode,level,power/1e6,$2,$3,$5/1e6
    if(mode=="Discharging" && $2==mode && energy>$4)
        printf "whole system net discharge %.3f W\n",(energy-$4)*0.0036/t
    else print "net discharge unavailable"
}
$1=="idle" && ($2 in a) && $4>=a[$2] && $5>=b[$2] {
    count[$3]+=$4-a[$2]; dt[$3]+=$5-b[$2]; total+=$4-a[$2]; seen[$2]=1
}
$1=="task" && ($2 in a) && $4>=a[$2] && $5>=b[$2] {
    cpu[$3]+=$4-a[$2]; slices[$3]+=$5-b[$2]; seen[$2]=1
}
END {
    for (name in cpu) printf "%s cpu_ms=%.3f one_core_pct=%.5f scheduled=%d\n",name,cpu[name]/1e6,cpu[name]/1e7/t,slices[name]
    for (name in count) printf "%s idle_entries=%d logical_cpu_seconds=%.2f\n",name,count[name],dt[name]/1e6
    if (length(count)) printf "system idle entries/s %.1f\n", total/t
    for (i in key) if (!(i in seen)) print "lost counter", i, key[i]
}' "$out/first" "$out/last" | tee "$out/summary"
systemctl show -p Id -p ActiveState -p MainPID -p MemoryCurrent -p CPUUsageNSec px13-battery-watch.service px13-gpud.service px13-dial.socket >"$out/services" || true
