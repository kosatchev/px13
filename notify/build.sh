#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eo pipefail
cd "$(dirname "$0")"
mkdir -p build/{home,tmp}
options=()
if [[ -f ../keyboard/.sdk/env ]]; then
    source ../common/env.sh
    options=(-DCMAKE_PREFIX_PATH="$SDK")
fi
export TMPDIR="$PWD/build/tmp" HOME="$PWD/build/home"
export DBUS_SYSTEM_BUS_ADDRESS=disabled: DBUS_SESSION_BUS_ADDRESS=disabled: QT_QPA_PLATFORM=offscreen
cmake -S . -B build -G Ninja "${options[@]}"
cmake --build build --parallel 2
ctest --test-dir build --no-tests=error --output-on-failure
