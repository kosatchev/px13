#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")"
ulimit -c 0
export DBUS_SYSTEM_BUS_ADDRESS=disabled: DBUS_SESSION_BUS_ADDRESS=disabled:
bash common/versions.sh
bash benchmarks/test.sh
bash driver/package.sh
bash keyboard/packaging/build.sh
bash keyboard/rollback/build.sh
bash battery/packaging/build.sh
bash dial/packaging/build.sh
bash gpu/build.sh
bash gpu/packaging/build.sh
PX13_REQUIRE_ALL=1 bash keyboard/tests/integration.sh
