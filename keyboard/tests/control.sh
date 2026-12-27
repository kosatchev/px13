#!/bin/bash
set -euo pipefail
tmp=$(mktemp -d "$TMPDIR/control.XXXXXX")
ctl=${1:-"$PWD/build/control-mock"}
cd "$tmp"
mkdir state led
echo 255 > led/max_brightness
echo 85 > led/brightness
echo 1,2,5,10,30 > led/px13_steps
snapshot() {
    if [[ -f state/profile ]]; then printf x; od -An -tx1 -v state/profile | tr -d ' \n'; else printf '%s' -; fi
}
save() { "$ctl" save "$@" "$(cat led/px13_steps)" "$(snapshot)"; }
reject_save() { if save "$@"; then echo 'Unexpected save'; exit 1; fi; }
reject() { if "$ctl" "$@"; then echo "Unexpected success: $*"; exit 1; fi; }
"$ctl" restore
reject_save factory 10
reject trial-factory 10
reject save factory 33
save factory 33
test "$(cat led/px13_steps)" = factory
echo 1,2 > led/px13_steps
"$ctl" restore
test "$(cat led/px13_steps)" = factory
"$ctl" trial-factory 67 > factory.log &
pid=$!
for i in {1..100}; do if grep -q ACTIVE factory.log; then break; fi; sleep .005; done
test "$(cat led/brightness)" = 170
wait "$pid"
test "$(cat led/brightness)" = 85
before=$(snapshot)
save 2,10,50 10
reject save factory 33 factory "$before"
reject save factory 33 2,10,50 "$before"
reject save factory 33 factory "$(snapshot)"
current=$(snapshot)
save 2,10,50 2
reject save 1,5 1 2,10,50 "$current"
save 2,10,50 10
test "$(cat led/px13_steps)" = 2,10,50
test "$(cat led/brightness)" = 85
reject_save 1,1 1
reject_save 1,101 1
reject_save 1,5 2
reject_save 1,5,2 5
reject_save 1,2,3 2 extra
reject trial 0
reject trial 101
echo 1 > led/px13_steps
"$ctl" restore
test "$(cat led/px13_steps)" = 2,10,50
"$ctl" trial 10 > trial.log &
pid=$!
for i in {1..100}; do if grep -q ACTIVE trial.log; then break; fi; sleep .005; done
test "$(cat led/brightness)" = 26
reject_save 1,5 1
wait "$pid"
test "$(cat led/brightness)" = 85
"$ctl" trial 1 > second.log &
pid=$!
for i in {1..100}; do if grep -q ACTIVE second.log; then break; fi; sleep .005; done
test "$(cat led/brightness)" = 3
echo 13 > led/brightness
wait "$pid" && exit 1 || test "$?" = 4
test "$(cat led/brightness)" = 13
echo "1,3" > state/profile
reject restore
mv state/profile state/previous
mkdir state/profile
reject_save 1,5 5
test "$(cat led/px13_steps)" = 2,10,50
echo 3 > led/max_brightness
reject trial 1
reject_save 1,5 1
echo "PASS: save, reboot, invalid input, trial, lock, user override, rollback, stock LED"
