#!/usr/bin/env bash
# Wavedeck installer for Ubuntu 24.04 (per-user, no root needed except for missing apt packages)
set -e
SRC="$(cd "$(dirname "$0")" && pwd)"
PREFIX="${PREFIX:-$HOME/.local}"
DEPS="python3-gi python3-gi-cairo gir1.2-gtk-3.0 gir1.2-gstreamer-1.0 gir1.2-gst-plugins-base-1.0 \
gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-libav gstreamer1.0-pipewire"

missing=""
for p in $DEPS; do dpkg -s "$p" >/dev/null 2>&1 || missing="$missing $p"; done
if [ -n "$missing" ]; then
  echo "Installing missing packages:$missing"
  sudo apt-get install -y $missing || echo "WARNING: could not install some packages; Wavedeck may still work."
fi

DEST="$PREFIX/share/wavedeck"
mkdir -p "$DEST" "$PREFIX/bin" "$PREFIX/share/applications" "$PREFIX/share/icons/hicolor/scalable/apps"
rm -rf "$DEST/wavedeck"
cp -r "$SRC/wavedeck" "$DEST/"
cp "$SRC/run.py" "$DEST/run.py"
find "$DEST" -name '__pycache__' -prune -exec rm -rf {} +

cat > "$PREFIX/bin/wavedeck" <<WRAP
#!/bin/sh
exec /usr/bin/python3 "$DEST/run.py" "\$@"
WRAP
chmod +x "$PREFIX/bin/wavedeck"

cp "$SRC/wavedeck/data/wavedeck.svg" "$PREFIX/share/icons/hicolor/scalable/apps/wavedeck.svg"
sed "s|^Exec=wavedeck|Exec=$PREFIX/bin/wavedeck|" "$SRC/wavedeck.desktop" > "$PREFIX/share/applications/wavedeck.desktop"
update-desktop-database "$PREFIX/share/applications" >/dev/null 2>&1 || true
gtk-update-icon-cache -f -t "$PREFIX/share/icons/hicolor" >/dev/null 2>&1 || true

echo
echo "Wavedeck installed."
echo "  Run it from the app grid, or:  $PREFIX/bin/wavedeck  [files/folders...]"
case ":$PATH:" in *":$PREFIX/bin:"*) ;; *) echo "  (add $PREFIX/bin to your PATH to run just 'wavedeck')";; esac
