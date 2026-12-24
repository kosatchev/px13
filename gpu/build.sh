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
cmake -S . -B build -G Ninja "${options[@]}"
if [[ ${1:-} == --release ]]; then
    cmake --build build --parallel 2 --target px13-gpud kcm_px13_gpu gpu-policies gpu-gui-test
    ctest --test-dir build -L release --no-tests=error --output-on-failure
else
    cmake --build build --parallel 2
    ctest --test-dir build --output-on-failure
fi
