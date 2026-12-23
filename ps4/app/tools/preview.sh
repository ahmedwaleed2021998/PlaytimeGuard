#!/usr/bin/env bash
# Playtime Guard TV app - Render Mesa GLES2 headless previews to PNG.
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
source "$root/tools/ninja-build.sh"
cxx=$(command -v "${HOST_CXX:-clang++}")
cc=$(command -v "${HOST_CC:-clang}")
build="$root/build/preview"
ninja_begin "$build/build.ninja"

sources=()
while IFS= read -r -d '' src; do
    sources+=("$src")
done < <(find "$root/host" "$root/src" -type f \( -name '*.cpp' -o -name '*.c' \) \
    ! -path "$root/src/platform/*" ! -path "$root/src/runtime/*" ! -path "$root/src/main.cpp" \
    -print0 | sort -z)

objects=()
for src in "${sources[@]}"; do
    rel=${src#"$root/"}
    obj="$build/obj/${rel//\//_}.o"
    if [[ $src == *.c ]]; then
        ninja_inputs=("$src" "$cc")
        ninja_edge CC "$obj" "${compiler_cache[@]}" "$cc" -std=c11 -O2 -w -I"$root/src" \
            -MD -MF "$obj.d" -c "$src" -o "$obj"
    else
        warnings=(-Wall -Wextra)
        [[ $rel == src/guard/* || $rel == host/* ]] && warnings+=(-Werror)
        ninja_inputs=("$src" "$cxx")
        ninja_edge CXX "$obj" "${compiler_cache[@]}" "$cxx" -std=c++20 -O2 "${warnings[@]}" \
            -DGL_GLEXT_PROTOTYPES=1 -I"$root/src" -I"$root/host" -MD -MF "$obj.d" -c "$src" -o "$obj"
    fi
    objects+=("$obj")
done

ninja_inputs=("${objects[@]}")
ninja_edge LINK "$build/guard_preview" "$cxx" "${objects[@]}" -lEGL -lGLESv2 -lpthread -lm \
    -o "$build/guard_preview"
ninja_run

output=${1:-"$root/build/preview/pictures"}
mkdir -p "$output"
rm -f "$output"/*.ppm "$output"/*.png
EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe \
    "$build/guard_preview" "$root/assets" "$output" "${@:2}"

python3 - "$output" <<'PY'
from pathlib import Path
from PIL import Image
import sys

out = Path(sys.argv[1])
for ppm in sorted(out.glob("*.ppm")):
    png = ppm.with_suffix(".png")
    Image.open(ppm).save(png, "PNG")
    ppm.unlink()
    print(f"Rendered {png}")
PY
