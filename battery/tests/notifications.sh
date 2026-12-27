#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
ctl=$1
run_case() (
    local goal=$1 timing=$2
    cd "$(mktemp -d "$PWD/notice.XXXXXX")"
    mkdir dmi BAT0 config
    echo ASUS >dmi/sys_vendor
    echo HN7306EA >dmi/board_name
    echo "ProArt PX13 HN7306EA" >dmi/product_name
    echo Battery >BAT0/type
    echo 1 >BAT0/present
    limit=BAT0/charge_control_end_threshold
    echo 80 >"$limit"
    echo 'on 80' >config/battery.conf
    "$ctl" watch >watch.log 2>&1 &
    watcher=$!
    trap 'kill -TERM "$watcher" || true; wait "$watcher" || true' EXIT
    await_line() {
        for i in {1..300}; do
            if grep -Fq "$1" "$2"; then return; fi
            sleep .01
        done
        cat watch.log config/battery.conf "$limit"
        exit 1
    }
    await_line 'watch ready' watch.log
    args=(save 'on 90' 'on 80' 80)
    if [[ $goal == 100 ]]; then args=(full 'on 80' 80); fi
    "$ctl" "${args[@]}" >save.log 2>&1 &
    saving=$!
    await_line "$goal" "$limit"
    echo 0 >BAT0/present
    if wait "$saving"; then exit 1; fi
    await_line 'stage=error' watch.log
    if [[ $timing == exhausted ]]; then
        for i in {1..500}; do
            if (( $(grep -c stage=error watch.log) >= 4 )); then break; fi
            sleep .012
        done
        test "$(grep -c stage=error watch.log)" = 4
    fi
    echo 1 >BAT0/present
    if [[ $timing == late || $timing == single ]]; then
        await_line 'action=skip-unconfirmed-' watch.log
    fi
    if [[ $timing == single ]]; then
        # A retry is not a second write. An indistinguishable coalesced
        # write must not become permanent or be overwritten on resume.
        "$ctl" resume 2>resume.log
        grep -q 'skip-watch-gap' resume.log
        grep -qx 'on 80' config/battery.conf
    else
        if [[ $timing == different ]]; then goal=85; fi
        if [[ $timing == duplicate || $timing == different ]]; then
            # Truncation and the subsequent write may both generate events.
            echo "$goal" >"$limit"
        else
            # One MODIFY without truncation.
            echo "$goal" 1<>"$limit"
        fi
        await_line "on $goal" config/battery.conf
        "$ctl" resume 2>resume.log
        grep -qx "on $goal" config/battery.conf
    fi
    test "$(<"$limit")" = "$goal"
    test ! -e temporary-full && test ! -e temporary-full.pending && test ! -e temporary-full.save
)
for timing in early late different duplicate single exhausted; do
    for goal in 90 100; do
        echo "BAT0 goal=$goal timing=$timing"
        run_case "$goal" "$timing"
    done
done
echo 'PASS BAT0 fresh writes, retries, duplicate notifications, ambiguity and wake'
