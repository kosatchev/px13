#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
umask 022
mkdir -p build/{home,tmp} ../dist
export HOME="$PWD/build/home" TMPDIR="$PWD/build/tmp"
export XDG_CONFIG_HOME="$HOME/config" XDG_CACHE_HOME="$HOME/cache" XDG_RUNTIME_DIR="$TMPDIR/run"
export DBUS_SYSTEM_BUS_ADDRESS=disabled: DBUS_SESSION_BUS_ADDRESS=disabled:
readelf=../keyboard/.sdk/usr/bin/x86_64-linux-gnu-readelf
sdk_libs="$PWD/../keyboard/.sdk/usr/lib/x86_64-linux-gnu:$PWD/../driver/build/tools/usr/lib/x86_64-linux-gnu"
if LD_LIBRARY_PATH="$sdk_libs" "$readelf" --version >/dev/null 2>&1; then
    inspect_elf() { LD_LIBRARY_PATH="$sdk_libs" "$readelf" "$@"; }
elif readelf --version >/dev/null 2>&1; then
    inspect_elf() { readelf "$@"; }
else
    echo 'Missing working readelf. Check binutils and libctf-nobfd.so.0 in the local SDK.' >&2
    exit 1
fi
bash build.sh
stage=$(mktemp -d "$PWD/build/deb.XXXXXX")
root="$stage/root"
plugin=usr/lib/x86_64-linux-gnu/qt6/plugins/plasma/kcms/systemsettings_qwidgets
mkdir -p "$root"/{DEBIAN,etc/xdg/autostart,usr/libexec,usr/lib/systemd/system,usr/share/px13-dial,usr/share/doc/px13-dial,usr/share/systemsettings/categories} "$root/$plugin"
install -m 0644 packaging/{control,triggers} "$root/DEBIAN/"
for script in postinst prerm postrm; do
    sh -n "packaging/$script"
    install -m 0755 "packaging/$script" "$root/DEBIAN/"
done
install -m 0755 build/local/px13-dial-{session,worker,menu} "$root/usr/libexec/"
install -m 0644 build/local/plugins/plasma/kcms/systemsettings_qwidgets/kcm_px13_dial.so "$root/$plugin/"
install -m 0644 packaging/px13-dial{.socket,@.service} "$root/usr/lib/systemd/system/"
install -m 0644 packaging/px13-dial.desktop "$root/etc/xdg/autostart/"
install -m 0644 ../common/settings-px13.desktop "$root/usr/share/px13-dial/"
install -m 0644 src/active.js src/focus-only.js "$root/usr/share/px13-dial/"
install -m 0644 TESTING.md "$root/usr/share/doc/px13-dial/"
install -m 0644 ../driver/upstream/GPL-2.0 "$root/usr/share/doc/px13-dial/copyright"
version=$(sed -n 's/^Version: //p' packaging/control)
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9]+)?$ ]]
deb="px13-dial_${version}_amd64.deb"
# A shared checkout's default ACL can override umask during staging.
find "$root" -type d -exec chmod go-w {} +
dpkg-deb --root-owner-group --build "$root" "$stage/$deb"
dpkg-deb -R "$stage/$deb" "$stage/check"
diff -r "$root" "$stage/check"
bash tests/package.sh "$stage/check"
test -z "$(find "$stage/check" \( -type l -o -perm /6022 \) -print)"
for binary in "$root"/usr/libexec/* "$root/$plugin/kcm_px13_dial.so"; do
    if inspect_elf -d "$binary" | grep -E 'RPATH|RUNPATH'; then exit 1; fi
    if grep -aE 'python|/home/|--trial|fixture.sock' "$binary" >/dev/null; then exit 1; fi
    inspect_elf -d "$binary" | grep BIND_NOW
done
(cd "$root" && find ./usr ./etc -type f | LC_ALL=C sort) > "$stage/dial.list"
source ../common/versions.sh
for module in keyboard battery gpu driver; do
    package="../dist/px13-${module}_$(px13_version "$module")_amd64.deb"
    [[ -f "$package" ]] || continue
    sibling="$stage/$(basename "$package")"
    dpkg-deb -x "$package" "$sibling"
    (cd "$sibling" && find . -type f | LC_ALL=C sort) > "$sibling.list"
    LC_ALL=C comm -12 "$sibling.list" "$stage/dial.list" > "$stage/conflicts"
    test ! -s "$stage/conflicts"
    echo "PASS no collisions with $(basename "$package")"
done
cp "$stage/$deb" ../dist/
(cd ../dist && sha256sum "$deb" > "$deb.sha256" && sha256sum -c "$deb.sha256")
