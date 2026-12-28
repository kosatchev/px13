#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
umask 022
mkdir -p build/{home,tmp} ../dist
export HOME="$PWD/build/home" TMPDIR="$PWD/build/tmp"
source ../common/versions.sh
version=$(px13_version notify)
grep -Fq "project(px13notify VERSION $version " CMakeLists.txt
bash build.sh
stage=$(mktemp -d "$PWD/build/deb.XXXXXX")
root="$stage/root"
install -Dm 0644 packaging/control "$root/DEBIAN/control"
install -Dm 0755 build/px13-notify "$root/usr/libexec/px13-notify"
install -Dm 0644 packaging/px13-notify.desktop "$root/etc/xdg/autostart/px13-notify.desktop"
install -Dm 0644 packaging/org.px13.Notify.desktop "$root/usr/share/applications/org.px13.Notify.desktop"
install -Dm 0644 README.md "$root/usr/share/doc/px13-notify/README.md"
install -Dm 0644 ../driver/upstream/GPL-2.0 "$root/usr/share/doc/px13-notify/copyright"
deb="px13-notify_${version}_amd64.deb"
# A shared checkout's default ACL can override umask during staging.
find "$root" -type d -exec chmod go-w {} +
dpkg-deb --root-owner-group --build "$root" "$stage/$deb"
dpkg-deb -R "$stage/$deb" "$stage/check"
diff -r "$root" "$stage/check"
bash tests/package.sh "$stage/check"
cp "$stage/$deb" ../dist/
(cd ../dist && sha256sum "$deb" > "$deb.sha256" && sha256sum -c "$deb.sha256")
