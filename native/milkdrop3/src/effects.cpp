/*
  Wavedeck MilkDrop 3 engine - colours, effects, hard-cut modes, wave types and live values
  (phase 3).

  As the MilkDrop 3 manual describes, every effect is one line added to the preset's composite
  shader below a comment "//MilkDrop3 <Name> Mode:", so it can be read, adjusted and saved with
  the preset.  The effect lines themselves are our own.  Colour effects go at the end of
  shader_body (they change 'ret'); geometry effects go at its start (they change 'uv').
*/
#include "engine.h"
#include "jobs.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>

namespace md3 {

#define FRAND ((rand() % 7381)/7380.0f)

static const char LF = (char)LINEFEED_CONTROL_CHAR;

struct EffectDef { const char *name; bool top; const char *body; };
static const EffectDef kEffects[] = {
    // colour (end of shader_body)
    {"Solarize", false, "ret = ret*(1-ret)*4;"},
    {"Invert", false, "ret = 1-ret;"},
    {"Monochrome", false, "ret = dot(ret, float3(0.299,0.587,0.114));"},
    {"Burn", false, "ret = saturate(ret*ret*1.8);"},
    {"Blow", false, "ret = saturate(1-(1-ret)*(1-ret)*0.8);"},
    {"Rainbow", false, "ret = lerp(ret, dot(ret,0.4)*(0.55+0.45*cos(6.2832*(float3(0,0.333,0.667)+time*0.12+rad))), 0.75);"},
    {"Shadows", false, "ret = saturate(ret - 0.7*GetBlur1(uv + float2(0.008,0.012))*(1-ret));"},
    {"RedDot", false, "ret += float3(1,0.1,0.05)*saturate(1-length((uv-0.5)*aspect.xy)*22)*0.9;"},
    // geometry (start of shader_body)
    {"Lava", true, "uv += 0.015*float2(sin(uv.y*14+time*1.3), cos(uv.x*12+time*1.1));"},
    {"Zoom", true, "uv = (uv-0.5)*0.7+0.5;"},
    {"Rotate", true, "uv = mul(uv-0.5, float2x2(cos(time*0.3),-sin(time*0.3),sin(time*0.3),cos(time*0.3)))+0.5;"},
    {"RadX", true, "uv = float2(frac(atan2(uv.y-0.5,uv.x-0.5)/6.2832+0.5), saturate(length(uv-0.5)*1.4));"},
    {"RadY", true, "uv = float2(saturate(length(uv-0.5)*1.4), frac(atan2(uv.y-0.5,uv.x-0.5)/6.2832+0.5));"},
    {"Flip", true, "uv.x = 0.5-abs(uv.x-0.5);"},
    {"VerticalFlip", true, "uv.y = 1-uv.y;"},
    {"HorizontalFlip", true, "uv.x = 1-uv.x;"},
    {"Split", true, "uv.x = frac(uv.x*2);"},
    {"Multiplicate", true, "uv = frac(uv*2);"},
};

// F11 steps through these, then off
static const char *kF11[] = {"Solarize", "Invert", "Burn", "Blow", "Rainbow", "Shadows", "Lava", "Rotate", "Flip",
                             "Split", "Multiplicate"};
static const int kNumF11 = 11;

static const EffectDef *FindEffect(const std::string &name)
{
    for (const EffectDef &e : kEffects)
        if (strcasecmp(e.name, name.c_str()) == 0) return &e;
    return nullptr;
}

static std::string Marker(const std::string &name) { return "//MilkDrop3 " + name + " Mode:"; }

// position of the marker line, or npos
static size_t FindMarker(const std::string &t, const std::string &name, size_t *lineEnd2)
{
    std::string m = Marker(name);
    size_t p = 0;
    while ((p = t.find(m, p)) != std::string::npos) {
        size_t ls = p;
        while (ls > 0 && t[ls - 1] != LF && (t[ls - 1] == ' ' || t[ls - 1] == '\t')) ls--;
        if (ls == 0 || t[ls - 1] == LF) {
            // the marker line and the effect line after it
            size_t e1 = t.find(LF, p);
            size_t e2 = (e1 == std::string::npos) ? std::string::npos : t.find(LF, e1 + 1);
            if (lineEnd2) *lineEnd2 = (e2 == std::string::npos) ? t.size() : e2 + 1;
            return ls;
        }
        p += m.size();
    }
    return std::string::npos;
}

bool HasCompEffect(const std::string &t, const std::string &name)
{
    return FindMarker(t, name, nullptr) != std::string::npos;
}

std::string GetCompEffectLine(const std::string &t, const std::string &name)
{
    size_t e2 = 0;
    size_t s = FindMarker(t, name, &e2);
    if (s == std::string::npos) return std::string();
    size_t e1 = t.find(LF, s);
    if (e1 == std::string::npos || e1 + 1 >= e2) return std::string();
    std::string line = t.substr(e1 + 1, e2 - e1 - 1);
    while (!line.empty() && (line.back() == LF || line.back() == '\r')) line.pop_back();
    return line;
}

std::string RemoveCompEffect(const std::string &t, const std::string &name)
{
    std::string r = t;
    for (;;) {
        size_t e2 = 0;
        size_t s = FindMarker(r, name, &e2);
        if (s == std::string::npos) break;
        r.erase(s, e2 - s);
    }
    return r;
}

bool AddCompEffect(std::string &t, const std::string &name, const std::string &body, bool top)
{
    size_t sb = t.find("shader_body");
    if (sb == std::string::npos) {
        // a Shadertoy-style comp (mainImage): the effect lines go at the end of the text; the
        // shader builder applies them around mainImage() (hlsl.cpp)
        if (t.find("mainImage") == std::string::npos) return false;
        if (!t.empty() && t.back() != LF) t += LF;
        t += Marker(name) + LF + body + LF;
        return true;
    }
    size_t open = t.find('{', sb);
    size_t close = t.rfind('}');
    if (open == std::string::npos || close == std::string::npos || close < open) return false;
    std::string ins = Marker(name) + LF + body + LF;
    if (top) {
        size_t at = open + 1;
        if (at < t.size() && t[at] == LF) at++;
        t.insert(at, ins);
    } else {
        // at the start of the line holding the final '}'
        size_t ls = close;
        while (ls > 0 && t[ls - 1] != LF) ls--;
        t.insert(ls, ins);
    }
    return true;
}

// ------------------------------------------------------------------ engine side
bool Engine::EditComp(const std::function<bool(std::string &, CState *)> &edit, bool pushColorUndo)
{
    if (m_pState->m_szDesc.empty()) return false;
    auto j = std::make_shared<PresetJob>();
    j->id = ++m_jobIds;
    j->kind = JOB_COMP;
    j->engine = this;
    j->presetDir = m_pathCur.empty() ? std::string() : m_pathCur.substr(0, m_pathCur.find_last_of('/'));
    CState *targets[2] = {m_pState, DoubleShown() ? m_pOldState : nullptr};
    bool any = false;
    for (int s = 0; s < 2; s++) {
        CState *t = targets[s];
        if (!t) continue;
        std::string text = t->m_szCompShadersText;
        if (!edit(text, t)) continue;
        if (s == 0 && pushColorUndo) {
            m_colorUndo.push_back(t->m_szCompShadersText);
            if (m_colorUndo.size() > 3) m_colorUndo.erase(m_colorUndo.begin());
        }
        j->target[s] = t;
        j->newComp[s] = text;
        ShaderWork &w = j->work[s][1];
        w.active = m_shadersReady;
        w.kind = SK_COMP;
        w.text = text;
        w.fallbackText = t->m_szCompShadersText;   // on error: keep the current shader
        any = true;
    }
    if (!any) return false;
    if (!m_shadersReady) {
        // (no GL yet: just store the text)
        j->glStage = 2;
        m_compJob = j;
        return true;
    }
    if (m_compJob) m_compJob->cancelled = true;
    m_compJob = j;
    j->queued = true;
    Submit(j);
    return true;
}

bool Engine::ToggleEffect(const std::string &name)
{
    const EffectDef *e = FindEffect(name);
    if (!e) return false;
    bool on = !HasCompEffect(m_pState->m_szCompShadersText, e->name);
    return EditComp([e, on](std::string &t, CState *) {
        t = RemoveCompEffect(t, e->name);
        if (on) return AddCompEffect(t, e->name, e->body, e->top);
        return true;
    }, false);
}

std::string Engine::EffectListText()
{
    std::string r;
    for (const EffectDef &e : kEffects) {
        r += e.name; r += '\t'; r += e.top ? '1' : '0'; r += '\t'; r += e.body; r += '\n';
    }
    return r;
}

bool Engine::EffectOn(const std::string &name) const
{
    const EffectDef *e = FindEffect(name);
    return e && HasCompEffect(m_pState->m_szCompShadersText, e->name);
}

std::string Engine::EffectsOnText() const
{
    std::string r;
    for (const EffectDef &e : kEffects)
        if (HasCompEffect(m_pState->m_szCompShadersText, e.name)) { if (!r.empty()) r += ','; r += e.name; }
    for (const char *n : {"Color", "SoftColor", "Brightness", "Sharpness"})
        if (HasCompEffect(m_pState->m_szCompShadersText, n)) { if (!r.empty()) r += ','; r += n; }
    return r;
}

int Engine::CycleF11()
{
    int prev = m_f11Index;
    int next = (prev + 1 >= kNumF11) ? -1 : prev + 1;
    const char *prevName = prev >= 0 ? kF11[prev] : nullptr;
    const EffectDef *ne = next >= 0 ? FindEffect(kF11[next]) : nullptr;
    bool ok = EditComp([prevName, ne](std::string &t, CState *) {
        if (prevName) t = RemoveCompEffect(t, prevName);
        if (ne) {
            t = RemoveCompEffect(t, ne->name);
            return AddCompEffect(t, ne->name, ne->body, ne->top);
        }
        return true;
    }, false);
    if (ok) m_f11Index = next;
    return m_f11Index;
}

const char *Engine::F11Name(int i)
{
    return (i >= 0 && i < kNumF11) ? kF11[i] : "off";
}

bool Engine::ColorChange(bool soft)
{
    float c[3];
    if (soft) {
        for (float &v : c) v = 0.78f + 0.44f * FRAND;
    } else {
        // strong colours: one channel high, the others random, normalised to a peak of 1.0-1.4
        for (float &v : c) v = 0.15f + 0.85f * FRAND;
        c[rand() % 3] = 1.0f;
        float peak = 1.0f + 0.4f * FRAND;
        float mx = std::max(c[0], std::max(c[1], c[2]));
        for (float &v : c) v = v / mx * peak;
    }
    char body[128];
    snprintf(body, sizeof(body), "ret *= float3(%.3f,%.3f,%.3f);", c[0], c[1], c[2]);
    std::string name = soft ? "SoftColor" : "Color";
    std::string b = body;
    return EditComp([name, b](std::string &t, CState *) {
        t = RemoveCompEffect(t, name);
        return AddCompEffect(t, name, b, false);
    }, true);
}

bool Engine::ColorUndo()
{
    if (m_colorUndo.empty()) return false;
    std::string prev = m_colorUndo.back();
    m_colorUndo.pop_back();
    return EditComp([prev](std::string &t, CState *) { t = prev; return true; }, false);
}

bool Engine::AdjustBrightness(int dir)
{
    float f = 1.0f;
    std::string line = GetCompEffectLine(m_pState->m_szCompShadersText, "Brightness");
    if (!line.empty()) sscanf(line.c_str(), "ret *= %f", &f);
    f *= (dir > 0) ? 1.15f : 1.0f / 1.15f;
    f = std::max(0.1f, std::min(8.0f, f));
    char body[64];
    snprintf(body, sizeof(body), "ret *= %.3f;", f);
    std::string b = body;
    bool neutral = fabsf(f - 1.0f) < 0.02f;
    return EditComp([b, neutral](std::string &t, CState *) {
        t = RemoveCompEffect(t, "Brightness");
        return neutral ? true : AddCompEffect(t, "Brightness", b, false);
    }, false);
}

bool Engine::AdjustSharpness(int dir)
{
    float s = 0.0f;
    std::string line = GetCompEffectLine(m_pState->m_szCompShadersText, "Sharpness");
    if (!line.empty()) {
        float v;
        if (sscanf(line.c_str(), "ret += (ret - GetBlur1(uv))*%f", &v) == 1) s = v;
        else if (sscanf(line.c_str(), "ret = lerp(ret, GetBlur1(uv), %f", &v) == 1) s = -v;
    }
    s += (dir > 0) ? 0.3f : -0.2f;
    s = std::max(-0.8f, std::min(2.4f, s));
    char body[96];
    if (s >= 0) snprintf(body, sizeof(body), "ret += (ret - GetBlur1(uv))*%.2f;", s);
    else snprintf(body, sizeof(body), "ret = lerp(ret, GetBlur1(uv), %.2f);", -s);
    std::string b = body;
    bool neutral = fabsf(s) < 0.05f;
    return EditComp([b, neutral](std::string &t, CState *) {
        t = RemoveCompEffect(t, "Sharpness");
        return neutral ? true : AddCompEffect(t, "Sharpness", b, false);
    }, false);
}

void Engine::CycleWaveMode(int dir)
{
    if (m_pState->m_szDesc.empty()) return;
    m_pState->m_nWaveMode = ((m_pState->m_nWaveMode + dir) % 8 + 8) % 8;
}

int Engine::WaveMode() const { return m_pState->m_nWaveMode; }

// ------------------------------------------------------------------ hard cuts (F8)
// hardcut1..7 as listed in the MilkDrop 3 manual: the band, the threshold, and the minimum time
// between two cuts.  Mode 4 also cuts at once above 8; mode 6 flashes white above 4.9; mode 7
// adds an effect and keeps the preset.
struct HardCutRule { int band; float thresh; float minGap; };
static const HardCutRule kHardCut[7] = {
    {0, 1.5f, 0.2f}, {2, 2.9f, 0.5f}, {2, 2.9f, 1.0f}, {2, 2.9f, 3.0f}, {2, 2.9f, 5.0f}, {0, 1.5f, 0.1f}, {2, 2.9f, 1.5f}};

void Engine::SetHardCutMode(int m) { m_hardCutMode = std::max(0, std::min(7, m)); }

void Engine::DoHardCutModes()
{
    if (m_hardCutMode <= 0 || m_frame < 2) return;
    const HardCutRule &r = kHardCut[m_hardCutMode - 1];
    float v = mysound.imm_rel[r.band];
    float t = GetTime();
    bool cut = (v > r.thresh && t - m_lastHardCut >= r.minGap) || (m_hardCutMode == 4 && v > 8.0f);
    if (!cut) return;
    m_lastHardCut = t;
    if (m_hardCutMode == 7) {
        // an effect, the preset stays
        static const char *fx[] = {"Solarize", "Invert", "Burn", "Blow", "Rainbow", "Shadows", "Lava", "Rotate",
                                   "Flip", "Split", "Multiplicate"};
        std::string add = fx[rand() % 11];
        std::string prev = m_hc7Effect;
        m_hc7Effect = add;
        const EffectDef *e = FindEffect(add);
        EditComp([prev, e](std::string &t, CState *) {
            if (!prev.empty()) t = RemoveCompEffect(t, prev);
            t = RemoveCompEffect(t, e->name);
            return AddCompEffect(t, e->name, e->body, e->top);
        }, false);
        return;
    }
    if (m_bPresetLockedByUser || m_playlist.empty()) return;
    if (m_hardCutMode == 6 && v > 4.9f) m_flash = 1.0f;
    LoadRandomPreset(0.0f);
}

void Engine::DrawFlash()
{
    if (m_flash <= 0.01f) { m_flash = 0; return; }
    WFVERTEX q[4];
    DWORD c = D3DCOLOR_RGBA_01(1, 1, 1, std::min(1.0f, m_flash));
    const float xy[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    for (int i = 0; i < 4; i++) { q[i].x = xy[i][0]; q[i].y = xy[i][1]; q[i].z = 0; q[i].Diffuse = c; }
    R.Use();
    R.SetAlphaBlend(true);
    R.SetBlendFunc(BL_SRCALPHA, BL_INVSRCALPHA);
    R.Draw(PT_TRIANGLESTRIP, 2, q);
    R.SetAlphaBlend(false);
    m_flash *= 0.82f;
}

// ------------------------------------------------------------------ live values (N)
std::string Engine::ValuesText(int page) const
{
    std::string o;
    char buf[256];
    if (page == 1) {
        snprintf(buf, sizeof(buf), "bass %.2f  mid %.2f  treb %.2f\n", mysound.imm_rel[0], mysound.imm_rel[1], mysound.imm_rel[2]);
        o += buf;
        snprintf(buf, sizeof(buf), "bass_att %.2f  mid_att %.2f  treb_att %.2f\n", mysound.avg_rel[0], mysound.avg_rel[1], mysound.avg_rel[2]);
        o += buf;
        float span = m_fNextPresetTime - m_fPresetStartTime;
        float progress = span > 0.001f ? (GetTime() - m_fPresetStartTime) / span : 0.0f;
        snprintf(buf, sizeof(buf), "time %.1f  fps %.1f  frame %d  progress %.2f\n", GetTime() - m_fStartTime, m_fps, m_frame, progress);
        o += buf;
        if (m_pState->m_bBlending || m_doubleShown) {
            snprintf(buf, sizeof(buf), "blend: %s  pattern %s  progress %.2f%s  direction %s\n",
                     DoubleShown() ? "double preset" : (m_bPatternBlend ? "pattern" : "classic"),
                     m_bPatternBlend || m_doubleShown ? PatternName(std::max(0, m_curPattern)) : "-",
                     m_bPatternBlend ? const_cast<Engine *>(this)->PatternProgress() : m_pState->m_fBlendProgress,
                     m_forcedProgress >= 0 ? " (forced)" : "", m_curDir < 0 ? "inward" : "outward");
            o += buf;
            snprintf(buf, sizeof(buf), "random_1..5 %.3f %.3f %.3f %.3f %.3f\n", m_patRand[0], m_patRand[1], m_patRand[2],
                     m_patRand[3], m_patRand[4]);
            o += buf;
        }
        const AudioAnalyzer &a = m_audio;
        snprintf(buf, sizeof(buf), "beat_bpm %.1f  beat_conf %.2f  beat_phase %.2f  beat_pulse %.2f  beat_count %.0f  bar_phase %.2f\n",
                 a.beat_bpm, a.beat_conf, a.beat_phase, a.beat_pulse, a.beat_count, a.bar_phase);
        o += buf;
        snprintf(buf, sizeof(buf), "onset %.2f  kick %.2f  snare %.2f  hat %.2f  voice %.2f  voice_att %.2f\n", a.onset,
                 a.onset_kick, a.onset_snare, a.onset_hat, a.voice, a.voice_att);
        o += buf;
        snprintf(buf, sizeof(buf), "band1..8 %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f\n", a.band[0], a.band[1], a.band[2],
                 a.band[3], a.band[4], a.band[5], a.band[6], a.band[7]);
        o += buf;
        snprintf(buf, sizeof(buf), "wave mode %d  decay %.3f  zoom %.3f  rot %.3f  warp %.3f\n", m_pState->m_nWaveMode,
                 (double)*m_pState->var_pf_decay, (double)*m_pState->var_pf_zoom, (double)*m_pState->var_pf_rot,
                 (double)*m_pState->var_pf_warp);
        o += buf;
    } else {
        for (int i = 0; i < NUM_Q_VAR; i++) {
            snprintf(buf, sizeof(buf), "q%-2d %9.3f%s", i + 1, (double)*m_pState->var_pf_q[i], (i % 4 == 3) ? "\n" : "   ");
            o += buf;
        }
    }
    return o;
}

} // namespace md3
