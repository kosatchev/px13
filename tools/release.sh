#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
umask 022
export LC_ALL=C TMPDIR="$PWD/build/tmp"
mkdir -p "$TMPDIR"
source common/versions.sh
version=$(<VERSION)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[a-z]+\.[0-9]+)?$ ]]
if [[ -n $(git status --porcelain) ]]; then
    echo "Commit the release sources before archiving them." >&2
    exit 1
fi
commit=$(git rev-parse HEAD)
epoch=$(git show -s --format=%ct "$commit")
name=px13-control-$version
bundle=$name-amd64
stage=$(mktemp -d "$TMPDIR/release.XXXXXXXX")
mkdir "$stage/$bundle"
bash common/versions.sh
PX13_REQUIRE_ALL=1 bash keyboard/tests/integration.sh

files=()
for module in driver keyboard battery gpu dial notify; do
    v=$(px13_version "$module")
    pkg="px13-${module}_${v}_amd64.deb"
    if ! cmp -s "$module/packaging/control" <(dpkg-deb -f "dist/$pkg"); then
        echo "$pkg differs from $module/packaging/control. Rebuild with bash build-release.sh." >&2
        exit 1
    fi
    grep -Fq "./$pkg" docs/INSTALL.md
    files+=("$pkg")
done
kernel=$(sed -n 's/^Depends: linux-image-\([^ ]*\) .*/\1/p' driver/packaging/control)
files+=("$(px13_rollback_name).tar.gz" "px13-driver_$(px13_version driver)_$kernel.patch")
for file in "${files[@]}"; do
    (cd dist && sha256sum "$file" | cmp - "$file.sha256")
    cp "dist/$file" "$stage/$bundle/"
done
cp docs/INSTALL.md "$stage/$bundle/README.md"
cp CHANGELOG.md VERSION LICENSE "$stage/$bundle/"
printf '%s\n' "$commit" > "$stage/$bundle/COMMIT"
(
    cd "$stage/$bundle"
    sha256sum "${files[@]}" README.md VERSION CHANGELOG.md LICENSE COMMIT > SHA256SUMS
)
tar --sort=name --mtime="@$epoch" --owner=0 --group=0 --numeric-owner \
    -C "$stage" -cf - "$bundle" | gzip -n > "$stage/$bundle.tar.gz"
git archive --format=tar --prefix="$name-source/" "$commit" | gzip -n > "$stage/$name-source.tar.gz"
mkdir "$stage/check"
for archive in "$bundle" "$name-source"; do
    tar -C "$stage/check" -xzf "$stage/$archive.tar.gz"
done
diff -qr "$stage/$bundle" "$stage/check/$bundle"
(cd "$stage/check/$bundle" && sha256sum -c SHA256SUMS)
git ls-files -z | while IFS= read -r -d '' file; do
    cmp "$file" "$stage/check/$name-source/$file"
done
cp "$stage/$bundle.tar.gz" "$stage/$name-source.tar.gz" dist/
(
    cd dist
    sha256sum "${files[@]}" "$bundle.tar.gz" "$name-source.tar.gz" > SHA256SUMS
    sha256sum -c SHA256SUMS
)
