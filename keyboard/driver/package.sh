#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
umask 022
export TMPDIR="$PWD/build/tmp" HOME="$PWD/build/home"
bash build.sh
bash check-abi.sh
name=px13-keyboard-driver-test
version=0.1.0
deb="${name}_${version}_amd64.deb"
stage=$(mktemp -d "$PWD/build/deb.XXXXXX")
root="$stage/root"
lib="usr/lib/$name/7.0.0-56-generic"
src="$root/usr/src/$name-$version"
doc="$root/usr/share/doc/$name"
mkdir -p "$root/DEBIAN" "$root/$lib" "$doc" "$src"/{upstream,patches} ../../dist
install -m 0644 build/module/asus-wmi.ko "$root/$lib/"
install -m 0644 upstream/{asus-wmi.c,asus-wmi.h,GPL-2.0} "$src/upstream/"
install -m 0644 patches/px13.patch "$src/patches/"
install -m 0644 README.md SECURITY.md "$doc/"
install -m 0644 upstream/GPL-2.0 "$doc/copyright"
install -m 0644 build.sh check-abi.sh package.sh test.c px13.h steps.h transaction.h \
    upstream.sha256 README.md SECURITY.md "$src/"
install -m 0755 export-steps "$src/"
cat > "$root/DEBIAN/control" <<CONTROL
Package: $name
Version: $version
Architecture: amd64
Section: kernel
Priority: optional
Maintainer: PX13 local build <px13@localhost>
Description: Experimental PX13 keyboard PWM module for 7.0.0-56-generic
 Inert test artifact with corresponding source. No automatic activation.
CONTROL
dpkg-deb --root-owner-group --build "$root" "$stage/$deb"
dpkg-deb -R "$stage/$deb" "$stage/check"
diff -r "$root" "$stage/check"
cmp "$stage/check/$lib/asus-wmi.ko" build/module/asus-wmi.ko
test -z "$(find "$stage/check" \( -type l -o -perm /6022 \) -print)"
cp "$stage/$deb" ../../dist/
(cd ../../dist && sha256sum "$deb" > "$deb.sha256" && sha256sum -c "$deb.sha256")
