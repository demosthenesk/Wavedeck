#!/usr/bin/env bash
PREFIX="${PREFIX:-$HOME/.local}"
rm -rf "$PREFIX/share/wavedeck" "$PREFIX/bin/wavedeck" "$PREFIX/share/applications/wavedeck.desktop" \
       "$PREFIX/share/icons/hicolor/scalable/apps/wavedeck.svg"
update-desktop-database "$PREFIX/share/applications" >/dev/null 2>&1 || true
echo "Wavedeck removed. Your settings are kept in ~/.config/wavedeck (delete it to reset)."
