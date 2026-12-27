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
reject save-with-logging yes "on 80" "off 80"
reject save-with-logging
reject save "on 80"
reject save "on 80" "off 80" 100 trailing
reject save "off 80" "off 80" 100
reject restore
reject full "off 80" 101
reject full "off 80" 100 trailing
reject diagnostics off trailing
reject save-with-logging on "on 80" "off 85"
test ! -e config/battery-diagnostics && test ! -e config/battery.conf
"$ctl" save-with-logging on "on 80" "off 80"
test -f config/battery-diagnostics
reject save-with-logging off "on 85" "off 80"
test -f config/battery-diagnostics
"$ctl" diagnostics off
test ! -e config/battery-diagnostics
state 80 "on 80"
"$ctl" full "on 80"
state 100 "on 80"
test -f temporary-full
"$ctl" resume 2>resume.log
grep -Fq 'op=resume stage=restore temporary_full=1' resume.log
grep -Fq 'op=resume stage=change before=100 target=100 action=write' resume.log
state 100 "on 80"
mv temporary-full previous-boot
"$ctl" boot 2>boot.log
grep -Fq 'op=boot stage=config enabled=1 saved=80' boot.log
grep -Fq 'op=boot stage=change before=100 target=80 action=write' boot.log
grep -Fq 'op=boot stage=readback target=80 BAT0=80' boot.log
grep -Fq 'op=boot stage=done' boot.log
"$ctl" boot 2>unchanged.log
grep -Fq 'op=boot stage=change before=80 target=80 action=unchanged' unchanged.log
state 80 "on 80"
"$ctl" save "on 85" "on 80"
"$ctl" full "on 85"
"$ctl" restore "on 85"
state 85 "on 85"
# Stale snapshots must fail even with no observer. Explicit restore is
# possible after the user has read the conflicting live threshold.
echo 88 > "$limit"
reject full "on 85"
reject full "on 85" 88
reject save "on 90" "on 85" 85
reject save-with-logging on "on 90" "on 85" 85
reject restore "on 85" 85
state 88 "on 85"
test ! -e config/battery-diagnostics
"$ctl" restore "on 85" 88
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
"$ctl" boot 2>disabled.log
grep -Fq 'op=boot stage=config enabled=0 saved=85' disabled.log
! grep -q 'stage=change' disabled.log
state 100 "off 85"
echo 'on 100' > config/battery.conf
echo 80 > "$limit"
reject full "on 100" 80
reject restore "on 100" 85
state 80 "on 100"
"$ctl" restore "on 100" 80
state 100 "on 100"
test ! -e temporary-full
echo 'on 85' > config/battery.conf
# An existing attribute does not guarantee a usable initial sample.
echo 0 > BAT0/present
(sleep .65; echo 1 > BAT0/present) & ready=$!
"$ctl" boot
wait "$ready"
state 85 "on 85"
mv BAT0/type held
(sleep .65; mv held BAT0/type) & ready=$!
"$ctl" resume 2>ready.log
wait "$ready"
grep -q 'before=85 target=85 action=write' ready.log
: > "$limit"
(sleep .65; echo 100 > "$limit") & ready=$!
"$ctl" boot
wait "$ready"
state 85 "on 85"
: > "$limit"
reject boot 2>unconfirmed.log
grep -q 'BAT0.*не подтверждён' unconfirmed.log
test ! -s "$limit"
echo 100 > "$limit"
echo bad > config/battery.conf
reject boot 2>failed.log
grep -Fq 'op=boot stage=error' failed.log
state 100 bad
echo "PASS mock BAT0 files, configuration, helper arguments"
