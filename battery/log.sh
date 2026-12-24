#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Read-only. Show current state separately from historical journal events.
set -uo pipefail
case "${1:-both}" in
    both) boots=(-1 0) ;;
    0|-1) boots=("$1") ;;
    *) echo "bash battery/log.sh [0|-1]" >&2; exit 2 ;;
esac
if [[ ${boots[-1]} == 0 ]]; then
    printf 'Текущее ядро %s\n' "$(uname -r)"
    dpkg-query -W -f='${Package} ${db:Status-Status} ${Version}\n' \
        px13-driver px13-battery px13-keyboard 2>/dev/null || true
    for file in /sys/module/asus_wmi/parameters/px13_charge \
        /sys/class/power_supply/BAT0/charge_control_end_threshold /etc/px13/battery.conf; do
        if [[ -r $file ]] && read -r value < "$file"; then
            printf '%s = %s\n' "$file" "$value"
        else
            printf '%s недоступен\n' "$file"
        fi
    done
    if [[ -e /run/px13-battery.full ]]; then echo 'Установлен флаг временных 100%'; fi
    if [[ -f /etc/px13/battery-diagnostics ]]; then echo 'Запись событий питания в журнал включена'
    else echo 'Запись событий питания в журнал выключена'; fi
    if [[ -e /sys/class/power_supply/BAT0/px13_charge_ec ]]; then echo 'Атрибут чтения EC есть'
    else echo 'Атрибут чтения EC отсутствует'; fi
fi

for boot in "${boots[@]}"; do
    if [[ $boot == 0 ]]; then echo '=== Текущая загрузка ==='
    else echo '=== Предыдущая загрузка ==='; fi
    journalctl --no-pager -o short-iso-precise -b "$boot" \
        --grep='PX13: .*BAT0|px13-battery|BAT0 watch ready|порог|BAT0|зарядк' \
        _TRANSPORT=kernel + SYSLOG_IDENTIFIER=px13-battery + \
        _SYSTEMD_UNIT=px13-battery.service + _SYSTEMD_UNIT=px13-battery-watch.service + \
        _SYSTEMD_UNIT=px13-battery-resume.service + UNIT=px13-battery.service + \
        UNIT=px13-battery-watch.service + UNIT=px13-battery-resume.service \
        || echo 'Нет доступных записей для этой загрузки. Проверьте доступ к журналу.' >&2
done
