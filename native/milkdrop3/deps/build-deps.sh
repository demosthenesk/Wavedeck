#!/bin/bash
# Builds the static glslang (HLSL front end) and SPIRV-Cross (GLSL back end) libraries that
# libmilkdrop3 links, into deps/prefix.  Needs git, cmake, ninja (or make) and a C++17 compiler.
#   deps/build-deps.sh [SRC_DIR]      (SRC_DIR: where to clone; default deps/src)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="${1:-$HERE/src}"
PREFIX="$HERE/prefix"
GLSLANG_COMMIT=9ca251cdc6cc97f1e464eae7f2a5bf152ca0bcb6
SPVC_COMMIT=41c2648c7d1d45b9c97922af2f6ad75e26802c29
GEN=Ninja; command -v ninja >/dev/null || GEN="Unix Makefiles"
mkdir -p "$SRC"
fetch() {  # url dir commit
    if [ ! -d "$SRC/$2/.git" ]; then git clone --filter=blob:none "$1" "$SRC/$2"; fi
    git -C "$SRC/$2" fetch -q origin "$3" 2>/dev/null || true
    git -C "$SRC/$2" checkout -q "$3"
}
fetch https://github.com/KhronosGroup/glslang.git glslang "$GLSLANG_COMMIT"
fetch https://github.com/KhronosGroup/SPIRV-Cross.git SPIRV-Cross "$SPVC_COMMIT"
# small leniency patches for the D3D9-era HLSL found in MilkDrop presets
for p in "$HERE"/patches/glslang-*.patch; do
    git -C "$SRC/glslang" apply --check "$p" 2>/dev/null && git -C "$SRC/glslang" apply "$p" || true
done
cmake -S "$SRC/glslang" -B "$SRC/build-glslang" -G "$GEN" -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DBUILD_SHARED_LIBS=OFF -DENABLE_OPT=OFF -DENABLE_HLSL=ON \
  -DGLSLANG_TESTS=OFF -DGLSLANG_ENABLE_INSTALL=ON -DENABLE_GLSLANG_BINARIES=OFF -DCMAKE_INSTALL_PREFIX="$PREFIX"
cmake --build "$SRC/build-glslang" --target install -j"$(nproc)"
cmake -S "$SRC/SPIRV-Cross" -B "$SRC/build-spvc" -G "$GEN" -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DSPIRV_CROSS_STATIC=ON -DSPIRV_CROSS_SHARED=OFF -DSPIRV_CROSS_CLI=OFF \
  -DSPIRV_CROSS_ENABLE_TESTS=OFF -DSPIRV_CROSS_ENABLE_HLSL=OFF -DSPIRV_CROSS_ENABLE_MSL=OFF \
  -DSPIRV_CROSS_ENABLE_CPP=OFF -DSPIRV_CROSS_ENABLE_REFLECT=OFF -DSPIRV_CROSS_ENABLE_C_API=OFF \
  -DSPIRV_CROSS_ENABLE_UTIL=OFF -DCMAKE_INSTALL_PREFIX="$PREFIX"
cmake --build "$SRC/build-spvc" --target install -j"$(nproc)"
echo "deps installed in $PREFIX"
