# Changelog

## 1.1.0 (2026-10-31)
- Whole interface is now scalable: zoom 100–300%, default 150% (window 412 px wide instead of 275).
- Options → Zoom menu, zoom selector in Preferences, Ctrl+Plus / Ctrl+Minus / Ctrl+0 (150%); Ctrl+D toggles 200%.
- Larger small labels (kbps, kHz, mono/stereo, EQ band labels, SHUFFLE/REPEAT) and a bigger playlist font and row height.
- Crisp, pixel-snapped edges at fractional zoom levels.
- Fix: the REPEAT label no longer collides with its indicator LED.

## 1.0.0 (2026-10-31)
- First release: main player panel, 10-band EQ with presets and .EQF import/export, and the playlist editor.
- Keyboard shortcuts and modifier-click behaviour mapped from Winamp 5.9.2 resources (REA analysis).
- Gapless playback, internet streams, MPRIS2 media keys, drag and drop, single-instance CLI.
- Themes: Graphite Amber, Midnight Teal, Phosphor Green, Paper Light.
- Self-contained x86_64 AppImage build (packaging/build-appimage.sh).
