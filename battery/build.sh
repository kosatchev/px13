#!/bin/bash
set -eo pipefail
cd "$(dirname "$0")"
mkdir -p build/{home,tmp}
options=()
if [[ -f ../keyboard/.sdk/env ]]; then
    source ../common/env.sh
    options=(-DCMAKE_PREFIX_PATH="$SDK" -DKF6CoreAddons_DIR="$PWD/../keyboard/.sdk" -DKF6KCMUtils_DIR="$PWD/../keyboard/.sdk")
fi
export TMPDIR="$PWD/build/tmp" HOME="$PWD/build/home"
export DBUS_SYSTEM_BUS_ADDRESS=disabled: DBUS_SESSION_BUS_ADDRESS=disabled:
cmake -S . -B build -G Ninja "${options[@]}"
cmake --build build --parallel 2
ctest --test-dir build --parallel 2 --no-tests=error --output-on-failure
