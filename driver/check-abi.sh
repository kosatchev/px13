#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
k=7.0.0-56-generic
ko=build/module/asus-wmi.ko
stock="/lib/modules/$k/kernel/drivers/platform/x86/asus-wmi.ko.zst"
echo "6c24be806c5aa51df6ed8a20d862ec79ee53ef0dd4341c94a2224a532312f1c5  $stock" | sha256sum -c -
for field in vermagic name; do
    test "$(modinfo -F "$field" "$ko")" = "$(modinfo -F "$field" "$stock")"
done
# Linking a second object can reorder the same module dependencies.
for module in "$ko" "$stock"; do
    modinfo -F depends "$module" | tr ',' '\n' | LC_ALL=C sort > "build/${module##*/}.depends"
done
diff -u build/asus-wmi.ko.zst.depends build/asus-wmi.ko.depends
modprobe --show-exports "$stock" > build/stock.exports
modprobe --show-exports "$ko" > build/test.exports
test -s build/stock.exports
diff -u build/stock.exports build/test.exports
modprobe --show-modversions "$ko" > build/imports
awk 'NR==FNR { crc[$2]=$1; next }
     crc[$2]!=$1 { print "Mismatch", $2; bad=1 }
     { n++ }
     END { if (!n || bad) exit 1; print "Verified imports", n }' \
    "/usr/src/linux-headers-$k/Module.symvers" build/imports
echo "Verified exports $(wc -l < build/test.exports)"
for flag in px13_charge px13_pwm; do
    modinfo -p "$ko" | grep -q "^$flag:"
done
