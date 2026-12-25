#!/bin/bash
set -euo pipefail
root=$1
for script in postinst postrm; do sh -n "$root/DEBIAN/$script"; done
test -x "$root/usr/libexec/px13-keyboard-control"
test -s "$root/usr/share/systemsettings/categories/settings-px13.desktop"
plugin="$root/usr/lib/x86_64-linux-gnu/qt6/plugins/plasma/kcms/systemsettings_qwidgets/kcm_px13_keyboard.so"
test -s "$plugin"
grep -aFq '/usr/libexec/px13-keyboard-control' "$plugin"
if grep -aFq 'px13-keyboard-trial' "$plugin"; then exit 1; fi
test ! -e "$root/DEBIAN/preinst"
test ! -d "$root/lib/modules"
test -f "$root/usr/lib/udev/rules.d/85-px13-keyboard.rules"
grep -Eq '^Depends: px13-driver \(= [0-9.]+(-[0-9]+)?\),' "$root/DEBIAN/control"
if grep -aE 'control-mock|MOCK_DEVICE|PX13_KEYBOARD_CONFIG' "$plugin"; then exit 1; fi
if grep -E 'depmod|initramfs|modprobe|rmmod' "$root"/DEBIAN/post*; then exit 1; fi
grep -aq 'trial-factory' "$root/usr/libexec/px13-keyboard-control"
echo "PASS: standalone keyboard KCM and helper, no kernel driver or module actions"
