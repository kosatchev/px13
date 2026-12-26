#!/bin/bash
set -euo pipefail
ctl=$1
tmp=$(mktemp -d "$PWD/watch.XXXXXX")
cd "$tmp"
mkdir dmi BAT0 config
echo ASUS > dmi/sys_vendor
echo HN7306EA > dmi/board_name
echo "ProArt PX13 HN7306EA" > dmi/product_name
echo Battery > BAT0/type
echo 1 > BAT0/present
limit=BAT0/charge_control_end_threshold
echo 100 > "$limit"
echo 'on 80' > config/battery.conf
wait_for() {
    for i in {1..100}; do
        if grep -qx "$1" "$2"; then return 0; fi
        sleep 0.02
    done
    cat log config/battery.conf
    exit 1
}
start_watch() {
    "$ctl" watch >log 2>&1 &
    pid=$!
    wait_for 'BAT0 watch ready' log
}
stop_watch() { kill -CONT "$pid" || true; kill "$pid"; wait "$pid" || true; }
start_watch
trap 'stop_watch' EXIT
"$ctl" boot
test "$(cat "$limit")" = 80
wait_for 'PX13: BAT0 op=watch stage=watch saved=80 BAT0=80 action=unchanged' log
# A transient read error must not indefinitely block subsequent wake requests.
echo 0 > BAT0/present
echo 85 > "$limit"
wait_for 'PX13: BAT0 op=watch stage=error reason=.*' log
echo 1 > BAT0/present
wait_for 'on 85' config/battery.conf
"$ctl" resume 2>recovered.log
grep -q 'stage=done' recovered.log
test "$(cat "$limit")" = 85
stop_watch
echo 89 > "$limit"
"$ctl" resume 2>offline.log
grep -q 'skip-watch-gap' offline.log
test "$(cat "$limit")" = 89
echo 91 > "$limit"
start_watch
"$ctl" resume 2>restart.log
grep -q 'skip-watch-gap' log
test "$(cat "$limit")" = 91
grep -qx 'on 85' config/battery.conf
# A fresh write after reattachment resolves the ambiguity.
echo 87 > "$limit"
wait_for 'on 87' config/battery.conf
"$ctl" resume 2>after-gap.log
grep -q 'stage=done' after-gap.log
# Simulate a successful write via PowerDevil while the PX13 page is closed.
echo 77 > "$limit"
wait_for 'on 77' config/battery.conf
"$ctl" full 'on 77'
sleep .08
test -f temporary-full && test "$(cat "$limit")" = 100
grep -qx 'on 77' config/battery.conf
stop_watch
start_watch
"$ctl" resume
test "$(cat "$limit")" = 100
grep -qx 'on 77' config/battery.conf
# The write arrived first, but resume gets the controller lock first.
kill -STOP "$pid"
echo 85 > "$limit"
"$ctl" resume 2>resume.log
grep -q 'skip-unconfirmed-sync' resume.log
test "$(cat "$limit")" = 85
kill -CONT "$pid"
wait_for 'on 85' config/battery.conf
wait_for 'PX13: BAT0 op=watch stage=watch saved=77 BAT0=85 action=imported' log
test ! -f temporary-full
kill -STOP "$pid"
echo 88 > "$limit"
(sleep .15; kill -CONT "$pid") &
resume_pid=$!
"$ctl" resume
wait "$resume_pid"
test "$(cat "$limit")" = 88
grep -qx 'on 88' config/battery.conf
echo 77 > "$limit"
wait_for 'on 77' config/battery.conf
"$ctl" full 'on 77'
echo 45 > "$limit"
wait_for "PX13: BAT0 op=watch stage=conflict BAT0=45 action=external-out-of-range" log
test ! -e temporary-full
"$ctl" resume
test "$(cat "$limit")" = 45
grep -qx 'on 77' config/battery.conf
echo 92 > "$limit"
wait_for 'on 92' config/battery.conf
test ! -f temporary-full
echo 100 > "$limit"
wait_for 'on 100' config/battery.conf
wait_for 'PX13: BAT0 op=watch stage=watch saved=92 BAT0=100 action=imported' log
echo 80 > "$limit"
wait_for 'on 80' config/battery.conf
# Drop readback after the write. When the battery returns, the watcher
# must not persist our failed operation as a new KDE request.
for goal in 90 100; do
    "$ctl" save-with-logging on "on $goal" "on 80" 80 2>partial.log &
    saving=$!
    wait_for "$goal" "$limit"
    echo 0 > BAT0/present
    if wait "$saving"; then exit 1; fi
    test ! -f config/battery-diagnostics
    echo 1 > BAT0/present
    wait_for "PX13: BAT0 op=watch stage=watch saved=80 BAT0=$goal action=skip-unconfirmed-save" log
    grep -qx 'on 80' config/battery.conf
    test ! -f temporary-full.save
    "$ctl" restore 'on 80' "$goal"
    test "$(cat "$limit")" = 80
done
# Lose readback of a temporary full charge on a continuously attached
# watcher. Only the helper's own notification should be ignored.
"$ctl" full 'on 80' 80 2>partial-full.log &
saving=$!
wait_for 100 "$limit"
echo 0 > BAT0/present
if wait "$saving"; then exit 1; fi
echo 1 > BAT0/present
wait_for 'PX13: BAT0 op=watch stage=watch saved=80 BAT0=100 action=skip-unconfirmed-full' log
test ! -e temporary-full.pending && test ! -e temporary-full
grep -qx 'on 80' config/battery.conf
echo 100 1<>"$limit"
wait_for 'on 100' config/battery.conf
"$ctl" resume
test "$(cat "$limit")" = 100
echo 80 > "$limit"
wait_for 'on 80' config/battery.conf
# A new inotify queue cannot contain an earlier helper's write. Simulate
# losing readback with no watcher, then writing the same value after attach.
for goal in 90 100; do
    stop_watch
    if [[ $goal == 90 ]]; then
        args=(save 'on 90' 'on 80' 80)
        marker=temporary-full.save
    else
        args=(full 'on 80' 80)
        marker=temporary-full.pending
    fi
    "$ctl" "${args[@]}" 2>unconfirmed.log &
    saving=$!
    wait_for "$goal" "$limit"
    echo 0 > BAT0/present
    if wait "$saving"; then exit 1; fi
    echo 1 > BAT0/present
    test -f "$marker"
    start_watch
    grep -qx 'on 80' config/battery.conf
    "$ctl" resume 2>gap.log
    grep -q 'skip-watch-gap' gap.log
    test "$(cat "$limit")" = "$goal"
    # Do not truncate. Two MODIFY events could mask a skipped first write.
    echo "$goal" 1<>"$limit"
    wait_for "on $goal" config/battery.conf
    "$ctl" resume
    test "$(cat "$limit")" = "$goal"
    test ! -f "$marker"
    echo 80 > "$limit"
    wait_for 'on 80' config/battery.conf
done
# Do not overwrite KDE's 85% while its write is waiting in the watcher.
kill -STOP "$pid"
echo 85 > "$limit"
if "$ctl" full 'on 80' 2>delayed.log; then exit 1; fi
test "$(cat "$limit")" = 85 && test ! -f temporary-full
kill -CONT "$pid"
wait_for 'on 85' config/battery.conf
if "$ctl" full 'on 80' 80; then exit 1; fi
test "$(cat "$limit")" = 85
echo 80 > "$limit"
wait_for 'on 80' config/battery.conf
"$ctl" full 'on 80'
stop_watch
mv temporary-full previous-boot
start_watch
"$ctl" boot
test "$(cat "$limit")" = 80
"$ctl" save 'off 80' 'on 80'
echo 90 > "$limit"
sleep .1
"$ctl" resume
grep -qx 'off 80' config/battery.conf
test "$(cat "$limit")" = 90
echo "PASS watch, permanent KDE 100%, temporary 100%, resume, reboot, disable"
