#!/usr/bin/env bash
# Build a self-contained Wavedeck AppImage (Python 3.12 + PyGObject + GTK 3 + GStreamer bundled).
#
# Run on Ubuntu 24.04 (x86_64). Output goes to  $OUT_ROOT/<version>/Wavedeck-<version>-x86_64.AppImage
# OUT_ROOT defaults to ../Releases next to this source tree (i.e. /mnt/STORE/REA/WINAMP/Releases).
#
#   bash packaging/build-appimage.sh            # build
#   OUT_ROOT=/some/dir bash packaging/build-appimage.sh
set -euo pipefail

SRC="$(cd "$(dirname "$0")/.." && pwd)"
PK="$SRC/packaging"
VERSION="$(sed -n "s/^__version__ = '\(.*\)'/\1/p" "$SRC/wavedeck/__init__.py")"
OUT_ROOT="${OUT_ROOT:-$(cd "$SRC/.." && pwd)/Releases}"
OUT_DIR="$OUT_ROOT/$VERSION"
WORK="${WORK:-$(mktemp -d /tmp/wavedeck-appimage.XXXXXX)}"
APPDIR="$WORK/AppDir"
ARCH=x86_64
TRIPLET=x86_64-linux-gnu
PY=python3.12
SYS=/usr/lib/$TRIPLET

need_pkgs="rsync libglib2.0-bin python3-gi python3-gi-cairo python3-cairo gir1.2-gtk-3.0 gir1.2-gstreamer-1.0 gir1.2-gst-plugins-base-1.0
gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-libav gstreamer1.0-pulseaudio
gstreamer1.0-alsa librsvg2-common dconf-gsettings-backend glib-networking libgdk-pixbuf2.0-bin desktop-file-utils"
missing=""
for p in $need_pkgs; do dpkg -s "$p" >/dev/null 2>&1 || missing="$missing $p"; done
if [ -n "$missing" ]; then
  echo ">> installing build inputs:$missing"
  sudo apt-get install -y --no-install-recommends $missing
fi

APPIMAGETOOL="${APPIMAGETOOL:-$PK/tools/appimagetool-x86_64.AppImage}"
RUNTIME="${RUNTIME:-$PK/tools/runtime-x86_64}"
mkdir -p "$PK/tools"
[ -f "$APPIMAGETOOL" ] || curl -fsSL -o "$APPIMAGETOOL" https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage
[ -f "$RUNTIME" ] || curl -fsSL -o "$RUNTIME" https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-x86_64
chmod +x "$APPIMAGETOOL"

echo ">> building Wavedeck $VERSION in $APPDIR"
rm -rf "$APPDIR"
U="$APPDIR/usr"
L="$U/lib/$TRIPLET"
mkdir -p "$U/bin" "$L" "$U/share/wavedeck" "$U/lib/python3/dist-packages"

# ---- application -------------------------------------------------------------
cp -r "$SRC/wavedeck" "$U/share/wavedeck/"
cp "$SRC/run.py" "$U/share/wavedeck/run.py"
find "$U/share/wavedeck" -name '__pycache__' -prune -exec rm -rf {} +

# ---- python ------------------------------------------------------------------
cp "/usr/bin/$PY" "$U/bin/$PY"
ln -s "$PY" "$U/bin/python3"
rsync -a --exclude 'test/' --exclude 'tests/' --exclude 'idlelib/' --exclude 'tkinter/' --exclude 'turtledemo/' \
      --exclude 'ensurepip/' --exclude 'lib2to3/' --exclude 'config-3.12-*' --exclude 'pydoc_data/' \
      --exclude 'site-packages/' --exclude 'dist-packages/' "/usr/lib/$PY/" "$U/lib/$PY/"
for m in gi cairo; do cp -r "/usr/lib/python3/dist-packages/$m" "$U/lib/python3/dist-packages/"; done
find "$U/lib/python3/dist-packages" -name '__pycache__' -prune -exec rm -rf {} +

# ---- GObject introspection typelibs -------------------------------------------
mkdir -p "$L/girepository-1.0"
cp $SYS/girepository-1.0/*.typelib "$L/girepository-1.0/"

# ---- GStreamer -----------------------------------------------------------------
PLUGINS="coreelements playback typefindfunctions audioconvert audioresample volume autodetect pulseaudio alsa app gio
pbtypes audioparsers wavparse aiff auparse flac mpg123 ogg vorbis opus opusparse speex isomp4 matroska id3demux apetag
icydemux soup libav musepack wavpack modplug faad equalizer spectrum audiofx level replaygain rawparse"
mkdir -p "$L/gstreamer-1.0" "$L/gstreamer1.0/gstreamer-1.0"
for p in $PLUGINS; do
  f="$SYS/gstreamer-1.0/libgst$p.so"
  if [ -f "$f" ]; then cp "$f" "$L/gstreamer-1.0/"; else echo "   (plugin $p not available, skipped)"; fi
done
cp "$SYS/gstreamer1.0/gstreamer-1.0/gst-plugin-scanner" "$L/gstreamer1.0/gstreamer-1.0/"

# ---- GDK-Pixbuf loaders, GIO modules, GSettings schemas ------------------------------
mkdir -p "$L/gdk-pixbuf-2.0/2.10.0/loaders" "$L/gio/modules" "$U/share/glib-2.0/schemas"
cp $SYS/gdk-pixbuf-2.0/2.10.0/loaders/libpixbufloader-{svg,png,gif,bmp,ico,xpm}.so "$L/gdk-pixbuf-2.0/2.10.0/loaders/" 2>/dev/null || true
cp $SYS/gdk-pixbuf-2.0/gdk-pixbuf-query-loaders "$L/gdk-pixbuf-2.0/"
cp $SYS/gio/modules/libdconfsettings.so $SYS/gio/modules/libgiognutls.so "$L/gio/modules/" 2>/dev/null || true
cp /usr/share/glib-2.0/schemas/org.gtk.Settings.*.gschema.xml "$U/share/glib-2.0/schemas/"
glib-compile-schemas "$U/share/glib-2.0/schemas"

# ---- GtkSourceView 4 data (MilkDrop 3 preset editor: def.lang for the generated MilkDrop languages,
#      the style schemes; LGPL-2.1+) --------------------------------------------------------
if [ -d /usr/share/gtksourceview-4 ]; then
  mkdir -p "$U/share/gtksourceview-4/language-specs" "$U/share/gtksourceview-4/styles" "$U/share/doc/gtksourceview-4"
  cp /usr/share/gtksourceview-4/language-specs/def.lang /usr/share/gtksourceview-4/language-specs/language2.rng \
     "$U/share/gtksourceview-4/language-specs/" 2>/dev/null || true
  cp /usr/share/gtksourceview-4/styles/*.xml /usr/share/gtksourceview-4/styles/*.rng "$U/share/gtksourceview-4/styles/" 2>/dev/null || true
  [ -f /usr/share/doc/libgtksourceview-4-0/copyright ] && cp /usr/share/doc/libgtksourceview-4-0/copyright "$U/share/doc/gtksourceview-4/"
  echo ">> bundled GtkSourceView 4 data"
else
  echo "WARNING: GtkSourceView 4 not installed - the preset editor uses its own highlighter" >&2
fi

# ---- shared library closure -------------------------------------------------------
ROOTS=("$U/bin/$PY" "$L/gstreamer1.0/gstreamer-1.0/gst-plugin-scanner" "$L/gdk-pixbuf-2.0/gdk-pixbuf-query-loaders")
while IFS= read -r f; do ROOTS+=("$f"); done < <(find "$U/lib/$PY/lib-dynload" "$U/lib/python3/dist-packages" \
    "$L/gstreamer-1.0" "$L/gdk-pixbuf-2.0" "$L/gio" -name '*.so')
# libraries opened with dlopen() or only referenced from typelibs
for lib in libgtk-3.so.0 libgdk-3.so.0 libgdk_pixbuf-2.0.so.0 libpango-1.0.so.0 libpangocairo-1.0.so.0 \
           libpangoft2-1.0.so.0 libatk-1.0.so.0 libgirepository-1.0.so.1 libgstreamer-1.0.so.0 libgstbase-1.0.so.0 \
           libgstaudio-1.0.so.0 libgstpbutils-1.0.so.0 libgsttag-1.0.so.0 libgstvideo-1.0.so.0 libsoup-3.0.so.0 \
           libcairo-gobject.so.2 librsvg-2.so.2 libgtksourceview-4.so.0; do
  if [ -f "$SYS/$lib" ]; then cp "$SYS/$lib" "$L/$lib"; ROOTS+=("$L/$lib"); fi
done
# ---- libprojectM 4 (MilkDrop renderer, LGPL-2.1) --------------------------------------------
# Built by packaging/projectm/build-projectm.sh (upstream release + packaging/projectm/*.patch).
PROJECTM_PREFIX="${PROJECTM_PREFIX:-$(cd "$SRC/.." && pwd)/Claude Enviroment/deps/prefix}"
PMLIB="$(ls "$PROJECTM_PREFIX"/lib/libprojectM-4.so.4.* 2>/dev/null | head -1 || true)"
if [ -n "$PMLIB" ]; then
  cp "$PMLIB" "$L/libprojectM-4.so.4"
  ROOTS+=("$L/libprojectM-4.so.4")
  mkdir -p "$U/share/doc/libprojectm"
  cp "$PK/projectm/"*.patch "$PK/projectm/README.md" "$U/share/doc/libprojectm/"
  [ -f "$PROJECTM_PREFIX/share/doc/libprojectm/LICENSE.txt" ] && \
    cp "$PROJECTM_PREFIX/share/doc/libprojectm/"* "$U/share/doc/libprojectm/" || \
    cp "$PK/projectm/LICENSE.txt" "$U/share/doc/libprojectm/"
  echo ">> bundled $(basename "$PMLIB")"
else
  echo "WARNING: libprojectM-4 not found in $PROJECTM_PREFIX - the MilkDrop window will be unavailable." >&2
  echo "         Build it with: bash packaging/projectm/build-projectm.sh" >&2
fi
# ---- libmilkdrop3 (Wavedeck's MilkDrop 3 engine: BSD-3 port of vis_milk2 + WDL ns-eel2 (zlib),
#      statically linked glslang (BSD-3 etc.) + SPIRV-Cross (Apache-2.0), stb_image (MIT/PD)) ---
MD3="$SRC/native/milkdrop3"
MD3_DEPS_PREFIX="${MD3_DEPS_PREFIX:-$MD3/deps/prefix}"
if [ -f "$MD3/CMakeLists.txt" ] && [ ! -f "$MD3_DEPS_PREFIX/lib/libglslang.a" ] && command -v git >/dev/null; then
  echo ">> building glslang + SPIRV-Cross for libmilkdrop3 (deps/build-deps.sh)"
  bash "$MD3/deps/build-deps.sh" >/dev/null || true
  MD3_DEPS_PREFIX="$MD3/deps/prefix"
fi
if [ -f "$MD3/CMakeLists.txt" ] && [ -f "$MD3_DEPS_PREFIX/lib/libglslang.a" ] && command -v cmake >/dev/null && command -v nasm >/dev/null; then
  cmake -S "$MD3" -B "$WORK/md3-build" -DCMAKE_BUILD_TYPE=Release -DMD3_DEPS_PREFIX="$MD3_DEPS_PREFIX" >/dev/null
  cmake --build "$WORK/md3-build" --target milkdrop3 >/dev/null
  cp "$WORK/md3-build/libmilkdrop3.so.0."* "$L/libmilkdrop3.so.0"
  ROOTS+=("$L/libmilkdrop3.so.0")
  mkdir -p "$U/share/doc/libmilkdrop3"
  cp "$MD3/LICENSE" "$MD3/README.md" "$U/share/doc/libmilkdrop3/"
  cp "$MD3/third_party/WDL/LICENSE" "$U/share/doc/libmilkdrop3/LICENSE.ns-eel2"
  for l in "$MD3"/third_party/licenses/LICENSE.*; do cp "$l" "$U/share/doc/libmilkdrop3/"; done
  echo ">> bundled libmilkdrop3 (MilkDrop 3 engine)"
else
  echo "WARNING: libmilkdrop3 not built (needs cmake, nasm and glslang/SPIRV-Cross: native/milkdrop3/deps/build-deps.sh)" >&2
  echo "         - the MilkDrop 3 window will be unavailable." >&2
fi
python3 "$PK/collect_libs.py" "$L" "$PK/excludelist" "${ROOTS[@]}"

# ---- precompile python ----------------------------------------------------------------
"/usr/bin/$PY" -m compileall -q -j0 "$U/share/wavedeck" "$U/lib/python3/dist-packages" >/dev/null || true

# ---- AppRun / desktop / icon --------------------------------------------------------------
sed "s/@VERSION@/$VERSION/g" "$PK/AppRun.in" > "$APPDIR/AppRun"
chmod +x "$APPDIR/AppRun"
sed "/^\[Desktop Entry\]/a X-AppImage-Version=$VERSION" "$SRC/wavedeck.desktop" > "$APPDIR/wavedeck.desktop"
mkdir -p "$U/share/applications" "$U/share/icons/hicolor/scalable/apps"
cp "$APPDIR/wavedeck.desktop" "$U/share/applications/"
mkdir -p "$U/share/icons/hicolor/256x256/apps"
cp "$SRC/wavedeck/data/wavedeck-256.png" "$APPDIR/wavedeck.png"
cp "$SRC/wavedeck/data/wavedeck-256.png" "$U/share/icons/hicolor/256x256/apps/wavedeck.png"
cp "$SRC/wavedeck/data/wavedeck.svg" "$U/share/icons/hicolor/scalable/apps/wavedeck.svg"
desktop-file-validate "$APPDIR/wavedeck.desktop" || true

# every user must be able to read the AppDir (source files may be private 0600)
chmod -R a+rX "$APPDIR"

# ---- pack ----------------------------------------------------------------------------
mkdir -p "$OUT_DIR"
OUT="$OUT_DIR/Wavedeck-$VERSION-$ARCH.AppImage"
echo ">> packing $OUT"
ARCH=$ARCH APPIMAGE_EXTRACT_AND_RUN=1 "$APPIMAGETOOL" --no-appstream --runtime-file "$RUNTIME" \
    --comp zstd "$APPDIR" "$OUT"
chmod +x "$OUT"
( cd "$OUT_DIR" && sha256sum "$(basename "$OUT")" > "$(basename "$OUT").sha256" )
du -h "$OUT"
echo ">> done: $OUT"
