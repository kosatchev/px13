#!/bin/bash
set -euo pipefail
root=$1
k=7.0.0-56-generic
work=$(mktemp -d "$TMPDIR/lifecycle.XXXXXX")
stock="kernel/drivers/platform/x86/asus-wmi.ko.zst"
override="updates/px13/asus-wmi.ko"
grep -aq "px13_charge_ec" "$root/lib/modules/$k/$override"
for script in preinst postinst postrm; do sh -n "$root/DEBIAN/$script"; done
# Use kmod with a private root only. No maintainer script runs against the host.
base="$work/lib/modules/$k"
mkdir -p "$base/kernel/drivers/platform/x86" "$base/updates/px13"
cp "/lib/modules/$k/$stock" "$base/$stock"
touch "$base"/modules.{order,builtin,builtin.modinfo}
select_module() {
    depmod -b "$work" -a "$k"
    test "$(modinfo -b "$work" -k "$k" -n asus_wmi)" = "$base/$1"
}
select_module "$stock"
for action in install upgrade; do
    cp "$root/lib/modules/$k/$override" "$base/$override"
    select_module "$override"
    modinfo -b "$work" -k "$k" -p asus_wmi | grep -q '^px13_pwm:'
done
mv "$base/$override" "$work/removed.ko"
select_module "$stock"
echo "PASS: local depmod install, upgrade, removal and stock module selection"

# Exercise the installer checks with fixture DMI, DSDT and EFI variables.
fw="$work/sys/firmware"
dmi="$work/sys/class/dmi/id"
mkdir -p "$dmi" "$fw/acpi/tables" "$fw/efi/efivars" "$work/sys/kernel/security" \
    "$work/sys/module/module/parameters" "$work/bin"
echo ASUS > "$dmi/sys_vendor"
echo "ProArt PX13 HN7306EA" > "$dmi/product_name"
echo HN7306EA > "$dmi/board_name"
echo HN7306EA.310 > "$dmi/bios_version"
echo N > "$work/sys/module/module/parameters/sig_enforce"
echo '[none] integrity confidentiality' > "$work/sys/kernel/security/lockdown"
echo fixture > "$fw/acpi/tables/DSDT"
hash=$(sha256sum "$fw/acpi/tables/DSDT" | cut -d' ' -f1)
sb="$fw/efi/efivars/SecureBoot-8be4df61-93ca-11d2-aa0d-00e098032b8c"
printf '\0\0\0\0\0' > "$sb"
sed -e "s@/sys/@$work/sys/@g" -e "s@^base=/lib@base=$work/lib@" -e "s/5db5f363a778f62f3aaa9825c13f28f08f3157a71aab04b21dbbe4bf28e4afb8/$hash/" \
    "$root/DEBIAN/preinst" > "$work/preinst"
printf '#!/bin/sh\necho "%s"\n' "$k" > "$work/bin/uname"
printf '#!/bin/sh\necho "%s"\n' "$base/$stock" > "$work/bin/modinfo"
chmod +x "$work/bin/"*
export PATH="$work/bin:$PATH"
sh "$work/preinst" install
version=$(sed -n 's/^Version: //p' "$root/DEBIAN/control")
test -s "$root/usr/src/px13-driver-$version/battery.h"
reject_install() {
    if sh "$work/preinst" install > "$work/failure" 2>&1; then exit 1; fi
    grep -q "$1" "$work/failure"
}
touch "$base/$override"
reject_install "unexpected existing override"
mv "$base/$override" "$work/stale"
cp "$base/$stock" "$work/good"
echo changed > "$base/$stock"
reject_install "stock module mismatch"
cp "$work/good" "$base/$stock"
printf '\0\0\0\0\1' > "$sb"
reject_install 'Secure Boot'
printf '\0\0\0\0\0' > "$sb"
echo Y > "$work/sys/module/module/parameters/sig_enforce"
reject_install 'unsigned module'
echo N > "$work/sys/module/module/parameters/sig_enforce"
echo changed > "$fw/acpi/tables/DSDT"
reject_install 'DSDT mismatch'
echo HN7306EA.311 > "$dmi/bios_version"
reject_install 'unsupported hardware'
echo "PASS: installer accepts matching fixture, rejects Secure Boot, signature enforcement, DSDT and BIOS mismatch"
