#!/usr/bin/env bash
# Builds the browser engine modules (maharajah_engine and the scalar
# maharajah_engine_nosimd, each .js + .wasm) with Emscripten,
# the C++ counterpart of Maharajah_ffi/tool/build_wasm.sh.
# Usage: tools/build_wasm.sh [output directory]   (default: build-wasm/out)
set -euo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build-wasm"
OUT_DIR="${1:-${BUILD_DIR}/out}"

# the shell's CXXFLAGS may point at Homebrew headers, which emcc must not see
CXXFLAGS= emcmake cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release
cmake --build "${BUILD_DIR}" -j --target maharajah_engine maharajah_engine_nosimd

mkdir -p "${OUT_DIR}"
cp "${BUILD_DIR}/sources/maharajah_engine.js" "${BUILD_DIR}/sources/maharajah_engine.wasm" \
  "${BUILD_DIR}/sources/maharajah_engine_nosimd.js" "${BUILD_DIR}/sources/maharajah_engine_nosimd.wasm" "${OUT_DIR}/"
echo "WASM engines written to ${OUT_DIR}/maharajah_engine{,_nosimd}.js/.wasm"
