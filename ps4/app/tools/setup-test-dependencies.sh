#!/usr/bin/env bash
# Playtime Guard TV app - Fetch pinned GoogleTest release for host unit tests.
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
dest="$root/.deps/test/googletest"
version="1.17.0"
dir="$dest/googletest-$version"

if [[ -d "$dir/googletest/include/gtest" ]]; then
    printf '%s\n' "$dir"
    exit 0
fi

mkdir -p "$dest"
tarball="$dest/v$version.tar.gz"
curl -fsSL "https://github.com/google/googletest/archive/refs/tags/v$version.tar.gz" -o "$tarball"
tar -xzf "$tarball" -C "$dest"
rm -f "$tarball"
printf '%s\n' "$dir"
