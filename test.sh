#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")"
ulimit -c 0
export DBUS_SYSTEM_BUS_ADDRESS=disabled: DBUS_SESSION_BUS_ADDRESS=disabled:
export QT_QPA_PLATFORM=offscreen
export HOME="$PWD/build/home" TMPDIR="$PWD/build/tmp"
mkdir -p "$HOME" "$TMPDIR"
bash common/versions.sh
bash tools/test-checksums.sh
bash benchmarks/test.sh
bash gpu/build.sh
bash keyboard/packaging/build.sh --check
bash dial/build.sh
bash battery/build.sh
bash notify/build.sh
echo 'PASS all PX13 application tests'
