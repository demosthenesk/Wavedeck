# libmilkdrop3 — the Wavedeck MilkDrop 3 engine

A native C++17 / OpenGL 3.3 core port of the BSD-licensed MilkDrop 3 sources (`vis_milk2`,
Nullsoft 2005-2013 and Maxim Volskiy 2018) with the upstream WDL **ns-eel2** expression compiler
(x86-64 JIT). It is independent of the projectM-based MilkDrop 2 viewer in Wavedeck.

Status: **phase 5** (Wavedeck 1.6.0, "MilkDrop 3 (preview)" with the preset editor).

* Phase 1 — fixed-function ("MilkDrop 1-era") presets: per-frame / per-vertex equations and the
  warp mesh, simple and custom waves, custom shapes (incl. textured and instanced), borders,
  motion vectors, darken-center, decay / gamma / video echo / brighten / darken / solarize /
  invert / wrap, audio analysis (FFT, bass / mid / treb and their `_att` values) and the classic
  soft blends between presets (directional, plasma and radial wipes).
* Phase 2 — MilkDrop 2 / 3 pixel-shader presets: warp and composite shaders (Direct3D 9 HLSL,
  ps_2_0 … ps_3_0) translated to GLSL 3.30 with glslang's HLSL front end and SPIRV-Cross, with a
  disk cache; blur1–3 (with blurN_min/max and edge darkening), the noise textures
  (noise_lq/lq_lite/mq/hq, noisevol_lq/hq), disk textures (jpg/png/tga/bmp/gif via stb_image,
  dds via a small reader of our own), rand00–rand15 random textures (with name filters such as
  `rand03_smalltiled`), all shader inputs (texsize_*, aspect, q1–q32, rand_preset/frame,
  roam/slow_roam, rot_* matrices, hue_shader, time/fps/frame/progress, bass/mid/treb/vol and
  `_att`, GetMain/GetPixel/GetBlur1–3, lum) and blending between any two presets (with or without
  shaders), as in `milkdropfs.cpp`.
* Phase 3 — MilkDrop 3 features (written from the MilkDrop 3 manual and the observed file
  formats; no code from the closed MilkDrop 3.40 releases): double presets (`.milk2`) with 30
  blending patterns of our own (`src/patterns.cpp`), pattern blends and their controls (forced
  progress, order, swap, direction, random values, blocking); mash-ups (mini, deep, the five-part
  menu, random warp / comp shader, 3 undo steps) and shader locks with partial preset imports
  (`CState::Import` flags, as in vis_milk2); colours and effects as `//MilkDrop3 <Name> Mode:`
  lines in the composite shader (`src/effects.cpp`); hard-cut modes 1–7; live values;
  `CState::ExportText` (.milk / .milk2 writing); sprites (`src/sprites.cpp`: the vis_milk2
  sprite code plus `[SPRITEn_BEGIN]` sections, five layers, eleven blend modes, sprites.ini).
  Preset changes no longer stall (`src/jobs.cpp`): shader translation, the driver's GLSL compile
  and link (in a second EGL context shared with the caller's) and texture decoding / uploads run
  on a worker thread, the switch happens when everything is ready, and the next preset is
  prepared in advance.
* Phase 4 — MilkDrop 3.40 presets (behaviour from the MilkDrop 3.40 manual and its sample files;
  clean-room, no code from the closed releases): `.milk3` Common code and buffers A–D
  (`src/buffers.cpp`: ping-pong float targets, 16/32 bit, mipmaps, scale, the manual's frame-read
  rules), Shadertoy-style `mainImage()` passes and the `md_` prefix (GLSL-ish -> HLSL in
  `src/hlsl.cpp`, bottom-left origin), shader errors with line numbers (`#line` source strings:
  `bufA(12): ...`), equation errors with line numbers (`per_frame_12: ...`), beat / onset / band /
  voice analysis (`src/beat.cpp`, our own: STFT spectral flux, autocorrelation tempo over four
  period multiples, comb-filter phase with a phase-locked beat clock), get_fft* / get_wave* and
  sampler_fft / sampler_wave, mouse, the 3D camera, smooth thick lines and "draw into" targets
  (`src/draw3d.cpp`), q1–q64, t1–t16, 16 waves / shapes, webcam values = 0 (black sampler).
* Phase 5 — the preset editor (Wavedeck's `md3_editor.py`, like MilkDrop 3's MilkPanel) and the m menu:
  * `md3_apply_edit` replaces the preset on screen at once, or preset 1 of a double preset. The
    feedback picture and the `.milk3` buffer targets are kept. Errors go to md3_get_preset_errors
    after the commit.
  * `md3_set_preset_values` changes values live (`CState::ApplyText(live)`: only the keys given).
  * `md3_effect_list` gives the effect lines.
  * `GlobalSpeed`: each preset has its own clock (the per-preset animation speed).
  * The beat analyser got an octave stage: T/2, T or 2T, from a log-Gaussian tempo prior and the
    kick / snare onset strength at the in-between beats.

## Build

    deps/build-deps.sh                                      # glslang + SPIRV-Cross (static), once
    cmake -S . -B build -G Ninja && cmake --build build     # needs g++, cmake, nasm

`deps/build-deps.sh` clones pinned commits of glslang and SPIRV-Cross, applies the small patch in
`deps/patches/` (a missing final `return` is a warning, as with Microsoft's D3D9-era compiler)
and installs static libraries into `deps/prefix` (or pass `-DMD3_DEPS_PREFIX=...`).

Outputs `build/libmilkdrop3.so.0`, `build/md3_render_test` (headless EGL test driver) and
`build/eel_test`, `build/md3_hlsl_test` (shader translation only, no GL) and `build/md3_beat_test` (beat analysis on generated or raw audio).
`tests/compare.sh out.png FRAME preset...` renders presets with this engine and with projectM side
by side; `tests/batch_run.py LIST OUT` runs the acceptance batch (load + render every preset of a
list in parallel worker processes, then summarise the failure reasons).

## API (include/milkdrop3.h)

All calls must come from the thread whose OpenGL 3.3 core context was current at `md3_create()`.
`md3_render()` draws into the framebuffer bound at the time of the call (viewport 0,0,w,h) and
restores that binding.

| call | purpose |
|---|---|
| `md3_create()` / `md3_destroy()` / `md3_create_error()` | life cycle |
| `md3_render(e, w, h)` | draw one frame |
| `md3_add_pcm(e, stereo_float, frames)` | feed audio (interleaved stereo, -1..1) |
| `md3_load_preset_file(e, path, blend_s)` / `md3_load_preset_text(e, text, name, blend_s)` | load a preset (0 = hard cut) |
| `md3_set_playlist(e, paths, n)` | list used by next/prev/random and automatic changes |
| `md3_next(e, hard)` / `md3_prev(e)` / `md3_random(e, hard)` | navigation (with history) |
| `md3_set_random_order`, `md3_set_locked`/`md3_get_locked`, `md3_set_skip_shader_presets` | behaviour |
| `md3_set_texture_dirs(e, "dir1\ndir2")`, `md3_set_shader_cache_dir(e, dir)` | texture folders; translated-shader cache (default `$XDG_CACHE_HOME/wavedeck/md3/shaders`, `""` = off, or `WAVEDECK_MD3_NO_CACHE=1`) |
| `md3_get_shader_status(e)`, `md3_get_shader_log(e)` | which shaders are in use / fell back, and the last compiler log |
| `md3_set_fps`, `md3_set_mesh`, `md3_set_time_between_presets`, `md3_set_blend_times`, `md3_set_hard_cuts` | settings |
| `md3_get_preset_name/path/serial`, `md3_get_playlist_index`, `md3_preset_uses_shaders`, `md3_get_preset_rating`, `md3_get_last_error/error_serial`, `md3_get_fps`, `md3_get_audio_levels`, `md3_is_blending` | information |
| `md3_load_pending`, `md3_load_index`, `md3_set_prefetch`/`md3_prefetch_ready` | asynchronous loading (phase 3): loads are switched to when ready; `md3_get_preset_serial` changes then |
| `md3_set_double_mode`, `md3_get_double_shown`, `md3_set_pattern_mode`, `md3_next_pattern`, `md3_set/step/release_forced_progress`, `md3_set_reverse_patterns`, `md3_set_direction_mode`, `md3_swap_double`, `md3_reroll_pattern`, `md3_set_blocked_slot`, `md3_get_slot_name/path`, `md3_export_preset`, `md3_pattern_name` | double presets and patterns |
| `md3_set_shader_lock`/`md3_cycle_shader_lock`, `md3_mini_mashup`, `md3_deep_mashup`, `md3_load_mashup`, `md3_undo`, `md3_random_shader` | locks and mash-ups |
| `md3_toggle_effect`, `md3_effect_on`, `md3_effects_on`, `md3_cycle_f11`, `md3_color`/`md3_color_undo`, `md3_brightness`, `md3_sharpness`, `md3_cycle_wave_mode`, `md3_set_hard_cut_mode`, `md3_get_values` | colours, effects, waves, hard cuts, live values |
| `md3_set_sprite_dirs`, `md3_sprite_load_image`, `md3_sprite_launch`, `md3_sprite_kill`, `md3_sprite_unblock`, `md3_sprite_set`, `md3_sprite_prop`, `md3_sprite_info`, `md3_sprite_count` | sprites |
| `md3_set_sample_rate`, `md3_set_mouse`, `md3_preset_uses_mouse`, `md3_get_extra`, `md3_extra_name` | phase 4: PCM sample rate, mouse, the 43 MilkDrop 3 read-only values (beat_pulse … webcam_motion_y) |
| `md3_apply_edit(e, text, name, path, slot)`, `md3_set_preset_values(e, "key=value\n...", slot)`, `md3_get_preset_errors`, `md3_effect_list()` | phase 5 (editor): apply an edited preset at once (feedback and buffers stay), live values, errors with lines, the effect lines |

## Porting notes

* `src/render.*` emulates the Direct3D 9 fixed-function state MilkDrop uses (one GLSL program,
  D3DCOLOR vertex colours as BGRA bytes, texture V flipped, MilkDrop's `OrthoLH(2,-2)` Y flip).
* D3D9 half-texel offsets are removed; the warp pass emulates 8-bit truncation so decaying images
  fade to black as on D3D9-era hardware.
* The render-target size equals the output size; wave modes 2/3/5 use the nearest of the
  original 256/512/1024/2048 texture-size cases.
* Presets are parsed from memory; `int()` is added to ns-eel2 as `floor()` (vis_milk2's ns-eel maps
  `int` to `floor`);
  ns-eel2 is built with `NSEEL_EEL1_COMPAT_MODE` (MilkDrop's `if/above/below/equal/bnot/
  sigmoid/band/bor/megabuf/gmegabuf/exec2/exec3`).

### Pixel shaders (phase 2)

* The preset text is wrapped exactly like `LoadShaderFromMemory()` does it (shared include, the
  warp/comp `#define`s, `shader_body` → `void PS(...)`, `float3 ret = 0;` and the final
  `_return_value` line), then glslang (HLSL, DX9-compatible mode) → SPIR-V → SPIRV-Cross →
  GLSL 3.30.  The constants become one flat `vec4` array that the engine fills by name; the
  `float4x3` rotation matrices are passed as four rows and rebuilt with a constructor.
* D3DX accepts things glslang does not; these are fixed up in the source text or the include:
  writable constants (`time *= 0.4` — the shader gets writable copies), non-static globals
  (made `static`, so their initializers work), `sampler` → `sampler2D`/`sampler3D`,
  `= sampler_state {...}` initializers, `-(a < b)` (glslang parser bug), `float1` types,
  flattened `{scalars}` initializers for vector arrays, `refract`/`normalize`/`faceforward` with
  vector→scalar truncation, and — important for the look of many presets — D3D9's
  `sqrt/rsqrt/log/log2/log10/pow` working on |x| (the ps_2/3 `rsq`/`log` instructions take the
  absolute value; GLSL would return NaN, i.e. black).
* A shader that still fails falls back to the shader MilkDrop generates from the preset's own
  settings (decay, gamma, echo, brighten, …), and the error is reported (`md3_get_last_error`).
* MilkDrop 1-era presets (no PSVERSION) keep the fixed-function path, MilkDrop 2+ presets
  without shader text get MilkDrop's generated shaders, as in the original.
* The composite pass reads the previous warp target, like `ApplyShaderParams(TEX_VS)` in the
  original; blur passes read the same image.
* Render targets are stored top row first like Direct3D surfaces, so D3D texture coordinates are
  used unchanged (only the image handed to the caller is flipped); images load top row first too.
* Textures are found case-insensitively in the texture folders and then the preset's folder;
  every folder is indexed once (cached in `~/.cache/wavedeck/md3/`, revalidated by the folder's
  mtime), so lookups and rand00–15 picks stay fast with thousands of files.  Loaded images are
  evicted like `EvictSomeTexture()` (oldest/biggest first, never those of the current or
  blend-from preset).
* Shaders are compiled at the start of the next frame (where the GL context is current) instead
  of with the multi-frame `LoadPresetTick()` machine.  Translations are cached on disk
  (pruned to ~6000 files / 96 MB).
* Runaway preset code: WDL's x86-64 JIT got a shared iteration budget (`NSEEL_loop_budget`,
  `GLUE_BUDGET_BYTES` in `third_party/WDL/eel2/glue_x86_64_sse.h`): every `loop()`/`while()`
  iteration uses one, and when the budget of one code run is spent all running loops stop.  The
  engine sets 16M per per-frame/init run, 2M per wave/shape run and 64K per per-vertex/per-point
  run (`md3_eel_exec` in `src/state.h`).  A single loop keeps MilkDrop's 1,048,576 cap; nested
  `while()`s (found in real presets) can no longer run for hours.
* glslang can crash on unusual input, so translations run in a helper process (forked once,
  reused over a socket, restarted after a crash, killed after 10 s); such a shader just falls back.
