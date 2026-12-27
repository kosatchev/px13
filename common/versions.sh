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
    echo "px13-driver-rollback-$version-r5"
}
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
    driver=$(px13_version driver)
    keyboard=$(px13_version keyboard)
    grep -Fq "Depends: px13-driver (= $driver)," keyboard/packaging/control
    grep -Fq "\$version != $driver ]]" keyboard/rollback/rollback.sh
    grep -Fq "\"installed $keyboard\"" keyboard/rollback/rollback.sh
    echo 'PASS package, plugin, driver dependency and rollback versions'
fi
