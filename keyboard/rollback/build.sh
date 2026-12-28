#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
umask 022
mkdir -p ../build/tmp ../../dist
export TMPDIR="$PWD/../build/tmp"
stage=$(mktemp -d "$TMPDIR/kit.XXXXXX")
source ../../common/versions.sh
name=$(px13_rollback_name)
mkdir "$stage/$name"
cp README.md rollback.sh "$stage/$name/"
if [[ -f ../../dist/$name.tar.gz ]]; then
    (cd ../../dist && sha256sum -c "$name.tar.gz.sha256")
    tar -xOzf "../../dist/$name.tar.gz" "$name/asus-wmi.ko.zst" > "$stage/$name/asus-wmi.ko.zst"
else
    cp /lib/modules/7.0.0-56-generic/kernel/drivers/platform/x86/asus-wmi.ko.zst "$stage/$name/"
fi
cp ../../driver/upstream/GPL-2.0 "$stage/$name/"
(
    cd "$stage/$name"
    echo "6c24be806c5aa51df6ed8a20d862ec79ee53ef0dd4341c94a2224a532312f1c5  asus-wmi.ko.zst" | sha256sum -c -
    sha256sum README.md rollback.sh asus-wmi.ko.zst GPL-2.0 > SHA256SUMS
)
tar -C "$stage" -czf "$stage/$name.tar.gz" "$name"
mkdir "$stage/check"
tar -C "$stage/check" -xzf "$stage/$name.tar.gz"
(cd "$stage/check/$name" && sha256sum -c SHA256SUMS && bash -n rollback.sh)
bash test.sh "$stage/check/$name"
cp "$stage/$name.tar.gz" ../../dist/
(cd ../../dist && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256" && sha256sum -c "$name.tar.gz.sha256")
