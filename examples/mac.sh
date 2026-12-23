#!/usr/bin/env bash
# Builds hello.c on a Mac, on Metal.. Needs Xcode 16.3 or later, Rust (for shaders/) and libpng (brew).
set -euo pipefail
cd "$(dirname "$0")/.."; out="${1:-build-mac}"; mkdir -p "$out"
cargo run -q --manifest-path shaders/Cargo.toml -- draw.wgsl "$out"   # screen.metal and strip.metal, found beside the program and compiled as it starts
xcrun clang -std=gnu23 -fobjc-arc -O2 -I. $(pkg-config --cflags libpng) examples/hello.c draw.c gpu_metal.m letters_ct.m times_metal.c -o "$out/hello" \
  $(pkg-config --libs libpng) -framework Metal -framework QuartzCore -framework CoreText -framework CoreGraphics -framework Foundation
echo "$out/hello <a font file> <out.png>"
