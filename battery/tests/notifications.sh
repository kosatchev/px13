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
    trap 'kill -CONT "$watcher" || true; kill -TERM "$watcher" || true; wait "$watcher" || true' EXIT
    await_line() {
        for i in {1..300}; do
            if grep -Fq "$1" "$2"; then return; fi
            sleep .01
        done
        cat watch.log config/battery.conf "$limit"
        exit 1
    }
    await_line 'watch ready' watch.log
    if [[ $timing == retry || $timing == retry-late ]]; then
        # Send the flush either with the write or while a retry is
        # already pending. Only the timer will see the device recover.
        if [[ $timing == retry-late ]]; then
            echo 0 >BAT0/present
            echo 80 1<>"$limit"
            await_line 'stage=error' watch.log
        fi
        kill -STOP "$watcher"
        echo 1 >BAT0/present
        if [[ $goal == 90 ]]; then
            if [[ $timing == retry ]]; then echo 80 1<>"$limit"; fi
            args=(save 'on 90' 'on 80' 80)
        else
            echo 85 1<>"$limit"
            args=(resume)
        fi
        "$ctl" "${args[@]}" >attempt.log 2>&1 &
        helper=$!
        for i in {1..50}; do
            if [[ -s test.lock.sync ]]; then break; fi
            sleep .01
        done
        test -s test.lock.sync
        echo 0 >BAT0/present
        kill -CONT "$watcher"
        if [[ $timing == retry-late ]]; then
            for i in {1..50}; do
                if (( $(grep -c stage=error watch.log) >= 2 )); then break; fi
                sleep .01
            done
            test "$(grep -c stage=error watch.log)" -ge 2
        else
            await_line 'stage=error' watch.log
        fi
        echo 1 >BAT0/present
        wait "$helper"
        if [[ $goal == 90 ]]; then
            test "$(<"$limit")" = 90
            grep -qx 'on 90' config/battery.conf
        else
            grep -q 'stage=restore' attempt.log
            grep -qx 'on 85' config/battery.conf
        fi
        return
    fi
    if [[ $timing == earlier ]]; then
        # Replay an independent write of the old value just before our
        # unconfirmed write. A queue longer than 4 KiB must stay ordered.
        (
            flock -x 9
            echo 80 1<>"$limit"
            for i in {1..160}; do : >"config/separator-$i"; done
            if [[ $goal == 100 ]]; then : >temporary-full.pending
            else echo "on $goal" >temporary-full.save; fi
            echo "$goal" >"$limit"
            : <test.lock.sync
        ) 9<>test.lock
        await_line 'action=skip-unconfirmed-' watch.log
        "$ctl" resume 2>resume.log
        grep -qx 'on 80' config/battery.conf
        test "$(<"$limit")" = "$goal"
        test ! -e temporary-full.pending && test ! -e temporary-full.save
        return
    fi
    args=(save 'on 90' 'on 80' 80)
    if [[ $goal == 100 ]]; then args=(full 'on 80' 80); fi
    if [[ $timing == batch && $goal == 90 ]]; then args=(save-with-logging on 'on 90' 'on 80' 80); fi
    "$ctl" "${args[@]}" >save.log 2>&1 &
    saving=$!
    await_line "$goal" "$limit"
    if [[ $timing == batch || $timing == close ]]; then kill -STOP "$watcher"; fi
    echo 0 >BAT0/present
    if wait "$saving"; then exit 1; fi
    if [[ $timing == batch || $timing == close ]]; then
        # Both writes are queued before the observer can read anything.
        # The failed combined request also rolled back the logging flag.
        echo 1 >BAT0/present
        test ! -e config/battery-diagnostics
        if [[ $timing == batch ]]; then
            echo "$goal" 1<>"$limit"
            expected=$goal
        else
            : 1<>"$limit"
            expected=80
        fi
        kill -CONT "$watcher"
        if [[ $timing == batch ]]; then
            await_line 'action=imported' watch.log
        else
            await_line 'action=skip-unconfirmed-' watch.log
        fi
        "$ctl" resume 2>resume.log
        test "$(<"$limit")" = "$goal"
        grep -qx "on $expected" config/battery.conf
        test ! -e temporary-full && test ! -e temporary-full.pending && test ! -e temporary-full.save
        "$ctl" boot 2>boot.log
        test "$(<"$limit")" = "$expected"
        return
    fi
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
run_case 90 retry-late
for timing in retry earlier batch close early late different duplicate single exhausted; do
    for goal in 90 100; do
        echo "BAT0 goal=$goal timing=$timing"
        run_case "$goal" "$timing"
    done
done
echo 'PASS BAT0 fresh writes, retries, duplicate notifications, ambiguity and wake'
