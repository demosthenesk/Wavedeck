# Wavedeck 1.2.0 — a classic three-panel audio player for Linux

Wavedeck is a native Linux audio player (GTK 3, GStreamer, Python 3) that works like the classic three-panel desktop player: a compact main window, a 10-band graphic equalizer and a playlist editor, docked together in one window. It ships as a single AppImage for Ubuntu 24.04 and other recent x86_64 distributions.

**Download:** the latest AppImage is on the [Releases](https://github.com/demosthenesk/Wavedeck/releases/latest) page.

![Wavedeck at 150% zoom: main panel with spectrum analyser and seven-segment time, 10-band equalizer with its response curve, and the playlist editor](docs/screenshots/main.png)

It was built clean-room from a behaviour map of Winamp 5.9.2. That map came from REA's static inspection of the installed `winamp.exe`: its resource tree, menus, accelerator tables and string tables. No Winamp code, bitmaps or skin artwork are used. All graphics are drawn in code. Wavedeck is not affiliated with Winamp or its owners.

## Screenshots

**Four built-in themes:** Graphite Amber, Midnight Teal (with the oscilloscope), Phosphor Green and Paper Light.

![The four themes side by side: Graphite Amber, Midnight Teal, Phosphor Green and Paper Light](docs/screenshots/themes.png)

| Main menu (Options submenu) | EQ presets |
|---|---|
| ![Main menu with the Options submenu open: preferences, themes, time mode, always on top, zoom, double size, window shade, repeat, shuffle](docs/screenshots/main-menu.png) | ![Equalizer PRESETS menu with the Load submenu listing the built-in presets](docs/screenshots/eq-presets.png) |

**Jump to file (J):** type to filter the playlist, then Enter plays the track or *Play next* queues it.

![Jump to file dialog filtering the playlist for "noise"](docs/screenshots/jump-to-file.png)

**MilkDrop visualizer (Ctrl+Shift+K):** plays MilkDrop 2 presets to the music. Shown here with *Wavedeck - Ion Storm*, one of the bundled sample presets.

![The MilkDrop window playing the bundled sample preset Wavedeck - Ion Storm next to the player](docs/screenshots/milkdrop.png)

**Window shade (Ctrl+W, or double-click the title bar):** the player shrinks to one strip with the title, transport buttons and time.

![Window shade mode: a single strip with the scrolling title, mini transport buttons and time](docs/screenshots/shade.png)

*The screenshots use generated test-signal tracks.*

## Install

### AppImage (recommended)

1. Download `Wavedeck-<version>-x86_64.AppImage` from [Releases](https://github.com/demosthenesk/Wavedeck/releases/latest). Each release also has a `.sha256` checksum.
2. Make it executable and run it:

   ```bash
   chmod +x Wavedeck-1.2.0-x86_64.AppImage
   ./Wavedeck-1.2.0-x86_64.AppImage ~/Music
   ```

The AppImage bundles Python 3.12, PyGObject, GTK 3 and GStreamer with its MP3/FLAC/Ogg/Opus/AAC/WMA/APE/ALAC codecs, so nothing needs installing on Ubuntu 24.04. glibc, the graphics stack and fonts come from your system.

### From source

```bash
git clone https://github.com/demosthenesk/Wavedeck.git
cd Wavedeck
bash install.sh          # installs into ~/.local, asks for sudo only if a GStreamer/GTK package is missing
```

To try it without installing, run `python3 run.py [files or folders]`. To remove it, run `bash uninstall.sh`.

Dependencies (installed automatically if missing): `python3-gi python3-gi-cairo gir1.2-gtk-3.0 gir1.2-gstreamer-1.0 gir1.2-gst-plugins-base-1.0 gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-libav`.

### Building the AppImage

On Ubuntu 24.04:
1. Bump `__version__` in `wavedeck/__init__.py`.
2. Add an entry to `CHANGELOG.md`.
3. Run:
   ```bash
   bash packaging/build-appimage.sh      # writes ../Releases/<version>/Wavedeck-<version>-x86_64.AppImage
   ```

The script:
- installs any missing build packages with apt;
- downloads `appimagetool` into `packaging/tools/` on first use;
- collects the library closure, skipping the libraries listed in `packaging/excludelist` (every desktop system already has them);
- packs the AppImage with zstd.

Set `OUT_ROOT=/other/dir` to write somewhere else.

## Usage

```bash
wavedeck song.mp3 ~/Music/Album      # replace the playlist and play
wavedeck --enqueue more.flac         # add to the running player
wavedeck --play-pause | --next | --prev | --stop
wavedeck --milkdrop                  # open the MilkDrop visualizer window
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
- EQ and PL toggles, window shade (double-click the title bar), always on top.
- Zoom from 100% to 300% (default 150%) from Options → Zoom, Preferences, or Ctrl+Plus / Ctrl+Minus. Ctrl+D toggles 200%.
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

**MilkDrop visualizer**
- A separate window that plays MilkDrop 2 presets (`.milk`) to the music Wavedeck is playing. Open it with Visualization > MilkDrop or Ctrl+Shift+K.
- Rendering is done by libprojectM, which is bundled in the AppImage: nothing to install.
- 10 original sample presets are included. For thousands more, download the [MilkDrop 2 preset collection on archive.org](https://archive.org/details/Milkdrop252kPresetCollection.7z) (also linked from the MilkDrop settings and from *Get more presets!* in the menus), unpack it, then open MilkDrop settings (Alt+K or right-click > Settings…) and pick its preset folder. A `textures` folder next to it is found automatically, or you can set one.
- Large collections work: the list of 50,000+ presets loads in the background, and *Choose preset…* (Ctrl+K) searches it as you type.
- Keys (as in Winamp's MilkDrop): N or Space next preset (blend), H hard cut, P or Backspace previous, R random/in order, L lock the current preset, F or Alt+Enter fullscreen (or double-click), F1 key help, Esc leaves fullscreen or closes. The player's own keys (Z X C V B…) keep working in the MilkDrop window.
- Settings: preset duration (or never), blend time, hard cuts on loud beats, mesh size, frame rate, render resolution, and whether preset and song names are shown.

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
| Ctrl+Shift+K | MilkDrop window on/off | Ctrl+K / Alt+K | choose MilkDrop preset / MilkDrop settings |
| Del / Ctrl+Del / Ctrl+Shift+Del | remove / crop / clear | Ctrl+Shift+1/2/3, Ctrl+R, Ctrl+Shift+R | sort, reverse, randomize |
| Ctrl+N / Ctrl+O / Ctrl+S | new / open / save playlist | Ctrl+Alt+B / Ctrl+Alt+I | bookmark / edit bookmarks |

## Not included (yet)

- Loading `.wsz` skins.
- Winamp visualization plug-ins (`vis_*.dll`); MilkDrop presets are supported through the built-in MilkDrop window.
- The video window.
- The media library.
- Tag editing.

On GNOME Wayland, the compositor ignores "always on top" and the saved window position. Both work under an Xorg session.

## Files

- Settings: `~/.config/wavedeck/config.json`
- Last playlist: `~/.config/wavedeck/playlist.m3u8`
- To force an output (for example PipeWire), set `WAVEDECK_AUDIOSINK=pipewiresink`.

## Third-party software

The AppImage bundles [libprojectM](https://github.com/projectM-visualizer/projectm) 4.1.8 for the MilkDrop window. It is licensed under the GNU LGPL v2.1, ships as a separate shared library, and carries one small patch (`packaging/projectm/`, rebuild with `packaging/projectm/build-projectm.sh`). Its license and the patch are inside the AppImage under `usr/share/doc/libprojectm/`. The AppImage also contains GTK, GStreamer, Python and their libraries, each under its own license.

License: MIT.
