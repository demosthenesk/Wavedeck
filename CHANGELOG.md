# Changelog

## 1.2.0 (2026-12-27)
- New **MilkDrop visualizer** window (Visualization > MilkDrop, Ctrl+Shift+K). It plays MilkDrop 2 presets (`.milk`) to the music Wavedeck is playing.
  - Rendering is done by libprojectM 4.1.8 (LGPL-2.1), bundled in the AppImage: nothing to install.
  - Works with large collections (tested with 50,000+ presets) and their texture folders.
  - Keys like Winamp's MilkDrop: N/Space next, H hard cut, P previous, R random, L lock, F fullscreen, F1 help.
  - Choose preset… (Ctrl+K) with type-ahead search, and MilkDrop settings (Alt+K): preset folder, texture folder, preset duration, blend time, mesh size, frame rate, render resolution, preset/song names.
  - 10 original sample presets are included for a first start.
  - *Get more presets!* (menus and MilkDrop settings) links to the MilkDrop 2 preset collection on archive.org.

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
