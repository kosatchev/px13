#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
root=$1
app="$root/usr/libexec/px13-notify"
desktop="$root/usr/share/applications/org.px13.Notify.desktop"
watch="$root/etc/xdg/autostart/px13-notify.desktop"
test -x "$app"
test "$(find "$root" -type f | wc -l)" = 6
test -z "$(find "$root" \( -type l -o -perm /6022 \) -print)"
grep -Fxq 'Exec=/usr/libexec/px13-notify --watch' "$watch"
grep -Fxq 'Exec=/usr/libexec/px13-notify --details' "$desktop"
for file in "$desktop" "$watch"; do
    grep -Fxq 'OnlyShowIn=KDE;' "$file"
    grep -Fxq 'TryExec=/usr/libexec/px13-notify' "$file"
done
test -z "$(find "$root/DEBIAN" -type f ! -name control -print)"
if grep -aEq 'pkexec|/home/|fixture/|KernelEvent|VisibleText|/dev/input/|/dev/hidraw|/dev/kmsg' "$app"; then exit 1; fi
sdk=../keyboard/.sdk/usr
tools=../driver/build/tools/usr
if [[ -x "$sdk/bin/x86_64-linux-gnu-readelf" ]]; then
    export LD_LIBRARY_PATH="$sdk/lib/x86_64-linux-gnu:$tools/lib/x86_64-linux-gnu"
    elf="$sdk/bin/x86_64-linux-gnu-readelf"
else
    elf=readelf
fi
deps=$("$elf" -d "$app")
grep -q BIND_NOW <<< "$deps"
if grep -Eq 'RPATH|RUNPATH' <<< "$deps"; then exit 1; fi
echo 'PASS unprivileged session executable, desktop and autostart, no fixture API or installation hooks'
