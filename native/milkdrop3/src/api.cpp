// libmilkdrop3 - C API wrapper around md3::Engine.
#include "milkdrop3.h"
#include "engine.h"

#include <algorithm>
#include <string>
#include <vector>

struct md3_engine {
    md3::Engine eng;
    std::string name, path, text, tmp, slotName, slotPath, effects, sprites;
};

static std::string g_create_error;

extern "C" {

const char *md3_version(void) { return "0.5.0 (phase 5: preset editor)"; }

md3_engine *md3_create(void)
{
    md3_engine *e = new md3_engine();
    std::string err;
    if (!e->eng.Init(err)) {
        g_create_error = err;
        delete e;
        return nullptr;
    }
    g_create_error.clear();
    return e;
}

const char *md3_create_error(void) { return g_create_error.c_str(); }

void md3_destroy(md3_engine *e) { delete e; }

void md3_render(md3_engine *e, int width, int height)
{
    if (e) e->eng.Render(width, height);
}

void md3_add_pcm(md3_engine *e, const float *stereo, int frames)
{
    if (e) e->eng.AddPCM(stereo, frames);
}

int md3_load_preset_file(md3_engine *e, const char *path, float blend_seconds)
{
    if (!e || !path) return 0;
    return e->eng.LoadPresetFile(path, blend_seconds) ? 1 : 0;
}

int md3_load_preset_text(md3_engine *e, const char *text, const char *name, float blend_seconds)
{
    if (!e || !text) return 0;
    e->eng.m_requestPath.clear();
    return e->eng.LoadPresetText(text, name ? name : "", blend_seconds) ? 1 : 0;
}

void md3_set_playlist(md3_engine *e, const char *const *paths, int count)
{
    if (!e) return;
    std::vector<std::string> v;
    for (int i = 0; i < count; i++)
        if (paths[i]) v.emplace_back(paths[i]);
    e->eng.SetPlaylist(v);
}

int md3_next(md3_engine *e, int hard_cut)
{
    if (!e) return 0;
    return e->eng.NextPreset(hard_cut ? 0.0f : e->eng.BlendTimeUser()) ? 1 : 0;
}

int md3_prev(md3_engine *e)
{
    if (!e) return 0;
    return e->eng.PrevPreset(0.0f) ? 1 : 0;
}

int md3_random(md3_engine *e, int hard_cut)
{
    if (!e) return 0;
    return e->eng.LoadRandomPreset(hard_cut ? 0.0f : e->eng.BlendTimeUser()) ? 1 : 0;
}

void md3_set_random_order(md3_engine *e, int random) { if (e) e->eng.SetSequential(!random); }
void md3_set_skip_shader_presets(md3_engine *e, int skip) { if (e) e->eng.SetSkipShaderPresets(skip != 0); }
void md3_set_texture_dirs(md3_engine *e, const char *dirs)
{
    if (!e) return;
    std::vector<std::string> v;
    std::string cur;
    for (const char *p = dirs ? dirs : ""; ; p++) {
        if (*p == '\n' || *p == 0) {
            if (!cur.empty()) v.push_back(cur);
            cur.clear();
            if (!*p) break;
        } else {
            cur += *p;
        }
    }
    e->eng.SetTextureDirs(v);
}
void md3_set_shader_cache_dir(md3_engine *e, const char *dir) { if (e) e->eng.SetShaderCache(dir ? dir : ""); }
int md3_get_shader_status(md3_engine *e) { return e ? e->eng.ShaderStatus() : 0; }
const char *md3_get_shader_log(md3_engine *e) { return e ? e->eng.ShaderLog().c_str() : ""; }
const char *md3_get_preset_errors(md3_engine *e) { return e ? e->eng.m_presetErrors.c_str() : ""; }
void md3_set_locked(md3_engine *e, int locked) { if (e) e->eng.SetLocked(locked != 0); }
int md3_get_locked(md3_engine *e) { return e && e->eng.Locked() ? 1 : 0; }
void md3_set_fps(md3_engine *e, float fps) { if (e) e->eng.SetFpsHint(fps); }
void md3_set_mesh(md3_engine *e, int gx, int gy) { if (e) e->eng.SetMeshSize(gx, gy); }

void md3_set_time_between_presets(md3_engine *e, float seconds, float random_extra)
{
    if (e) e->eng.SetTimeBetweenPresets(seconds, random_extra);
}

void md3_set_blend_times(md3_engine *e, float auto_seconds, float user_seconds)
{
    if (e) e->eng.SetBlendTimes(auto_seconds, user_seconds);
}

void md3_set_hard_cuts(md3_engine *e, int enabled, float thresh, float halflife)
{
    if (e) e->eng.SetHardCuts(enabled != 0, thresh, halflife);
}

const char *md3_get_preset_name(md3_engine *e)
{
    if (!e) return "";
    e->name = e->eng.State()->m_szDesc;
    return e->name.c_str();
}

const char *md3_get_preset_path(md3_engine *e)
{
    if (!e) return "";
    e->path = e->eng.m_currentPath;
    return e->path.c_str();
}

int md3_get_playlist_index(md3_engine *e) { return e ? e->eng.m_nCurrentPreset : -1; }
unsigned md3_get_preset_serial(md3_engine *e) { return e ? e->eng.m_presetSerial : 0; }
int md3_preset_uses_shaders(md3_engine *e) { return e && e->eng.State()->m_nMaxPSVersion > 0 ? 1 : 0; }
float md3_get_preset_rating(md3_engine *e) { return e ? e->eng.State()->m_fRating : 0.0f; }
const char *md3_get_last_error(md3_engine *e) { return e ? e->eng.m_lastError.c_str() : ""; }
unsigned md3_get_error_serial(md3_engine *e) { return e ? e->eng.m_errorSerial : 0; }
float md3_get_fps(md3_engine *e) { return e ? e->eng.GetFps() : 0.0f; }
int md3_is_blending(md3_engine *e) { return e && e->eng.State()->m_bBlending ? 1 : 0; }

void md3_get_audio_levels(md3_engine *e, float *out6)
{
    if (!e || !out6) return;
    const md3::td_mysounddata &s = e->eng.Sound();
    for (int i = 0; i < 3; i++) {
        out6[i] = s.imm_rel[i];
        out6[3 + i] = s.avg_rel[i];
    }
}

// ---- phase 3
int md3_load_pending(md3_engine *e) { return e && e->eng.LoadPending() ? 1 : 0; }
int md3_load_index(md3_engine *e, int idx, float blend) { return e && e->eng.LoadIndex(idx, blend) ? 1 : 0; }
void md3_set_prefetch(md3_engine *e, int on) { if (e) e->eng.SetPrefetch(on != 0); }
int md3_prefetch_ready(md3_engine *e) { return e && e->eng.PrefetchReady() ? 1 : 0; }

const char *md3_pattern_name(int i) { return md3::Engine::PatternName(i); }
int md3_pattern_count(void) { return MD3_NUM_PATTERNS; }
void md3_set_double_mode(md3_engine *e, int on) { if (e) e->eng.SetDoubleMode(on != 0); }
int md3_get_double_mode(md3_engine *e) { return e && e->eng.DoubleMode() ? 1 : 0; }
int md3_get_double_shown(md3_engine *e) { return e && e->eng.DoubleShown() ? 1 : 0; }
void md3_set_pattern_mode(md3_engine *e, int m) { if (e) e->eng.SetPatternMode(m); }
int md3_get_pattern_mode(md3_engine *e) { return e ? e->eng.PatternMode() : -2; }
int md3_get_current_pattern(md3_engine *e) { return e ? e->eng.CurrentPattern() : -1; }
void md3_next_pattern(md3_engine *e, int dir) { if (e) e->eng.NextPattern(dir >= 0 ? 1 : -1); }
void md3_set_reverse_patterns(md3_engine *e, int on) { if (e) e->eng.SetReversePatterns(on != 0); }
int md3_get_reverse_patterns(md3_engine *e) { return e && e->eng.ReversePatterns() ? 1 : 0; }
void md3_step_forced_progress(md3_engine *e) { if (e) e->eng.StepForcedProgress(); }
void md3_release_forced_progress(md3_engine *e) { if (e) e->eng.ReleaseForcedProgress(); }
void md3_set_forced_progress(md3_engine *e, float p) { if (e) e->eng.SetForcedProgress(p); }
float md3_get_forced_progress(md3_engine *e) { return e ? e->eng.ForcedProgress() : -1.0f; }
float md3_get_blend_progress(md3_engine *e)
{
    if (!e) return 0;
    if (e->eng.PatternBlendActive()) return e->eng.PatternProgress();
    return e->eng.State()->m_bBlending ? e->eng.State()->m_fBlendProgress : 1.0f;
}
void md3_set_direction_mode(md3_engine *e, int m) { if (e) e->eng.SetDirectionMode(m); }
int md3_get_direction_mode(md3_engine *e) { return e ? e->eng.DirectionMode() : 2; }
void md3_swap_double(md3_engine *e) { if (e) e->eng.SwapDoublePresets(); }
void md3_reroll_pattern(md3_engine *e) { if (e) e->eng.RerollPatternRandoms(); }
void md3_set_blocked_slot(md3_engine *e, int s) { if (e) e->eng.SetBlockedSlot(s); }
int md3_get_blocked_slot(md3_engine *e) { return e ? e->eng.BlockedSlot() : 0; }
const char *md3_get_slot_name(md3_engine *e, int slot)
{
    if (!e) return "";
    e->slotName = (slot == 1) ? e->eng.OldState()->m_szDesc : e->eng.State()->m_szDesc;
    return e->slotName.c_str();
}
const char *md3_get_slot_path(md3_engine *e, int slot)
{
    if (!e) return "";
    e->slotPath = (slot == 1) ? e->eng.PathOld() : e->eng.m_currentPath;
    return e->slotPath.c_str();
}
int md3_apply_edit(md3_engine *e, const char *text, const char *name, const char *path, int slot)
{
    if (!e || !text) return 0;
    return e->eng.ApplyEdit(text, name ? name : "", path ? path : "", slot) ? 1 : 0;
}

int md3_set_preset_values(md3_engine *e, const char *text, int slot)
{
    if (!e || !text) return 0;
    return e->eng.SetPresetValues(text, slot) ? 1 : 0;
}

const char *md3_effect_list(void)
{
    static std::string s = md3::Engine::EffectListText();
    return s.c_str();
}

const char *md3_export_preset(md3_engine *e, int slot)
{
    if (!e) return "";
    e->text = e->eng.ExportPresetText(slot);
    return e->text.c_str();
}

void md3_set_shader_lock(md3_engine *e, int m) { if (e) e->eng.SetShaderLock(m); }
void md3_cycle_shader_lock(md3_engine *e) { if (e) e->eng.CycleShaderLock(); }
int md3_get_shader_lock(md3_engine *e) { return e ? e->eng.ShaderLock() : 0; }
int md3_mini_mashup(md3_engine *e) { return e && e->eng.MiniMashup() ? 1 : 0; }
int md3_deep_mashup(md3_engine *e) { return e && e->eng.DeepMashup() ? 1 : 0; }
int md3_undo(md3_engine *e, int which) { return e && e->eng.Undo(which) ? 1 : 0; }
int md3_random_shader(md3_engine *e, int warp) { return e && e->eng.RandomShaderPart(warp != 0) ? 1 : 0; }
int md3_load_mashup(md3_engine *e, const char *const *paths)
{
    if (!e || !paths) return 0;
    std::string p[5];
    for (int i = 0; i < 5; i++) p[i] = paths[i] ? paths[i] : "";
    return e->eng.LoadMashup(p) ? 1 : 0;
}

int md3_toggle_effect(md3_engine *e, const char *n) { return e && n && e->eng.ToggleEffect(n) ? 1 : 0; }
int md3_effect_on(md3_engine *e, const char *n) { return e && n && e->eng.EffectOn(n) ? 1 : 0; }
const char *md3_effects_on(md3_engine *e)
{
    if (!e) return "";
    e->effects = e->eng.EffectsOnText();
    return e->effects.c_str();
}
int md3_cycle_f11(md3_engine *e) { return e ? e->eng.CycleF11() : -1; }
const char *md3_f11_name(int i) { return md3::Engine::F11Name(i); }
int md3_color(md3_engine *e, int soft) { return e && e->eng.ColorChange(soft != 0) ? 1 : 0; }
int md3_color_undo(md3_engine *e) { return e && e->eng.ColorUndo() ? 1 : 0; }
int md3_brightness(md3_engine *e, int dir) { return e && e->eng.AdjustBrightness(dir) ? 1 : 0; }
int md3_sharpness(md3_engine *e, int dir) { return e && e->eng.AdjustSharpness(dir) ? 1 : 0; }
void md3_cycle_wave_mode(md3_engine *e, int dir) { if (e) e->eng.CycleWaveMode(dir >= 0 ? 1 : -1); }
int md3_get_wave_mode(md3_engine *e) { return e ? e->eng.WaveMode() : 0; }
void md3_set_hard_cut_mode(md3_engine *e, int m) { if (e) e->eng.SetHardCutMode(m); }
int md3_get_hard_cut_mode(md3_engine *e) { return e ? e->eng.HardCutMode() : 0; }
const char *md3_get_values(md3_engine *e, int page)
{
    if (!e) return "";
    e->text = e->eng.ValuesText(page);
    return e->text.c_str();
}

void md3_set_sprite_dirs(md3_engine *e, const char *dirs)
{
    if (!e) return;
    std::vector<std::string> v;
    std::string cur;
    for (const char *p = dirs ? dirs : ""; ; p++) {
        if (*p == '\n' || *p == 0) {
            if (!cur.empty()) v.push_back(cur);
            cur.clear();
            if (!*p) break;
        } else {
            cur += *p;
        }
    }
    e->eng.SetSpriteDirs(v);
}
int md3_sprite_load_image(md3_engine *e, const char *path) { return (e && path) ? e->eng.LoadSpriteImage(path) : -1; }
int md3_sprite_launch(md3_engine *e, const char *ini, int num) { return e && ini && e->eng.LaunchSpriteFromIni(ini, num) ? 1 : 0; }
void md3_sprite_kill(md3_engine *e, int which) { if (e) e->eng.KillSprites(which); }
int md3_sprite_unblock(md3_engine *e) { return e && e->eng.UnblockSprite() ? 1 : 0; }
int md3_sprite_set(md3_engine *e) { return e ? e->eng.SetSpriteInPreset() : 0; }
int md3_sprite_prop(md3_engine *e, const char *key, float value) { return e && key && e->eng.SpriteProperty(key, value) ? 1 : 0; }
const char *md3_sprite_info(md3_engine *e)
{
    if (!e) return "";
    e->sprites = e->eng.SpriteInfoText();
    return e->sprites.c_str();
}
int md3_sprite_count(md3_engine *e) { return e ? e->eng.SpriteCount() : 0; }

// ---- phase 4
void md3_set_sample_rate(md3_engine *e, int hz) { if (e) e->eng.SetSampleRate(hz); }
void md3_set_mouse(md3_engine *e, float x, float y, int buttons) { if (e) e->eng.SetMouse(x, y, buttons); }
int md3_preset_uses_mouse(md3_engine *e) { return e && e->eng.PresetUsesMouse() ? 1 : 0; }
int md3_get_extra(md3_engine *e, double *out, int max)
{
    if (!e || !out) return 0;
    int n = std::min(max, (int)NUM_EXTRA_VARS);
    for (int i = 0; i < n; i++) out[i] = e->eng.ExtraVars()[i];
    return n;
}
const char *md3_extra_name(int index)
{
    return (index >= 0 && index < NUM_EXTRA_VARS) ? md3::kExtraVarNames[index] : "";
}

} // extern "C"
