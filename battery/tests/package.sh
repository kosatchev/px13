#!/bin/bash
set -euo pipefail
root=$1
policy="$root/usr/share/polkit-1/actions/org.px13.battery.policy"
for command in diagnostics save-with-logging; do
    test "$(xmllint --nonet --xpath "count(/policyconfig/action[
        annotate[@key='org.freedesktop.policykit.exec.path']='/usr/libexec/px13-battery'
        and annotate[@key='org.freedesktop.policykit.exec.argv1']='$command'
        and message[@xml:lang='ru'] and count(defaults/*)=3
        and defaults/allow_any='auth_admin' and defaults/allow_inactive='auth_admin'
        and defaults/allow_active='auth_admin'])" "$policy")" = 1
done
bash -n "$root/usr/share/doc/px13-battery/log.sh"
test -s "$root/usr/share/doc/px13-battery/LOGGING.md"
test -s "$root/usr/share/dbus-1/system.d/org.px13.Battery.conf"
tmp=$(mktemp -d "$TMPDIR/categories.XXXXXX")
cd "$tmp"
mkdir -p categories
cp "$root/usr/share/px13-battery/settings-px13.desktop" category
# Run only category handling with paths redirected to the fixture.
sed -e 's|^dir=/usr/.*|dir="$PWD/categories"|' -e 's|^target=/usr/.*|target="$PWD/category"|' \
    -e 's|^gpu=/usr/.*|gpu="$PWD/gpu"|' -e '/^for unit /,$d' "$root/DEBIAN/postinst" > trigger
sed -e 's|/usr/share/systemsettings/categories|./categories|g' -e 's|/usr/share/px13-battery/settings-px13.desktop|"$PWD/category"|g' \
    -e '/^if .*\/run\/systemd/,$d' "$root/DEBIAN/postrm" > remove
fallback=categories/settings-px13-battery.desktop
main=categories/settings-px13.desktop
sh trigger triggered
test -L "$fallback"
cmp "$fallback" category
cp category "$main"
sh trigger triggered
test ! -L "$fallback"
cp category gpu
mv "$main" previous
sh trigger triggered
test ! -L "$fallback"
mv gpu previous-gpu
sh trigger triggered
test -L "$fallback"
sh remove remove
test ! -L "$fallback"
cp category "$fallback"
sh remove remove
cmp category "$fallback"
echo "PASS PX13 battery standalone and shared categories"

# Validate the shipped unit with a local root and placeholder boot targets.
if command -v systemd-analyze >/dev/null; then
    tree="$tmp/unit"
    units="$tree/usr/lib/systemd/system"
    mkdir -p "$units" "$tree/bin" "$tree/usr/libexec"
    cp "$root/usr/lib/systemd/system/"px13-battery*.service "$units/"
    cp "$root/usr/libexec/px13-battery" "$tree/usr/libexec/"
    printf '#!/bin/sh\nexit 1\n' > "$tree/bin/sh"
    chmod +x "$tree/bin/sh"
    for unit in sysinit basic sockets paths timers local-fs multi-user sleep; do
        echo '[Unit]' > "$units/$unit.target"
    done
    systemd-analyze --root="$tree" --man=no verify px13-battery.service px13-battery-watch.service px13-battery-resume.service
    echo "PASS systemd unit"
fi
