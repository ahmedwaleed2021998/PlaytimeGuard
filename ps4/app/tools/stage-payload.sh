#!/usr/bin/env bash
# Playtime Guard TV app - stages background ELF and elfldr into package-extra/guard/.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

payload=$1
stage=$2
rm -rf -- "$stage"
mkdir -p "$stage/guard"

[[ -f $payload ]] || {
    echo "Missing PS4 guard ELF: $payload (run 'make payload' first)" >&2
    exit 1
}

elfldr=${PGUARD_ELFLDR:-$(dirname "$payload")/../.deps/elfldr/elfldr.elf}
[[ -f $elfldr ]] || {
    echo "Missing elfldr.elf: $elfldr" >&2
    exit 1
}

cp "$payload" "$stage/guard/playtime_guard.elf"
cp "$elfldr" "$stage/guard/elfldr.elf"
printf '==> [payload] Staged playtime_guard.elf (%s bytes) and elfldr.elf\n' "$(stat -c %s "$payload")"
