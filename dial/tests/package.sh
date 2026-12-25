#!/bin/bash
set -euo pipefail
root=$1
tmp=$(mktemp -d "$TMPDIR/dial-package.XXXXXX")
cd "$tmp"
for file in "$root"/usr/libexec/px13-dial-{session,worker,menu}; do test -x "$file"; done
grep -Fq 'workspace.windowActivated.connect' "$root/usr/share/px13-dial/active.js"
grep -Fq 'workspace.windowActivated.connect' "$root/usr/share/px13-dial/focus-only.js"
! grep -Eq 'desktopFileName|resourceClass|caption' "$root/usr/share/px13-dial/focus-only.js" || exit 1
grep -Fxq 'Exec=/usr/libexec/px13-dial-session --login' "$root/etc/xdg/autostart/px13-dial.desktop"
grep -Fxq 'ExecStart=!/usr/libexec/px13-dial-worker' "$root/usr/lib/systemd/system/px13-dial@.service"
grep -Fxq 'ListenSequentialPacket=/run/px13-dial.sock' "$root/usr/lib/systemd/system/px13-dial.socket"
# Execute only the shared category logic in a project-local tree.
mkdir -p usr/share/{systemsettings/categories,px13-battery,px13-gpu,px13-dial}
cp "$root/usr/share/px13-dial/settings-px13.desktop" usr/share/px13-dial/
sed -e 's|/usr/share/|./usr/share/|g' -e '/^unit=/,$d' "$root/DEBIAN/postinst" > trigger
sed -e 's|/usr/share/|./usr/share/|g' -e '/^if .*\/run\/systemd/,$d' "$root/DEBIAN/postrm" > remove
fallback=usr/share/systemsettings/categories/settings-px13-dial.desktop
for peer in px13-gpu px13-battery systemsettings/categories; do
    sh trigger triggered
    test -L "$fallback"
    touch "usr/share/$peer/settings-px13.desktop"
    sh trigger triggered
    test ! -L "$fallback"
    mv "usr/share/$peer/settings-px13.desktop" "usr/share/$peer/previous"
done
sh trigger triggered
sh remove remove
test ! -L "$fallback"
echo "PASS shared PX13 category"
tree="$tmp/unit"
units="$tree/usr/lib/systemd/system"
mkdir -p "$units" "$tree/usr/libexec" "$tree/bin"
cp "$root"/usr/lib/systemd/system/* "$units/"
cp "$root"/usr/libexec/* "$tree/usr/libexec/"
printf '#!/bin/sh\nexit 1\n' > "$tree/bin/sh"
chmod +x "$tree/bin/sh"
for target in sysinit basic sockets paths timers local-fs multi-user; do echo '[Unit]' > "$units/$target.target"; done
printf '[Service]\nExecStart=/bin/sh\n' > "$units/systemd-logind.service"
systemd-analyze --root="$tree" --man=no verify px13-dial.socket px13-dial@.service
echo "PASS isolated systemd verification"
