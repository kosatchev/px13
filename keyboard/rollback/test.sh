#!/bin/bash
set -euo pipefail
kit=$1
source ../../common/versions.sh
driver=$(px13_version driver)
keyboard=$(px13_version keyboard)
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
    -e 's|dpkg --remove|./purge --remove|' \
    -e 's|modinfo -k|modinfo -b "$PWD" -k|' \
    -e 's|depmod -a|depmod -b "$PWD" -a|' \
    -e 's|update-initramfs -u|./initramfs -u|' "$kit/rollback.sh" > fixture
cat > query <<'MOCK'
#!/bin/sh
if test "$3" = px13-keyboard; then
    if test -f ui; then cat ui; exit 0; fi
    echo "dpkg-query: no packages found matching px13-keyboard" >&2
    exit 1
fi
if test -f state; then cat state; exit 0; fi
echo 'dpkg-query: no packages found matching px13-driver' >&2
exit 1
MOCK
cat > purge <<'MOCK'
#!/bin/sh
set -eu
if test -f ui; then test "$*" = "--remove px13-keyboard px13-driver"; else test "$*" = "--remove px13-driver"; fi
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
echo "installed $keyboard" > ui
echo "installed $driver" > state
bash fixture --check
reject --repair-initramfs
reject --rollback --extra
echo "installed 0.2.0-2" > state
reject --rollback
echo "installed $driver" > state
echo changed >> "$stock"
reject --rollback
cp "$kit/asus-wmi.ko.zst" "$stock"
touch blocked
reject --rollback
mv blocked unblocked
echo "installed 0.2.11" > ui
reject --rollback
echo "installed $keyboard" > ui
test -f state && test -f "$override"
bash fixture --rollback
test -f purged && test -f removed
bash fixture --rollback
bash fixture --repair-initramfs
test -f repaired
mv ui absent
echo "installed $driver" > state
touch "$override"
bash fixture --rollback
test ! -f state
echo "PASS: dry run, refusal, failure, rollback, repeat, recovery"
