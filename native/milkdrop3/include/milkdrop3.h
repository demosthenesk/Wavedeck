/*
  libmilkdrop3 - the Wavedeck MilkDrop 3 engine (C API).

  A native OpenGL 3.3 core port of the BSD-licensed MilkDrop 3 sources (vis_milk2).
  All functions must be called from the thread that owns the OpenGL context that was current
  when md3_create() was called, with that context current.

  Phase 1: fixed-function ("MilkDrop 1") presets.
  Phase 2: pixel-shader presets (MilkDrop 2 / 3 warp and composite shaders, translated from
  HLSL to GLSL and cached on disk), blur, noise and disk textures.
*/
#ifndef MILKDROP3_H
#define MILKDROP3_H

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__GNUC__)
#define MD3_API __attribute__((visibility("default")))
#else
#define MD3_API
#endif

typedef struct md3_engine md3_engine;

/* library version, e.g. "0.1.0 (phase 1)" */
MD3_API const char *md3_version(void);

/* create an engine in the current GL context; returns NULL on failure (see md3_create_error) */
MD3_API md3_engine *md3_create(void);
MD3_API const char *md3_create_error(void);
MD3_API void md3_destroy(md3_engine *e);

/* draw one frame into the currently bound draw framebuffer, viewport 0,0,width,height */
MD3_API void md3_render(md3_engine *e, int width, int height);

/* audio: interleaved stereo float samples (-1..1), any amount, as they arrive */
MD3_API void md3_add_pcm(md3_engine *e, const float *stereo, int frames);

/* presets. blend_seconds = 0 for a hard cut. Return 1 on success. */
MD3_API int md3_load_preset_file(md3_engine *e, const char *path, float blend_seconds);
MD3_API int md3_load_preset_text(md3_engine *e, const char *text, const char *name, float blend_seconds);

/* playlist used by next/prev/random and by the automatic preset changes */
MD3_API void md3_set_playlist(md3_engine *e, const char *const *paths, int count);
MD3_API int md3_next(md3_engine *e, int hard_cut);       /* history forward, else random/sequential */
MD3_API int md3_prev(md3_engine *e);
MD3_API int md3_random(md3_engine *e, int hard_cut);
MD3_API void md3_set_random_order(md3_engine *e, int random);
/* phase 1: let next/random/automatic changes pass over presets that need pixel shaders */
MD3_API void md3_set_skip_shader_presets(md3_engine *e, int skip);
/* texture folders, separated by '\n' (the preset's own folder is searched after them) */
MD3_API void md3_set_texture_dirs(md3_engine *e, const char *dirs);
/* translated-shader cache folder ("" = no cache).  Default: $XDG_CACHE_HOME/wavedeck/md3/shaders */
MD3_API void md3_set_shader_cache_dir(md3_engine *e, const char *dir);
MD3_API void md3_set_locked(md3_engine *e, int locked);
MD3_API int md3_get_locked(md3_engine *e);

/* settings */
MD3_API void md3_set_fps(md3_engine *e, float fps);                 /* expected frame rate (hint) */
MD3_API void md3_set_mesh(md3_engine *e, int grid_x, int grid_y);   /* warp mesh, e.g. 48x36 */
MD3_API void md3_set_time_between_presets(md3_engine *e, float seconds, float random_extra); /* 0 = never */
MD3_API void md3_set_blend_times(md3_engine *e, float auto_seconds, float user_seconds);
MD3_API void md3_set_hard_cuts(md3_engine *e, int enabled, float loudness_threshold, float halflife);

/* information */
MD3_API const char *md3_get_preset_name(md3_engine *e);
MD3_API const char *md3_get_preset_path(md3_engine *e);
MD3_API int md3_get_playlist_index(md3_engine *e);
MD3_API unsigned md3_get_preset_serial(md3_engine *e);   /* changes whenever a preset is loaded */
MD3_API int md3_preset_uses_shaders(md3_engine *e);      /* 1 if the preset has warp/comp shaders */
/* after the first frame with the current preset: bit 0 warp shader in use, bit 1 warp shader
   failed (the preset's default shader is drawn instead), bit 2 comp in use, bit 3 comp failed */
MD3_API int md3_get_shader_status(md3_engine *e);
MD3_API const char *md3_get_shader_log(md3_engine *e);   /* full log of the last shader failure */
MD3_API const char *md3_get_preset_errors(md3_engine *e); /* all errors since the last preset load, one per line */
MD3_API float md3_get_preset_rating(md3_engine *e);
MD3_API const char *md3_get_last_error(md3_engine *e);
MD3_API unsigned md3_get_error_serial(md3_engine *e);
MD3_API float md3_get_fps(md3_engine *e);
/* out[0..5] = bass, mid, treb, bass_att, mid_att, treb_att */
MD3_API void md3_get_audio_levels(md3_engine *e, float *out6);
MD3_API int md3_is_blending(md3_engine *e);

/* ---- phase 3: MilkDrop 3 features ---- */
/* Preset loads are asynchronous: the shaders of the new preset are prepared in the background and
   the switch happens when they are ready (md3_get_preset_serial() changes then). */
MD3_API int md3_load_pending(md3_engine *e);             /* 1 while a requested preset is being prepared */
MD3_API int md3_load_index(md3_engine *e, int playlist_index, float blend_seconds);
MD3_API void md3_set_prefetch(md3_engine *e, int on);    /* keep the next preset ready (default on) */
MD3_API int md3_prefetch_ready(md3_engine *e);

/* blending patterns and double presets (.milk2; md3_load_preset_file() reads them too) */
MD3_API const char *md3_pattern_name(int index);         /* 0..29; other values: "classic" */
MD3_API int md3_pattern_count(void);
MD3_API void md3_set_double_mode(md3_engine *e, int on);  /* F9 */
MD3_API int md3_get_double_mode(md3_engine *e);
MD3_API int md3_get_double_shown(md3_engine *e);       /* a double preset is on screen (F9 pair or .milk2) */
MD3_API void md3_set_pattern_mode(md3_engine *e, int mode); /* -2 classic MilkDrop 2 blends, -1 random, 0..29 */
MD3_API int md3_get_pattern_mode(md3_engine *e);
MD3_API int md3_get_current_pattern(md3_engine *e);
MD3_API void md3_next_pattern(md3_engine *e, int dir);    /* p */
MD3_API void md3_set_reverse_patterns(md3_engine *e, int on); /* : */
MD3_API int md3_get_reverse_patterns(md3_engine *e);
MD3_API void md3_step_forced_progress(md3_engine *e);     /* P: +5% */
MD3_API void md3_release_forced_progress(md3_engine *e);  /* ; */
MD3_API void md3_set_forced_progress(md3_engine *e, float p); /* <0 releases */
MD3_API float md3_get_forced_progress(md3_engine *e);     /* -1 = not forced */
MD3_API float md3_get_blend_progress(md3_engine *e);      /* what is shown now */
MD3_API void md3_set_direction_mode(md3_engine *e, int mode); /* U: 0 inward, 1 outward, 2 automatic */
MD3_API int md3_get_direction_mode(md3_engine *e);
MD3_API void md3_swap_double(md3_engine *e);              /* u */
MD3_API void md3_reroll_pattern(md3_engine *e);           /* o */
MD3_API void md3_set_blocked_slot(md3_engine *e, int slot); /* b: 0 none, 1 preset 1, 2 preset 2 */
MD3_API int md3_get_blocked_slot(md3_engine *e);
MD3_API const char *md3_get_slot_name(md3_engine *e, int slot);  /* 1 = preset 1 (the older), 2 = current */
MD3_API const char *md3_get_slot_path(md3_engine *e, int slot);
/* the preset as text: slot 1/2 = one preset (.milk); slot 2 in double mode = the pair (.milk2) */
MD3_API const char *md3_export_preset(md3_engine *e, int slot);

/* shader locks (D), mash-ups (a/A z/Z M ! @) */
MD3_API void md3_set_shader_lock(md3_engine *e, int mode); /* bit 0 comp, bit 1 warp */
MD3_API void md3_cycle_shader_lock(md3_engine *e);
MD3_API int md3_get_shader_lock(md3_engine *e);
MD3_API int md3_mini_mashup(md3_engine *e);
MD3_API int md3_deep_mashup(md3_engine *e);
MD3_API int md3_undo(md3_engine *e, int which);            /* 0 mini mash-up, 1 deep mash-up / M menu */
MD3_API int md3_random_shader(md3_engine *e, int warp);   /* 1 warp (!), 0 comp (@) */
/* the M menu: paths[0..4] = general, motion+equations, waves/shapes, warp shader, comp shader;
   NULL or "" keeps the current preset's part */
MD3_API int md3_load_mashup(md3_engine *e, const char *const *paths);

/* colours and effects (comp-shader lines "//MilkDrop3 <Name> Mode:") */
MD3_API int md3_toggle_effect(md3_engine *e, const char *name);
MD3_API int md3_effect_on(md3_engine *e, const char *name);
MD3_API const char *md3_effects_on(md3_engine *e);       /* comma-separated names */
MD3_API int md3_cycle_f11(md3_engine *e);                 /* returns the new F11 index, -1 = off */
MD3_API const char *md3_f11_name(int index);
MD3_API int md3_color(md3_engine *e, int soft);           /* c */
MD3_API int md3_color_undo(md3_engine *e);                /* C */
MD3_API int md3_brightness(md3_engine *e, int dir);
MD3_API int md3_sharpness(md3_engine *e, int dir);
MD3_API void md3_cycle_wave_mode(md3_engine *e, int dir); /* w / W */
MD3_API int md3_get_wave_mode(md3_engine *e);
MD3_API void md3_set_hard_cut_mode(md3_engine *e, int mode); /* F8: 0 off, 1..7 hardcut1..7 */
MD3_API int md3_get_hard_cut_mode(md3_engine *e);
MD3_API const char *md3_get_values(md3_engine *e, int page); /* N: 1 live values, 2 q variables */

/* sprites */
MD3_API void md3_set_sprite_dirs(md3_engine *e, const char *dirs); /* '\n'-separated */
MD3_API int md3_sprite_load_image(md3_engine *e, const char *path);
MD3_API int md3_sprite_launch(md3_engine *e, const char *sprites_ini, int number);
MD3_API void md3_sprite_kill(md3_engine *e, int which);    /* 0 newest, 1 oldest, 2 all */
MD3_API int md3_sprite_unblock(md3_engine *e);             /* g */
MD3_API int md3_sprite_set(md3_engine *e);                 /* store the current sprite in the preset: 1-3, 0 = full */
/* keys: layer 0-4, blend 0-10, blend_step +-1, alpha, burn, move_x, move_y, center, size (+-),
   size_reset, repeat, rot 0/1/2, speed (+-), rot_reset, colorkey, fx 0-6 */
MD3_API int md3_sprite_prop(md3_engine *e, const char *key, float value);
MD3_API const char *md3_sprite_info(md3_engine *e);
MD3_API int md3_sprite_count(md3_engine *e);

/* phase 4: MilkDrop 3.40 presets (.milk3 buffers, Shadertoy passes, beat analysis, mouse, 3D) */
MD3_API void md3_set_sample_rate(md3_engine *e, int hz);    /* of the PCM given to md3_add_pcm (default 44100) */
/* mouse over the visualizer: x, y 0..1 from the top left (-1 = outside), buttons bit 0 = left */
MD3_API void md3_set_mouse(md3_engine *e, float x, float y, int buttons);
MD3_API int md3_preset_uses_mouse(md3_engine *e);           /* 1: a left-drag goes to the preset */
/* the 43 read-only MilkDrop 3 values (beat_pulse ... webcam_motion_y, order of md3_extra_name) */
MD3_API int md3_get_extra(md3_engine *e, double *out, int max);
MD3_API const char *md3_extra_name(int index);

/* phase 5: the preset editor */
/* the edited preset (a whole .milk / .milk2 / .milk3 text) replaces the one on screen at once,
   keeping the feedback picture and the .milk3 buffers; slot 1 = preset 1 of the double preset shown,
   2 = the current preset. Errors: md3_get_preset_errors() once md3_load_pending() is 0. */
MD3_API int md3_apply_edit(md3_engine *e, const char *text, const char *name, const char *path, int slot);
/* live values: "key=value" lines with the .milk keys (zoom=1.02, wavecode_3_r=0.5, ...); code is not touched */
MD3_API int md3_set_preset_values(md3_engine *e, const char *text, int slot);
/* the effects of md3_toggle_effect: "name<TAB>top(0/1)<TAB>shader line" per line */
MD3_API const char *md3_effect_list(void);

#ifdef __cplusplus
}
#endif
#endif
