#!/bin/bash
set -euo pipefail
root=$1
policy="$root/usr/share/polkit-1/actions/org.px13.gpu.policy"
for command in --logging --save-with-logging; do
    test "$(xmllint --nonet --xpath "count(/policyconfig/action[
        annotate[@key='org.freedesktop.policykit.exec.path']='/usr/libexec/px13-gpud'
        and annotate[@key='org.freedesktop.policykit.exec.argv1']='$command'
        and message[@xml:lang='ru'] and count(defaults/*)=3
        and defaults/allow_any='auth_admin' and defaults/allow_inactive='auth_admin'
        and defaults/allow_active='auth_admin'])" "$policy")" = 1
done
unit=px13-gpud.service
test ! -e "$root/etc/px13/gpu.conf"
test -x "$root/usr/libexec/px13-gpud"
test -f "$root/usr/share/doc/px13-gpu/TESTING.md"
test -f "$root/usr/share/dbus-1/system.d/org.px13.GPU.conf"
policy="$root/usr/share/polkit-1/actions/org.px13.gpu.policy"
test "$(xmllint --nonet --xpath 'boolean(
    count(/policyconfig/action)=3 and
    /policyconfig/action[@id="org.px13.gpu.configure"
        and message[@xml:lang="ru"]="Разрешить PX13 изменить настройки производительности встроенной графики AMD?"
        and count(annotate)=2
        and annotate[@key="org.freedesktop.policykit.exec.path"]="/usr/libexec/px13-gpud"
        and annotate[@key="org.freedesktop.policykit.exec.argv1"]="--request"
        and count(defaults/*)=3
        and defaults/allow_any="auth_admin"
        and defaults/allow_inactive="auth_admin"
        and defaults/allow_active="auth_admin"]
)' "$policy")" = true
echo "PASS localized GPU authorization prompt"
grep -Fxq 'ExecStopPost=/usr/libexec/px13-gpud --restore' "$root/usr/lib/systemd/system/$unit"
grep -Fxq 'BusName=org.px13.GPU' "$root/usr/lib/systemd/system/$unit"
if [[ ${2:-} == --release ]]; then exit 0; fi
tmp=$(mktemp -d "$TMPDIR/categories.XXXXXX")
cd "$tmp"
mkdir -p categories
cp "$root/usr/share/px13-gpu/settings-px13.desktop" category
# Exercise only category branches. No invocation of systemctl or dpkg helpers.
sed -e 's|^dir=/usr/.*|dir="$PWD/categories"|' -e 's|^target=/usr/.*|target="$PWD/category"|' \
    -e '/^unit=/,$d' "$root/DEBIAN/postinst" > trigger
sed -e 's|/usr/share/systemsettings/categories|./categories|g' -e 's|/usr/share/px13-gpu/settings-px13.desktop|"$PWD/category"|g' \
    -e '/^if .*\/run\/systemd/,$d' "$root/DEBIAN/postrm" > remove
fallback=categories/settings-px13-gpu.desktop
main=categories/settings-px13.desktop
sh trigger triggered
test -L "$fallback" && cmp "$fallback" category
cp category "$main"
sh trigger triggered
test ! -L "$fallback"
sh remove remove
cmp "$main" category
mv "$main" previous
sh trigger triggered
test -L "$fallback"
sh remove remove
test ! -L "$fallback"
echo "PASS shared PX13 category"

if command -v systemd-analyze >/dev/null; then
    tree="$tmp/unit"
    units="$tree/usr/lib/systemd/system"
    mkdir -p "$units" "$tree/usr/libexec" "$tree/bin"
    cp "$root/usr/lib/systemd/system/$unit" "$units/"
    cp "$root/usr/libexec/px13-gpud" "$tree/usr/libexec/"
    printf '#!/bin/sh\nexit 1\n' > "$tree/bin/sh"
    chmod +x "$tree/bin/sh"
    for target in sysinit basic sockets paths timers local-fs multi-user; do
        echo '[Unit]' > "$units/$target.target"
    done
    for service in dbus systemd-logind upower power-profiles-daemon; do
        printf '[Service]\nExecStart=/bin/sh\n' > "$units/$service.service"
    done
    printf '[Socket]\nListenStream=/run/dbus/system_bus_socket\n' > "$units/dbus.socket"
    systemd-analyze --root="$tree" --man=no verify "$unit"
    echo "PASS isolated systemd unit verification"
fi

# Redirect the package scripts into a disposable project tree. Stub every
# service command, including the privileged restore helper.
mkdir -p fixture/{run/systemd/system,run/px13-gpu,etc/px13,usr/libexec,usr/share/systemsettings/categories,usr/share/px13-gpu,bin}
cp category fixture/usr/share/px13-gpu/settings-px13.desktop
for script in postinst prerm postrm; do
    sed -E 's#/(usr|run|etc)/#"$PWD"/fixture/\1/#g' "$root/DEBIAN/$script" > "fixture/$script"
done
cat > fixture/bin/mock <<'MOCK'
#!/bin/sh
echo "${0##*/} $*" >> fixture/calls
case "$1" in
    is-active) exit 3 ;;
    --restore) exit "${RESTORE_STATUS:-0}" ;;
esac
MOCK
chmod +x fixture/bin/mock
for name in deb-systemd-helper deb-systemd-invoke systemctl; do
    ln -s mock "fixture/bin/$name"
done
cp fixture/bin/mock fixture/usr/libexec/px13-gpud
export PATH="$PWD/fixture/bin:$PATH"
sh fixture/postinst configure
grep -Fxq 'deb-systemd-invoke restart px13-gpud.service' fixture/calls
test ! -e fixture/etc/px13/gpu.conf
touch fixture/etc/px13/{gpu,battery}.conf fixture/etc/px13/{gpu,battery}-diagnostics fixture/run/px13-gpu/transaction
if RESTORE_STATUS=1 sh fixture/prerm remove; then exit 1; fi
sh fixture/prerm remove
grep -Fxq 'deb-systemd-invoke stop px13-gpud.service' fixture/calls
grep -Fxq 'px13-gpud --restore' fixture/calls
sh fixture/postrm remove
test -f fixture/etc/px13/gpu.conf
sh fixture/postrm purge
test ! -e fixture/etc/px13/gpu-diagnostics && test -f fixture/etc/px13/battery-diagnostics
test ! -e fixture/etc/px13/gpu.conf
test -f fixture/etc/px13/battery.conf
echo "PASS simulated configure, restore failure, remove and purge"
