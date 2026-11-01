# Wavedeck

A native Linux audio player (Ubuntu 24.04, GTK 3, GStreamer, Python 3) that works like the classic three-panel desktop player: a compact main window, a 10-band graphic equalizer and a playlist editor, docked together in one window.

It was built clean-room from a behaviour map of Winamp 5.9.2. That map came from REA's static inspection of the installed `winamp.exe`: its resource tree, menus, accelerator tables and string tables. No Winamp code, bitmaps or skin artwork are used. All graphics are drawn in code. Wavedeck is not affiliated with Winamp or its owners.

## Install

```bash
cd wavedeck
bash install.sh          # installs into ~/.local, asks for sudo only if a GStreamer/GTK package is missing
```

To try it without installing, run `python3 run.py [files or folders]`. To remove it, run `bash uninstall.sh`.

### AppImage

Each release is also built as a single self-contained AppImage. It bundles Python 3.12, PyGObject, GTK 3 and GStreamer with its MP3/FLAC/Ogg/Opus/AAC/WMA/APE codecs. Releases are stored one folder per version:

```
appimages/<version>/Wavedeck-<version>-x86_64.AppImage   (+ .sha256)
```

To run one:

```bash
chmod +x Wavedeck-1.1.0-x86_64.AppImage
./Wavedeck-1.1.0-x86_64.AppImage ~/Music
```

To build a new release on Ubuntu 24.04:
1. Bump `__version__` in `wavedeck/__init__.py`.
2. Add an entry to `CHANGELOG.md`.
3. Run:
   ```bash
   bash packaging/build-appimage.sh      # writes ../appimages/<version>/
   ```

The script installs any missing build packages with apt, downloads `appimagetool` into `packaging/tools/` on first use, collects the library closure (skipping the libraries listed in `packaging/excludelist`, which every desktop system already has) and packs the AppImage with zstd. Set `OUT_ROOT=/other/dir` to write somewhere else.

Dependencies (installed automatically if missing): `python3-gi python3-gi-cairo gir1.2-gtk-3.0 gir1.2-gstreamer-1.0 gir1.2-gst-plugins-base-1.0 gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-libav`.

## Usage

```bash
wavedeck song.mp3 ~/Music/Album      # replace the playlist and play
wavedeck --enqueue more.flac         # add to the running player
wavedeck --play-pause | --next | --prev | --stop
```

Only one instance runs at a time. Later calls are passed to the open window. You can also drag files or folders onto the main panel to play them, or onto the playlist to add them at the drop point. Media keys and the GNOME media controls work through MPRIS.

## What is implemented

**Main panel**
- Seven-segment elapsed/remaining time. Click it or press Ctrl+T to switch. It blinks while paused.
- Spectrum analyser with falling peaks, or an oscilloscope. Click the display to cycle between them and off.
- Scrolling song title.
- Bitrate, sample rate and mono/stereo readouts.
- Volume and balance sliders with on-screen feedback. Middle-click the balance slider to centre it.
- Seek bar with a "SEEK TO" preview.
- Transport buttons with the same modifier clicks as the original:
  - Shift+Play opens a file and Ctrl+Play opens a URL.
  - Shift+Stop fades out and Ctrl+Stop stops after the current track.
  - Ctrl+Prev/Next jump to the start or end of the list.
  - Shift+Prev/Next skip 5 s.
  - Eject opens a file, Shift+Eject a folder, Ctrl+Eject a URL.
- Shuffle, repeat and manual playlist advance.
- EQ and PL toggles, window shade (double-click the title bar), double size, always on top.
- Right-click context menus on every element.

**Equalizer**
- 10 bands (60 Hz to 16 kHz) plus preamp, with ON and AUTO toggles.
- Live response curve.
- Clicking the +12/0/−12 labels sets all bands at once. Double-click a slider to reset it, or use the mouse wheel to adjust it.
- 16 built-in presets plus your own: save, load and delete them.
- Per-file auto-load presets and a default preset.
- Import and export of `.EQF` preset files, so presets from the Windows player can be loaded.

**Playlist**
- Selection with click, Shift and Ctrl, plus keyboard navigation.
- Drag to reorder, or Alt+Up/Down.
- Remove, crop, clear, remove missing files, move files to the Trash.
- Select all, none or invert.
- Sort by title, filename or path; reverse; randomize.
- Open and save M3U, M3U8 and PLS.
- Generate an HTML playlist.
- Rebuild titles from tags.
- Selected and total running time.
- Jump to file with type-ahead search, plus "Play next".
- File info dialog (Alt+3).
- Bookmarks.
- Gapless playback.
- Tags are read in the background.
- Internet radio streams with buffering.
- The playlist, position and settings are restored at the next start.

**Themes:** Graphite Amber, Midnight Teal, Phosphor Green and Paper Light (Options → Themes).

## Keyboard shortcuts

These match the original player. Press F1 inside the app for the full list.

| Key | Action | Key | Action |
|---|---|---|---|
| Z X C V B | prev / play / pause / stop / next | L, Shift+L, Ctrl+L | open file / folder / URL |
| ← → | −5 s / +5 s | ↑ ↓ | volume (in the playlist: move the selection) |
| J / Ctrl+J | jump to file / time | R / S / Shift+R | repeat / shuffle / manual advance |
| Shift+V / Ctrl+V | fade-out stop / stop after current | Ctrl+Z / Ctrl+B | start / end of list |
| Num 1 / Num 3 | 10 tracks back / forward | Ctrl+T | elapsed or remaining time |
| Alt+E / Alt+G | playlist / equalizer | Ctrl+D / Ctrl+W / Ctrl+A | double size / shade / always on top |
| Ctrl+ + / Ctrl+ − / Ctrl+0 | zoom in / out / reset to 150% | Options → Zoom | 100–300% (default 150%) |
| Alt+3 | file info | Ctrl+P | preferences |
| Del / Ctrl+Del / Ctrl+Shift+Del | remove / crop / clear | Ctrl+Shift+1/2/3, Ctrl+R, Ctrl+Shift+R | sort, reverse, randomize |
| Ctrl+N / Ctrl+O / Ctrl+S | new / open / save playlist | Ctrl+Alt+B / Ctrl+Alt+I | bookmark / edit bookmarks |

## Not included (yet)

- Loading `.wsz` skins.
- Visualization plug-ins.
- The video window.
- The media library.
- Tag editing.

On GNOME Wayland, the compositor ignores "always on top" and the saved window position. Both work under an Xorg session.

## Files

- Settings: `~/.config/wavedeck/config.json`
- Last playlist: `~/.config/wavedeck/playlist.m3u8`
- To force an output (for example PipeWire), set `WAVEDECK_AUDIOSINK=pipewiresink`.

License: MIT.
