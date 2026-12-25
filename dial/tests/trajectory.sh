#!/bin/bash
set -eo pipefail
cd "$(dirname "$0")/.."
source ../common/env.sh
work=$(mktemp -d "$PWD/build/trajectory.XXXXXX")
for file in dial.h dial.cpp; do git show "6ced2e1dd478:dial/src/$file" > "$work/$file"; done
qt="$SDK/include/x86_64-linux-gnu/qt6"
compare_dial() {
    local target=$1
    shift
    "$CXX" --sysroot="$SDK/.." -std=c++20 -fPIC -I"$qt" -I"$qt/QtCore" \
        -I"$SDK/include/KF6/KConfigCore" -I"$SDK/include/KF6/KConfig" \
        tests/trajectory.cpp "$@" -L"$LD_LIBRARY_PATH" -L/lib/x86_64-linux-gnu \
        -lKF6ConfigCore -lQt6Core -o "$work/$target"
    "$work/$target" > "$work/$target.txt"
}
compare_dial old -I"$work" "$work/dial.cpp"
compare_dial current -Isrc build/local/libdial.a
cmp "$work/old.txt" "$work/current.txt"
echo "Matched $(wc -l < "$work/current.txt") samples with 0.3.7"
