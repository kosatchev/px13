#!/bin/bash
set -eo pipefail
cd "$(dirname "$0")"
mkdir -p build/{home,tmp}
export TMPDIR="$PWD/build/tmp" HOME="$PWD/build/home"
options=()
if [[ -f ../keyboard/.sdk/env ]]; then
    source ../common/env.sh
    options=(-DCMAKE_PREFIX_PATH="$SDK" -DKF6CoreAddons_DIR="$SDK/.." -DKF6KCMUtils_DIR="$SDK/.." -DPX13_LOCAL_SDK=ON)
fi
export DBUS_SESSION_BUS_ADDRESS=disabled: DBUS_SYSTEM_BUS_ADDRESS=disabled:
cmake -S . -B build/local -G Ninja "${options[@]}"
cmake --build build/local --parallel 2
ctest --test-dir build/local --no-tests=error --output-on-failure
