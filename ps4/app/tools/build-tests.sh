#!/usr/bin/env bash
# Playtime Guard TV app - Host unit tests with GoogleTest + ASAN/UBSAN.
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
source "$root/tools/ninja-build.sh"

gtest="$root/.deps/test/googletest/googletest-1.17.0"
[[ -d $gtest ]] || gtest=$(bash "$root/tools/setup-test-dependencies.sh")

cxx=$(command -v "${HOST_CXX:-clang++}")
cc=$(command -v "${HOST_CC:-clang}")
build="$root/build/tests"
ninja_begin "$build/build.ninja"

sanitizers=(-fsanitize=address,undefined -fno-omit-frame-pointer)
common_cxx=(
    -std=c++20 -O1 -g "${sanitizers[@]}" -Wall -Wextra -Werror
    -I"$root/src" -I"$root/tests" -isystem "$gtest/googletest/include"
)

sources=()
for src in \
    "$root"/src/core/*.cpp \
    "$root"/src/gfx/draw_list.cpp \
    "$root"/src/gfx/font.cpp \
    "$root"/src/gfx/script.cpp \
    "$root"/src/gfx/triangulate.cpp \
    "$root"/src/audio/*.cpp \
    "$root"/src/guard/*.cpp \
    "$root"/src/third_party/cjson/cJSON.c \
    "$root"/src/third_party/stb/*.c \
    "$root"/src/ui/glyphs.cpp \
    "$root"/src/ui/pixel_font.cpp \
    "$root"/src/ui/theme.cpp \
    "$root"/src/ui/widgets.cpp \
    "$root"/tests/*.cpp; do
    [[ -f $src ]] && sources+=("$src")
done

objects=()
for src in "${sources[@]}"; do
    rel=${src#"$root/"}
    obj="$build/obj/${rel//\//_}.o"
    if [[ $src == *.c ]]; then
        ninja_inputs=("$src" "$cc")
        ninja_edge CC "$obj" "${compiler_cache[@]}" "$cc" -std=c11 -O1 -g -w "${sanitizers[@]}" -I"$root/src" \
            -MD -MF "$obj.d" -c "$src" -o "$obj"
    else
        ninja_inputs=("$src" "$cxx")
        ninja_edge CXX "$obj" "${compiler_cache[@]}" "$cxx" "${common_cxx[@]}" \
            -MD -MF "$obj.d" -c "$src" -o "$obj"
    fi
    objects+=("$obj")
done

gtest_obj="$build/obj/gtest-all.o"
gtest_main_obj="$build/obj/gtest_main.o"
ninja_inputs=("$gtest/googletest/src/gtest-all.cc" "$cxx")
ninja_edge CXX "$gtest_obj" "${compiler_cache[@]}" "$cxx" -std=c++20 -O2 -w "${sanitizers[@]}" \
    -I"$gtest/googletest" -I"$gtest/googletest/include" -c "$gtest/googletest/src/gtest-all.cc" -o "$gtest_obj"
ninja_inputs=("$gtest/googletest/src/gtest_main.cc" "$cxx")
ninja_edge CXX "$gtest_main_obj" "${compiler_cache[@]}" "$cxx" -std=c++20 -O2 -w "${sanitizers[@]}" \
    -I"$gtest/googletest" -I"$gtest/googletest/include" -c "$gtest/googletest/src/gtest_main.cc" -o "$gtest_main_obj"

ninja_inputs=("${objects[@]}" "$gtest_obj" "$gtest_main_obj")
ninja_edge LINK "$build/unit_tests" "$cxx" "${sanitizers[@]}" \
    "${objects[@]}" "$gtest_obj" "$gtest_main_obj" -lpthread -lm -o "$build/unit_tests"
ninja_run
