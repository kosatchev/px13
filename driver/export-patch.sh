#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Export the packaged, out-of-tree module as a single Git patch.
set -euo pipefail
cd "$(dirname "$0")"
export LC_ALL=C HOME="$PWD/build/home" TMPDIR="$PWD/build/tmp"
mkdir -p "$HOME" "$TMPDIR" ../dist
sha256sum -c upstream.sha256
version=$(sed -n 's/^Version: //p' packaging/control)
kernel=$(sed -n 's/^Depends: linux-image-\([^ ]*\) .*/\1/p' packaging/control)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9]+)?$ && $kernel == 7.0.0-56-generic ]]
name="px13-driver_${version}_${kernel}.patch"
src=$PWD
stage=$(mktemp -d "$TMPDIR/export.XXXXXXXX")

# Use a private index and object database. No commits or changes to the
# developer's checkout, even if it contains unrelated staged changes.
(
    unset GIT_INDEX_FILE GIT_OBJECT_DIRECTORY GIT_COMMON_DIR
    export GIT_DIR="$stage/db" GIT_WORK_TREE="$stage/files" GIT_CONFIG_NOSYSTEM=1 GIT_CONFIG_GLOBAL=/dev/null
    mkdir -p "$GIT_WORK_TREE"
    cd "$GIT_WORK_TREE"
    git init --quiet --template=
    cp "$src"/upstream/asus-wmi.{c,h} .
    git add -f asus-wmi.c asus-wmi.h
    base=$(git write-tree)

    # Only the internal patch needs --unidiff-zero, on the pinned base.
    git apply --unidiff-zero --index "$src/patches/px13.patch"
    mv asus-wmi.c asus-wmi-main.c
    cp "$src"/{battery.h,charge.h,firmware.h,power-state.c,power-state.h,px13.h,steps.h,transaction.h} .
    cat > Kbuild <<'KBUILD'
obj-m += asus-wmi.o
asus-wmi-y := asus-wmi-main.o power-state.o
ccflags-y += -DPX13_PACKAGE
KBUILD
    git add -Af .
    git diff --cached --check "$base"
    result=$(git write-tree)
    {
        echo "Subject: [PATCH] asus-wmi: PX13 battery threshold and keyboard PWM (external module $version)"
        echo
        echo "Target: ProArt PX13 HN7306EA, BIOS HN7306EA.310, Ubuntu $kernel."
        echo "Apply with git apply in a separate directory containing only the two"
        echo "original files below. Do not apply to the kernel tree or its x86 directory."
        echo "Both extensions default to enabled, as in the PX13 package. This source"
        echo "patch does not perform package compatibility checks or install a module."
        echo
        (cd "$src/upstream" && sha256sum asus-wmi.c asus-wmi.h)
        echo
        git diff --cached --no-color --no-ext-diff --full-index --find-renames=90% -U3 "$base"
    } > "$stage/$name"

    git apply --index --reverse "$stage/$name"
    test "$(git write-tree)" = "$base"
    git apply --check --index "$stage/$name"
    git apply --index --whitespace=error "$stage/$name"
    test "$(git write-tree)" = "$result"
    git apply --stat "$stage/$name"
)

cp "$stage/$name" ../dist/
cd ../dist
sha256sum "$name" > "$name.sha256"
sha256sum -c "$name.sha256"
