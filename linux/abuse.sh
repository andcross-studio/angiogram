#!/usr/bin/env bash
# Builds and runs abuse.c on Linux, with what examples/build.sh needs: linux/abuse.sh <a font file> [out.png]
# It fails if a page no longer comes out as it did after a GPU lost, a sheet of letters overfull, a window resized every frame, and the rest.
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"; out="$(mktemp -d)"; trap 'rm -rf "$out"' EXIT
cc() { "${CC:-clang}" -std=c23 -O2 -I"$here" ${CFLAGS:-$(pkg-config --cflags harfbuzz freetype2 libpng) -I"$WGPU/include"} "$@"; }
for f in draw letters_ft times linux/abuse; do cc -c "$here/$f.c" -o "$out/${f##*/}.o"; done
cc -D_GNU_SOURCE -include "$here/times.h" -c "$here/gpu_webgpu.c" -o "$out/gpu.o"  # timed
cc "$out"/*.o -o "$out/abuse" -Wl,--wrap=letters_cut ${LDFLAGS:--L"$WGPU/lib" -Wl,-rpath,"$WGPU/lib"} -lwgpu_native -lharfbuzz -lfreetype -lpng -lz -lm -lpthread
"$out/abuse" "$@"
