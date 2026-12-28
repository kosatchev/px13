#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
umask 022
mkdir -p build/{home,tmp} ../dist
export HOME="$PWD/build/home" TMPDIR="$PWD/build/tmp"
bash build.sh
stage=$(mktemp -d "$PWD/build/deb.XXXXXX")
root="$stage/root"
plugin=usr/lib/x86_64-linux-gnu/qt6/plugins/plasma/kcms/systemsettings_qwidgets
mkdir -p "$root"/{DEBIAN,usr/libexec,usr/lib/systemd/system,usr/share/dbus-1/system.d,usr/share/px13-gpu,usr/share/doc/px13-gpu,usr/share/systemsettings/categories} "$root/$plugin"
install -m 0644 packaging/{control,triggers} "$root/DEBIAN/"
for script in postinst prerm postrm; do
    sh -n "packaging/$script"
    install -m 0755 "packaging/$script" "$root/DEBIAN/"
done
install -m 0755 build/px13-gpud "$root/usr/libexec/"
install -m 0644 build/plugins/plasma/kcms/systemsettings_qwidgets/kcm_px13_gpu.so "$root/$plugin/"
install -m 0644 packaging/org.px13.GPU.conf "$root/usr/share/dbus-1/system.d/"
install -Dm 0644 packaging/org.px13.gpu.policy "$root/usr/share/polkit-1/actions/org.px13.gpu.policy"
install -m 0644 packaging/px13-gpud.service "$root/usr/lib/systemd/system/"
install -m 0644 ../common/settings-px13.desktop "$root/usr/share/px13-gpu/"
install -m 0644 README.md TESTING.md "$root/usr/share/doc/px13-gpu/"
install -m 0644 ../driver/upstream/GPL-2.0 "$root/usr/share/doc/px13-gpu/copyright"
version=$(sed -n 's/^Version: //p' packaging/control)
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9]+)?$ ]]
deb="px13-gpu_${version}_amd64.deb"
# A shared checkout's default ACL can override umask during staging.
find "$root" -type d -exec chmod go-w {} +
dpkg-deb --root-owner-group --build "$root" "$stage/$deb"
dpkg-deb -R "$stage/$deb" "$stage/check"
diff -r "$root" "$stage/check"
bash tests/package.sh "$stage/check"
test -z "$(find "$stage/check" \( -type l -o -perm /6022 \) -print)"
grep -aFq '/usr/libexec/px13-gpud' "$root/$plugin/kcm_px13_gpu.so"
grep -aFq '/usr/bin/pkexec' "$root/$plugin/kcm_px13_gpu.so"
if grep -aEq "gpu-local.conf|mockPower|mockProfile|test-config|skip-write" "$root/$plugin/kcm_px13_gpu.so"; then exit 1; fi
if grep -aFir 'python' "$root" >/dev/null; then exit 1; fi
(cd "$root" && find ./usr -type f | sort) > "$stage/gpu.list"
if grep -aFq '/home/' "$root/usr/libexec/px13-gpud"; then echo 'Private path in gpud' >&2; exit 1; fi
source ../common/versions.sh
for sibling in keyboard battery dial driver; do
    package="../dist/px13-${sibling}_$(px13_version "$sibling")_amd64.deb"
    [[ -f "$package" ]] || continue
    dpkg-deb -x "$package" "$stage/$sibling"
    (cd "$stage/$sibling" && find . -type f | sort) > "$stage/$sibling.list"
    comm -12 "$stage/$sibling.list" "$stage/gpu.list" > "$stage/conflicts"
    test ! -s "$stage/conflicts"
    echo "PASS no file collisions with px13-$sibling"
done
cp "$stage/$deb" ../dist/
(cd ../dist && sha256sum "$deb" > "$deb.sha256" && sha256sum -c "$deb.sha256")
