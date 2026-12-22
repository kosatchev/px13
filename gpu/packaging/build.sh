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
install -m 0644 build/release/kcm_px13_gpu.so "$root/$plugin/"
install -m 0644 packaging/org.px13.GPU.conf "$root/usr/share/dbus-1/system.d/"
install -m 0644 packaging/px13-gpud.service "$root/usr/lib/systemd/system/"
install -m 0644 ../dial/src/settings-px13.desktop "$root/usr/share/px13-gpu/"
install -m 0644 README.md "$root/usr/share/doc/px13-gpu/"
install -m 0644 ../keyboard/driver/upstream/GPL-2.0 "$root/usr/share/doc/px13-gpu/copyright"
deb=px13-gpu_0.1.0_amd64.deb
dpkg-deb --root-owner-group --build "$root" "$stage/$deb"
dpkg-deb -R "$stage/$deb" "$stage/check"
diff -r "$root" "$stage/check"
bash tests/package.sh "$stage/check"
test -z "$(find "$stage/check" \( -type l -o -perm /6022 \) -print)"
grep -aFq '/usr/libexec/px13-gpud' "$root/$plugin/kcm_px13_gpu.so"
if grep -aFq 'gpu-local.conf' "$root/$plugin/kcm_px13_gpu.so"; then exit 1; fi
if grep -aFir 'python' "$root" >/dev/null; then exit 1; fi
if [[ -f ../dist/px13-keyboard_0.1.1_amd64.deb ]]; then
    dpkg-deb -x ../dist/px13-keyboard_0.1.1_amd64.deb "$stage/keyboard"
    (cd "$stage/keyboard" && find . -type f | sort) > "$stage/keyboard.list"
    (cd "$root" && find ./usr -type f | sort) > "$stage/gpu.list"
    comm -12 "$stage/keyboard.list" "$stage/gpu.list" > "$stage/conflicts"
    test ! -s "$stage/conflicts"
fi
cp "$stage/$deb" ../dist/
cp build/preview.png ../dist/px13-gpu-preview.png
(cd ../dist && sha256sum "$deb" > "$deb.sha256" && sha256sum -c "$deb.sha256")
