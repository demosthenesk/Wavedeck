/*
  Wavedeck MilkDrop 3 engine - blending patterns and double presets (phase 3).

  Our own implementation (clean-room): the 30 pattern names and the .milk2 parameters
  (blending_pattern, blending_progress, blending_direction, random_1..5) come from the MilkDrop 3
  manual and the observed file format; the masks below are written from scratch.

  A pattern blend keeps MilkDrop 2's shared feedback buffer: each preset draws its own warp, its
  own shapes / waves, and its own composite, and a mask pass puts preset 2 over preset 1 pixel by
  pixel.  A double preset is a pattern blend that stays at its blending_progress.
*/
#include "engine.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>

namespace md3 {

#define FRAND ((rand() % 7381)/7380.0f)

static const char *kPatternNames[MD3_NUM_PATTERNS] = {
    "zoom", "side", "plasma", "plasma2", "plasma3", "cercle", "square", "snail", "snail2", "snail3",
    "triangle", "donuts", "corner", "patches", "checkerboard", "bubbles", "stars", "stars2", "clock",
    "nuclear", "arrow", "cisor", "wave", "curtain", "vertical", "horizontal", "linesvertical",
    "lineshorizontal", "cross", "cross2"};

const char *Engine::PatternName(int i)
{
    return (i >= 0 && i < MD3_NUM_PATTERNS) ? kPatternNames[i] : "classic";
}

int Engine::PatternIndex(const std::string &name)
{
    std::string n;
    for (char c : name)
        if (!isspace((unsigned char)c)) n += (char)tolower((unsigned char)c);
    for (int i = 0; i < MD3_NUM_PATTERNS; i++)
        if (n == kPatternNames[i]) return i;
    return -1;
}

static const char *kPatVS = R"GLSL(#version 330 core
layout(location = 0) in vec2 aPos;
uniform float uYSign;
out vec2 vUV;
void main() {
    // storage space of the engine's targets: row 0 = top of the image, v = 0 at the top
    vUV = aPos * 0.5 + 0.5;
    gl_Position = vec4(aPos.x, aPos.y * uYSign, 0.0, 1.0);
}
)GLSL";

static const char *kPatFS = R"GLSL(#version 330 core
in vec2 vUV;
uniform sampler2D uTexA;     // preset 1 (mode 1)
uniform sampler2D uTexB;     // preset 2
uniform int uMode;           // 0: preset 2 with the mask as alpha; 1: mix of both; 2: the mask itself
uniform int uPattern;
uniform float uProgress;     // 0 = all preset 1 .. 1 = all preset 2
uniform float uDir;          // +1 or -1 (reverses the order in which the pattern uncovers the screen)
uniform float uTime;
uniform float uAspect;       // width / height
uniform float uR[5];         // random_1..random_5
out vec4 fragColor;

const float TAU = 6.2831853;

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash12(i), hash12(i + vec2(1, 0)), u.x), mix(hash12(i + vec2(0, 1)), hash12(i + vec2(1, 1)), u.x), u.y);
}
float fbm(vec2 p) {
    float s = 0.0, a = 0.5;
    for (int i = 0; i < 4; i++) { s += a * vnoise(p); p = p * 2.03 + 17.1; a *= 0.5; }
    return s / 0.9375;
}

// order in which each pixel is uncovered: 0 first .. 1 last
float field(vec2 uv) {
    vec2 asp = vec2(uAspect, 1.0);
    vec2 c = vec2(0.5) + (vec2(uR[0], uR[1]) - 0.5) * 0.2;
    vec2 p = (uv - c) * asp;
    vec2 ext = max(c, 1.0 - c) * asp;
    float rmax = length(ext);
    float r = length(p) / rmax;
    float a = atan(p.y, p.x) / TAU + 0.5;
    float aclk = fract(atan(p.x, -p.y) / TAU + 1.0);     // 0 at twelve o'clock, clockwise
    int side = int(clamp(uR[3] * 4.0, 0.0, 3.99));
    switch (uPattern) {
    case 0: { vec2 d = abs(uv - c) / max(c, 1.0 - c); return max(d.x, d.y); }                       // zoom
    case 1: return side == 0 ? uv.x : side == 1 ? 1.0 - uv.x : side == 2 ? uv.y : 1.0 - uv.y;     // side
    case 2: return smoothstep(0.18, 0.82, fbm(uv * asp * 2.5 + uR[4] * 37.0 + uTime * 0.03));      // plasma
    case 3: return smoothstep(0.18, 0.82, fbm(uv * asp * 6.0 + uR[4] * 53.0 - uTime * 0.05));      // plasma2
    case 4: { float n = fbm(uv * asp * 3.0 + uR[4] * 71.0 + vec2(uTime * 0.04, 0.0));             // plasma3
              return clamp(abs(n - 0.5) * 2.8, 0.0, 1.0); }
    case 5: return r;                                                                               // cercle
    case 6: { vec2 q = abs(p); return max(q.x / ext.y, q.y / ext.y) * ext.y / max(ext.x, ext.y); } // square
    case 7: return fract(a + r * 1.5 + uR[2]);                                                      // snail
    case 8: return fract(-2.0 * a + r * 3.0 + uR[2]);                                               // snail2
    case 9: return 0.5 * fract(a - r * 2.0 + uR[2]) + 0.5 * r;                                     // snail3
    case 10: { vec2 q = p / ext.y; q.y = -q.y;                                                      // triangle
               float d = max(abs(q.x) * 0.866025 + q.y * 0.5, -q.y);
               return clamp(d * 0.9 / max(1.0, uAspect * 0.75), 0.0, 1.0); }
    case 11: return fract(r * (3.0 + 3.0 * uR[2]));                                                // donuts
    case 12: { vec2 cn = vec2((side == 1 || side == 2) ? 1.0 : 0.0, side >= 2 ? 1.0 : 0.0);       // corner
               return length((uv - cn) * asp) / length(asp); }
    case 13: { vec2 g = floor(uv * vec2(8.0 * uAspect, 8.0)); return hash12(g + uR[4] * 91.0); }   // patches
    case 14: { vec2 gs = vec2(6.0 * uAspect, 6.0); vec2 g = floor(uv * gs);                        // checkerboard
               vec2 l = fract(uv * gs) - 0.5; float ck = mod(g.x + g.y, 2.0);
               return ck * 0.5 + 0.5 * max(abs(l.x), abs(l.y)) * 2.0; }
    case 15: { vec2 gs = vec2(5.0 * uAspect, 5.0); vec2 g = floor(uv * gs); float best = 1.0;     // bubbles
               for (int j = -1; j <= 1; j++)
                   for (int i = -1; i <= 1; i++) {
                       vec2 cc = g + vec2(i, j);
                       vec2 ctr = cc + vec2(hash12(cc + uR[4] * 13.0), hash12(cc + uR[4] * 29.0 + 5.0));
                       float d = length(uv * gs - ctr);
                       float t0 = hash12(cc * 1.7 + uR[4] * 7.0) * 0.6;
                       best = min(best, t0 + d * 0.5);
                   }
               return clamp(best, 0.0, 1.0); }
    case 16: { float s = 0.72 + 0.28 * cos(5.0 * (atan(p.y, p.x) + uR[2] * TAU));                // stars
               return clamp(r / s * 0.75, 0.0, 1.0); }
    case 17: { vec2 gs = vec2(4.0 * uAspect, 4.0); vec2 g = floor(uv * gs);                        // stars2
               vec2 l = fract(uv * gs) - 0.5; float rr = length(l) * 2.0;
               float s = 0.68 + 0.32 * cos(5.0 * atan(l.y, l.x) + hash12(g) * TAU);
               float t0 = hash12(g + uR[4] * 17.0) * 0.45;
               return clamp(t0 + rr / s * 0.5, 0.0, 1.0); }
    case 18: return fract(aclk + uR[2] * 0.25);                                                     // clock
    case 19: return clamp(0.65 * fract(aclk * 3.0) + 0.35 * r, 0.0, 1.0);                          // nuclear
    case 20: { float x = (side & 1) == 0 ? uv.x : 1.0 - uv.x;                                     // arrow
               return clamp(x * 0.78 + abs(uv.y - 0.5) * 0.44, 0.0, 1.0); }
    case 21: return clamp((1.0 - abs(uv.y - 0.5) * 2.0) * 0.7 + uv.x * 0.3, 0.0, 1.0);             // cisor
    case 22: return clamp(uv.x * 0.85 + 0.075 * (1.0 + sin(uv.y * TAU * 3.0 + uTime * 2.0 + uR[2] * TAU)), 0.0, 1.0); // wave
    case 23: return clamp(abs(uv.x - 0.5) * 1.84 + 0.04 * (1.0 + sin(uv.y * 40.0 + uR[2] * 10.0)), 0.0, 1.0); // curtain
    case 24: return fract(uv.x * (6.0 + 6.0 * uR[2]));                                              // vertical
    case 25: return fract(uv.y * (4.0 + 4.0 * uR[2]));                                              // horizontal
    case 26: return hash12(vec2(floor(uv.x * (48.0 + 48.0 * uR[2])), uR[4] * 97.0));               // linesvertical
    case 27: return hash12(vec2(uR[4] * 97.0, floor(uv.y * (27.0 + 27.0 * uR[2]))));               // lineshorizontal
    case 28: { vec2 q = abs(uv - c) / max(c, 1.0 - c); return min(q.x, q.y); }                      // cross
    case 29: { vec2 q = p / ext.y; return clamp(min(abs(q.x - q.y), abs(q.x + q.y)) * 0.75 / max(1.0, uAspect * 0.6), 0.0, 1.0); } // cross2
    }
    return r;
}

void main() {
    float f = field(vUV);
    if (uDir < 0.0) f = 1.0 - f;
    const float e = 0.03;
    float m = clamp((uProgress * (1.0 + e) - f) / e, 0.0, 1.0);
    if (uMode == 0) fragColor = vec4(texture(uTexB, vUV).rgb, m);
    else if (uMode == 1) fragColor = vec4(mix(texture(uTexA, vUV).rgb, texture(uTexB, vUV).rgb, m), 1.0);
    else fragColor = vec4(vec3(m), 1.0);
}
)GLSL";

bool Engine::InitPatterns(std::string &err)
{
    std::string log;
    m_patProg = LinkProgramGL(kPatVS, kPatFS, log);
    if (!m_patProg) {
        err = "could not build the blending-pattern shader: " + log;
        return false;
    }
    const char *names[] = {"uTexA", "uTexB", "uMode", "uPattern", "uProgress", "uDir", "uTime", "uAspect", "uR", "uYSign"};
    for (int i = 0; i < 10; i++)
        m_patLoc[i] = glGetUniformLocation(m_patProg, names[i]);
    glUseProgram(m_patProg);
    glUniform1i(m_patLoc[0], 0);
    glUniform1i(m_patLoc[1], 1);
    const float quad[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    glGenVertexArrays(1, &m_patVao);
    glGenBuffers(1, &m_patVbo);
    glBindVertexArray(m_patVao);
    glBindBuffer(GL_ARRAY_BUFFER, m_patVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (void *)0);
    glBindVertexArray(0);
    glUseProgram(0);
    return true;
}

void Engine::ShutdownPatterns()
{
    FreePatternTargets();
    if (m_patProg) glDeleteProgram(m_patProg);
    if (m_patVao) glDeleteVertexArrays(1, &m_patVao);
    if (m_patVbo) glDeleteBuffers(1, &m_patVbo);
    m_patProg = m_patVao = m_patVbo = 0;
}

void Engine::FreePatternTargets()
{
    for (int i = 0; i < 3; i++) {
        if (m_patFbo[i]) glDeleteFramebuffers(1, &m_patFbo[i]);
        if (m_patTex[i]) glDeleteTextures(1, &m_patTex[i]);
        m_patFbo[i] = m_patTex[i] = 0;
    }
}

void Engine::EnsurePatternTargets()
{
    if (m_patTex[0] && m_patW == m_nTexSizeX && m_patH == m_nTexSizeY)
        return;
    FreePatternTargets();
    m_patW = m_nTexSizeX;
    m_patH = m_nTexSizeY;
    for (int i = 0; i < 3; i++) {
        glGenTextures(1, &m_patTex[i]);
        glBindTexture(GL_TEXTURE_2D, m_patTex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, m_patW, m_patH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &m_patFbo[i]);
        glBindFramebuffer(GL_FRAMEBUFFER, m_patFbo[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_patTex[i], 0);
        glViewport(0, 0, m_patW, m_patH);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

void Engine::BindPatternTarget(int i)
{
    glBindFramebuffer(GL_FRAMEBUFFER, m_patFbo[i]);
    glViewport(0, 0, m_nTexSizeX, m_nTexSizeY);
    R.SetFinalTarget(false);
}

float Engine::PatternProgress() const
{
    if (!m_pState->m_bBlending) return 1.0f;
    if (m_forcedProgress >= 0) return m_forcedProgress;
    float p = std::max(0.0f, std::min(1.0f, m_pState->m_fBlendProgress));
    if (m_doubleShown) return p * m_doubleProgress;
    return p;
}

void Engine::DrawPatternPass(int mode, GLuint texA, GLuint texB, bool finalTarget, float progress)
{
    glUseProgram(m_patProg);
    glUniform1i(m_patLoc[2], mode);
    glUniform1i(m_patLoc[3], std::max(0, m_curPattern));
    glUniform1f(m_patLoc[4], progress);
    glUniform1f(m_patLoc[5], m_curDir);
    glUniform1f(m_patLoc[6], GetTime());
    glUniform1f(m_patLoc[7], m_nTexSizeY > 0 ? (float)m_nTexSizeX / (float)m_nTexSizeY : 1.0f);
    glUniform1fv(m_patLoc[8], 5, m_patRand);
    glUniform1f(m_patLoc[9], finalTarget ? -1.0f : 1.0f);
    glActiveTexture(GL_TEXTURE0);
    glBindSampler(0, 0);
    glBindTexture(GL_TEXTURE_2D, texA);
    glActiveTexture(GL_TEXTURE1);
    glBindSampler(1, 0);
    glBindTexture(GL_TEXTURE_2D, texB);
    if (mode == 0) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        glDisable(GL_BLEND);
    }
    glBindVertexArray(m_patVao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_BLEND);
    R.SetAlphaBlend(false);
    R.SetBlendFunc(BL_SRCALPHA, BL_INVSRCALPHA);
    R.Use();
}

// draws one preset "alone" (as if no blend were running): swaps it into m_pState / m_shaders
struct Engine::SoloScope {
    Engine *e;
    bool old;
    bool savedBlend;
    SoloScope(Engine *eng, bool oldPreset) : e(eng), old(oldPreset)
    {
        if (old) {
            std::swap(e->m_pState, e->m_pOldState);
            std::swap(e->m_shaders, e->m_OldShaders);
        }
        savedBlend = e->m_pState->m_bBlending;
        e->m_pState->m_bBlending = false;
        e->m_fSnapPoint = 0.5f;
    }
    ~SoloScope()
    {
        e->m_pState->m_bBlending = savedBlend;
        if (old) {
            std::swap(e->m_pState, e->m_pOldState);
            std::swap(e->m_shaders, e->m_OldShaders);
        }
    }
};

void Engine::RenderPatternFrame()
{
    EnsurePatternTargets();
    float prog = PatternProgress();

    // motion vectors of preset 2 go into VS0, like the normal path
    BindTarget(0);
    R.SetTexture(0);
    DrawMotionVectors();
    if (m_nFramesSinceResize == 0) {
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    DrawUserSprites(0);

    // 1. warp: preset 1 into VS1, preset 2 into the scratch target, then mask preset 2 over VS1
    for (int k = 0; k < 2; k++) {
        SoloScope solo(this, k == 0);
        if (k == 0) BindTarget(1); else BindPatternTarget(0);
        ComputeGridAlphaValues();
        // MilkDrop 3 buffers of this preset (before its warp)
        if (m_shaders.buf[0].prog || m_shaders.buf[1].prog || m_shaders.buf[2].prog || m_shaders.buf[3].prog) {
            RenderBufferPasses(m_pState, m_shaders);
            if (k == 0) BindTarget(1); else BindPatternTarget(0);
            R.Use();
        }
        if (m_pState->m_nWarpPSVersion > 0) WarpedBlit_Shaders(1, false, false);
        else WarpedBlit_NoShaders(1, false, false);
    }
    BindTarget(1);
    DrawPatternPass(0, 0, m_patTex[0], false, prog);
    BlurPasses();

    // 2. shapes, waves and sprites of each preset (on a copy of the warped image for preset 2)
    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_vsFbo[1]);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_patFbo[0]);
    glBlitFramebuffer(0, 0, m_nTexSizeX, m_nTexSizeY, 0, 0, m_nTexSizeX, m_nTexSizeY, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    for (int k = 0; k < 2; k++) {
        SoloScope solo(this, k == 0);
        if (k == 0) BindTarget(1); else BindPatternTarget(0);
        // (sprites are drawn into both images, so the mask pass leaves them whole)
        DrawCustomShapes();
        DrawUserSprites(1);
        DrawCustomWaves();
        DrawUserSprites(2);
        DrawWave(mysound.fWave[0], mysound.fWave[1]);
        DrawSprites();
        DrawUserSprites(3);
        DrawUserSprites(5);
    }
    BindTarget(1);
    DrawPatternPass(0, 0, m_patTex[0], false, prog);

    // 3. composite: each preset into its own target, then the mask decides, into the caller's target
    for (int k = 0; k < 2; k++) {
        SoloScope solo(this, k == 0);
        PrepareCompCanvas();
        BindPatternTarget(k + 1);
        if (m_pState->m_nCompPSVersion > 0) ShowToUser_Shaders(1, false, false);
        else ShowToUser_NoShaders();
        m_useCompCanvas = false;
    }
    BindTarget(-1);
    DrawPatternPass(1, m_patTex[1], m_patTex[2], true, prog);
    // MilkDrop 3 "draw into: top"
    R.Use();
    for (int k = 0; k < 2; k++) {
        SoloScope solo(this, k == 0);
        if (HasTargetObjects(m_pState, 6)) DrawTargetObjects(m_pState, 6);
    }
}

// ------------------------------------------------------------------ pattern / double settings
void Engine::PickPatternForBlend()
{
    if (m_patternMode == MD3_PATTERN_CLASSIC && !m_doubleMode) {
        m_bPatternBlend = false;
        return;
    }
    m_bPatternBlend = true;
    if (m_patternMode >= 0) m_curPattern = m_patternMode;
    else if (!m_doubleShown || m_curPattern < 0) m_curPattern = rand() % MD3_NUM_PATTERNS;
    if (m_dirMode == 0) m_curDir = -1.0f;
    else if (m_dirMode == 1) m_curDir = 1.0f;
    else m_curDir = (rand() & 1) ? 1.0f : -1.0f;
    for (float &r : m_patRand) r = FRAND;
}

void Engine::SetDoubleMode(bool on)
{
    if (on == m_doubleMode) return;
    m_doubleMode = on;
    if (on) {
        if (m_patternMode >= 0) m_curPattern = m_patternMode;
        else if (m_curPattern < 0) m_curPattern = rand() % MD3_NUM_PATTERNS;
        m_bPatternBlend = true;
        if (m_doubleProgress <= 0.01f || m_doubleProgress >= 0.99f) m_doubleProgress = 0.5f;
        // keep showing the current preset until the next one arrives (Space)
    } else {
        // leave the double preset: preset 2 takes the whole screen
        m_forcedProgress = -1;
        if (m_doubleShown && m_pState->m_bBlending) m_pState->m_bBlending = false;
        m_doubleShown = false;
    }
}

void Engine::NextPattern(int dir)
{
    if (m_bReversePatterns) dir = -dir;
    int cur = (m_patternMode >= 0) ? m_patternMode : std::max(0, m_curPattern);
    cur = (cur + dir + MD3_NUM_PATTERNS) % MD3_NUM_PATTERNS;
    m_patternMode = cur;
    m_curPattern = cur;
    for (float &r : m_patRand) r = FRAND;
}

void Engine::StepForcedProgress()
{
    float p = (m_forcedProgress >= 0) ? m_forcedProgress : PatternProgress();
    p = floorf(p * 20.0f + 0.5f) / 20.0f + 0.05f;
    if (p > 1.0001f) p = 0.0f;
    m_forcedProgress = std::min(1.0f, p);
    if (m_doubleShown && m_pState->m_bBlending) m_doubleProgress = std::max(0.0f, std::min(1.0f, m_forcedProgress));
}

void Engine::SwapDoublePresets()
{
    if (!m_pState->m_bBlending || m_pOldState->m_szDesc.empty()) return;
    bool b = m_pState->m_bBlending;
    float st = m_pState->m_fBlendStartTime, du = m_pState->m_fBlendDuration, pr = m_pState->m_fBlendProgress;
    std::swap(m_pState, m_pOldState);
    std::swap(m_shaders, m_OldShaders);
    std::swap(m_pathCur, m_pathOld);
    m_pOldState->m_bBlending = false;
    m_pState->m_bBlending = b;
    m_pState->m_fBlendStartTime = st;
    m_pState->m_fBlendDuration = du;
    m_pState->m_fBlendProgress = pr;
    m_currentPath = m_pathCur;
    m_presetSerial++;
    UpdateShaderStatus();
}

void Engine::RerollPatternRandoms()
{
    for (float &r : m_patRand) r = FRAND;
    if (m_dirMode == 2) m_curDir = (rand() & 1) ? 1.0f : -1.0f;
}

// ------------------------------------------------------------------ .milk2 files
static std::string Section(const std::string &t, const char *begin, const char *end, size_t *endPos)
{
    size_t b = t.find(begin);
    if (b == std::string::npos) return std::string();
    b += strlen(begin);
    while (b < t.size() && (t[b] == '\r' || t[b] == '\n')) b++;
    size_t e = t.find(end, b);
    if (e == std::string::npos) e = t.size();
    if (endPos) *endPos = e;
    return t.substr(b, e - b);
}

static std::string TakeName(std::string &body)
{
    // a "NAME=..." first line names the preset
    if (body.compare(0, 5, "NAME=") != 0) return std::string();
    size_t e = body.find_first_of("\r\n");
    std::string n = body.substr(5, (e == std::string::npos ? body.size() : e) - 5);
    body = (e == std::string::npos) ? std::string() : body.substr(e);
    while (!n.empty() && (n.back() == ' ' || n.back() == '\r')) n.pop_back();
    for (const char *ext : {".milk", ".milk2", ".milk3"}) {
        size_t L = strlen(ext);
        if (n.size() > L && strcasecmp(n.c_str() + n.size() - L, ext) == 0) { n = n.substr(0, n.size() - L); break; }
    }
    while (!n.empty() && n.back() == ' ') n.pop_back();
    return n;
}

bool Engine::ParseDoubleText(const std::string &text, DoubleInfo &d)
{
    if (text.find("[PRESET1_BEGIN]") == std::string::npos || text.find("[PRESET2_BEGIN]") == std::string::npos)
        return false;
    d.text1 = Section(text, "[PRESET1_BEGIN]", "[PRESET1_END]", nullptr);
    d.text2 = Section(text, "[PRESET2_BEGIN]", "[PRESET2_END]", nullptr);
    d.name1 = TakeName(d.text1);
    d.name2 = TakeName(d.text2);
    size_t hdrEnd = text.find("[PRESET1_BEGIN]");
    std::string hdr = text.substr(0, hdrEnd);
    auto val = [&](const char *key, std::string &out) {
        size_t p = 0;
        std::string k = std::string(key) + "=";
        while ((p = hdr.find(k, p)) != std::string::npos) {
            if (p == 0 || hdr[p - 1] == '\n' || hdr[p - 1] == '\r') {
                size_t e = hdr.find_first_of("\r\n", p);
                out = hdr.substr(p + k.size(), (e == std::string::npos ? hdr.size() : e) - p - k.size());
                return true;
            }
            p += k.size();
        }
        return false;
    };
    std::string v;
    d.pattern = val("blending_pattern", v) ? PatternIndex(v) : -1;
    d.progress = val("blending_progress", v) ? (float)atof(v.c_str()) : 0.5f;
    d.direction = val("blending_direction", v) ? (atof(v.c_str()) < 0 ? -1.0f : 1.0f) : 1.0f;
    for (int i = 0; i < 5; i++) {
        char k[16];
        snprintf(k, sizeof(k), "random_%d", i + 1);
        d.rnd[i] = val(k, v) ? (float)atof(v.c_str()) : FRAND;
    }
    if (d.pattern < 0) d.pattern = 5;   // unknown name: cercle
    d.progress = std::max(0.0f, std::min(1.0f, d.progress));
    return !d.text1.empty() && !d.text2.empty();
}

std::string Engine::ExportDoubleText() const
{
    std::string o;
    time_t now = time(nullptr);
    struct tm tmv;
    localtime_r(&now, &tmv);
    char buf[256];
    strftime(buf, sizeof(buf), "Created with Wavedeck MilkDrop 3 on %m/%d/%Y at %H:%M:%S\n", &tmv);
    o += buf;
    o += "\n";
    snprintf(buf, sizeof(buf), "blending_pattern=%s\n", PatternName(std::max(0, m_curPattern))); o += buf;
    float p = m_doubleProgress;
    if (m_forcedProgress >= 0) p = m_forcedProgress;
    snprintf(buf, sizeof(buf), "blending_progress=%.2f\n", p); o += buf;
    snprintf(buf, sizeof(buf), "blending_direction=%d\n", m_curDir < 0 ? -1 : 1); o += buf;
    for (int i = 0; i < 5; i++) {
        snprintf(buf, sizeof(buf), "random_%d=%f\n", i + 1, m_patRand[i]);
        o += buf;
    }
    o += "\n[PRESET1_BEGIN]\nNAME=" + m_pOldState->m_szDesc + "\n" + m_pOldState->ExportText(false) + "[PRESET1_END]\n\n";
    o += "[PRESET2_BEGIN]\nNAME=" + m_pState->m_szDesc + "\n" + m_pState->ExportText(false) + "[PRESET2_END]\n";
    return o;
}

} // namespace md3
