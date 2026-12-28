# Changelog

## 1.6.0 (2026-12-28)
- **MilkDrop 3 preset editor**, like MilkDrop 3's MilkPanel. Open it in the MilkDrop 3 window with File > Edit preset or Ctrl+E. It can be its own window or docked at the right of the picture. The preset is locked while you edit it.
  - **Code**: init, per-frame, per-vertex, Common, buffers A–D (with their format, mipmap and scale), warp and comp, and the init / per-frame / per-point code of the 16 custom waves and 16 shapes.
    - Syntax colouring for EEL and HLSL / Shadertoy code, line numbers, Ctrl+Space completion of the MilkDrop variables and functions, and an F9 quick reference.
    - Ctrl+Enter applies the preset at once and keeps the picture's feedback and the `.milk3` buffers.
    - Errors come back with their exact line, listed and marked in the code.
    - Uses GtkSourceView 4 (bundled in the AppImage), or its own highlighter where that is missing.
  - **Parameters**: sliders for motion, the simple waveform (with thickness and *draw into*), borders, motion vectors, decay / gamma / echo / blur ranges / shader versions and the FFT settings. They apply live; Shift gives fine steps.
  - **Waves / Shapes**: a list with on / off, copy / paste, import / export of `.wave` / `.shape` files (MilkDrop 3's format) and the properties of each wave and shape.
  - **Effects**: red / green / blue / brightness / sharpness sliders, the effect buttons, and the speed of the preset (saved with it as `GlobalSpeed`, as MilkPanel does).
  - **Mash-up**: the five parts from presets you choose. **Sprites**: the three sprite slots of a preset.
  - **Saving**: `.milk`, `.milk2` or `.milk3` is chosen from the content, and you can choose another. Save as writes into `~/.local/share/wavedeck/md3/presets/`.
    - Overwriting asks first. A preset from your collections is never changed without asking: Save offers a copy instead.
    - Undo / redo, and Revert to file.
    - A preset that is opened and saved without changes is written back byte for byte.
- **m menu** over the picture, as in the MilkDrop 3 manual: MOTION, custom shapes, custom waves, simple waveform, borders and motion vectors, post-processing, edit … code, preset mash-up.
  - Keys: Up / Down, Right / Enter, Left, PgUp / PgDn (faster), Shift (slower), Esc (cancel / close).
  - Values change live on the running preset.
- Beat detection: the tempo no longer jumps an octave at the extremes (70 BPM was read as 140, 174 as 87). Generated tracks from 65 to 185 BPM are all measured within 2 BPM.
- libmilkdrop3 0.5.0: md3_apply_edit, md3_set_preset_values, md3_effect_list; `GlobalSpeed` (per-preset animation speed).
- Tests: an automated editor test on a virtual display, with these checks:
  - every section is edited and the picture changes;
  - errors point to the exact line;
  - saving and reloading in all three formats;
  - 95 local presets saved back byte for byte.

## 1.5.0 (2026-12-28)
- **MilkDrop 3.40 presets** in the MilkDrop 3 (preview) window (libmilkdrop3 0.4.0):
  - **`.milk3` presets**: Common code and buffers A–D (four extra full-screen passes that remember their last frame, 16- or 32-bit floating point, optional mipmaps, 0.125×–4× of the screen size), run in MilkDrop 3's order — per-frame, per-vertex, buffers A to D, warp, waves and shapes, comp. A buffer reads an earlier buffer of the same frame and itself or later buffers from the last frame; warp and comp read this frame. `.milk3` presets load, and saving a preset with buffers writes a `.milk3`.
  - **Shadertoy-style passes**: a buffer or the comp can be a `mainImage()` in GLSL style (vec types, mix, fract, mod, texture, textureLod, texelFetch, atan(y, x) are translated), with iTime, iTimeDelta, iFrame, iResolution, iMouse, iDate, iChannelResolution, `#define iChannel0 sampler_fc_bufA` and the `md_` prefix for MilkDrop values; the origin is at the bottom left. `break`, early `return`, `continue`, `[loop]`, `[unroll]`, `[branch]` and `[fastopt]` work.
  - **Beat, onsets, bands and voice** (our own analysis): beat_pulse, beat_phase, beat_bpm, beat_conf, beat_count, bar_phase, onset, onset_kick / _snare / _hat, band1–band8 with the manual's frequency ranges (and _att), voice / voice_att — in every equation and shader. Generated 120, 128 and 140 BPM tracks are measured within 0.2 BPM. daw_* values are 0 (4/4 signature) without the MilkDrop3 Send plug-in, which is not part of Wavedeck.
  - **Sound in shaders**: get_fft, get_fft_hz, get_fft_peak, get_fft_peak_hz, get_wave, get_wave_left / _right, sampler_fft (with the presets' FFTAttack / FFTDecay / FFTPeak / FFTPeakHold) and sampler_wave.
  - **Mouse**: mouse.x / .y / .z in equations and `mouse` in shaders; when a preset uses the mouse, a left-drag goes to the preset instead of moving the window.
  - **3D**: the camera (cam3d, cam_x/y/z, cam_yaw/pitch/roll, cam_dist, cam_zoom), depth for wave points and shapes, shape tilt (ang_x, ang_y).
  - **Smooth thick lines** (wave_thickness, the waves' thickness, also per point) and **draw into** for waves, shapes and the simple waveform: the main picture, buffer A–D, only the picture the comp reads, or on top.
  - 16 custom waves and 16 shapes, q1–q64, t1–t16, shapes with up to 500 sides; megabuf / gmegabuf / memcpy / memset / freembuf / stack_* / mem_* in equations.
  - Error messages with line numbers: shader errors as `bufA(12): …` / `common(3): …`, equation errors as `per_frame_12: unknown function 'foo'`.
  - Webcam presets run: the webcam values stay 0 and sampler_webcam is black (no camera capture).
  - Effects and random colours also work on Shadertoy-style comps.
  - Tested with the presets of MilkDrop 3.40 on this computer (not included in Wavedeck): all 18 `.milk3` and all 337 `.milk` now compile and render (was 96.4%), and all 403 `.milk2`.

## 1.4.0 (2026-12-27)
- **MilkDrop 3 features** in the MilkDrop 3 (preview) window (libmilkdrop3 0.3.0):
  - **Double presets** (`.milk2`): two presets on screen at once, joined by one of 30 blending patterns (zoom, side, plasma, plasma2, plasma3, cercle, square, snail, snail2, snail3, triangle, donuts, corner, patches, checkerboard, bubbles, stars, stars2, clock, nuclear, arrow, cisor, wave, curtain, vertical, horizontal, linesvertical, lineshorizontal, cross, cross2). `.milk2` files load and save, with their pattern, progress, direction and random values. F9 pairs the next preset with the current one; p, P, ;, :, u, U, o, b and B change the pattern, progress, order, swap, direction, random values, blocking and blend time. Soft blends can use the patterns too (MilkDrop 3 settings).
  - **Mash-ups**: a / A mini mash-up and back, z / Z deep mash-up of all five parts and back (3 steps each), the M menu (keys 1–5, arrows, h / H, Enter, Esc, S), ! and @ for a random warp or comp shader.
  - **Colours and effects**: c / C random colours with 3 steps back; F11 steps through solarize, invert, burn, blow, rainbow, shadows, lava, rotate, flip, split, multiplicate and off; the Effects menu has more (monochrome, brightness, sharpness, soft colours, zoom, RadX/RadY, flips, red dot) and they combine. As in MilkDrop 3 they are lines in the composite shader, saved with the preset. D locks the comp shader, the warp shader, both or none across preset changes.
  - **F keys**: F2 maximum FPS (30 … 360, unlimited), F3 time between presets, F4 / F5 / F6 name, FPS and rating on screen, F7 always on top → borderless → normal, F8 hard cuts on the music (hardcut1–7, as in the MilkDrop 3 manual), F9 double presets, F11 effects.
  - **Presets**: L opens the MilkDrop 3 preset list (type to search, F filters .milk / .milk2 / .milk3 / all, `.milk2` and `.milk3` in their own colours, Enter / Space load, Insert renames, Delete deletes); S saves the preset (or the double preset) as a new file in `~/.local/share/wavedeck/md3/presets/`; + / − rate it (ratings are kept in Wavedeck's own file, not in the presets); e / E add to / remove from a playlist, and playlist `.txt` files load and stop; ` ~ and Scroll Lock lock; r random / in order; Ctrl+Delete then Delete moves a preset to the trash after asking. Wavedeck never changes or overwrites your preset collections.
  - **Sprites and messages**: up to three sprites stored in a preset (`[SPRITEn_BEGIN]`), sprites and messages on the number keys from `sprites.ini` / `messages.ini` (examples are created in `~/.config/wavedeck/md3/`), K, 00–99, *, j / J blend modes (11 modes), g, Delete / Shift+Delete / Ctrl+Shift+Delete / Ctrl+K, Ctrl+T; right-drag moves a sprite and the wheel resizes it; pictures, presets, playlists and folders can be dropped on the window.
  - N shows the live values, then the q variables; w / W change the waveform; F1 shows all the keys; Ctrl+arrows control the player.
  - A **menu bar** like MilkDrop 3's: File, Effects, Double, Sprites, Playlist, Options, Help.
  - **No more pauses on preset changes**: the next preset is prepared in the background — shader translation, the driver's shader compiler (in a second, shared OpenGL context) and the texture uploads — and is switched to when it is ready; the next random preset is kept ready in advance. At 1280×720, 1,000 hard cuts (one every 0.3 s) gave no frame longer than 40 ms.
  - Tested with all 403 local `.milk2` files and an automated key test of every implemented key on a virtual display. Wavedeck's own sample presets now include three double presets.

## 1.3.0 (2026-12-27)
- **MilkDrop 3 (preview)** (Visualization > MilkDrop 3 (preview), or `wavedeck --milkdrop3`): Wavedeck's own MilkDrop engine, a native C++17 / OpenGL 3.3 port of the BSD-licensed MilkDrop 3 sources (libmilkdrop3). It runs next to the projectM-based MilkDrop window, which is unchanged.
  - Pixel-shader presets: the Direct3D 9 HLSL warp and composite shaders of MilkDrop 2 / 3 presets are translated to OpenGL (glslang + SPIRV-Cross) and cached in `~/.cache/wavedeck/md3/`. Blur 1–3, noise textures, disk textures (jpg, png, tga, bmp, gif, dds), random textures (rand00–rand15) and blending between any two presets work as in MilkDrop.
  - Tested on a collection of 141,481 presets: 99.4% of the 113,377 presets with pixel shaders compile and render (99.5% of all presets), with no crashes. A preset whose shader cannot be translated is drawn with the shader MilkDrop would generate from its own settings.
  - Several preset folders (or one parent folder) in MilkDrop 3 settings (Alt+K in its window); `.milk` and `.mil` presets. Folders of 140,000+ presets are scanned in the background and cached, and *Choose MilkDrop 3 preset…* (Ctrl+K in its window) searches them as you type.
  - Presets with shaders are no longer skipped (the option moved to MilkDrop 3 settings, off by default); the S key no longer toggles it.
  - Robust against bad presets: runaway `loop()`/`while()` code is bounded (a shared iteration budget per run of the code; a single loop keeps MilkDrop's 1,048,576 limit), and the shader translator runs in a separate helper process, so a preset that crashes it only falls back to its default shader.
  - Images keep MilkDrop's orientation (Direct3D texture coordinates; projectM shows some presets upside down).
- AppImage: libmilkdrop3 is bundled with its licences (BSD-3, zlib, glslang, SPIRV-Cross, stb) in `usr/share/doc/libmilkdrop3/`.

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
