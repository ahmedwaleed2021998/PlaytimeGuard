#!/usr/bin/env bash
# Playtime Guard TV app - PS4 native PKG build.
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
format=${1:-Pkg}
format=${format,,}
case "$format" in folder|pkg|all) ;; *)
    echo "usage: tools/build.sh [Folder|Pkg|All]" >&2
    exit 2
esac

param="$root/sce_sys/param.json"
title_id=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["titleId"])' "$param")
content_id=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["contentId"])' "$param")

bash "$root/tools/validate-assets.sh" "$root/sce_sys"

build="$root/build"
dist="$root/dist"
mkdir -p "$build/obj" "$dist"

if [[ -f $root/.deps/orbis/runtime/lib/crt1.o && -x $root/.deps/orbis/gotools/bin/create-fself ]]; then
    toolchain="$root/.deps/orbis/runtime"
else
    setup_environment=$(bash "$root/tools/setup-orbis-toolchain.sh")
    eval "$setup_environment"
    toolchain="$OO_PS4_TOOLCHAIN"
fi
gotools="$root/.deps/orbis/gotools/bin"
cc=$(command -v "${PS4_CC:-clang-18}")
cxx=$(command -v "${PS4_CXX:-clang++-18}")
lld=$(command -v "${PS4_LLD:-ld.lld-18}")
target="x86_64-pc-freebsd12-elf"

mapfile -d '' -t source_paths < <(
    find "$root/src" -type f \( -name '*.c' -o -name '*.cc' -o -name '*.cpp' \) -print0 | sort -z
)
sources=()
for source in "${source_paths[@]}"; do
    sources+=("${source#"$root/"}")
done

source "$root/tools/ninja-build.sh"
ninja_begin "$build/app.ninja"

common_flags=(
    -target "$target" -O2 -fPIC
    -ffunction-sections -fdata-sections -fno-plt
    -DGL_GLES_PROTOTYPES=1 -DEGL_EGLEXT_PROTOTYPES=1 -D_GNU_SOURCE -DPGUARD_PS4 -D__PIGLET__
    -Wno-narrowing
    -cxx-isystem "$toolchain/include/c++/v1"
    -isystem "$toolchain/include"
    -I"$root/src"
)

objects=()
for source in "${sources[@]}"; do
    object="$build/obj/$source.o"
    mkdir -p "$(dirname "$object")"
    if [[ $source == *.c ]]; then
        standard=-std=c11
        compiler_for_source=$cc
        if [[ $source == src/third_party/* ]]; then
            extra=(-w)
        else
            extra=(-Wall -Wextra)
        fi
    else
        standard=-std=c++20
        compiler_for_source=$cxx
        compat=(-include "$root/src/platform/ps4/cxx_compat.hpp")
        if [[ $source == src/third_party/* ]]; then
            extra=(-w -fno-exceptions -fno-rtti "${compat[@]}")
        else
            extra=(-fno-exceptions -fno-rtti -Wall -Wextra "${compat[@]}")
        fi
    fi
    ninja_inputs=("$root/$source" "$compiler_for_source")
    ninja_edge CC "$object" "${compiler_cache[@]}" \
        "$compiler_for_source" "${common_flags[@]}" "$standard" "${extra[@]}" \
        -MD -MF "$object.d" -c "$root/$source" -o "$object"
    objects+=("$object")
done

stub_libraries=(
    libkernel
    libScePigletv2VSH
    libSceAudioOut
    libScePad
    libSceUserService
    libSceSysmodule
    libSceSystemService
    libSceCommonDialog
    libSceMsgDialog
)
stub_flags=()
stub_paths=()
for stub in "${stub_libraries[@]}"; do
    stub_flags+=("-l:$stub.so")
    stub_paths+=("$toolchain/lib/$stub.so")
done

wrap_options=(--wrap=sceSystemServiceHideSplashScreen)

ninja_inputs=("$toolchain/link.x" "$toolchain/lib/crt1.o" "$toolchain/lib/crti.o" \
    "$toolchain/lib/crtn.o" "${stub_paths[@]}" \
    "$toolchain/lib/libc.a" "$toolchain/lib/libc++.a" "$toolchain/lib/libc++abi.a" \
    "$toolchain/lib/libunwind.a" "$toolchain/lib/libm.a" "$toolchain/lib/libpthread.a" \
    "$toolchain/lib/libclang_rt.builtins-x86_64.a" "${objects[@]}")
ninja_edge LINK "$build/eboot.elf" "$lld" \
    -pie -T "$toolchain/link.x" --eh-frame-hdr --gc-sections -e _start \
    -L"$toolchain/lib" \
    -o "$build/eboot.elf" \
    "$toolchain/lib/crt1.o" "$toolchain/lib/crti.o" \
    "${objects[@]}" \
    "${wrap_options[@]}" \
    --start-group \
    "$toolchain/lib/libc++.a" "$toolchain/lib/libc++abi.a" "$toolchain/lib/libunwind.a" \
    "$toolchain/lib/libm.a" "$toolchain/lib/libpthread.a" "$toolchain/lib/libc.a" \
    "$toolchain/lib/libclang_rt.builtins-x86_64.a" \
    --end-group \
    --as-needed "${stub_flags[@]}" \
    "$toolchain/lib/crtn.o"

ninja_inputs=("$build/eboot.elf" "$gotools/create-fself" "$root/tools/make-piglet-self.sh")
ninja_edge FSELF "$build/eboot.bin" env OO_PS4_TOOLCHAIN="$toolchain" \
    bash "$root/tools/make-piglet-self.sh" "$gotools/create-fself" \
    -in "$build/eboot.elf" -out "$build/eboot.oelf" \
    -eboot "$build/eboot.bin"
ninja_run

app="$dist/$title_id"
rm -rf -- "$app"
mkdir -p "$app/sce_sys" "$app/sce_module"
cp "$toolchain/sce_module/libc.prx" "$toolchain/sce_module/libSceFios2.prx" "$app/sce_module/"
cp "$build/eboot.bin" "$app/eboot.bin"
python3 "$root/tools/make_sfo.py" "$param" "$app/sce_sys/param.sfo"
cp "$param" "$app/sce_sys/param.json"
cp "$root/sce_sys/icon0.png" "$app/sce_sys/icon0.png"

cp -a "$root/assets" "$app/assets"
[[ -z ${APP_EXTRA_DIR:-} || ! -d $root/$APP_EXTRA_DIR ]] || cp -a "$root/$APP_EXTRA_DIR/." "$app/"

for dir in "$app"/assets/audio/sfx/*/; do
    [[ -d $dir ]] || continue
    (cd "$dir" && find . -maxdepth 1 -type f ! -name index.txt -printf '%f\n' | LC_ALL=C sort > index.txt)
done

"$gotools/readoelf" "$build/eboot.elf" >"$build/eboot.readoelf.txt" 2>/dev/null || true

if [[ $format == pkg || $format == all ]]; then
    gp4="$app/$title_id.gp4"
    rm -f -- "$gp4"
    "$gotools/create-gp4" -out "$gp4" -content-id "$content_id" -path "$app"
    rm -f -- "$dist"/*.pkg
    DOTNET_ROLL_FORWARD=LatestMajor \
        dotnet "$toolchain/pkgtool/PkgTool.Core.dll" pkg_build "$gp4" "$dist"
    pkg=$(find "$dist" -maxdepth 1 -name '*.pkg' -print -quit)
    [[ -f $pkg ]] || { echo "PkgTool produced no .pkg in $dist" >&2; exit 2; }
    printf 'PKG: %s\n' "$pkg"
fi
