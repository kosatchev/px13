#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
set -euo pipefail
cd "$(dirname "$0")/.."
project=$(dirname "$PWD")
export TMPDIR="$PWD/build/tmp" HOME="$PWD/build/home" LC_ALL=C
mkdir -p "$TMPDIR" "$HOME"
work=$(mktemp -d "$TMPDIR/integration.XXXXXX")
cd "$work"
source "$project/common/versions.sh"
for pkg in driver keyboard gpu dial battery notify; do
    id="${pkg}_$(px13_version "$pkg")"
    file="px13-${id}_amd64.deb"
    if [[ ! -e "$project/dist/$file" && ($id == gpu_* || $id == dial_* || $id == battery_* || $id == notify_*) ]]; then
        if [[ ${PX13_REQUIRE_ALL:-0} == 1 ]]; then echo "Missing $file" >&2; exit 1; fi
        echo "SKIP missing $file"
        continue
    fi
    (cd "$project/dist" && sha256sum -c "$file.sha256")
    dpkg-deb -R "$project/dist/$file" "$pkg"
    (cd "$pkg" && find . -type f ! -path './DEBIAN/*' | sort) > "$pkg.files"
done
sort ./*.files | uniq -d > conflicts
if [[ -s conflicts ]]; then cat conflicts; exit 1; fi
echo 'PASS separate file ownership'
test "$(grep -hc '/asus-wmi.ko$' driver.files)" = 1
test -z "$(grep -hE '\.ko(\.zst)?$' keyboard.files || true)"
test -z "$(grep -E 'systemd/|autostart/|/libexec/|/udev/' driver.files || true)"
for other in gpu dial battery; do
    if [[ -d $other ]]; then
        grep -Fq 'interest-noawait /usr/share/systemsettings/categories/settings-px13.desktop' "$other/DEBIAN/triggers"
    fi
done
cmp keyboard/usr/share/systemsettings/categories/settings-px13.desktop "$project/common/settings-px13.desktop"
echo 'PASS single module, no background service and shared category triggers'

# Redirect module hooks into an isolated fixture. Do not execute any system hooks.
k=7.0.0-56-generic
mkdir -p bin "lib/modules/$k/kernel/drivers/platform/x86" "lib/modules/$k/updates/px13"
touch "lib/modules/$k/kernel/drivers/platform/x86/asus-wmi.ko.zst"
for name in depmod modinfo update-initramfs; do
    cat > "bin/$name" <<'STUB'
#!/bin/bash
echo "${0##*/} $*" >> calls
case ${0##*/} in
    modinfo) cat choice ;;
    update-initramfs) test ! -f fail-update ;;
esac
STUB
    chmod 755 "bin/$name"
done
empty=$(sha256sum "lib/modules/$k/kernel/drivers/platform/x86/asus-wmi.ko.zst" | cut -d' ' -f1)
for hook in postinst postrm; do
    sed -e "s/6c24be806c5aa51df6ed8a20d862ec79ee53ef0dd4341c94a2224a532312f1c5/$empty/g" \
        -e 's@/lib/modules/@./lib/modules/@g' -e 's@depmod -a@./bin/depmod -a@g' \
        -e 's@modinfo -k@./bin/modinfo -k@g' -e 's@update-initramfs -u@./bin/update-initramfs -u@g' \
        "driver/DEBIAN/$hook" > "$hook"
done
echo "./lib/modules/$k/updates/px13/asus-wmi.ko" > choice
sh postinst configure
touch fail-update
if sh postinst configure; then exit 1; fi
mv fail-update tested
echo "./lib/modules/$k/kernel/drivers/platform/x86/asus-wmi.ko.zst" > choice
sh postrm remove
test "$(grep -c "^update-initramfs -u -k $k$" calls)" = 3
if sh postinst configure > log 2>&1; then exit 1; fi
grep -q 'module priority conflict' log
echo 'PASS lifecycle hooks and failed initramfs update'

# The control experiment only sees files under this directory.
mkdir -p sys/class/{dmi/id,power_supply/{BAT0,AC0}}
echo 'ProArt PX13 HN7306EA' > sys/class/dmi/id/product_name
echo HN7306EA.310 > sys/class/dmi/id/bios_version
echo 1 > sys/class/power_supply/AC0/online
bat=sys/class/power_supply/BAT0
echo 1 > "$bat/present"
echo 90 > "$bat/capacity"
echo Charging > "$bat/status"
echo 65000000 > "$bat/energy_now"
echo 20000000 > "$bat/power_now"
limit=$bat/charge_control_end_threshold
echo 100 > "$limit"
sed -e 's@=/sys/@=./sys/@g' -e 's/\$EUID == 0/1 == 1/' -e 's/sleep 5/true/' \
    "$project/battery/experiments/check-stop.sh" > check
bash check --check > log
test "$(<"$limit")" = 100
bash check --trial-80 > log
test "$(grep -c threshold=80 log)" = 12
test "$(<"$limit")" = 100
echo Full > "$bat/status"
if bash check --trial-80 >log 2>&1; then exit 1; fi
test "$(<"$limit")" = 100
echo Charging > "$bat/status"
sed -e 's/^    true$/    echo 85 > "$limit"/' check > changed
if bash changed --trial-80 >log 2>&1; then exit 1; fi
test "$(<"$limit")" = 85
echo 'PASS BAT0 control experiment: no writes on Full, restore 100, preserve external 85'

# Read-only snapshot under the same isolated tree.
mkdir -p sys/module/asus_wmi/parameters sys/class/leds/asus::kbd_backlight
sed -e 's@=/sys/@=./sys/@g' "$project/keyboard/check-device.sh" > snapshot
if bash snapshot >log 2>&1; then exit 1; fi
echo Y > sys/module/asus_wmi/parameters/px13_charge
echo Y > sys/module/asus_wmi/parameters/px13_pwm
echo 255 > sys/class/leds/asus::kbd_backlight/max_brightness
echo factory > sys/class/leds/asus::kbd_backlight/px13_steps
bash snapshot > log
grep -qx 'charge_control_end_threshold=85' log
grep -qx 'px13_steps=factory' log
echo 'PASS post-boot snapshot'
