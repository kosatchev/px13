#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
umask 022
mkdir -p build/{home,tmp} ../dist
export HOME="$PWD/build/home" TMPDIR="$PWD/build/tmp"
bash driver/build.sh package
bash driver/check-abi.sh
(
    flags=()
    options=()
    if [[ -f .sdk/env ]]; then
        source .sdk/env
        flags=(--sysroot="$PWD/.sdk" -L"$SDK/lib/x86_64-linux-gnu" -L/lib/x86_64-linux-gnu)
        options=(-DCMAKE_PREFIX_PATH="$SDK" -DKF6CoreAddons_DIR="$PWD/.sdk" -DKF6KCMUtils_DIR="$PWD/.sdk")
    fi
    cmake -S . -B build -G Ninja "${options[@]}"
    cmake --build build --parallel 2 --target kcm_px13_system kcm_px13_mock keyboard-test
    ctest --test-dir build --output-on-failure
    cc=(x86_64-linux-gnu-gcc-13 "${flags[@]}" -Wall -Wextra -Werror -O2 -D_FORTIFY_SOURCE=3
        -fstack-protector-strong -fPIE -pie -Wl,-z,relro,-z,now src/control.c)
    "${cc[@]}" -o build/px13-keyboard-control
    "${cc[@]}" -DMOCK_DEVICE -o build/control-mock
    bash tests/control.sh
    QT_QPA_PLATFORM=offscreen build/keyboard-test "$PWD/build/kcm_px13_mock.so" --mock
)
name=px13-keyboard
version=0.1.1
k=7.0.0-56-generic
stage=$(mktemp -d "$PWD/build/deb.XXXXXX")
root="$stage/root"
lib="lib/modules/$k/updates/px13"
plugins="usr/lib/x86_64-linux-gnu/qt6/plugins/plasma/kcms/systemsettings_qwidgets"
doc="$root/usr/share/doc/$name"
src="$root/usr/src/$name-$version"
mkdir -p "$root"/{DEBIAN,var/lib/px13-keyboard,usr/libexec,usr/lib/udev/rules.d,usr/share/systemsettings/categories} \
    "$root/$lib" "$root/$plugins" "$doc" "$src"/{driver/{upstream,patches},src,tests,packaging}
install -m 0644 packaging/control "$root/DEBIAN/"
install -m 0755 packaging/{preinst,postinst,postrm} "$root/DEBIAN/"
install -m 0644 driver/build/module/asus-wmi.ko "$root/$lib/"
install -m 0644 build/release/kcm_px13_keyboard.so "$root/$plugins/"
category=../dial/src/settings-px13.desktop
if [[ -f settings-px13.desktop ]]; then category=settings-px13.desktop; fi
install -m 0644 "$category" "$root/usr/share/systemsettings/categories/"
install -m 0755 build/px13-keyboard-control "$root/usr/libexec/"
install -m 0644 packaging/85-px13-keyboard.rules "$root/usr/lib/udev/rules.d/"
install -m 0644 packaging/README.md "$doc/"
install -m 0644 driver/upstream/GPL-2.0 "$doc/copyright"
install -m 0644 driver/upstream/{asus-wmi.c,asus-wmi.h,GPL-2.0} "$src/driver/upstream/"
install -m 0644 driver/patches/px13.patch "$src/driver/patches/"
install -m 0644 driver/{build.sh,check-abi.sh,test.c,test-charge.c,charge.h,battery.h,firmware.h,px13.h,steps.h,transaction.h,upstream.sha256} "$src/driver/"
install -m 0644 src/{module.cpp,trial.h,control.c,metadata.json} "$src/src/"
install -m 0644 tests/{control.sh,test.cpp,package.sh} "$src/tests/"
install -m 0644 packaging/{control,preinst,postinst,postrm,85-px13-keyboard.rules,build.sh,README.md} "$src/packaging/"
install -m 0644 CMakeLists.txt "$src/"
install -m 0644 "$category" "$src/"
deb="${name}_${version}_amd64.deb"
dpkg-deb --root-owner-group --build "$root" "$stage/$deb"
dpkg-deb -R "$stage/$deb" "$stage/check"
diff -r "$root" "$stage/check"
test -z "$(find "$stage/check" \( -type l -o -perm /6022 \) -print)"
bash tests/package.sh "$stage/check"
cp "$stage/$deb" ../dist/
(cd ../dist && sha256sum "$deb" > "$deb.sha256" && sha256sum -c "$deb.sha256")
