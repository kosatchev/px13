#!/bin/bash
set -euo pipefail
ctl=$1
cd "$(mktemp -d "$PWD/power.XXXXXX")"
mkdir AC0 BAT0 dmi config
echo ASUS >dmi/sys_vendor
echo HN7306EA >dmi/board_name
echo "ProArt PX13 HN7306EA" >dmi/product_name
echo 0 >AC0/online
echo 74 >BAT0/capacity
echo Discharging >BAT0/status
echo '4b 08' >BAT0/px13_charge_ec
echo 75 >BAT0/charge_control_end_threshold
echo 18000000 >BAT0/power_now
echo 53100000 >BAT0/energy_now
echo 15500000 >BAT0/voltage_now
echo 64 >BAT0/cycle_count
echo 72000000 >BAT0/energy_full
echo 73000000 >BAT0/energy_full_design
wait_log() {
    for i in {1..150}; do
        if grep -Fq "$1" log; then return; fi
        sleep 0.02
    done
    cat log
    echo "Missing $1" >&2
    exit 1
}
start() {
    "$ctl" watch >log 2>&1 &
    pid=$!
    wait_log 'BAT0 watch ready'
}
stop() {
    kill "$pid" || true
    wait "$pid" || true
}
start
trap stop EXIT
if "$ctl" diagnostics yes; then exit 1; fi
test ! -e config/battery-diagnostics
! grep -q event= log
"$ctl" diagnostics on
wait_log 'event=diagnostics-on'
grep -q 'charge=74 status=Discharging power_uW=18000000 energy_uWh=53100000 BAT0=75 saved=none temporary_full=0 REBC=4b,08 bit7=0 ec_percent=75' log
echo 73 >BAT0/capacity
wait_log 'event=charge-level AC0=0 charge=73'
grep 'event=charge-level' log | grep -q 'REBC=skipped voltage_uV=15500000 temp_decic=NA cycles=64 full_uWh=72000000 design_uWh=73000000'
echo 1 >AC0/online
wait_log 'event=ac-connected'
echo Charging >BAT0/status
wait_log 'event=charge-start'
wait_log 'event=after-1s'
echo 74 >BAT0/capacity
wait_log 'event=charge-level AC0=1 charge=74'
echo 75 >BAT0/capacity
wait_log 'limit-reached'
echo 76 >BAT0/capacity
wait_log 'limit-exceeded+over-check'
echo 'Not charging' >BAT0/status
wait_log 'charge-stop'
echo 0 >AC0/online
wait_log 'event=ac-disconnected'
touch BAT0/sleep
wait_log 'event=sleep'
grep 'event=sleep' log | grep -q 'REBC=skipped'
echo 1 >AC0/online
touch BAT0/resume
wait_log 'event=resume'
echo 'cb 08' >BAT0/px13_charge_ec
wait_log 'bit7=1 ec_percent=75'
echo '00 00' >BAT0/px13_charge_ec
echo 0 >AC0/online
wait_log 'REBC=invalid'
touch BAT0/shutdown
wait_log 'event=shutdown-or-reboot'
! grep -q charging-above-limit log
stop
start
wait_log 'event=diagnostics-on'
"$ctl" diagnostics off
wait_log 'event=diagnostics-off'
echo 1 >AC0/online
sleep .15
! grep -q ac-connected log
test ! -e config/battery.conf && test ! -e temporary-full && test -f test.lock
flock -n test.lock true
test "$(cat BAT0/charge_control_end_threshold)" = 75
echo "PASS diagnostics persistence, AC0, BAT0, sleep, shutdown, no threshold changes"
