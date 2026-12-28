#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
umask 022
export TMPDIR="$PWD/build/tmp" HOME="$PWD/build/home"
mkdir -p "$TMPDIR" "$HOME" ../dist
bash build.sh package
bash check-abi.sh
name=px13-driver
version=$(sed -n 's/^Version: //p' packaging/control)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9]+)?$ ]]
if grep -aFq '/home/' build/module/asus-wmi.ko; then echo 'Private path in module' >&2; exit 1; fi
deb="${name}_${version}_amd64.deb"
stage=$(mktemp -d "$PWD/build/deb.XXXXXX")
root="$stage/root"
lib=lib/modules/7.0.0-56-generic/updates/px13
src="$root/usr/src/$name-$version"
doc="$root/usr/share/doc/$name"
mkdir -p "$root/DEBIAN" "$root/$lib" "$doc" "$src"/{upstream,patches,packaging}
install -m 0644 packaging/control "$root/DEBIAN/"
install -m 0755 packaging/{preinst,postinst,postrm} "$root/DEBIAN/"
install -m 0644 build/module/asus-wmi.ko "$root/$lib/"
install -m 0644 upstream/{asus-wmi.c,asus-wmi.h,GPL-2.0} "$src/upstream/"
install -m 0644 patches/px13.patch "$src/patches/"
install -m 0644 README.md SECURITY.md "$doc/"
install -m 0644 upstream/GPL-2.0 "$doc/copyright"
install -m 0644 build.sh check-abi.sh package.sh test*.c power-state.c *.h upstream.sha256 README.md SECURITY.md "$src/"
install -m 0644 packaging/{control,preinst,postinst,postrm,test.sh,removal-test.sh} "$src/packaging/"
# A shared checkout's default ACL can override umask during staging.
find "$root" -type d -exec chmod go-w {} +
dpkg-deb --root-owner-group --build "$root" "$stage/$deb"
dpkg-deb -R "$stage/$deb" "$stage/check"
diff -r "$root" "$stage/check"
test -z "$(find "$stage/check" \( -type l -o -perm /6022 \) -print)"
bash packaging/removal-test.sh "$stage/check/DEBIAN/postrm"
bash packaging/test.sh "$stage/check"
cp "$stage/$deb" ../dist/
(cd ../dist && sha256sum "$deb" > "$deb.sha256" && sha256sum -c "$deb.sha256")
