#!/usr/bin/env bash
# Build libprojectM 4 (the MilkDrop renderer used by Wavedeck) from the upstream release + our patch.
#
#   bash packaging/projectm/build-projectm.sh [install-prefix]
#
# Default prefix: "<source>/../Claude Enviroment/deps/prefix", where build-appimage.sh looks for it
# (override there with PROJECTM_PREFIX=...). Needs: cmake, g++, curl, OpenGL dev headers.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$(cd "$HERE/../.." && pwd)"
VER="${PROJECTM_VERSION:-4.1.8}"
PREFIX="${1:-$(cd "$SRC/.." && pwd)/Claude Enviroment/deps/prefix}"
WORK="${WORK:-$(dirname "$PREFIX")}"
mkdir -p "$WORK"
cd "$WORK"
TARBALL="libprojectM-$VER.tar.gz"
if [ ! -f "$TARBALL" ]; then
  curl -fsSL -o "$TARBALL" "https://github.com/projectM-visualizer/projectm/releases/download/v$VER/$TARBALL"
fi
rm -rf "libprojectM-$VER"
tar xzf "$TARBALL"
cd "libprojectM-$VER"
for p in "$HERE"/*.patch; do patch -p1 < "$p"; done
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DENABLE_SYSTEM_PROJECTM_EVAL=OFF -DENABLE_PLAYLIST=OFF \
      -DBUILD_SHARED_LIBS=ON -DENABLE_GLES=OFF -DCMAKE_INSTALL_PREFIX="$PREFIX"
cmake --build build -j"$(nproc)"
cmake --install build
mkdir -p "$PREFIX/share/doc/libprojectm"
cp LICENSE.txt COPYING AUTHORS.txt "$PREFIX/share/doc/libprojectm/" 2>/dev/null || true
echo "libprojectM $VER installed in $PREFIX"
