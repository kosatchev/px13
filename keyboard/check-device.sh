#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Read-only post-boot snapshot. No writes or module loading.
set -euo pipefail
mod=/sys/module/asus_wmi/parameters
bat=/sys/class/power_supply/BAT0
led=/sys/class/leds/asus::kbd_backlight
read_one() {
    local value
    if [[ -r $1 ]] && IFS= read -r value < "$1"; then
        printf '%s' "$value"
    else
        printf '%s' 'unavailable'
    fi
}
date -Is
printf 'kernel=%s\n' "$(uname -r)"
for path in "$mod"/{px13_charge,px13_pwm} "$bat"/{charge_control_end_threshold,capacity,status,energy_now,power_now} \
            "$led"/{max_brightness,brightness,px13_steps}; do
    printf '%s=%s\n' "${path##*/}" "$(read_one "$path")"
done
if [[ $(read_one "$mod/px13_charge") != Y || $(read_one "$mod/px13_pwm") != Y ]]; then
    echo 'Оба расширения не подтверждены. Проверьте ядро, параметры загрузки и наличие asus_wmi.' >&2
    exit 1
fi
[[ $(read_one "$led/max_brightness") == 255 && $(read_one "$led/px13_steps") != unavailable &&
   $(read_one "$bat/charge_control_end_threshold") =~ ^([0-9]{1,2}|100)$ ]] || exit 1
