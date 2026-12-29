#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the private toolchain against the runtime libraries of KDE neon amd64.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD
[[ $(dpkg --print-architecture) == amd64 ]] || { echo 'Expected amd64' >&2; exit 1; }
targets=(keyboard/.sdk gpu/build/sys dial/build/layer driver/build/tools)
for dir in "${targets[@]}"; do
    if [[ -e $dir || -L $dir ]]; then
        echo "Existing $dir left intact. Prepare the SDK in a clean source tree." >&2
        exit 1
    fi
done

mkdir -p build/sdk/debs
work=$(mktemp -d "$root/build/sdk/stage.XXXXXXXX")
export HOME="$work/home" TMPDIR="$work/tmp" XDG_CACHE_HOME="$work/cache"
mkdir -p "$HOME" "$TMPDIR" "$XDG_CACHE_HOME"
packages=(
    cmake cmake-data ninja-build make libjsoncpp25 librhash0 libuv1t64
    binutils binutils-common binutils-x86-64-linux-gnu libbinutils
    libctf0 libctf-nobfd0 libsframe1 libjansson4
    gcc-13-base gcc-13-x86-64-linux-gnu g++-13-x86-64-linux-gnu cpp-13-x86-64-linux-gnu
    libgcc-13-dev libstdc++-13-dev libc6-dev linux-libc-dev libisl23 libmpc3
    qt6-base-dev qt6-base-dev-tools kf6-kconfig-dev kf6-kcoreaddons-dev kf6-kcmutils-dev
    libgl-dev libglx-dev libopengl-dev libwayland-dev libxkbcommon-dev
    libevdev-dev libsystemd-dev liblayershellqtinterface-dev
)
(
    cd build/sdk/debs
    apt-get -o Dir::Cache="$XDG_CACHE_HOME" -o Dir::Cache::pkgcache= \
        -o Dir::Cache::srcpkgcache= -o Dir::Log="$work" download "${packages[@]}"
    for pkg in "${packages[@]}"; do
        files=("${pkg}_"*.deb)
        if [[ ${#files[@]} != 1 || ! -f ${files[0]} ]]; then
            echo "Expected one DEB for $pkg in build/sdk/debs" >&2
            exit 1
        fi
        case "$pkg" in
            libsystemd-dev) dir=gpu/build/sys ;;
            liblayershellqtinterface-dev) dir=dial/build/layer ;;
            libctf-nobfd0|make) dir=driver/build/tools ;;
            *) dir=keyboard/.sdk ;;
        esac
        mkdir -p "$work/$dir"
        dpkg-deb -x "${files[0]}" "$work/$dir"
    done
)

sdk="$work/keyboard/.sdk"
# Resolve the development symlinks and Qt's versioned CMake imports.
lib=usr/lib/x86_64-linux-gnu
for path in /"$lib"/{libQt6*,libKF6*,libGL*,libOpenGL,libstdc++,libevdev,libxkbcommon,libwayland-*}.so.* \
            /"$lib"/libproxy/libpxbackend-1.0.so; do
    [[ -f $path ]] || continue
    ln -s "$path" "$sdk/$lib/"
done
ln -s /lib "$sdk/lib"
ln -s /lib64 "$sdk/lib64"
for file in libQt6{Core,Widgets,DBus}.so libKF6{CoreAddons,KCMUtils,KCMUtilsCore,ConfigCore}.so libevdev.so; do
    [[ -f $sdk/$lib/$file ]] || { echo "Missing desktop runtime for $file" >&2; exit 1; }
done

# Only the Widgets KCM interfaces are used. Avoid pulling in QML development targets.
cat > "$sdk/KF6CoreAddonsConfig.cmake" <<'CMAKE'
add_library(KF6::CoreAddons INTERFACE IMPORTED)
target_include_directories(KF6::CoreAddons INTERFACE "$ENV{SDK}/include/KF6/KCoreAddons" "$ENV{SDK}/include/KF6")
target_link_libraries(KF6::CoreAddons INTERFACE KF6CoreAddons)
CMAKE
cat > "$sdk/KF6KCMUtilsConfig.cmake" <<'CMAKE'
add_library(KF6::KCMUtils INTERFACE IMPORTED)
target_include_directories(KF6::KCMUtils INTERFACE "$ENV{SDK}/include/KF6/KCMUtils" "$ENV{SDK}/include/KF6/KCMUtilsCore")
target_link_libraries(KF6::KCMUtils INTERFACE KF6KCMUtils KF6KCMUtilsCore)
CMAKE
echo 'source ../common/env.sh' > "$sdk/env"
export LD_LIBRARY_PATH="$sdk/$lib:$work/driver/build/tools/$lib"
"$sdk/usr/bin/cmake" --version
"$sdk/usr/bin/x86_64-linux-gnu-g++-13" --version
"$sdk/usr/bin/x86_64-linux-gnu-readelf" --version
for dir in "${targets[@]}"; do
    mkdir -p "$(dirname "$dir")"
    mv -T "$work/$dir" "$dir"
done
echo 'SDK ready. Run bash test.sh from the project root.'
