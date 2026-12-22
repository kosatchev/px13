#!/bin/bash
set -euo pipefail
ctl=$1
tmp=$(mktemp -d "$PWD/bat0.XXXXXX")
cd "$tmp"
mkdir dmi BAT0 config
echo ASUS > dmi/sys_vendor
echo HN7306EA > dmi/board_name
echo "ProArt PX13 HN7306EA" > dmi/product_name
echo Battery > BAT0/type
echo 1 > BAT0/present
limit=BAT0/charge_control_end_threshold
echo 100 > "$limit"
reject() { if "$ctl" "$@"; then exit 1; fi; }
state() {
    test "$(cat "$limit")" = "$1"
    test "$(cat config/battery.conf)" = "$2"
}
"$ctl" check
test ! -e test.lock && test ! -e config/battery.conf
"$ctl" boot
test ! -e config/battery.conf
"$ctl" save "on 80" "off 80"
state 80 "on 80"
"$ctl" full "on 80"
state 100 "on 80"
test -f temporary-full
"$ctl" resume
state 100 "on 80"
mv temporary-full previous-boot
"$ctl" boot
state 80 "on 80"
"$ctl" save "on 85" "on 80"
"$ctl" full "on 85"
"$ctl" restore "on 85"
state 85 "on 85"
reject save "on 49" "on 85"
reject full "on 80"
reject boot extra
echo Unknown > dmi/board_name
reject full "on 85"
echo HN7306EA > dmi/board_name
echo 0 > BAT0/present
reject full "on 85"
state 85 "on 85"
echo 1 > BAT0/present
"$ctl" save "off 85" "on 85"
echo 100 > "$limit"
"$ctl" boot
state 100 "off 85"
echo bad > config/battery.conf
reject boot
state 100 bad
echo "PASS mock BAT0 files, configuration, helper arguments"
