#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
driver=../driver
if [[ -d driver ]]; then driver=driver; fi
umask 022
mkdir -p build/{home,tmp}
export HOME="$PWD/build/home" TMPDIR="$PWD/build/tmp"
export DBUS_SESSION_BUS_ADDRESS=disabled: DBUS_SYSTEM_BUS_ADDRESS=disabled:
export XDG_CACHE_HOME="$HOME/cache" XDG_CONFIG_HOME="$HOME/config" XDG_DATA_HOME="$HOME/share" XDG_RUNTIME_DIR="$TMPDIR/run"
mkdir -p -m 700 "$XDG_RUNTIME_DIR"
(
    flags=()
    options=()
    if [[ -f .sdk/env ]]; then
        source .sdk/env
        export CC="$SDK/bin/x86_64-linux-gnu-gcc-13" CFLAGS="--sysroot=$PWD/.sdk"
        flags=(--sysroot="$PWD/.sdk" -L"$SDK/lib/x86_64-linux-gnu" -L/lib/x86_64-linux-gnu)
        options=(-DCMAKE_PREFIX_PATH="$SDK" -DKF6CoreAddons_DIR="$PWD/.sdk" -DKF6KCMUtils_DIR="$PWD/.sdk")
    fi
    cmake -S . -B build -G Ninja "${options[@]}"
    cmake --build build --parallel 2 --target kcm_px13_system kcm_px13_mock keyboard-test journal-editors
    ctest --test-dir build --no-tests=error --output-on-failure
    cc=(x86_64-linux-gnu-gcc-13 -I"$driver" "${flags[@]}" -Wall -Wextra -Werror -O2 -D_FORTIFY_SOURCE=3
        -fstack-protector-strong -fPIE -pie -Wl,-z,relro,-z,now src/control.c)
    "${cc[@]}" -o build/px13-keyboard-control
)
if [[ ${1:-} == --check ]]; then exit 0; fi
mkdir -p ../dist
name=px13-keyboard
version=$(sed -n 's/^Version: //p' packaging/control)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9]+)?$ ]]
stage=$(mktemp -d "$PWD/build/deb.XXXXXX")
root="$stage/root"
plugins="usr/lib/x86_64-linux-gnu/qt6/plugins/plasma/kcms/systemsettings_qwidgets"
doc="$root/usr/share/doc/$name"
src="$root/usr/src/$name-$version"
mkdir -p "$root"/{DEBIAN,var/lib/px13-keyboard,usr/libexec,usr/lib/udev/rules.d,usr/share/systemsettings/categories} \
    "$root/$plugins" "$doc" "$src"/{driver/upstream,src,tests,packaging}
install -m 0644 packaging/control "$root/DEBIAN/"
install -m 0755 packaging/{postinst,postrm} "$root/DEBIAN/"
install -m 0644 build/release/kcm_px13_keyboard.so "$root/$plugins/"
category=../common/settings-px13.desktop
if [[ -f settings-px13.desktop ]]; then category=settings-px13.desktop; fi
install -m 0644 "$category" "$root/usr/share/systemsettings/categories/"
install -m 0755 build/px13-keyboard-control "$root/usr/libexec/"
install -m 0644 packaging/85-px13-keyboard.rules "$root/usr/lib/udev/rules.d/"
install -m 0644 packaging/README.md "$doc/"
install -m 0644 "$driver"/upstream/GPL-2.0 "$doc/copyright"
install -m 0644 "$driver"/upstream/GPL-2.0 "$src/driver/upstream/"
install -m 0644 "$driver"/steps.h "$src/driver/"
install -m 0644 src/{module.cpp,trial.h,profile.h,control.c,metadata.json} "$src/src/"
install -m 0644 tests/{control.sh,test.cpp,package.sh} "$src/tests/"
install -m 0644 packaging/{control,postinst,postrm,85-px13-keyboard.rules,build.sh,README.md} "$src/packaging/"
common=../common
if [[ -f common/Journal.cmake ]]; then common=common; fi
mkdir -p "$src/common"
install -m 0644 "$common"/{Journal.cmake,LogMarker.h,JournalEvents.h,JournalPanel.h,JournalEditors.cpp,SettingsModule.h,PercentEditor.h} "$src/common/"
install -m 0644 CMakeLists.txt "$src/"
install -m 0644 "$category" "$src/"
deb="${name}_${version}_amd64.deb"
# A shared checkout's default ACL can override umask during staging.
find "$root" -type d -exec chmod go-w {} +
dpkg-deb --root-owner-group --build "$root" "$stage/$deb"
dpkg-deb -R "$stage/$deb" "$stage/check"
diff -r "$root" "$stage/check"
test -z "$(find "$stage/check" \( -type l -o -perm /6022 \) -print)"
bash tests/package.sh "$stage/check"
cp "$stage/$deb" ../dist/
(cd ../dist && sha256sum "$deb" > "$deb.sha256" && sha256sum -c "$deb.sha256")
