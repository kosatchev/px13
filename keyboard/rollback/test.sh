#!/bin/bash
set -euo pipefail
kit=$1
work=$(mktemp -d "$TMPDIR/rollback.XXXXXX")
cd "$work"
k=7.0.0-56-generic
base="$work/lib/modules/$k"
stock="$base/kernel/drivers/platform/x86/asus-wmi.ko.zst"
override="$base/updates/px13/asus-wmi.ko"
mkdir -p "$(dirname "$stock")" "$(dirname "$override")"
cp "$kit/asus-wmi.ko.zst" "$stock"
touch "$base"/modules.{order,builtin,builtin.modinfo}
depmod -b "$work" -a "$k"
# Substitute system paths and every mutating tool before running any test.
sed -e 's|^base=/lib|base=$PWD/lib|' \
    -e 's|/sys/module/|./sys/module/|' \
    -e 's|(( EUID == 0 ))|true|' \
    -e 's|dpkg-query -W|./query -W|' \
    -e 's|dpkg --purge|./purge --purge|' \
    -e 's|modinfo -k|modinfo -b "$PWD" -k|' \
    -e 's|depmod -a|depmod -b "$PWD" -a|' \
    -e 's|update-initramfs -u|./initramfs -u|' "$kit/rollback.sh" > fixture
cat > query <<'MOCK'
#!/bin/sh
if test -f state; then cat state; exit 0; fi
echo 'dpkg-query: no packages found matching px13-keyboard' >&2
exit 1
MOCK
cat > purge <<'MOCK'
#!/bin/sh
set -eu
test "$*" = '--purge px13-keyboard'
test ! -e blocked
mv state purged
mv lib/modules/7.0.0-56-generic/updates/px13/asus-wmi.ko removed
depmod -b "$PWD" -a 7.0.0-56-generic
MOCK
cat > initramfs <<'MOCK'
#!/bin/sh
test "$*" = '-u -k 7.0.0-56-generic' && touch repaired
MOCK
chmod +x query purge initramfs
reject() { if bash fixture "$@" >log 2>&1; then exit 1; fi; }
bash fixture --check
bash fixture --rollback
touch "$override"
echo "installed 0.1.1" > state
bash fixture --check
reject --repair-initramfs
reject --rollback --extra
echo "installed 0.2.0" > state
reject --rollback
echo "installed 0.1.1" > state
echo changed >> "$stock"
reject --rollback
cp "$kit/asus-wmi.ko.zst" "$stock"
touch blocked
reject --rollback
mv blocked unblocked
test -f state && test -f "$override"
bash fixture --rollback
test -f purged && test -f removed
bash fixture --rollback
bash fixture --repair-initramfs
test -f repaired
echo "PASS: dry run, refusal, failure, rollback, repeat, recovery"
