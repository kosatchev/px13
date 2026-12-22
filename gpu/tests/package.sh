#!/bin/bash
set -euo pipefail
root=$1
tmp=$(mktemp -d "$TMPDIR/categories.XXXXXX")
cd "$tmp"
mkdir -p categories
cp "$root/usr/share/px13-gpu/settings-px13.desktop" category
# Exercise only category branches. No invocation of systemctl or dpkg helpers.
sed -e 's|^dir=/usr/.*|dir="$PWD/categories"|' -e 's|^target=/usr/.*|target="$PWD/category"|' \
    -e '/^unit=/,$d' "$root/DEBIAN/postinst" > trigger
sed -e 's|/usr/share/systemsettings/categories|./categories|g' -e 's|/usr/share/px13-gpu/settings-px13.desktop|"$PWD/category"|g' \
    -e '/^if .*\/run\/systemd/,$d' "$root/DEBIAN/postrm" > remove
fallback=categories/settings-px13-gpu.desktop
main=categories/settings-px13.desktop
sh trigger triggered
test -L "$fallback" && cmp "$fallback" category
cp category "$main"
sh trigger triggered
test ! -L "$fallback"
sh remove remove
cmp "$main" category
mv "$main" previous
sh trigger triggered
test -L "$fallback"
sh remove remove
test ! -L "$fallback"
echo "PASS shared PX13 category"
