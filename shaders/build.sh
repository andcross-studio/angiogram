#!/usr/bin/env bash
# draw.wgsl into build/shaders, in Metal's language, HLSL and SPIR-V. After every change of it, before a phone build.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; out="$here/../../../build"; mkdir -p "$out/shaders"
cd "$here" && CARGO_TARGET_DIR="$out/naga-target" "${CARGO:-$HOME/.cargo/bin/cargo}" run -q -j 4 -- ../draw.wgsl "$out/shaders"
echo "$(cd "$out/shaders" && pwd)"
