#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
k=7.0.0-56-generic
ko=build/module/asus-wmi.ko
stock=$(modinfo -k "$k" -n asus_wmi)
for field in vermagic name depends; do
    test "$(modinfo -F "$field" "$ko")" = "$(modinfo -F "$field" "$stock")"
done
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
