#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
px13_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
px13_version() {
    local version
    version=$(sed -n 's/^Version: //p' "$px13_root/$1/packaging/control") || return 1
    [[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9]+)?$ ]] || return 1
    echo "$version"
}
px13_rollback_name() {
    local version
    version=$(px13_version driver) || return 1
    echo "px13-driver-rollback-$version-r8"
}
# Local rebuilds write individual checksums. The release archive contains
# one manifest, whose other entries may no longer be present or up to date.
px13_verify_dist() (
    local file=$1 manifest=SHA256SUMS digest
    cd "$px13_root/dist" || exit 1
    if [[ -e $file.sha256 || -L $file.sha256 ]]; then
        manifest=$file.sha256
    fi
    digest=$(sha256sum -- "$file") || exit 1
    if ! awk -v file="$file" -v hash="${digest%% *}" '
        $2 == file || $2 == "*" file {
            count++
            valid = (NF == 2 && tolower($1) == hash)
        }
        END { exit !(count == 1 && valid) }
    ' "$manifest"; then
        echo "Expected one matching SHA-256 for $file in dist/$manifest" >&2
        exit 1
    fi
    echo "$file: OK"
)
if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    set -euo pipefail
    cd "$px13_root"
    for module in battery dial gpu keyboard; do
        version=$(px13_version "$module")
        if ! grep -Fq "project(px13$module VERSION $version " "$module/CMakeLists.txt" ||
           ! grep -Fq "\"Version\": \"$version\"" "$module/src/metadata.json"; then
            echo "Version mismatch for $module ($version)" >&2
            exit 1
        fi
    done
    notify=$(px13_version notify)
    grep -Fq "project(px13notify VERSION $notify " notify/CMakeLists.txt
    kernel=$(sed -n 's/^Depends: linux-image-\([^ ]*\) .*/\1/p' driver/packaging/control)
    bios=$(sed -n 's/.*DMI_BIOS_VERSION, "\([^"]*\)".*/\1/p' driver/firmware.h)
    test -n "$kernel" && test -n "$bios"
    grep -Fq "PX13_KERNEL=\"$kernel\"" notify/CMakeLists.txt
    grep -Fq "PX13_BIOS=\"$bios\"" notify/CMakeLists.txt
    driver=$(px13_version driver)
    keyboard=$(px13_version keyboard)
    grep -Fq "Depends: px13-driver (= $driver)," keyboard/packaging/control
    grep -Fq "\$version != $driver ]]" keyboard/rollback/rollback.sh
    grep -Fq "\"installed $keyboard\"" keyboard/rollback/rollback.sh
    echo 'PASS package, plugin, driver dependency and rollback versions'
fi
