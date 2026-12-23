#!/usr/bin/env bash
# Builds hello.c on Linux. Needs clang 19 or later (#embed), wgpu-native v29 (its release unpacked at $WGPU), HarfBuzz, FreeType and libpng.
set -euo pipefail
cd "$(dirname "$0")/.."; out="${1:-hello}"
"${CC:-clang}" -std=c23 -O2 -I. ${CFLAGS:-$(pkg-config --cflags harfbuzz freetype2 libpng) -I"$WGPU/include"} examples/hello.c draw.c gpu_webgpu.c letters_ft.c -o "$out" \
  ${LDFLAGS:--L"$WGPU/lib" -Wl,-rpath,"$WGPU/lib"} -lwgpu_native -lharfbuzz -lfreetype -lpng -lz -lm -lpthread
