#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")"
ulimit -c 0
export DBUS_SYSTEM_BUS_ADDRESS=disabled: DBUS_SESSION_BUS_ADDRESS=disabled:
case "${1:-}" in
    "") ;;
    --apps)
        # Reuse the verified driver without reading kernel headers or a
        # system copy of asus-wmi. The rollback kit verifies the stock hash.
        source common/versions.sh
        driver="px13-driver_$(px13_version driver)_amd64.deb"
        (cd dist && sha256sum -c "$driver.sha256")
        test "$(dpkg-deb -f "dist/$driver" Package)" = px13-driver
        test "$(dpkg-deb -f "dist/$driver" Version)" = "$(px13_version driver)"
        test "$(dpkg-deb -f "dist/$driver" Architecture)" = amd64
        rollback="$(px13_rollback_name).tar.gz"
        test -s "dist/$rollback" || {
            echo 'Missing local stock module archive for rollback' >&2
            exit 1
        }
        ;;
    *) echo 'Usage: bash build-release.sh [--apps]' >&2; exit 2 ;;
esac
# Check all four pages and the notifier before creating the first DEB. Each standalone
# packager repeats its own suite against the binaries it actually ships.
bash test.sh
if [[ ${1:-} != --apps ]]; then bash driver/package.sh; fi
bash keyboard/packaging/build.sh
bash keyboard/rollback/build.sh
bash battery/packaging/build.sh
bash dial/packaging/build.sh
bash gpu/packaging/build.sh
bash notify/packaging/build.sh
PX13_REQUIRE_ALL=1 bash keyboard/tests/integration.sh
