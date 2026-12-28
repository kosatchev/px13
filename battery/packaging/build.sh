#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
umask 022
mkdir -p build/{home,tmp} ../dist
export HOME="$PWD/build/home" TMPDIR="$PWD/build/tmp"
bash build.sh
stage=$(mktemp -d "$PWD/build/deb.XXXXXX")
root="$stage/root"
plugin=usr/lib/x86_64-linux-gnu/qt6/plugins/plasma/kcms/systemsettings_qwidgets
mkdir -p "$root"/{DEBIAN,etc/px13,usr/libexec,usr/lib/systemd/system,usr/share/px13-battery,usr/share/doc/px13-battery,usr/share/systemsettings/categories} "$root/$plugin"
install -m 0644 packaging/{control,triggers} "$root/DEBIAN/"
install -Dm 0644 packaging/org.px13.Battery.conf "$root/usr/share/dbus-1/system.d/org.px13.Battery.conf"
install -Dm 0644 packaging/org.px13.battery.policy "$root/usr/share/polkit-1/actions/org.px13.battery.policy"
for script in preinst postinst prerm postrm; do
    sh -n "packaging/$script"
    install -m 0755 "packaging/$script" "$root/DEBIAN/"
done
install -m 0755 build/px13-battery "$root/usr/libexec/"
install -m 0644 build/release/kcm_px13_battery.so "$root/$plugin/"
install -m 0644 packaging/px13-battery*.service "$root/usr/lib/systemd/system/"
install -m 0644 ../common/settings-px13.desktop "$root/usr/share/px13-battery/"
install -m 0644 README.md LOGGING.md log.sh "$root/usr/share/doc/px13-battery/"
install -m 0644 ../driver/upstream/GPL-2.0 "$root/usr/share/doc/px13-battery/copyright"
source ../common/versions.sh
deb="px13-battery_$(px13_version battery)_amd64.deb"
# A shared checkout's default ACL can override umask during staging.
find "$root" -type d -exec chmod go-w {} +
dpkg-deb --root-owner-group --build "$root" "$stage/$deb"
dpkg-deb -R "$stage/$deb" "$stage/check"
diff -r "$root" "$stage/check"
bash tests/package.sh "$stage/check"
test -z "$(find "$stage/check" \( -type l -o -perm /6022 \) -print)"
grep -aFq '/usr/libexec/px13-battery' "$root/$plugin/kcm_px13_battery.so"
grep -aFq "/sys/class/power_supply/BAT0" "$root/usr/libexec/px13-battery"
grep -aFq "/run/px13-battery.lock" "$root/usr/libexec/px13-battery"
if grep -aFq "/sys/class/power_supply/BAT0" build/battery-fixture; then exit 1; fi
if grep -aFq 'battery-local.conf' "$root/$plugin/kcm_px13_battery.so"; then exit 1; fi
if grep -aFir 'python' "$root" >/dev/null; then exit 1; fi
(cd "$root" && find ./usr ./etc -type f | sort) > "$stage/battery.list"
for other in ../dist/px13-{keyboard,gpu}_*.deb; do
    if [[ -f "$other" ]]; then
        dst=$(mktemp -d "$stage/other.XXXXXX")
        dpkg-deb -x "$other" "$dst"
        (cd "$dst" && find . -type f | sort) > "$stage/other.list"
        comm -12 "$stage/battery.list" "$stage/other.list" > "$stage/conflicts"
        test ! -s "$stage/conflicts"
        echo "PASS no file collisions with $other"
    fi
done
cp "$stage/$deb" ../dist/
cp build/preview.png ../dist/px13-battery-preview.png
(cd ../dist && sha256sum "$deb" > "$deb.sha256" && sha256sum -c "$deb.sha256")
