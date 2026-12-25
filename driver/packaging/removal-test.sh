#!/bin/bash
set -euo pipefail
hook=$(realpath "$1")
work=$(mktemp -d "$TMPDIR/removal.XXXXXX")
cd "$work"
k=7.0.0-56-generic
base="./lib/modules/$k"
stock="$base/kernel/drivers/platform/x86/asus-wmi.ko.zst"
mkdir -p bin "$(dirname "$stock")"
printf 'test module\n' >reference
hash=$(sha256sum reference | cut -d' ' -f1)
sed -e 's@/lib/modules/@./lib/modules/@g' -e 's@depmod -a@./bin/depmod -a@g' \
    -e 's@modinfo -k@./bin/modinfo -k@g' -e 's@update-initramfs -u@./bin/update-initramfs -u@g' \
    -e "s/6c24be806c5aa51df6ed8a20d862ec79ee53ef0dd4341c94a2224a532312f1c5/$hash/g" "$hook" > postrm
for name in depmod modinfo update-initramfs; do
    cat > "bin/$name" <<'STUB'
#!/bin/sh
echo "$0" >> calls
case "$0" in
    */modinfo) cat choice ;;
    */update-initramfs) test ! -f fail-update ;;
    */depmod) test ! -f fail-index ;;
esac
STUB
    chmod 755 "bin/$name"
done
reject() {
    if sh postrm remove >log 2>&1 || grep -q 'reboot to return' log; then
        echo "Unexpected success during $1"; exit 1
    fi
}
echo "$stock" >choice
reject missing-stock
echo damaged > "$stock"
reject damaged-stock
test ! -e calls
cp reference "$stock"
touch fail-index
reject index-failure
mv fail-index tested-index
echo ./other >choice
reject wrong-selection
echo "$stock" >choice
touch fail-update
reject failed-initramfs
mv fail-update tested-update
sh postrm remove > log
grep -q 'reboot to return' log
mv "$base" removed
sh postrm disappear > log
if grep -q 'reboot to return' log; then exit 1; fi
echo 'PASS missing or damaged module, failed index/initramfs, wrong selection, kernel removed'
