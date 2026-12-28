#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
source common/versions.sh
mkdir -p build/tmp
px13_root=$(mktemp -d "$PWD/build/tmp/checksums.XXXXXXXX")
mkdir "$px13_root/dist"
cd "$px13_root/dist"

reject() {
    if px13_verify_dist "$1" > /dev/null 2>&1; then
        echo "Unexpected checksum success for $1 ($2)" >&2
        exit 1
    fi
}

driver=px13-driver_1.2.3_amd64.deb
kit=px13-driver-rollback-1.2.3-r8.tar.gz
echo driver > "$driver"
echo rollback > "$kit"
reject "$driver" 'no manifest'
sha256sum "$driver" "$kit" > SHA256SUMS
px13_verify_dist "$driver" > /dev/null
px13_verify_dist "$kit" > /dev/null
echo corrupt >> "$kit"
reject "$kit" 'corrupt rollback kit'
px13_verify_dist "$driver" > /dev/null
sha256sum --binary "$kit" > "$kit.sha256"
px13_verify_dist "$kit" > /dev/null
cp "$kit.sha256" "$driver.sha256"
reject "$driver" 'sidecar for another file, valid manifest'
mv "$driver.sha256" unrelated.sha256
sha256sum "$driver" >> SHA256SUMS
reject "$driver" 'duplicate entry'
sha256sum "$kit" > SHA256SUMS
reject "$driver" 'missing entry'
mv SHA256SUMS saved
px13_verify_dist "$kit" > /dev/null
echo 'PASS release manifest, local checksums and invalid inputs'
