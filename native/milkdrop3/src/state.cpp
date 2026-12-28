/*
  Wavedeck MilkDrop 3 engine - preset state (parsing, defaults, blending, expression compiling).

  Ported to Linux / C++17 from vis_milk2/state.cpp of the MilkDrop 3 sources.
  Original code: Copyright 2005-2013 Nullsoft, Inc.; MilkDrop 3 changes Copyright 2018 Maxim Volskiy
  and individual contributors. BSD 3-clause licence (see LICENSE in this directory).
  Changes for Wavedeck:
   - presets are parsed from a memory buffer (PresetText) instead of FILE pointers and GetPrivateProfileString;
   - each ns-eel2 VM is freed and re-created where the original called NSEEL_VM_resetvars();
   - preset init code is run with the variables of the state being loaded (the original used the
     state that was current at the time, which during a blended load is the *previous* preset);
   - error messages go to Engine::AddError.
*/
#include "state.h"
#include "hlsl.h"
#include "engine.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <unordered_map>
#include <algorithm>
#include <vector>
#include <string>

namespace md3 {

#define FRAND ((rand() % 7381)/7380.0f)

// ------------------------------------------------------------------ in-memory "INI" reader
// Lines look like  name=value  or  name value ; the first occurrence of a name wins.
class PresetText
{
public:
    explicit PresetText(const std::string &text)
    {
        size_t i = 0, n = text.size();
        while (i < n) {
            size_t e = i;
            while (e < n && text[e] != '\r' && text[e] != '\n') e++;
            size_t k = i;
            while (k < e && text[k] != '=' && text[k] != ' ') k++;
            if (k < e && k > i) {
                std::string key = text.substr(i, k - i);
                if (m.find(key) == m.end())
                    m.emplace(std::move(key), text.substr(k + 1, e - k - 1));
            }
            i = e;
            while (i < n && (text[i] == '\r' || text[i] == '\n')) i++;
        }
    }
    const std::string *get(const char *name) const
    {
        auto it = m.find(name);
        return it == m.end() ? nullptr : &it->second;
    }
    int Int(const char *name, int def) const
    {
        const std::string *s = get(name);
        int v;
        return (s && sscanf(s->c_str(), "%d", &v) == 1) ? v : def;
    }
    float Float(const char *name, float def) const
    {
        const std::string *s = get(name);
        if (!s) return def;
        // C locale parsing, like _sscanf_l(.., g_use_C_locale, ..) in the original
        char *end = nullptr;
        double v = strtod_c(s->c_str(), &end);
        return (end && end != s->c_str()) ? (float)v : def;
    }
    static double strtod_c(const char *s, char **end)
    {
        // minimal locale-independent strtod (presets always use '.')
        const char *p = s;
        while (*p == ' ' || *p == '\t') p++;
        bool neg = false;
        if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
        double v = 0; bool any = false;
        while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; any = true; }
        if (*p == '.') {
            p++;
            double f = 0.1;
            while (*p >= '0' && *p <= '9') { v += (*p - '0') * f; f *= 0.1; p++; any = true; }
        }
        if (any && (*p == 'e' || *p == 'E')) {
            const char *q = p + 1; bool eneg = false;
            if (*q == '+' || *q == '-') { eneg = (*q == '-'); q++; }
            if (*q >= '0' && *q <= '9') {
                int ex = 0;
                while (*q >= '0' && *q <= '9') { ex = ex * 10 + (*q - '0'); q++; }
                v *= pow(10.0, eneg ? -ex : ex);
                p = q;
            }
        }
        if (!any) { *end = (char *)s; return 0; }
        *end = (char *)p;
        return neg ? -v : v;
    }
private:
    std::unordered_map<std::string, std::string> m;
};

static void ReadCode(const PresetText &f, char *pStr, const char *prefix)
{
    pStr[0] = 0;
    int char_pos = 0;
    for (int line = 1;; line++) {
        char name[64];
        snprintf(name, sizeof(name), "%s%d", prefix, line);
        const std::string *s = f.get(name);
        if (!s) break;
        const char *src = s->c_str();
        int len = (int)s->size();
        if (src[0] == '`') { src++; len--; }
        if (char_pos + len + 2 >= MAX_BIGSTRING_LEN) break;
        memcpy(&pStr[char_pos], src, len);
        char_pos += len;
        pStr[char_pos++] = LINEFEED_CONTROL_CHAR;
        pStr[char_pos] = 0;
    }
}

// .milk3 code sections can be longer than MAX_BIGSTRING_LEN
static void ReadCodeStr(const PresetText &f, std::string &out, const char *prefix)
{
    out.clear();
    for (int line = 1;; line++) {
        char name[64];
        snprintf(name, sizeof(name), "%s%d", prefix, line);
        const std::string *s = f.get(name);
        if (!s) break;
        const char *src = s->c_str();
        if (src[0] == '`') src++;
        out += src;
        out += (char)LINEFEED_CONTROL_CHAR;
    }
}

// ------------------------------------------------------------------ MilkDrop 3 read-only values
// (the order matches Engine::m_extra)
const char *const kExtraVarNames[NUM_EXTRA_VARS] = {
    "beat_pulse", "beat_phase", "beat_bpm", "beat_conf", "beat_count", "bar_phase",
    "onset", "onset_kick", "onset_snare", "onset_hat",
    "band1", "band2", "band3", "band4", "band5", "band6", "band7", "band8",
    "band1_att", "band2_att", "band3_att", "band4_att", "band5_att", "band6_att", "band7_att", "band8_att",
    "voice", "voice_att",
    "daw_play", "daw_bpm", "daw_pos", "daw_time", "daw_bar", "daw_sig_num", "daw_sig_den",
    "mouse.x", "mouse.y", "mouse.z",
    "webcam_on", "webcam_new", "webcam_motion", "webcam_motion_x", "webcam_motion_y",
};

void RegisterExtraVars(NSEEL_VMCTX vm, double **out)
{
    for (int i = 0; i < NUM_EXTRA_VARS; i++)
        out[i] = NSEEL_VM_regvar(vm, kExtraVarNames[i]);
}

// ------------------------------------------------------------------ CBlendableFloat
float CBlendableFloat::eval(float fTime)
{
    if (fTime < 0)
        return val;
    if ((m_bBlending && (fTime > m_fBlendStartTime + m_fBlendDuration)) || (fTime < m_fBlendStartTime))
        m_bBlending = false;
    if (!m_bBlending)
        return val;
    float mix = (fTime - m_fBlendStartTime) / m_fBlendDuration;
    return (m_fBlendFrom * (1.0f - mix) + val * mix);
}

void CBlendableFloat::StartBlendFrom(CBlendableFloat *f_from, float fAnimTime, float fDuration)
{
    if (fDuration < 0.001f)
        return;
    m_fBlendFrom      = f_from->eval(fAnimTime);
    m_bBlending       = true;
    m_fBlendStartTime = fAnimTime;
    m_fBlendDuration  = fDuration;
}

// ------------------------------------------------------------------ CState
CState::CState(Engine *engine) : m_engine(engine)
{
    m_szPerFrameInit[0] = m_szPerFrameExpr[0] = m_szPerPixelExpr[0] = 0;
    m_szWarpShadersText[0] = m_szCompShadersText[0] = 0;
    for (int i = 0; i < MAX_CUSTOM_WAVES; i++)
        m_wave[i].m_szInit[0] = m_wave[i].m_szPerFrame[0] = m_wave[i].m_szPerPoint[0] = 0;
    for (int i = 0; i < MAX_CUSTOM_SHAPES; i++)
        m_shape[i].m_szInit[0] = m_shape[i].m_szPerFrame[0] = 0;
    memset(q_values_after_init_code, 0, sizeof(q_values_after_init_code));
    monitor_after_init_code = 0;
    m_fPresetStartTime = -1;
    Default();
}

CState::~CState()
{
    FreeVarsAndCode(true);
    NSEEL_VM_free(m_pf_eel);
    NSEEL_VM_free(m_pv_eel);
    for (int i = 0; i < MAX_CUSTOM_WAVES; i++) {
        NSEEL_VM_free(m_wave[i].m_pf_eel);
        NSEEL_VM_free(m_wave[i].m_pp_eel);
    }
    for (int i = 0; i < MAX_CUSTOM_SHAPES; i++)
        NSEEL_VM_free(m_shape[i].m_pf_eel);
}

NSEEL_VMCTX CState::NewVM(NSEEL_VMCTX old)
{
    if (old)
        NSEEL_VM_free(old);
    NSEEL_VMCTX vm = NSEEL_VM_alloc();
    NSEEL_VM_SetGRAM(vm, &m_engine->m_gram);
    NSEEL_VM_SetCustomFuncThis(vm, m_engine);
    return vm;
}

#define REG(vm, name) NSEEL_VM_regvar(vm, name)

void CState::RegisterBuiltInVariables(int flags)
{
    char buf[16];
    if (flags & RECOMPILE_PRESET_CODE) {
        m_pf_eel = NewVM(m_pf_eel);
        NSEEL_VMCTX v = m_pf_eel;
        var_pf_zoom = REG(v, "zoom");       var_pf_zoomexp = REG(v, "zoomexp");
        var_pf_rot = REG(v, "rot");         var_pf_warp = REG(v, "warp");
        var_pf_cx = REG(v, "cx");           var_pf_cy = REG(v, "cy");
        var_pf_dx = REG(v, "dx");           var_pf_dy = REG(v, "dy");
        var_pf_sx = REG(v, "sx");           var_pf_sy = REG(v, "sy");
        var_pf_time = REG(v, "time");       var_pf_fps = REG(v, "fps");
        var_pf_bass = REG(v, "bass");       var_pf_mid = REG(v, "mid");          var_pf_treb = REG(v, "treb");
        var_pf_bass_att = REG(v, "bass_att"); var_pf_mid_att = REG(v, "mid_att"); var_pf_treb_att = REG(v, "treb_att");
        var_pf_frame = REG(v, "frame");     var_pf_decay = REG(v, "decay");
        var_pf_wave_a = REG(v, "wave_a");   var_pf_wave_r = REG(v, "wave_r");
        var_pf_wave_g = REG(v, "wave_g");   var_pf_wave_b = REG(v, "wave_b");
        var_pf_wave_x = REG(v, "wave_x");   var_pf_wave_y = REG(v, "wave_y");
        var_pf_wave_mystery = REG(v, "wave_mystery"); var_pf_wave_mode = REG(v, "wave_mode");
        for (int vi = 0; vi < NUM_Q_VAR; vi++) { snprintf(buf, sizeof(buf), "q%d", vi + 1); var_pf_q[vi] = REG(v, buf); }
        var_pf_progress = REG(v, "progress");
        var_pf_ob_size = REG(v, "ob_size"); var_pf_ob_r = REG(v, "ob_r"); var_pf_ob_g = REG(v, "ob_g");
        var_pf_ob_b = REG(v, "ob_b");       var_pf_ob_a = REG(v, "ob_a");
        var_pf_ib_size = REG(v, "ib_size"); var_pf_ib_r = REG(v, "ib_r"); var_pf_ib_g = REG(v, "ib_g");
        var_pf_ib_b = REG(v, "ib_b");       var_pf_ib_a = REG(v, "ib_a");
        var_pf_mv_x = REG(v, "mv_x");       var_pf_mv_y = REG(v, "mv_y");
        var_pf_mv_dx = REG(v, "mv_dx");     var_pf_mv_dy = REG(v, "mv_dy");   var_pf_mv_l = REG(v, "mv_l");
        var_pf_mv_r = REG(v, "mv_r");       var_pf_mv_g = REG(v, "mv_g");     var_pf_mv_b = REG(v, "mv_b");
        var_pf_mv_a = REG(v, "mv_a");
        var_pf_monitor = REG(v, "monitor");
        var_pf_echo_zoom = REG(v, "echo_zoom"); var_pf_echo_alpha = REG(v, "echo_alpha");
        var_pf_echo_orient = REG(v, "echo_orient");
        var_pf_wave_usedots = REG(v, "wave_usedots"); var_pf_wave_thick = REG(v, "wave_thick");
        var_pf_wave_additive = REG(v, "wave_additive"); var_pf_wave_brighten = REG(v, "wave_brighten");
        var_pf_darken_center = REG(v, "darken_center"); var_pf_gamma = REG(v, "gamma");
        var_pf_wrap = REG(v, "wrap");       var_pf_invert = REG(v, "invert");
        var_pf_brighten = REG(v, "brighten"); var_pf_darken = REG(v, "darken");
        var_pf_solarize = REG(v, "solarize");
        var_pf_meshx = REG(v, "meshx");     var_pf_meshy = REG(v, "meshy");
        var_pf_pixelsx = REG(v, "pixelsx"); var_pf_pixelsy = REG(v, "pixelsy");
        var_pf_aspectx = REG(v, "aspectx"); var_pf_aspecty = REG(v, "aspecty");
        var_pf_blur1min = REG(v, "blur1_min"); var_pf_blur2min = REG(v, "blur2_min");
        var_pf_blur3min = REG(v, "blur3_min"); var_pf_blur1max = REG(v, "blur1_max");
        var_pf_blur2max = REG(v, "blur2_max"); var_pf_blur3max = REG(v, "blur3_max");
        var_pf_blur1_edge_darken = REG(v, "blur1_edge_darken");
        var_pf_wave_thickness = REG(v, "wave_thickness");
        var_pf_cam3d = REG(v, "cam3d");     var_pf_cam_x = REG(v, "cam_x");     var_pf_cam_y = REG(v, "cam_y");
        var_pf_cam_z = REG(v, "cam_z");     var_pf_cam_yaw = REG(v, "cam_yaw"); var_pf_cam_pitch = REG(v, "cam_pitch");
        var_pf_cam_roll = REG(v, "cam_roll"); var_pf_cam_dist = REG(v, "cam_dist"); var_pf_cam_zoom = REG(v, "cam_zoom");
        RegisterExtraVars(v, var_pf_extra);

        m_pv_eel = NewVM(m_pv_eel);
        v = m_pv_eel;
        var_pv_zoom = REG(v, "zoom");       var_pv_zoomexp = REG(v, "zoomexp");
        var_pv_rot = REG(v, "rot");         var_pv_warp = REG(v, "warp");
        var_pv_cx = REG(v, "cx");           var_pv_cy = REG(v, "cy");
        var_pv_dx = REG(v, "dx");           var_pv_dy = REG(v, "dy");
        var_pv_sx = REG(v, "sx");           var_pv_sy = REG(v, "sy");
        var_pv_time = REG(v, "time");       var_pv_fps = REG(v, "fps");
        var_pv_bass = REG(v, "bass");       var_pv_mid = REG(v, "mid");          var_pv_treb = REG(v, "treb");
        var_pv_bass_att = REG(v, "bass_att"); var_pv_mid_att = REG(v, "mid_att"); var_pv_treb_att = REG(v, "treb_att");
        var_pv_frame = REG(v, "frame");
        var_pv_x = REG(v, "x");             var_pv_y = REG(v, "y");
        var_pv_rad = REG(v, "rad");         var_pv_ang = REG(v, "ang");
        for (int vi = 0; vi < NUM_Q_VAR; vi++) { snprintf(buf, sizeof(buf), "q%d", vi + 1); var_pv_q[vi] = REG(v, buf); }
        var_pv_progress = REG(v, "progress");
        var_pv_meshx = REG(v, "meshx");     var_pv_meshy = REG(v, "meshy");
        var_pv_pixelsx = REG(v, "pixelsx"); var_pv_pixelsy = REG(v, "pixelsy");
        var_pv_aspectx = REG(v, "aspectx"); var_pv_aspecty = REG(v, "aspecty");
        RegisterExtraVars(v, var_pv_extra);
    }

    if (flags & RECOMPILE_WAVE_CODE) {
        for (int i = 0; i < MAX_CUSTOM_WAVES; i++) {
            CWave &w = m_wave[i];
            w.m_pf_eel = NewVM(w.m_pf_eel);
            NSEEL_VMCTX v = w.m_pf_eel;
            w.var_pf_time = REG(v, "time");   w.var_pf_fps = REG(v, "fps");
            w.var_pf_frame = REG(v, "frame"); w.var_pf_progress = REG(v, "progress");
            for (int vi = 0; vi < NUM_Q_VAR; vi++) { snprintf(buf, sizeof(buf), "q%d", vi + 1); w.var_pf_q[vi] = REG(v, buf); }
            for (int vi = 0; vi < NUM_T_VAR; vi++) { snprintf(buf, sizeof(buf), "t%d", vi + 1); w.var_pf_t[vi] = REG(v, buf); }
            w.var_pf_bass = REG(v, "bass"); w.var_pf_mid = REG(v, "mid"); w.var_pf_treb = REG(v, "treb");
            w.var_pf_bass_att = REG(v, "bass_att"); w.var_pf_mid_att = REG(v, "mid_att"); w.var_pf_treb_att = REG(v, "treb_att");
            w.var_pf_r = REG(v, "r"); w.var_pf_g = REG(v, "g"); w.var_pf_b = REG(v, "b"); w.var_pf_a = REG(v, "a");
            w.var_pf_samples = REG(v, "samples");
            w.var_pf_thickness = REG(v, "thickness");
            RegisterExtraVars(v, w.var_pf_extra);

            w.m_pp_eel = NewVM(w.m_pp_eel);
            v = w.m_pp_eel;
            w.var_pp_time = REG(v, "time");   w.var_pp_fps = REG(v, "fps");
            w.var_pp_frame = REG(v, "frame"); w.var_pp_progress = REG(v, "progress");
            for (int vi = 0; vi < NUM_Q_VAR; vi++) { snprintf(buf, sizeof(buf), "q%d", vi + 1); w.var_pp_q[vi] = REG(v, buf); }
            for (int vi = 0; vi < NUM_T_VAR; vi++) { snprintf(buf, sizeof(buf), "t%d", vi + 1); w.var_pp_t[vi] = REG(v, buf); }
            w.var_pp_bass = REG(v, "bass"); w.var_pp_mid = REG(v, "mid"); w.var_pp_treb = REG(v, "treb");
            w.var_pp_bass_att = REG(v, "bass_att"); w.var_pp_mid_att = REG(v, "mid_att"); w.var_pp_treb_att = REG(v, "treb_att");
            w.var_pp_sample = REG(v, "sample"); w.var_pp_value1 = REG(v, "value1"); w.var_pp_value2 = REG(v, "value2");
            w.var_pp_x = REG(v, "x"); w.var_pp_y = REG(v, "y");
            w.var_pp_r = REG(v, "r"); w.var_pp_g = REG(v, "g"); w.var_pp_b = REG(v, "b"); w.var_pp_a = REG(v, "a");
            w.var_pp_z = REG(v, "z"); w.var_pp_thickness = REG(v, "thickness");
            RegisterExtraVars(v, w.var_pp_extra);
        }
    }

    if (flags & RECOMPILE_SHAPE_CODE) {
        for (int i = 0; i < MAX_CUSTOM_SHAPES; i++) {
            CShape &s = m_shape[i];
            s.m_pf_eel = NewVM(s.m_pf_eel);
            NSEEL_VMCTX v = s.m_pf_eel;
            s.var_pf_time = REG(v, "time");   s.var_pf_fps = REG(v, "fps");
            s.var_pf_frame = REG(v, "frame"); s.var_pf_progress = REG(v, "progress");
            for (int vi = 0; vi < NUM_Q_VAR; vi++) { snprintf(buf, sizeof(buf), "q%d", vi + 1); s.var_pf_q[vi] = REG(v, buf); }
            for (int vi = 0; vi < NUM_T_VAR; vi++) { snprintf(buf, sizeof(buf), "t%d", vi + 1); s.var_pf_t[vi] = REG(v, buf); }
            s.var_pf_bass = REG(v, "bass"); s.var_pf_mid = REG(v, "mid"); s.var_pf_treb = REG(v, "treb");
            s.var_pf_bass_att = REG(v, "bass_att"); s.var_pf_mid_att = REG(v, "mid_att"); s.var_pf_treb_att = REG(v, "treb_att");
            s.var_pf_x = REG(v, "x"); s.var_pf_y = REG(v, "y"); s.var_pf_rad = REG(v, "rad"); s.var_pf_ang = REG(v, "ang");
            s.var_pf_tex_ang = REG(v, "tex_ang"); s.var_pf_tex_zoom = REG(v, "tex_zoom");
            s.var_pf_sides = REG(v, "sides"); s.var_pf_textured = REG(v, "textured");
            s.var_pf_instance = REG(v, "instance"); s.var_pf_instances = REG(v, "num_inst");
            s.var_pf_additive = REG(v, "additive"); s.var_pf_thick = REG(v, "thick");
            s.var_pf_r = REG(v, "r"); s.var_pf_g = REG(v, "g"); s.var_pf_b = REG(v, "b"); s.var_pf_a = REG(v, "a");
            s.var_pf_r2 = REG(v, "r2"); s.var_pf_g2 = REG(v, "g2"); s.var_pf_b2 = REG(v, "b2"); s.var_pf_a2 = REG(v, "a2");
            s.var_pf_border_r = REG(v, "border_r"); s.var_pf_border_g = REG(v, "border_g");
            s.var_pf_border_b = REG(v, "border_b"); s.var_pf_border_a = REG(v, "border_a");
            s.var_pf_z = REG(v, "z"); s.var_pf_ang_x = REG(v, "ang_x"); s.var_pf_ang_y = REG(v, "ang_y");
            RegisterExtraVars(v, s.var_pf_extra);
        }
    }
}

void CState::Default(unsigned ApplyFlags)
{
    if ((ApplyFlags & STATE_GENERAL) && (ApplyFlags & STATE_MOTION) && (ApplyFlags & STATE_WAVE)) {
        m_szDesc.clear();
        m_fPresetStartTime = -1;
        m_bUsesMouse = false;
    }

    m_nMinPSVersion = 0;
    m_nMaxPSVersion = 0;
    m_bBlending = false;
    m_fBlendStartTime = m_fBlendDuration = m_fBlendProgress = 0;
    m_fVideoEchoAlphaOld = 0;
    m_nVideoEchoOrientationOld = 0;

    if (ApplyFlags & STATE_GENERAL) {
        m_fRating = 3.0f;
        m_fDecay = 0.98f;
        m_fGammaAdj = 2.0f;
        m_fVideoEchoZoom = 2.0f;
        m_fVideoEchoAlpha = 0.0f;
        m_nVideoEchoOrientation = 0;
        m_bRedBlueStereo = false;
        m_bBrighten = false;
        m_bDarken = false;
        m_bTexWrap = true;
        m_bDarkenCenter = false;
        m_bSolarize = false;
        m_bInvert = false;
        m_fShader = 0.0f;
        m_fBlur1Min = 0.0f; m_fBlur2Min = 0.0f; m_fBlur3Min = 0.0f;
        m_fBlur1Max = 1.0f; m_fBlur2Max = 1.0f; m_fBlur3Max = 1.0f;
        m_fBlur1EdgeDarken = 0.25f;
    }

    if (ApplyFlags & STATE_WAVE) {
        m_nWaveMode = 0;
        m_nOldWaveMode = -1;
        m_bAdditiveWaves = false;
        m_bWaveDots = false;
        m_bWaveThick = false;
        m_fWaveAlpha = 0.8f;
        m_fWaveScale = 1.0f;
        m_fWaveSmoothing = 0.75f;
        m_fWaveParam = 0.0f;
        m_bModWaveAlphaByVolume = false;
        m_fModWaveAlphaStart = 0.75f;
        m_fModWaveAlphaEnd = 0.95f;
        m_fWaveR = 1.0f; m_fWaveG = 1.0f; m_fWaveB = 1.0f;
        m_fWaveX = 0.5f; m_fWaveY = 0.5f;
        m_bMaximizeWaveColor = true;
        m_fMvX = 12.0f; m_fMvY = 9.0f; m_fMvDX = 0.0f; m_fMvDY = 0.0f; m_fMvL = 0.9f;
        m_fMvR = 1.0f; m_fMvG = 1.0f; m_fMvB = 1.0f; m_fMvA = 1.0f;
        m_fWaveThickness = 0.0f;
        m_nWaveTarget = 0;
        for (int i = 0; i < MAX_CUSTOM_WAVES; i++) {
            CWave &w = m_wave[i];
            w.enabled = 0; w.samples = 512; w.sep = 0; w.scaling = 1.0f; w.smoothing = 0.5f;
            w.x = 0.5f; w.y = 0.5f;
            w.r = 1.0f; w.g = 1.0f; w.b = 1.0f; w.a = 1.0f;
            w.bSpectrum = 0; w.bUseDots = 0; w.bDrawThick = 0; w.bAdditive = 0;
            w.thickness = 0; w.target = 0;
            w.m_szInit[0] = w.m_szPerFrame[0] = w.m_szPerPoint[0] = 0;
            memset(w.t_values_after_init_code, 0, sizeof(w.t_values_after_init_code));
        }
        for (int i = 0; i < MAX_CUSTOM_SHAPES; i++) {
            CShape &s = m_shape[i];
            s.enabled = 0; s.sides = 4; s.additive = 0; s.thickOutline = 0; s.textured = 0; s.instances = 1;
            s.tex_zoom = 1.0f; s.tex_ang = 0.0f;
            s.x = 0.5f; s.y = 0.5f; s.rad = 0.1f; s.ang = 0.0f;
            s.r = 1.0f; s.g = 0.0f; s.b = 0.0f; s.a = 1.0f;
            s.r2 = 0.0f; s.g2 = 1.0f; s.b2 = 0.0f; s.a2 = 0.0f;
            s.border_r = 1.0f; s.border_g = 1.0f; s.border_b = 1.0f; s.border_a = 0.1f;
            s.target = 0;
            s.m_szInit[0] = s.m_szPerFrame[0] = 0;
            memset(s.t_values_after_init_code, 0, sizeof(s.t_values_after_init_code));
        }
    }

    if (ApplyFlags & STATE_MOTION) {
        m_fWarpAnimSpeed = 1.0f;
        m_fWarpScale = 1.0f;
        m_fZoomExponent = 1.0f;
        m_fZoom = 1.0f;
        m_fRot = 0.0f;
        m_fRotCX = 0.5f;
        m_fRotCY = 0.5f;
        m_fXPush = 0.0f;
        m_fYPush = 0.0f;
        m_fWarpAmount = 1.0f;
        m_fStretchX = 1.0f;
        m_fStretchY = 1.0f;
        m_fOuterBorderSize = 0.01f;
        m_fOuterBorderR = 0.0f; m_fOuterBorderG = 0.0f; m_fOuterBorderB = 0.0f; m_fOuterBorderA = 0.0f;
        m_fInnerBorderSize = 0.01f;
        m_fInnerBorderR = 0.25f; m_fInnerBorderG = 0.25f; m_fInnerBorderB = 0.25f; m_fInnerBorderA = 0.0f;
        m_szPerFrameInit[0] = 0;
        m_szPerFrameExpr[0] = 0;
        m_szPerPixelExpr[0] = 0;
    }

    if (ApplyFlags & STATE_WARP) {
        m_szWarpShadersText[0] = 0;
        m_nWarpPSVersion = 0;
    }
    if (ApplyFlags & STATE_COMP) {
        m_szCompShadersText[0] = 0;
        m_nCompPSVersion = 0;
        // .milk3 Common + buffers travel with the comp shader (mash-ups, shader locks)
        m_szCommon.clear();
        for (int i = 0; i < NUM_BUFFERS; i++) {
            m_szBuf[i].clear();
            m_bufFormat[i] = 16;
            m_bufMipmap[i] = false;
            m_bufScale[i] = 1.0f;
        }
    }
    if (ApplyFlags & STATE_GENERAL) {
        m_fFFTAttack = 0.5f;
        m_fFFTDecay = 0.5f;
        m_fFFTPeak = 0.5f;
        m_fFFTPeakHold = 0.75f;
        m_fGlobalSpeed = 1.0f;
    }

    RandomizePresetVars();
    FreeVarsAndCode();
}

void CState::StartBlendFrom(CState *s_from, float fAnimTime, float fTimespan)
{
    CState *s_to = this;

    // bools, ints, and strings instantly change
    s_to->m_fVideoEchoAlphaOld = s_from->m_fVideoEchoAlpha.eval(-1);
    s_to->m_nVideoEchoOrientationOld = s_from->m_nVideoEchoOrientation;
    s_to->m_nOldWaveMode = s_from->m_nWaveMode;

    m_bBlending = true;
    m_fBlendStartTime = fAnimTime;
    m_fBlendDuration = fTimespan;
    m_fBlendProgress = 0;

    // CBlendableFloats blend over time
    m_fGammaAdj.StartBlendFrom(&s_from->m_fGammaAdj, fAnimTime, fTimespan);
    m_fVideoEchoZoom.StartBlendFrom(&s_from->m_fVideoEchoZoom, fAnimTime, fTimespan);
    m_fVideoEchoAlpha.StartBlendFrom(&s_from->m_fVideoEchoAlpha, fAnimTime, fTimespan);
    m_fDecay.StartBlendFrom(&s_from->m_fDecay, fAnimTime, fTimespan);
    m_fWaveAlpha.StartBlendFrom(&s_from->m_fWaveAlpha, fAnimTime, fTimespan);
    m_fWaveScale.StartBlendFrom(&s_from->m_fWaveScale, fAnimTime, fTimespan);
    m_fWaveSmoothing.StartBlendFrom(&s_from->m_fWaveSmoothing, fAnimTime, fTimespan);
    m_fWaveParam.StartBlendFrom(&s_from->m_fWaveParam, fAnimTime, fTimespan);
    m_fWarpScale.StartBlendFrom(&s_from->m_fWarpScale, fAnimTime, fTimespan);
    m_fZoomExponent.StartBlendFrom(&s_from->m_fZoomExponent, fAnimTime, fTimespan);
    m_fShader.StartBlendFrom(&s_from->m_fShader, fAnimTime, fTimespan);
    m_fModWaveAlphaStart.StartBlendFrom(&s_from->m_fModWaveAlphaStart, fAnimTime, fTimespan);
    m_fModWaveAlphaEnd.StartBlendFrom(&s_from->m_fModWaveAlphaEnd, fAnimTime, fTimespan);

    m_fZoom.StartBlendFrom(&s_from->m_fZoom, fAnimTime, fTimespan);
    m_fRot.StartBlendFrom(&s_from->m_fRot, fAnimTime, fTimespan);
    m_fRotCX.StartBlendFrom(&s_from->m_fRotCX, fAnimTime, fTimespan);
    m_fRotCY.StartBlendFrom(&s_from->m_fRotCY, fAnimTime, fTimespan);
    m_fXPush.StartBlendFrom(&s_from->m_fXPush, fAnimTime, fTimespan);
    m_fYPush.StartBlendFrom(&s_from->m_fYPush, fAnimTime, fTimespan);
    m_fWarpAmount.StartBlendFrom(&s_from->m_fWarpAmount, fAnimTime, fTimespan);
    m_fStretchX.StartBlendFrom(&s_from->m_fStretchX, fAnimTime, fTimespan);
    m_fStretchY.StartBlendFrom(&s_from->m_fStretchY, fAnimTime, fTimespan);
    m_fWaveR.StartBlendFrom(&s_from->m_fWaveR, fAnimTime, fTimespan);
    m_fWaveG.StartBlendFrom(&s_from->m_fWaveG, fAnimTime, fTimespan);
    m_fWaveB.StartBlendFrom(&s_from->m_fWaveB, fAnimTime, fTimespan);
    m_fWaveX.StartBlendFrom(&s_from->m_fWaveX, fAnimTime, fTimespan);
    m_fWaveY.StartBlendFrom(&s_from->m_fWaveY, fAnimTime, fTimespan);
    m_fOuterBorderSize.StartBlendFrom(&s_from->m_fOuterBorderSize, fAnimTime, fTimespan);
    m_fOuterBorderR.StartBlendFrom(&s_from->m_fOuterBorderR, fAnimTime, fTimespan);
    m_fOuterBorderG.StartBlendFrom(&s_from->m_fOuterBorderG, fAnimTime, fTimespan);
    m_fOuterBorderB.StartBlendFrom(&s_from->m_fOuterBorderB, fAnimTime, fTimespan);
    m_fOuterBorderA.StartBlendFrom(&s_from->m_fOuterBorderA, fAnimTime, fTimespan);
    m_fInnerBorderSize.StartBlendFrom(&s_from->m_fInnerBorderSize, fAnimTime, fTimespan);
    m_fInnerBorderR.StartBlendFrom(&s_from->m_fInnerBorderR, fAnimTime, fTimespan);
    m_fInnerBorderG.StartBlendFrom(&s_from->m_fInnerBorderG, fAnimTime, fTimespan);
    m_fInnerBorderB.StartBlendFrom(&s_from->m_fInnerBorderB, fAnimTime, fTimespan);
    m_fInnerBorderA.StartBlendFrom(&s_from->m_fInnerBorderA, fAnimTime, fTimespan);
    m_fMvX.StartBlendFrom(&s_from->m_fMvX, fAnimTime, fTimespan);
    m_fMvY.StartBlendFrom(&s_from->m_fMvY, fAnimTime, fTimespan);
    m_fMvDX.StartBlendFrom(&s_from->m_fMvDX, fAnimTime, fTimespan);
    m_fMvDY.StartBlendFrom(&s_from->m_fMvDY, fAnimTime, fTimespan);
    m_fMvL.StartBlendFrom(&s_from->m_fMvL, fAnimTime, fTimespan);
    m_fMvR.StartBlendFrom(&s_from->m_fMvR, fAnimTime, fTimespan);
    m_fMvG.StartBlendFrom(&s_from->m_fMvG, fAnimTime, fTimespan);
    m_fMvB.StartBlendFrom(&s_from->m_fMvB, fAnimTime, fTimespan);
    m_fMvA.StartBlendFrom(&s_from->m_fMvA, fAnimTime, fTimespan);
    m_fBlur1Min.StartBlendFrom(&s_from->m_fBlur1Min, fAnimTime, fTimespan);
    m_fBlur2Min.StartBlendFrom(&s_from->m_fBlur2Min, fAnimTime, fTimespan);
    m_fBlur3Min.StartBlendFrom(&s_from->m_fBlur3Min, fAnimTime, fTimespan);
    m_fBlur1Max.StartBlendFrom(&s_from->m_fBlur1Max, fAnimTime, fTimespan);
    m_fBlur2Max.StartBlendFrom(&s_from->m_fBlur2Max, fAnimTime, fTimespan);
    m_fBlur3Max.StartBlendFrom(&s_from->m_fBlur3Max, fAnimTime, fTimespan);
    m_fBlur1EdgeDarken.StartBlendFrom(&s_from->m_fBlur1EdgeDarken, fAnimTime, fTimespan);

    // if motion vectors were transparent before, don't morph the # in X and Y - just
    // start in the right place, and fade them in.
    bool bOldStateTransparent = (s_from->m_fMvA.eval(-1) < 0.001f);
    bool bNewStateTransparent = (s_to->m_fMvA.eval(-1) < 0.001f);
    if (!bOldStateTransparent && bNewStateTransparent) {
        s_from->m_fMvX = s_to->m_fMvX.eval(fAnimTime);
        s_from->m_fMvY = s_to->m_fMvY.eval(fAnimTime);
        s_from->m_fMvDX = s_to->m_fMvDX.eval(fAnimTime);
        s_from->m_fMvDY = s_to->m_fMvDY.eval(fAnimTime);
        s_from->m_fMvL = s_to->m_fMvL.eval(fAnimTime);
        s_from->m_fMvR = s_to->m_fMvR.eval(fAnimTime);
        s_from->m_fMvG = s_to->m_fMvG.eval(fAnimTime);
        s_from->m_fMvB = s_to->m_fMvB.eval(fAnimTime);
    }
    if (bNewStateTransparent && !bOldStateTransparent) {
        s_to->m_fMvX = s_from->m_fMvX.eval(fAnimTime);
        s_to->m_fMvY = s_from->m_fMvY.eval(fAnimTime);
        s_to->m_fMvDX = s_from->m_fMvDX.eval(fAnimTime);
        s_to->m_fMvDY = s_from->m_fMvDY.eval(fAnimTime);
        s_to->m_fMvL = s_from->m_fMvL.eval(fAnimTime);
        s_to->m_fMvR = s_from->m_fMvR.eval(fAnimTime);
        s_to->m_fMvG = s_from->m_fMvG.eval(fAnimTime);
        s_to->m_fMvB = s_from->m_fMvB.eval(fAnimTime);
    }
}

void CWave::Import(PresetText &f, int i, bool code)
{
    char buf[64];
#define WI(field, key) snprintf(buf, sizeof(buf), "wavecode_%d_%s", i, key); field = f.Int(buf, field)
#define WF(field, key) snprintf(buf, sizeof(buf), "wavecode_%d_%s", i, key); field = f.Float(buf, field)
    WI(enabled, "enabled"); WI(samples, "samples"); WI(sep, "sep"); WI(bSpectrum, "bSpectrum");
    WI(bUseDots, "bUseDots"); WI(bDrawThick, "bDrawThick"); WI(bAdditive, "bAdditive");
    WF(scaling, "scaling"); WF(smoothing, "smoothing");
    WF(r, "r"); WF(g, "g"); WF(b, "b"); WF(a, "a");
    WF(thickness, "thickness"); WI(target, "target");
#undef WI
#undef WF
    if (!code) return;
    char prefix[64];
    snprintf(prefix, sizeof(prefix), "wave_%d_init", i);      ReadCode(f, m_szInit, prefix);
    snprintf(prefix, sizeof(prefix), "wave_%d_per_frame", i); ReadCode(f, m_szPerFrame, prefix);
    snprintf(prefix, sizeof(prefix), "wave_%d_per_point", i); ReadCode(f, m_szPerPoint, prefix);
}

void CShape::Import(PresetText &f, int i, bool code)
{
    char buf[64];
#define SI(field, key) snprintf(buf, sizeof(buf), "shapecode_%d_%s", i, key); field = f.Int(buf, field)
#define SF(field, key) snprintf(buf, sizeof(buf), "shapecode_%d_%s", i, key); field = f.Float(buf, field)
    SI(enabled, "enabled"); SI(sides, "sides"); SI(additive, "additive"); SI(thickOutline, "thickOutline");
    SI(textured, "textured"); SI(instances, "num_inst");
    SF(x, "x"); SF(y, "y"); SF(rad, "rad"); SF(ang, "ang"); SF(tex_ang, "tex_ang"); SF(tex_zoom, "tex_zoom");
    SF(r, "r"); SF(g, "g"); SF(b, "b"); SF(a, "a"); SF(r2, "r2"); SF(g2, "g2"); SF(b2, "b2"); SF(a2, "a2");
    SF(border_r, "border_r"); SF(border_g, "border_g"); SF(border_b, "border_b"); SF(border_a, "border_a");
    SI(target, "target");
#undef SI
#undef SF
    if (!code) return;
    char prefix[64];
    snprintf(prefix, sizeof(prefix), "shape_%d_init", i);      ReadCode(f, m_szInit, prefix);
    snprintf(prefix, sizeof(prefix), "shape_%d_per_frame", i); ReadCode(f, m_szPerFrame, prefix);
}

// ------------------------------------------------------------------ sprite sections ([SPRITEn_BEGIN])
// MilkDrop 3 stores up to three sprites in a preset, each in its own section (format observed in
// presets; the meaning of the fields follows the MilkDrop 3 manual). They are cut out of the text
// before the key=value parse, because every section has its own code_1, code_2, ...
static std::string CutSpriteSections(const std::string &text, std::vector<SpriteDef> *out)
{
    std::string rest;
    rest.reserve(text.size());
    size_t pos = 0;
    while (pos < text.size()) {
        size_t b = text.find("[SPRITE", pos);
        if (b == std::string::npos) { rest.append(text, pos, std::string::npos); break; }
        size_t close = text.find(']', b);
        if (close == std::string::npos || close - b > 20 || close < b + 7 ||
            text.compare(close - 6, 6, "_BEGIN") != 0) {
            rest.append(text, pos, b + 7 - pos);
            pos = b + 7;
            continue;
        }
        std::string tag = text.substr(b + 1, close - b - 7);          // "SPRITE1"
        std::string endTag = "[" + tag + "_END]";
        size_t e = text.find(endTag, close);
        size_t bodyEnd = (e == std::string::npos) ? text.size() : e;
        rest.append(text, pos, b - pos);
        if (out && out->size() < 3) {
            PresetText f(text.substr(close + 1, bodyEnd - close - 1));
            SpriteDef d;
            if (const std::string *s = f.get("SpriteName")) d.name = *s;
            if (const std::string *s = f.get("SpriteColorKey")) d.colorkey = (unsigned)strtoul(s->c_str(), nullptr, 0);
            d.layer = f.Int("SpriteLayer", d.layer);
            d.blend = f.Int("SpriteBlend", d.blend);
            d.alpha = f.Float("SpriteAlpha", d.alpha);
            d.burn = f.Int("SpriteBurn", d.burn);
            d.x = f.Float("SpriteX", d.x);
            d.y = f.Float("SpriteY", d.y);
            d.sx = f.Float("SpriteSX", d.sx);
            d.sy = f.Float("SpriteSY", d.sy);
            d.rot = f.Float("SpriteRot", d.rot);
            d.speed = f.Float("SpriteSpeed", d.speed);
            d.repx = f.Float("SpriteRepeatX", d.repx);
            d.repy = f.Float("SpriteRepeatY", d.repy);
            for (int l = 1;; l++) {
                char k[32];
                snprintf(k, sizeof(k), "init_%d", l);
                const std::string *s = f.get(k);
                if (!s) break;
                d.init += *s; d.init += '\n';
            }
            for (int l = 1;; l++) {
                char k[32];
                snprintf(k, sizeof(k), "code_%d", l);
                const std::string *s = f.get(k);
                if (!s) break;
                d.code += *s; d.code += '\n';
            }
            if (!d.name.empty())
                out->push_back(d);
        }
        pos = (e == std::string::npos) ? text.size() : e + endTag.size();
    }
    return rest;
}

bool CState::Import(const std::string &text, const std::string &name, float fTime, unsigned flags, CState *donor)
{
    flags &= STATE_ALL;
    if (!donor) flags = STATE_ALL;
    std::string donorText, donorDesc;
    float donorStart = fTime;
    std::vector<SpriteDef> donorSprites;
    if (flags != STATE_ALL) {
        donorText = donor->ExportText(true);
        donorDesc = donor->m_szDesc;
        donorStart = donor->m_fPresetStartTime;
        donorSprites = donor->m_sprites;
    }
    Default(STATE_ALL);
    if (flags != STATE_ALL) {
        ApplyText(donorText, (~flags) & STATE_ALL);
        if (!(flags & STATE_GENERAL)) m_sprites = donorSprites;
    }
    ApplyText(text, flags);
    if ((flags & STATE_GENERAL) && (flags & STATE_MOTION) && (flags & STATE_WAVE)) {
        m_fPresetStartTime = fTime;
        m_szDesc = name.empty() ? std::string("(untitled)") : name;
    } else {
        m_fPresetStartTime = donorStart;
        m_szDesc = donorDesc.empty() ? (name.empty() ? std::string("(untitled)") : name) : donorDesc;
    }
    RecompileExpressions();
    return true;
}

void CState::ApplyText(const std::string &textIn, unsigned flags, bool live)
{
    std::vector<SpriteDef> sprites;
    std::string text = CutSpriteSections(textIn, &sprites);
    // MilkDrop 3: a preset that reads the mouse gets the left-drags (mouse.x/y/z, mouse, iMouse)
    if (textIn.find("mouse") != std::string::npos || textIn.find("iMouse") != std::string::npos) m_bUsesMouse = true;
    PresetText f(text);

    int nMilkdropPresetVersion = f.Int("MILKDROP_PRESET_VERSION", 100);
    int nWarpPSVersionInFile, nCompPSVersionInFile;
    if (nMilkdropPresetVersion < 200) {
        nWarpPSVersionInFile = 0;
        nCompPSVersionInFile = 0;
    } else if (nMilkdropPresetVersion == 200) {
        nWarpPSVersionInFile = f.Int("PSVERSION", 2);
        nCompPSVersionInFile = nWarpPSVersionInFile;
    } else {
        nWarpPSVersionInFile = f.Int("PSVERSION_WARP", 2);
        nCompPSVersionInFile = f.Int("PSVERSION_COMP", 2);
    }

    if (flags & STATE_GENERAL) {
        m_fRating               = f.Float("fRating", m_fRating);
        m_fDecay                = f.Float("fDecay", m_fDecay.eval(-1));
        m_fGammaAdj             = f.Float("fGammaAdj", m_fGammaAdj.eval(-1));
        m_fVideoEchoZoom        = f.Float("fVideoEchoZoom", m_fVideoEchoZoom.eval(-1));
        m_fVideoEchoAlpha       = f.Float("fVideoEchoAlpha", m_fVideoEchoAlpha.eval(-1));
        m_nVideoEchoOrientation = f.Int("nVideoEchoOrientation", m_nVideoEchoOrientation);
        m_bRedBlueStereo        = f.Int("bRedBlueStereo", m_bRedBlueStereo) != 0;
        m_bBrighten             = f.Int("bBrighten", m_bBrighten) != 0;
        m_bDarken               = f.Int("bDarken", m_bDarken) != 0;
        m_bSolarize             = f.Int("bSolarize", m_bSolarize) != 0;
        m_bInvert               = f.Int("bInvert", m_bInvert) != 0;
        m_fShader               = f.Float("fShader", m_fShader.eval(-1));
        m_fBlur1Min             = f.Float("b1n", m_fBlur1Min.eval(-1));
        m_fBlur2Min             = f.Float("b2n", m_fBlur2Min.eval(-1));
        m_fBlur3Min             = f.Float("b3n", m_fBlur3Min.eval(-1));
        m_fBlur1Max             = f.Float("b1x", m_fBlur1Max.eval(-1));
        m_fBlur2Max             = f.Float("b2x", m_fBlur2Max.eval(-1));
        m_fBlur3Max             = f.Float("b3x", m_fBlur3Max.eval(-1));
        m_fBlur1EdgeDarken      = f.Float("b1ed", m_fBlur1EdgeDarken.eval(-1));
        m_fFFTAttack            = f.Float("FFTAttack", m_fFFTAttack);
        m_fFFTDecay             = f.Float("FFTDecay", m_fFFTDecay);
        m_fFFTPeak              = f.Float("FFTPeak", m_fFFTPeak);
        m_fFFTPeakHold          = f.Float("FFTPeakHold", m_fFFTPeakHold);
        {
            // (MilkPanel writes GlobalSpeed=X when the speed is not 100 %; values above 5 are read
            // as a percentage)
            float gs = f.Float("GlobalSpeed", m_fGlobalSpeed);
            if (gs > 5.0f) gs *= 0.01f;
            m_fGlobalSpeed = std::max(0.05f, std::min(5.0f, gs));
        }
        if (!live) m_sprites = sprites;
    }

    if (flags & STATE_WAVE) {
        m_nWaveMode             = f.Int("nWaveMode", m_nWaveMode);
        m_bAdditiveWaves        = f.Int("bAdditiveWaves", m_bAdditiveWaves) != 0;
        m_bWaveDots             = f.Int("bWaveDots", m_bWaveDots) != 0;
        m_bWaveThick            = f.Int("bWaveThick", m_bWaveThick) != 0;
        m_bModWaveAlphaByVolume = f.Int("bModWaveAlphaByVolume", m_bModWaveAlphaByVolume) != 0;
        m_bMaximizeWaveColor    = f.Int("bMaximizeWaveColor", m_bMaximizeWaveColor) != 0;
        m_fWaveAlpha            = f.Float("fWaveAlpha", m_fWaveAlpha.eval(-1));
        m_fWaveScale            = f.Float("fWaveScale", m_fWaveScale.eval(-1));
        m_fWaveSmoothing        = f.Float("fWaveSmoothing", m_fWaveSmoothing.eval(-1));
        m_fWaveParam            = f.Float("fWaveParam", m_fWaveParam.eval(-1));
        m_fModWaveAlphaStart    = f.Float("fModWaveAlphaStart", m_fModWaveAlphaStart.eval(-1));
        m_fModWaveAlphaEnd      = f.Float("fModWaveAlphaEnd", m_fModWaveAlphaEnd.eval(-1));
        // (sic: the original uses m_fRot as the default for these five)
        m_fWaveR                = f.Float("wave_r", live ? m_fWaveR.eval(-1) : m_fRot.eval(-1));
        m_fWaveG                = f.Float("wave_g", live ? m_fWaveG.eval(-1) : m_fRot.eval(-1));
        m_fWaveB                = f.Float("wave_b", live ? m_fWaveB.eval(-1) : m_fRot.eval(-1));
        m_fWaveX                = f.Float("wave_x", live ? m_fWaveX.eval(-1) : m_fRot.eval(-1));
        m_fWaveY                = f.Float("wave_y", live ? m_fWaveY.eval(-1) : m_fRot.eval(-1));
        m_fMvX                  = f.Float("nMotionVectorsX", m_fMvX.eval(-1));
        m_fMvY                  = f.Float("nMotionVectorsY", m_fMvY.eval(-1));
        m_fMvDX                 = f.Float("mv_dx", m_fMvDX.eval(-1));
        m_fMvDY                 = f.Float("mv_dy", m_fMvDY.eval(-1));
        m_fMvL                  = f.Float("mv_l", m_fMvL.eval(-1));
        m_fMvR                  = f.Float("mv_r", m_fMvR.eval(-1));
        m_fMvG                  = f.Float("mv_g", m_fMvG.eval(-1));
        m_fMvB                  = f.Float("mv_b", m_fMvB.eval(-1));
        if (!live) m_fMvA       = (f.Int("bMotionVectorsOn", 0) == 0) ? 0.0f : 1.0f; // backwards compatibility
        m_fMvA                  = f.Float("mv_a", m_fMvA.eval(-1));
        m_fWaveThickness        = f.Float("fWaveThickness", m_fWaveThickness);
        m_nWaveTarget           = f.Int("nWaveTarget", m_nWaveTarget);
        for (int i = 0; i < MAX_CUSTOM_WAVES; i++)
            m_wave[i].Import(f, i, !live);
        for (int i = 0; i < MAX_CUSTOM_SHAPES; i++)
            m_shape[i].Import(f, i, !live);
    }

    if (flags & STATE_MOTION) {
        m_fZoom                 = f.Float("zoom", m_fZoom.eval(-1));
        m_fRot                  = f.Float("rot", m_fRot.eval(-1));
        m_fRotCX                = f.Float("cx", m_fRotCX.eval(-1));
        m_fRotCY                = f.Float("cy", m_fRotCY.eval(-1));
        m_fXPush                = f.Float("dx", m_fXPush.eval(-1));
        m_fYPush                = f.Float("dy", m_fYPush.eval(-1));
        m_fWarpAmount           = f.Float("warp", m_fWarpAmount.eval(-1));
        m_fStretchX             = f.Float("sx", m_fStretchX.eval(-1));
        m_fStretchY             = f.Float("sy", m_fStretchY.eval(-1));
        m_bTexWrap              = f.Int("bTexWrap", m_bTexWrap) != 0;
        m_bDarkenCenter         = f.Int("bDarkenCenter", m_bDarkenCenter) != 0;
        m_fWarpAnimSpeed        = f.Float("fWarpAnimSpeed", m_fWarpAnimSpeed);
        m_fWarpScale            = f.Float("fWarpScale", m_fWarpScale.eval(-1));
        m_fZoomExponent         = f.Float("fZoomExponent", m_fZoomExponent.eval(-1));
        m_fOuterBorderSize      = f.Float("ob_size", m_fOuterBorderSize.eval(-1));
        m_fOuterBorderR         = f.Float("ob_r", m_fOuterBorderR.eval(-1));
        m_fOuterBorderG         = f.Float("ob_g", m_fOuterBorderG.eval(-1));
        m_fOuterBorderB         = f.Float("ob_b", m_fOuterBorderB.eval(-1));
        m_fOuterBorderA         = f.Float("ob_a", m_fOuterBorderA.eval(-1));
        m_fInnerBorderSize      = f.Float("ib_size", m_fInnerBorderSize.eval(-1));
        m_fInnerBorderR         = f.Float("ib_r", m_fInnerBorderR.eval(-1));
        m_fInnerBorderG         = f.Float("ib_g", m_fInnerBorderG.eval(-1));
        m_fInnerBorderB         = f.Float("ib_b", m_fInnerBorderB.eval(-1));
        m_fInnerBorderA         = f.Float("ib_a", m_fInnerBorderA.eval(-1));
        if (!live) {
            ReadCode(f, m_szPerFrameInit, "per_frame_init_");
            ReadCode(f, m_szPerFrameExpr, "per_frame_");
            ReadCode(f, m_szPerPixelExpr, "per_pixel_");
        }
    }
    if (live) return;

    if (flags & STATE_WARP) {
        ReadCode(f, m_szWarpShadersText, "warp_");
        if (!m_szWarpShadersText[0])
            GenWarpPShaderText(m_szWarpShadersText, m_fDecay.eval(-1), m_bTexWrap);
        m_nWarpPSVersion = nWarpPSVersionInFile;
    }
    if (flags & STATE_COMP) {
        ReadCode(f, m_szCompShadersText, "comp_");
        if (!m_szCompShadersText[0])
            GenCompPShaderText(m_szCompShadersText, m_fGammaAdj.eval(-1), m_fVideoEchoAlpha.eval(-1), m_fVideoEchoZoom.eval(-1),
                               m_nVideoEchoOrientation, m_fShader.eval(-1), m_bBrighten, m_bDarken, m_bSolarize, m_bInvert);
        m_nCompPSVersion = nCompPSVersionInFile;
        ReadCodeStr(f, m_szCommon, "common_");
        for (int i = 0; i < NUM_BUFFERS; i++) {
            char k[32];
            snprintf(k, sizeof(k), "buf%c_", 'A' + i);
            ReadCodeStr(f, m_szBuf[i], k);
            snprintf(k, sizeof(k), "buf%c_format", 'A' + i);
            m_bufFormat[i] = f.Int(k, m_bufFormat[i]) >= 32 ? 32 : 16;
            snprintf(k, sizeof(k), "buf%c_mipmap", 'A' + i);
            m_bufMipmap[i] = f.Int(k, m_bufMipmap[i]) != 0;
            snprintf(k, sizeof(k), "buf%c_scale", 'A' + i);
            m_bufScale[i] = std::max(0.125f, std::min(4.0f, f.Float(k, m_bufScale[i])));
            // (a buffer with only blank lines is off)
            bool any = false;
            for (char c : m_szBuf[i]) if (c != ' ' && c != '\t' && c != LINEFEED_CONTROL_CHAR) { any = true; break; }
            if (!any) m_szBuf[i].clear();
        }
        {
            bool any = false;
            for (char c : m_szCommon) if (c != ' ' && c != '\t' && c != LINEFEED_CONTROL_CHAR) { any = true; break; }
            if (!any) m_szCommon.clear();
        }
    }
    m_nMaxPSVersion = std::max(m_nWarpPSVersion, m_nCompPSVersion);
    m_nMinPSVersion = std::min(m_nWarpPSVersion, m_nCompPSVersion);
}

// ------------------------------------------------------------------ export (vis_milk2 CState::Export)
static void WriteCode(std::string &o, const char *pStr, const char *prefix, bool bPrependApostrophe = false)
{
    int line = 1;
    const char *p = pStr;
    while (*p) {
        const char *e = p;
        while (*e && *e != LINEFEED_CONTROL_CHAR) e++;
        o += prefix; o += std::to_string(line); o += '=';
        if (bPrependApostrophe) o += '`';
        o.append(p, e - p);
        o += '\n';
        p = (*e) ? e + 1 : e;
        line++;
    }
}

std::string CState::ExportText(bool precise) const
{
    std::string o;
    char buf[256];
    auto kv = [&](const char *k, double v, int dec) {
        if (precise) snprintf(buf, sizeof(buf), "%s=%.9g\n", k, v);
        else snprintf(buf, sizeof(buf), "%s=%.*f\n", k, dec, v);
        o += buf;
    };
    auto ki = [&](const char *k, int v) { snprintf(buf, sizeof(buf), "%s=%d\n", k, v); o += buf; };
    auto ev = [](const CBlendableFloat &f) { return (double)const_cast<CBlendableFloat &>(f).eval(-1); };

    // IMPORTANT: THESE MUST BE THE FIRST LINES. Otherwise it is assumed to be a MilkDrop 1-era preset.
    if (m_nMaxPSVersion > 0) {
        ki("MILKDROP_PRESET_VERSION", 201);
        ki("PSVERSION", m_nMaxPSVersion);
        ki("PSVERSION_WARP", m_nWarpPSVersion);
        ki("PSVERSION_COMP", m_nCompPSVersion);
    }
    o += "[preset00]\n";
    kv("fRating", m_fRating, 3);
    kv("fGammaAdj", ev(m_fGammaAdj), 3);
    kv("fDecay", ev(m_fDecay), 3);
    kv("fVideoEchoZoom", ev(m_fVideoEchoZoom), 3);
    kv("fVideoEchoAlpha", ev(m_fVideoEchoAlpha), 3);
    ki("nVideoEchoOrientation", m_nVideoEchoOrientation);
    ki("nWaveMode", m_nWaveMode);
    ki("bAdditiveWaves", m_bAdditiveWaves);
    ki("bWaveDots", m_bWaveDots);
    ki("bWaveThick", m_bWaveThick);
    ki("bModWaveAlphaByVolume", m_bModWaveAlphaByVolume);
    ki("bMaximizeWaveColor", m_bMaximizeWaveColor);
    ki("bTexWrap", m_bTexWrap);
    ki("bDarkenCenter", m_bDarkenCenter);
    ki("bRedBlueStereo", m_bRedBlueStereo);
    ki("bBrighten", m_bBrighten);
    ki("bDarken", m_bDarken);
    ki("bSolarize", m_bSolarize);
    ki("bInvert", m_bInvert);
    kv("fWaveAlpha", ev(m_fWaveAlpha), 3);
    kv("fWaveScale", ev(m_fWaveScale), 3);
    kv("fWaveSmoothing", ev(m_fWaveSmoothing), 3);
    kv("fWaveParam", ev(m_fWaveParam), 3);
    kv("fModWaveAlphaStart", ev(m_fModWaveAlphaStart), 3);
    kv("fModWaveAlphaEnd", ev(m_fModWaveAlphaEnd), 3);
    kv("fWarpAnimSpeed", m_fWarpAnimSpeed, 3);
    kv("fWarpScale", ev(m_fWarpScale), 3);
    kv("fZoomExponent", ev(m_fZoomExponent), 5);
    kv("fShader", ev(m_fShader), 3);
    kv("zoom", ev(m_fZoom), 5);
    kv("rot", ev(m_fRot), 5);
    kv("cx", ev(m_fRotCX), 3);
    kv("cy", ev(m_fRotCY), 3);
    kv("dx", ev(m_fXPush), 5);
    kv("dy", ev(m_fYPush), 5);
    kv("warp", ev(m_fWarpAmount), 5);
    kv("sx", ev(m_fStretchX), 5);
    kv("sy", ev(m_fStretchY), 5);
    kv("wave_r", ev(m_fWaveR), 3);
    kv("wave_g", ev(m_fWaveG), 3);
    kv("wave_b", ev(m_fWaveB), 3);
    kv("wave_x", ev(m_fWaveX), 3);
    kv("wave_y", ev(m_fWaveY), 3);
    kv("ob_size", ev(m_fOuterBorderSize), 3);
    kv("ob_r", ev(m_fOuterBorderR), 3);
    kv("ob_g", ev(m_fOuterBorderG), 3);
    kv("ob_b", ev(m_fOuterBorderB), 3);
    kv("ob_a", ev(m_fOuterBorderA), 3);
    kv("ib_size", ev(m_fInnerBorderSize), 3);
    kv("ib_r", ev(m_fInnerBorderR), 3);
    kv("ib_g", ev(m_fInnerBorderG), 3);
    kv("ib_b", ev(m_fInnerBorderB), 3);
    kv("ib_a", ev(m_fInnerBorderA), 3);
    kv("nMotionVectorsX", ev(m_fMvX), 3);
    kv("nMotionVectorsY", ev(m_fMvY), 3);
    kv("mv_dx", ev(m_fMvDX), 3);
    kv("mv_dy", ev(m_fMvDY), 3);
    kv("mv_l", ev(m_fMvL), 3);
    kv("mv_r", ev(m_fMvR), 3);
    kv("mv_g", ev(m_fMvG), 3);
    kv("mv_b", ev(m_fMvB), 3);
    kv("mv_a", ev(m_fMvA), 3);
    kv("b1n", ev(m_fBlur1Min), 3);
    kv("b2n", ev(m_fBlur2Min), 3);
    kv("b3n", ev(m_fBlur3Min), 3);
    kv("b1x", ev(m_fBlur1Max), 3);
    kv("b2x", ev(m_fBlur2Max), 3);
    kv("b3x", ev(m_fBlur3Max), 3);
    kv("b1ed", ev(m_fBlur1EdgeDarken), 3);
    // MilkDrop 3 additions: written when set (MilkDrop 2 ignores them)
    if (precise || m_fWaveThickness != 0) kv("fWaveThickness", m_fWaveThickness, 3);
    if (precise || m_nWaveTarget != 0) ki("nWaveTarget", m_nWaveTarget);
    if (precise || m_fFFTAttack != 0.5f || m_fFFTDecay != 0.5f || m_fFFTPeak != 0.5f || m_fFFTPeakHold != 0.75f) {
        kv("FFTAttack", m_fFFTAttack, 3);
        kv("FFTDecay", m_fFFTDecay, 3);
        kv("FFTPeak", m_fFFTPeak, 3);
        kv("FFTPeakHold", m_fFFTPeakHold, 3);
    }
    if (precise || m_fGlobalSpeed != 1.0f) kv("GlobalSpeed", m_fGlobalSpeed, 3);

    for (int i = 0; i < MAX_CUSTOM_WAVES; i++) {
        const CWave &w = m_wave[i];
        char p[64];
        auto wi = [&](const char *k, int v) { snprintf(buf, sizeof(buf), "wavecode_%d_%s=%d\n", i, k, v); o += buf; };
        auto wf = [&](const char *k, double v, int dec) {
            if (precise) snprintf(buf, sizeof(buf), "wavecode_%d_%s=%.9g\n", i, k, v);
            else snprintf(buf, sizeof(buf), "wavecode_%d_%s=%.*f\n", i, k, dec, v);
            o += buf;
        };
        wi("enabled", w.enabled); wi("samples", w.samples); wi("sep", w.sep); wi("bSpectrum", w.bSpectrum);
        wi("bUseDots", w.bUseDots); wi("bDrawThick", w.bDrawThick); wi("bAdditive", w.bAdditive);
        wf("scaling", w.scaling, 5); wf("smoothing", w.smoothing, 5);
        wf("r", w.r, 3); wf("g", w.g, 3); wf("b", w.b, 3); wf("a", w.a, 3);
        if (precise || w.thickness != 0) wf("thickness", w.thickness, 3);
        if (precise || w.target != 0) wi("target", w.target);
        snprintf(p, sizeof(p), "wave_%d_init", i);      WriteCode(o, w.m_szInit, p);
        snprintf(p, sizeof(p), "wave_%d_per_frame", i); WriteCode(o, w.m_szPerFrame, p);
        snprintf(p, sizeof(p), "wave_%d_per_point", i); WriteCode(o, w.m_szPerPoint, p);
    }
    for (int i = 0; i < MAX_CUSTOM_SHAPES; i++) {
        const CShape &s = m_shape[i];
        char p[64];
        auto si = [&](const char *k, int v) { snprintf(buf, sizeof(buf), "shapecode_%d_%s=%d\n", i, k, v); o += buf; };
        auto sf = [&](const char *k, double v, int dec) {
            if (precise) snprintf(buf, sizeof(buf), "shapecode_%d_%s=%.9g\n", i, k, v);
            else snprintf(buf, sizeof(buf), "shapecode_%d_%s=%.*f\n", i, k, dec, v);
            o += buf;
        };
        si("enabled", s.enabled); si("sides", s.sides); si("additive", s.additive);
        si("thickOutline", s.thickOutline); si("textured", s.textured); si("num_inst", s.instances);
        sf("x", s.x, 3); sf("y", s.y, 3); sf("rad", s.rad, 5); sf("ang", s.ang, 5);
        sf("tex_ang", s.tex_ang, 5); sf("tex_zoom", s.tex_zoom, 5);
        sf("r", s.r, 3); sf("g", s.g, 3); sf("b", s.b, 3); sf("a", s.a, 3);
        sf("r2", s.r2, 3); sf("g2", s.g2, 3); sf("b2", s.b2, 3); sf("a2", s.a2, 3);
        sf("border_r", s.border_r, 3); sf("border_g", s.border_g, 3); sf("border_b", s.border_b, 3);
        sf("border_a", s.border_a, 3);
        if (precise || s.target != 0) si("target", s.target);
        snprintf(p, sizeof(p), "shape_%d_init", i);      WriteCode(o, s.m_szInit, p);
        snprintf(p, sizeof(p), "shape_%d_per_frame", i); WriteCode(o, s.m_szPerFrame, p);
    }
    WriteCode(o, m_szPerFrameInit, "per_frame_init_");
    WriteCode(o, m_szPerFrameExpr, "per_frame_");
    WriteCode(o, m_szPerPixelExpr, "per_pixel_");
    if (m_nWarpPSVersion >= 2 || precise)
        WriteCode(o, m_szWarpShadersText, "warp_", true);
    if (m_nCompPSVersion >= 2 || precise)
        WriteCode(o, m_szCompShadersText, "comp_", true);
    // .milk3: Common and buffers A..D
    if (!m_szCommon.empty())
        WriteCode(o, m_szCommon.c_str(), "common_", true);
    for (int i = 0; i < NUM_BUFFERS; i++) {
        if (m_szBuf[i].empty()) continue;
        snprintf(buf, sizeof(buf), "buf%c_format=%d\n", 'A' + i, m_bufFormat[i]); o += buf;
        if (m_bufMipmap[i]) { snprintf(buf, sizeof(buf), "buf%c_mipmap=1\n", 'A' + i); o += buf; }
        if (m_bufScale[i] != 1.0f) { snprintf(buf, sizeof(buf), "buf%c_scale=%.4f\n", 'A' + i, m_bufScale[i]); o += buf; }
        char p[16];
        snprintf(p, sizeof(p), "buf%c_", 'A' + i);
        WriteCode(o, m_szBuf[i].c_str(), p, true);
    }

    // MilkDrop 3 sprite sections
    for (size_t n = 0; n < m_sprites.size() && n < 3; n++) {
        const SpriteDef &d = m_sprites[n];
        snprintf(buf, sizeof(buf), "[SPRITE%d_BEGIN]\n", (int)n + 1); o += buf;
        o += "SpriteName=" + d.name + "\n";
        snprintf(buf, sizeof(buf), "SpriteColorKey=0x%06X\n", d.colorkey & 0xFFFFFF); o += buf;
        snprintf(buf, sizeof(buf), "SpriteLayer=%d\nSpriteBlend=%d\nSpriteAlpha=%f\nSpriteBurn=%d\n",
                 d.layer, d.blend, d.alpha, d.burn); o += buf;
        snprintf(buf, sizeof(buf), "SpriteX=%f\nSpriteY=%f\nSpriteSX=%f\nSpriteSY=%f\n", d.x, d.y, d.sx, d.sy); o += buf;
        snprintf(buf, sizeof(buf), "SpriteRot=%f\nSpriteSpeed=%f\nSpriteRepeatX=%f\nSpriteRepeatY=%f\n",
                 d.rot, d.speed, d.repx, d.repy); o += buf;
        for (int part = 0; part < 2; part++) {
            const std::string &src = part ? d.code : d.init;
            const char *pre = part ? "code_" : "init_";
            int l = 1;
            size_t a = 0;
            while (a < src.size()) {
                size_t e = src.find('\n', a);
                if (e == std::string::npos) e = src.size();
                if (e > a) { o += pre; o += std::to_string(l++); o += '='; o.append(src, a, e - a); o += '\n'; }
                a = e + 1;
            }
        }
        snprintf(buf, sizeof(buf), "[SPRITE%d_END]\n", (int)n + 1); o += buf;
    }
    return o;
}

void CState::FreeVarsAndCode(bool bFree)
{
    auto fr = [bFree](NSEEL_CODEHANDLE &h) { if (h) { if (bFree) NSEEL_code_free(h); h = nullptr; } };
    fr(m_pf_codehandle);
    fr(m_pp_codehandle);
    for (int i = 0; i < MAX_CUSTOM_WAVES; i++) { fr(m_wave[i].m_pf_codehandle); fr(m_wave[i].m_pp_codehandle); }
    for (int i = 0; i < MAX_CUSTOM_SHAPES; i++) fr(m_shape[i].m_pf_codehandle);
    // free the old variable names & re-register the built-in variables
    RegisterBuiltInVariables(0xFFFFFFFF);
}

void CState::StripLinefeedCharsAndComments(const char *src, char *dest)
{
    // replaces all LINEFEED_CONTROL_CHAR characters in src with a space in dest;
    // also strips out all comments (beginning with '//' and going til end of line).
    int i2 = 0;
    int len = (int)strlen(src);
    bool bComment = false;
    for (int i = 0; i < len; i++) {
        if (bComment) {
            if (src[i] == LINEFEED_CONTROL_CHAR)
                bComment = false;
        } else {
            if ((src[i] == '\\' && src[i + 1] == '\\') || (src[i] == '/' && src[i + 1] == '/'))
                bComment = true;
            else if (src[i] != LINEFEED_CONTROL_CHAR)
                dest[i2++] = src[i];
        }
    }
    dest[i2] = 0;
}

// MilkDrop 3 shows code errors with their line number. ns-eel2 (in MilkDrop's lenient EEL1 mode)
// skips a broken statement without saying where; this check finds the common mistakes and
// returns "LINE: message" (LINE = the number in the .milk key, e.g. per_frame_12), or "".
static std::string EelLint(const char *code)
{
    static const char *known[] = {"abs", "acos", "asin", "atan", "atan2", "band", "bor", "bnot", "ceil", "cos", "exec2",
                                  "exec3", "exp", "floor", "freembuf", "invsqrt", "log", "log10", "max", "min",
                                  "mem_get_values", "mem_insert_shuffle", "mem_multiply_sum", "mem_set_values", "memcpy",
                                  "memset", "rand", "sigmoid", "sign", "sin", "sqr", "sqrt", "stack_exch", "stack_peek",
                                  "stack_pop", "stack_push", "tan", "if", "loop", "while", "above", "below", "equal", "pow",
                                  "int", "megabuf", "gmegabuf", "assign", "_and", "_or", "_not", "_equal", "_noteq",
                                  "_below", "_above", "_beleq", "_aboeq", "_set", "_mod", "_mulop", "_divop", "_orop",
                                  "_andop", "_addop", "_subop", "_modop", "_powop", "__memtop"};
    int line = 1, depth = 0, openLine = 0;
    const char *p = code;
    std::vector<int> stackLines;
    char last = 0;   // last non-space character on the current statement
    while (*p) {
        char c = *p;
        if (c == LINEFEED_CONTROL_CHAR) { line++; p++; continue; }
        if ((c == '/' && p[1] == '/') || (c == '\\' && p[1] == '\\')) {
            while (*p && *p != LINEFEED_CONTROL_CHAR) p++;
            continue;
        }
        if (c == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) { if (*p == LINEFEED_CONTROL_CHAR) line++; p++; }
            if (*p) p += 2;
            continue;
        }
        if (isalpha((unsigned char)c) || c == '_') {
            const char *b = p;
            while (isalnum((unsigned char)*p) || *p == '_' || *p == '.') p++;
            std::string w(b, p - b);
            const char *q = p;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == '(') {
                std::string lw = w;
                for (auto &ch : lw) ch = (char)tolower((unsigned char)ch);
                bool ok = false;
                for (const char *k : known) if (lw == k) { ok = true; break; }
                if (!ok) return std::to_string(line) + ": unknown function '" + w + "'";
            }
            last = 'a';
            continue;
        }
        if (c == '(' || c == '[') { stackLines.push_back(line); depth++; }
        else if (c == ')' || c == ']') {
            if (depth == 0) return std::to_string(line) + ": ')' without '('";
            depth--;
            stackLines.pop_back();
        } else if (c == ';' && depth == 0) {
            if (last && strchr("+-*/%&|^=<>!", last)) return std::to_string(line) + ": expression ends with '" + last + "'";
            last = 0;
            p++;
            continue;
        }
        if (c != ' ' && c != '\t') last = c;
        p++;
    }
    if (depth > 0) { openLine = stackLines.empty() ? line : stackLines.back(); return std::to_string(openLine) + ": '(' without ')'"; }
    return std::string();
}

void CState::RecompileExpressions(int flags, int bReInit)
{
    if ((flags & RECOMPILE_PRESET_CODE) && bReInit) {
        flags |= RECOMPILE_WAVE_CODE;
        flags |= RECOMPILE_SHAPE_CODE;
    }
    auto fr = [](NSEEL_CODEHANDLE &h) { if (h) { NSEEL_code_free(h); h = nullptr; } };
    if (flags & RECOMPILE_PRESET_CODE) { fr(m_pf_codehandle); fr(m_pp_codehandle); }
    if (flags & RECOMPILE_WAVE_CODE)
        for (int i = 0; i < MAX_CUSTOM_WAVES; i++) { fr(m_wave[i].m_pf_codehandle); fr(m_wave[i].m_pp_codehandle); }
    if (flags & RECOMPILE_SHAPE_CODE)
        for (int i = 0; i < MAX_CUSTOM_SHAPES; i++) fr(m_shape[i].m_pf_codehandle);

    if (bReInit)
        RegisterBuiltInVariables(flags);

    // QUICK FIX: if the code strings ONLY have spaces and linefeeds, erase them
    auto blank = [](char *pOrig) {
        char *p = pOrig;
        while (*p == ' ' || *p == ';' || *p == '\t' || *p == LINEFEED_CONTROL_CHAR) p++;
        if (*p == 0) pOrig[0] = 0;
    };
    blank(m_szPerFrameExpr); blank(m_szPerPixelExpr); blank(m_szPerFrameInit);
    for (int i = 0; i < MAX_CUSTOM_WAVES; i++) { blank(m_wave[i].m_szInit); blank(m_wave[i].m_szPerFrame); blank(m_wave[i].m_szPerPoint); }
    for (int i = 0; i < MAX_CUSTOM_SHAPES; i++) { blank(m_shape[i].m_szInit); blank(m_shape[i].m_szPerFrame); }

    static thread_local char buf[MAX_BIGSTRING_LEN * 3];
    char msg[512];
    const char *desc = m_szDesc.c_str();
    auto lint = [&](const char *code, const char *key) {
        if (!code[0]) return;
        std::string e = EelLint(code);
        if (e.empty()) return;
        size_t c = e.find(':');
        snprintf(msg, sizeof(msg), "preset \"%s\": %s%s:%s", desc, key, e.substr(0, c).c_str(), e.substr(c + 1).c_str());
        m_engine->AddError(msg);
    };
    if (flags & RECOMPILE_PRESET_CODE) {
        if (bReInit) lint(m_szPerFrameInit, "per_frame_init_");
        lint(m_szPerFrameExpr, "per_frame_");
        lint(m_szPerPixelExpr, "per_pixel_");
    }
    if (flags & RECOMPILE_WAVE_CODE)
        for (int i = 0; i < MAX_CUSTOM_WAVES; i++) {
            if (!m_wave[i].enabled) continue;
            char k[48];
            snprintf(k, sizeof(k), "wave_%d_init", i); if (bReInit) lint(m_wave[i].m_szInit, k);
            snprintf(k, sizeof(k), "wave_%d_per_frame", i); lint(m_wave[i].m_szPerFrame, k);
            snprintf(k, sizeof(k), "wave_%d_per_point", i); lint(m_wave[i].m_szPerPoint, k);
        }
    if (flags & RECOMPILE_SHAPE_CODE)
        for (int i = 0; i < MAX_CUSTOM_SHAPES; i++) {
            if (!m_shape[i].enabled) continue;
            char k[48];
            snprintf(k, sizeof(k), "shape_%d_init", i); if (bReInit) lint(m_shape[i].m_szInit, k);
            snprintf(k, sizeof(k), "shape_%d_per_frame", i); lint(m_shape[i].m_szPerFrame, k);
        }

    if (flags & RECOMPILE_PRESET_CODE) {
        // 1. compile AND EXECUTE preset init code
        StripLinefeedCharsAndComments(m_szPerFrameInit, buf);
        if (buf[0] && bReInit) {
            NSEEL_CODEHANDLE pf_codehandle_init = NSEEL_code_compile(m_pf_eel, buf, 0);
            if (!pf_codehandle_init) {
                snprintf(msg, sizeof(msg), "preset \"%s\": error in per-frame init code", desc);
                m_engine->AddError(msg);
                for (int vi = 0; vi < NUM_Q_VAR; vi++) q_values_after_init_code[vi] = 0;
                monitor_after_init_code = 0;
            } else {
                m_engine->LoadPerFrameEvallibVars(this);
                md3_eel_exec(pf_codehandle_init, MD3_BUDGET_FRAME);
                for (int vi = 0; vi < NUM_Q_VAR; vi++) q_values_after_init_code[vi] = *var_pf_q[vi];
                monitor_after_init_code = *var_pf_monitor;
                NSEEL_code_free(pf_codehandle_init);
            }
        }
        // 2. compile preset per-frame code
        StripLinefeedCharsAndComments(m_szPerFrameExpr, buf);
        if (buf[0] && !(m_pf_codehandle = NSEEL_code_compile(m_pf_eel, buf, 0))) {
            snprintf(msg, sizeof(msg), "preset \"%s\": error in per-frame code", desc);
            m_engine->AddError(msg);
        }
        // 3. compile preset per-pixel code
        StripLinefeedCharsAndComments(m_szPerPixelExpr, buf);
        if (buf[0] && !(m_pp_codehandle = NSEEL_code_compile(m_pv_eel, buf, 0))) {
            snprintf(msg, sizeof(msg), "preset \"%s\": error in per-vertex code", desc);
            m_engine->AddError(msg);
        }
    }

    if (flags & RECOMPILE_WAVE_CODE) {
        for (int i = 0; i < MAX_CUSTOM_WAVES; i++) {
            CWave &w = m_wave[i];
            StripLinefeedCharsAndComments(w.m_szInit, buf);
            if (buf[0] && bReInit) {
                NSEEL_CODEHANDLE h = NSEEL_code_compile(w.m_pf_eel, buf, 0);
                if (!h) {
                    snprintf(msg, sizeof(msg), "preset \"%s\": error in wave %d init code", desc, i);
                    m_engine->AddError(msg);
                    for (int vi = 0; vi < NUM_Q_VAR; vi++) *w.var_pf_q[vi] = q_values_after_init_code[vi];
                    for (int vi = 0; vi < NUM_T_VAR; vi++) w.t_values_after_init_code[vi] = 0;
                } else {
                    m_engine->LoadCustomWavePerFrameEvallibVars(this, i);
                    md3_eel_exec(h, MD3_BUDGET_OBJECT);
                    for (int vi = 0; vi < NUM_T_VAR; vi++) w.t_values_after_init_code[vi] = *w.var_pf_t[vi];
                    NSEEL_code_free(h);
                }
            }
            StripLinefeedCharsAndComments(w.m_szPerFrame, buf);
            if (buf[0] && !(w.m_pf_codehandle = NSEEL_code_compile(w.m_pf_eel, buf, 0))) {
                snprintf(msg, sizeof(msg), "preset \"%s\": error in wave %d per-frame code", desc, i);
                m_engine->AddError(msg);
            }
            StripLinefeedCharsAndComments(w.m_szPerPoint, buf);
            if (buf[0] && !(w.m_pp_codehandle = NSEEL_code_compile(w.m_pp_eel, buf, 0))) {
                snprintf(msg, sizeof(msg), "preset \"%s\": error in wave %d per-point code", desc, i);
                m_engine->AddError(msg);
            }
        }
    }

    if (flags & RECOMPILE_SHAPE_CODE) {
        for (int i = 0; i < MAX_CUSTOM_SHAPES; i++) {
            CShape &s = m_shape[i];
            StripLinefeedCharsAndComments(s.m_szInit, buf);
            if (buf[0] && bReInit) {
                NSEEL_CODEHANDLE h = NSEEL_code_compile(s.m_pf_eel, buf, 0);
                if (!h) {
                    snprintf(msg, sizeof(msg), "preset \"%s\": error in shape %d init code", desc, i);
                    m_engine->AddError(msg);
                    for (int vi = 0; vi < NUM_Q_VAR; vi++) *s.var_pf_q[vi] = q_values_after_init_code[vi];
                    for (int vi = 0; vi < NUM_T_VAR; vi++) s.t_values_after_init_code[vi] = 0;
                } else {
                    m_engine->LoadCustomShapePerFrameEvallibVars(this, i, 0);
                    md3_eel_exec(h, MD3_BUDGET_OBJECT);
                    for (int vi = 0; vi < NUM_T_VAR; vi++) s.t_values_after_init_code[vi] = *s.var_pf_t[vi];
                    NSEEL_code_free(h);
                }
            }
            StripLinefeedCharsAndComments(s.m_szPerFrame, buf);
            if (buf[0] && !(s.m_pf_codehandle = NSEEL_code_compile(s.m_pf_eel, buf, 0))) {
                snprintf(msg, sizeof(msg), "preset \"%s\": error in shape %d per-frame code", desc, i);
                m_engine->AddError(msg);
            }
        }
    }
}

void CState::RandomizePresetVars()
{
    for (int i = 0; i < 4; i++)
        m_rand_preset[i] = FRAND;

    int k = 0;
    do {
        for (int i = 0; i < 4; i++) {
            float xlate_mult = 1;
            float rot_mult = 0.9f * powf(k / 8.0f, 3.2f);
            for (int c = 0; c < 3; c++) m_xlate[k][c] = (FRAND * 2 - 1) * xlate_mult;
            for (int c = 0; c < 3; c++) m_rot_base[k][c] = FRAND * 6.28f;
            for (int c = 0; c < 3; c++) m_rot_speed[k][c] = (FRAND * 2 - 1) * rot_mult;
            k++;
        }
    } while (k < 20);
}

} // namespace md3
