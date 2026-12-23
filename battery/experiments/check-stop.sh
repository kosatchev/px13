#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
export PATH=/usr/sbin:/usr/bin:/sbin:/bin LC_ALL=C
bat=/sys/class/power_supply/BAT0
ac=/sys/class/power_supply/AC0/online
dmi=/sys/class/dmi/id
limit=$bat/charge_control_end_threshold
fail() { echo "$*" >&2; exit 1; }
snapshot() {
    printf '%(%FT%T%z)T threshold=%s capacity=%s status=%s uWh=%s uW=%s\n' -1 \
        "$(<"$limit")" "$(<"$bat/capacity")" "$(<"$bat/status")" "$(<"$bat/energy_now")" "$(<"$bat/power_now")"
}
[[ $(<"$dmi/product_name") == 'ProArt PX13 HN7306EA' && $(<"$dmi/bios_version") == HN7306EA.310 ]] || fail 'Неизвестная модель или BIOS'
[[ -r $limit && $(<"$bat/present") == 1 ]] || fail 'Нужна обычная загрузка с asus_wmi и BAT0'
snapshot
[[ $# == 1 && $1 == --check ]] && exit 0
[[ $# == 1 && $1 == --trial-80 && $EUID == 0 ]] || fail 'Режимы: --check | --trial-80 (root)'
[[ $(<"$limit") == 100 && $(<"$ac") == 1 && $(<"$bat/status") == Charging &&
   $(<"$bat/capacity") -gt 80 ]] || fail 'Нужны порог 100%, питание от сети и активная зарядка выше 80%'
restore() {
    trap - EXIT
    trap '' INT TERM HUP
    local current
    current=$(cat "$limit") || fail 'Проверьте порог BAT0 вручную'
    if [[ $current == 80 ]]; then
        echo 100 > "$limit" || fail 'Не удалось вернуть 100%'
    fi
    [[ $(<"$limit") == 100 ]] || fail 'Порог изменился извне. Проверьте BAT0'
    echo 'Возврат к 100% подтверждён через BAT0'
}
trap restore EXIT
trap 'exit 1' INT TERM HUP
echo 80 > "$limit"
for i in {1..12}; do
    sleep 5
    [[ $(<"$limit") == 80 && $(<"$ac") == 1 ]] || fail 'Изменилось питание или порог'
    snapshot
done
