/*
  Wavedeck MilkDrop 3 engine - pixel-shader passes.

  Ported to OpenGL 3.3 core from vis_milk2 of the MilkDrop 3 sources: milkdropfs.cpp
  (WarpedBlit_Shaders, ShowToUser_Shaders, BlurPasses, GetSafeBlurMinMax, ApplyShaderParams,
  UvToMathSpace) and plugin.cpp (LoadShaders, RecompilePShader, CShaderParams::CacheParams, the
  blur-target and composite-grid setup of AllocateDX9Stuff), plus data/blur1_ps.fx,
  data/blur2_ps.fx (rewritten in GLSL).  Original code: Copyright 2005-2013 Nullsoft, Inc.;
  MilkDrop 3 changes Copyright 2018 Maxim Volskiy and contributors.  BSD 3-clause (see LICENSE).

  Changes for Wavedeck:
   - shaders are translated HLSL -> GLSL (hlsl.cpp) and linked with small vertex shaders that
     match vis_milk2's warp_vs.fx / comp_vs.fx; constants live in one vec4 array;
   - a preset whose shader cannot be translated falls back to the shader MilkDrop would generate
     for that preset's own settings (decay, gamma, echo, ...), not to a fixed default;
   - tile culling during blends is not needed (alpha blending gives the same image);
   - render targets are stored top row first, like D3D surfaces, so texture coordinates are
     used unchanged; only the final image for the caller is flipped;
   - D3D9's half-pixel offsets are removed throughout (GL samples texel centres), except in
     the blur passes, whose tap positions depend on them and get an explicit -0.5 texel.
*/
#include "engine.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <sys/time.h>

namespace md3 {

#define FRAND ((rand() % 7381)/7380.0f)

// ------------------------------------------------------------------ GLSL helpers
static const char *kWarpVS = R"GLSL(#version 330 core
in vec3 aPos;
in vec4 aCol;
in vec4 aUV;
in vec2 aRadAng;
uniform float md3_yMul;
out vec4 md3_vDiffuse;
out vec4 md3_vUV;
out vec2 md3_vRadAng;
void main() {
    // warp_vs.fx: vPosProj = vPosIn (no 2D ortho matrix here, unlike the fixed-function path)
    gl_Position = vec4(aPos.x, aPos.y * md3_yMul, 0.0, 1.0);
    md3_vDiffuse = aCol;
    md3_vUV = aUV;
    md3_vRadAng = aRadAng;
}
)GLSL";

static const char *kCompVS = R"GLSL(#version 330 core
in vec3 aPos;
in vec4 aCol;
in vec4 aUV;
in vec2 aRadAng;
uniform float md3_yMul;
out vec4 md3_vDiffuse;
out vec2 md3_vUV;
out vec2 md3_vRadAng;
void main() {
    gl_Position = vec4(aPos.x, aPos.y * md3_yMul, 0.0, 1.0);
    md3_vDiffuse = aCol;
    md3_vUV = aUV.xy;
    md3_vRadAng = aRadAng;
}
)GLSL";

// blur_vs.fx + blur1_ps.fx / blur2_ps.fx
static const char *kBlurVS = R"GLSL(#version 330 core
in vec3 aPos;
in vec4 aCol;
in vec4 aUV;
in vec2 aRadAng;
uniform vec2 md3_halfTexel;   // D3D9 rasterizes at pixel corners; GL at pixel centres
out vec2 vUV;
void main() {
    gl_Position = vec4(aPos.x, -aPos.y, 0.0, 1.0);
    vUV = aUV.xy - md3_halfTexel;
}
)GLSL";

static const char *kBlur1PS = R"GLSL(#version 330 core
in vec2 vUV;
uniform sampler2D sampler_main;
uniform vec4 _c0; // source texsize (.xy), and inverse (.zw)
uniform vec4 _c1; // w1..w4
uniform vec4 _c2; // d1..d4
uniform vec4 _c3; // scale, bias, w_div
out vec4 fragColor;
void main() {
    // LONG HORIZ. PASS 1:
    vec2 uv2 = vUV + _c0.zw * vec2(1.0, 1.0);   // + moves blur UP, LEFT by 1-pixel increments
    vec3 blur =
        (texture(sampler_main, uv2 + vec2( _c2.x * _c0.z, 0)).xyz + texture(sampler_main, uv2 + vec2(-_c2.x * _c0.z, 0)).xyz) * _c1.x +
        (texture(sampler_main, uv2 + vec2( _c2.y * _c0.z, 0)).xyz + texture(sampler_main, uv2 + vec2(-_c2.y * _c0.z, 0)).xyz) * _c1.y +
        (texture(sampler_main, uv2 + vec2( _c2.z * _c0.z, 0)).xyz + texture(sampler_main, uv2 + vec2(-_c2.z * _c0.z, 0)).xyz) * _c1.z +
        (texture(sampler_main, uv2 + vec2( _c2.w * _c0.z, 0)).xyz + texture(sampler_main, uv2 + vec2(-_c2.w * _c0.z, 0)).xyz) * _c1.w;
    blur *= _c3.z;
    blur = blur * _c3.x + _c3.y;
    fragColor = vec4(blur, 1.0);
}
)GLSL";

static const char *kBlur2PS = R"GLSL(#version 330 core
in vec2 vUV;
uniform sampler2D sampler_main;
uniform vec4 _c0; // source texsize (.xy), and inverse (.zw)
uniform vec4 _c5; // w1,w2,d1,d2
uniform vec4 _c6; // w_div, edge_darken_c1, edge_darken_c2, edge_darken_c3
out vec4 fragColor;
void main() {
    // SHORT VERTICAL PASS 2:
    vec2 uv2 = vUV + _c0.zw * vec2(1.0, 0.0);   // + moves blur UP, LEFT by TWO-pixel increments!
    vec3 blur =
        (texture(sampler_main, uv2 + vec2(0, _c5.z * _c0.w)).xyz + texture(sampler_main, uv2 + vec2(0, -_c5.z * _c0.w)).xyz) * _c5.x +
        (texture(sampler_main, uv2 + vec2(0, _c5.w * _c0.w)).xyz + texture(sampler_main, uv2 + vec2(0, -_c5.w * _c0.w)).xyz) * _c5.y;
    blur *= _c6.x;
    // tone it down at the edges:  (only happens on 1st X pass!)
    float t = min(min(vUV.x, vUV.y), 1.0 - max(vUV.x, vUV.y));
    t = sqrt(max(t, 0.0));
    t = _c6.y + _c6.z * clamp(t * _c6.w, 0.0, 1.0);
    blur *= t;
    fragColor = vec4(blur, 1.0);
}
)GLSL";

static GLuint CompileStage(GLenum type, const char *src, std::string &log)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[4096];
        buf[0] = 0;
        glGetShaderInfoLog(s, sizeof(buf), nullptr, buf);
        log = buf;
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static GLuint LinkProgram(const char *vs, const char *fs, std::string &log)
{
    GLuint v = CompileStage(GL_VERTEX_SHADER, vs, log);
    if (!v) return 0;
    GLuint f = CompileStage(GL_FRAGMENT_SHADER, fs, log);
    if (!f) { glDeleteShader(v); return 0; }
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glBindAttribLocation(p, 0, "aPos");
    glBindAttribLocation(p, 1, "aCol");
    glBindAttribLocation(p, 2, "aUV");
    glBindAttribLocation(p, 3, "aRadAng");
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[4096];
        buf[0] = 0;
        glGetProgramInfoLog(p, sizeof(buf), nullptr, buf);
        log = buf;
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

GLuint LinkProgramGL(const char *vs, const char *fs, std::string &log) { return LinkProgram(vs, fs, log); }

// compile + link without waiting: with GL_KHR_parallel_shader_compile the driver does the work on
// its own threads and ShaderProgramReady() polls; otherwise this is the usual blocking link
PendingProgram Engine::StartShaderProgram(int kind, const std::string &fsSrc)
{
    PendingProgram p;
    const char *vs = (kind == SK_WARP) ? kWarpVS : kCompVS;
    const char *fs = fsSrc.c_str();
    p.vs = glCreateShader(GL_VERTEX_SHADER);
    glShaderSource(p.vs, 1, &vs, nullptr);
    glCompileShader(p.vs);
    p.fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(p.fs, 1, &fs, nullptr);
    glCompileShader(p.fs);
    p.prog = glCreateProgram();
    glAttachShader(p.prog, p.vs);
    glAttachShader(p.prog, p.fs);
    glBindAttribLocation(p.prog, 0, "aPos");
    glBindAttribLocation(p.prog, 1, "aCol");
    glBindAttribLocation(p.prog, 2, "aUV");
    glBindAttribLocation(p.prog, 3, "aRadAng");
    glLinkProgram(p.prog);
    return p;
}

bool Engine::ShaderProgramReady(const PendingProgram &p)
{
    if (!p.prog || !m_parallelCompile) return true;
    GLint done = 1;
    glGetProgramiv(p.prog, GL_COMPLETION_STATUS_KHR, &done);
    return done != 0;
}

GLuint Engine::FinishShaderProgram(PendingProgram &p, std::string &log)
{
    if (!p.prog) return 0;
    GLint ok = 0;
    char buf[4096];
    glGetShaderiv(p.fs, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        buf[0] = 0;
        glGetShaderInfoLog(p.fs, sizeof(buf), nullptr, buf);
        log = buf;
    }
    if (ok) {
        glGetShaderiv(p.vs, GL_COMPILE_STATUS, &ok);
        if (!ok) { buf[0] = 0; glGetShaderInfoLog(p.vs, sizeof(buf), nullptr, buf); log = buf; }
    }
    if (ok) {
        glGetProgramiv(p.prog, GL_LINK_STATUS, &ok);
        if (!ok) { buf[0] = 0; glGetProgramInfoLog(p.prog, sizeof(buf), nullptr, buf); log = buf; }
    }
    glDetachShader(p.prog, p.vs);
    glDetachShader(p.prog, p.fs);
    glDeleteShader(p.vs);
    glDeleteShader(p.fs);
    GLuint prog = p.prog;
    p = PendingProgram();
    if (!ok) {
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

void PShaderInfo::Release()
{
    if (prog) glDeleteProgram(prog);
    prog = 0;
    fallback = false;
    locG = locYMul = -1;
    numVec4 = 0;
    consts.clear();
    tex.clear();
    texsize.clear();
    for (int &i : idxC) i = -1;
    for (int &i : idxQ) i = -1;
    idxRot = idxRandFrame = idxRandPreset = idxMisc = -1;
}

// ------------------------------------------------------------------ init / targets
void Engine::SetShaderCache(const std::string &dir)
{
    m_cacheDirSet = true;
    SetShaderCacheDir(dir);
    std::string idx = dir;
    if (!idx.empty()) {
        size_t s = idx.find_last_of('/');
        idx = (s == std::string::npos) ? idx : idx.substr(0, s);   // .../md3 (next to .../md3/shaders)
    }
    m_tex.SetIndexCacheDir(idx);
}

bool Engine::InitShaders(std::string &err)
{
    std::string log;
    m_blurProg[0] = LinkProgram(kBlurVS, kBlur1PS, log);
    if (m_blurProg[0]) m_blurProg[1] = LinkProgram(kBlurVS, kBlur2PS, log);
    if (!m_blurProg[0] || !m_blurProg[1]) {
        err = "could not build the blur shaders: " + log;
        return false;
    }
    const char *names[8] = {"_c0", "_c1", "_c2", "_c3", "_c5", "_c6", "sampler_main", "md3_halfTexel"};
    for (int p = 0; p < 2; p++)
        for (int i = 0; i < 8; i++)
            m_blurLoc[p][i] = glGetUniformLocation(m_blurProg[p], names[i]);

    glGenVertexArrays(1, &m_shVao);
    glGenBuffers(1, &m_shVbo);
    glGenBuffers(1, &m_shIbo);
    glBindVertexArray(m_shVao);
    glBindBuffer(GL_ARRAY_BUFFER, m_shVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(MYVERTEX), (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, GL_BGRA, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(MYVERTEX), (void *)12);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(MYVERTEX), (void *)16);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(MYVERTEX), (void *)32);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_shIbo);
    glBindVertexArray(0);

    for (int bil = 0; bil < 2; bil++)
        for (int wrap = 0; wrap < 2; wrap++) {
            GLuint &s = m_samplers[bil][wrap];
            glGenSamplers(1, &s);
            GLint mode = wrap ? GL_REPEAT : GL_CLAMP_TO_EDGE;
            // MIN/MAG/MIPFILTER = LINEAR or POINT, as set by ApplyShaderParams()
            glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, bil ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST);
            glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, bil ? GL_LINEAR : GL_NEAREST);
            glSamplerParameteri(s, GL_TEXTURE_WRAP_S, mode);
            glSamplerParameteri(s, GL_TEXTURE_WRAP_T, mode);
            glSamplerParameteri(s, GL_TEXTURE_WRAP_R, mode);
        }

    m_parallelCompile = md3gl::hasParallelCompile();
    if (m_parallelCompile) md3gl::p_glMaxShaderCompilerThreads(0xFFFFFFFFu);
    if (!m_tex.Init()) {
        err = "could not create the noise textures";
        return false;
    }
    for (PShaderSet *s : {&m_shaders, &m_OldShaders}) {
        s->warp.Release();
        s->comp.Release();
    }
    m_shadersReady = true;
    return true;
}

void Engine::ShutdownShaders()
{
    if (!m_shadersReady) return;
    m_shaders.Release();
    m_OldShaders.Release();
    FreeBlurTargets();
    for (GLuint p : m_blurProg) if (p) glDeleteProgram(p);
    m_blurProg[0] = m_blurProg[1] = 0;
    if (m_shVao) glDeleteVertexArrays(1, &m_shVao);
    if (m_shVbo) glDeleteBuffers(1, &m_shVbo);
    if (m_shIbo) glDeleteBuffers(1, &m_shIbo);
    m_shVao = m_shVbo = m_shIbo = 0;
    for (auto &row : m_samplers)
        for (GLuint &s : row) { if (s) glDeleteSamplers(1, &s); s = 0; }
    m_tex.Shutdown();
    m_shadersReady = false;
}

void Engine::FreeBlurTargets()
{
    for (int i = 0; i < NUM_BLUR_TEX; i++) {
        if (m_blurFbo[i]) glDeleteFramebuffers(1, &m_blurFbo[i]);
        if (m_blurTex[i]) glDeleteTextures(1, &m_blurTex[i]);
        m_blurFbo[i] = m_blurTex[i] = 0;
    }
    for (int i = 1; i <= 3; i++) {
        char nm[16];
        snprintf(nm, sizeof(nm), "blur%d", i);
        m_tex.UnregisterExternal(nm);
    }
}

void Engine::AllocateBlurTargets()
{
    FreeBlurTargets();
    // main VS = 1024; blur0 = 512; blur1 = 256 <- user sees this as "blur1"; blur2 = 128;
    // blur3 = 128 <- "blur2"; blur4 = 64; blur5 = 64 <- "blur3"
    int w = m_nTexSizeX, h = m_nTexSizeY;
    for (int i = 0; i < NUM_BLUR_TEX; i++) {
        if (!(i & 1) || (i < 2)) {
            w = std::max(16, w / 2);
            h = std::max(16, h / 2);
        }
        int w2 = ((w + 3) / 16) * 16;
        int h2 = ((h + 3) / 4) * 4;
        m_nBlurTexW[i] = w2;
        m_nBlurTexH[i] = h2;
        glGenTextures(1, &m_blurTex[i]);
        glBindTexture(GL_TEXTURE_2D, m_blurTex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w2, h2, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glGenFramebuffers(1, &m_blurFbo[i]);
        glBindFramebuffer(GL_FRAMEBUFFER, m_blurFbo[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_blurTex[i], 0);
        glViewport(0, 0, w2, h2);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        if (i & 1) {
            char nm[16];
            snprintf(nm, sizeof(nm), "blur%d", i / 2 + 1);
            m_tex.RegisterExternal(nm, m_blurTex[i], w2, h2);
        }
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, m_callerFbo);
}

void Engine::UvToMathSpace(float u, float v, float *rad, float *ang)
{
    // (screen space = -1..1 on both axes; corresponds to UV space)
    // uv space = [0..1] on both axes
    // "math" space = what the preset authors are used to:
    //      upper left = [0,0];  bottom right = [1,1];  rad == 1 at corners of screen
    //      ang == 0 at three o'clock, and increases counter-clockwise (to 6.28).
    float px = (u * 2 - 1) * m_fAspectX;
    float py = (v * 2 - 1) * m_fAspectY;
    *rad = sqrtf(px * px + py * py) / sqrtf(m_fAspectX * m_fAspectX + m_fAspectY * m_fAspectY);
    *ang = atan2f(py, px);
    if (*ang < 0)
        *ang += 6.2831853071796f;
}

static float SquishToCenter(float x, float fExp)
{
    if (x > 0.5f)
        return powf(x * 2 - 1, fExp) * 0.5f + 0.5f;
    return (1 - powf(1 - x * 2, fExp)) * 0.5f;
}

void Engine::BuildCompGrid()
{
    // BUILD VERTEX LIST for final composite blit (without D3D9's half-texel offset)
    memset(m_comp_verts, 0, sizeof(m_comp_verts));
    float fDivX = 1.0f / (float)(FCGSX - 2);
    float fDivY = 1.0f / (float)(FCGSY - 2);
    const float PI = 3.1415926535898f;
    for (int j = 0; j < FCGSY; j++) {
        int j2 = j - j / (FCGSY / 2);
        float v = j2 * fDivY;
        v = SquishToCenter(v, 3.0f);
        float sy = -(v * 2 - 1);
        for (int i = 0; i < FCGSX; i++) {
            int i2 = i - i / (FCGSX / 2);
            float u = i2 * fDivX;
            u = SquishToCenter(u, 3.0f);
            float sx = u * 2 - 1;
            MYVERTEX *p = &m_comp_verts[i + j * FCGSX];
            p->x = sx;
            p->y = sy;
            p->z = 0;
            float rad, ang;
            UvToMathSpace(u, v, &rad, &ang);
            // fix-ups:
            if (i == FCGSX / 2 - 1) {
                if (j < FCGSY / 2 - 1) ang = PI * 1.5f;
                else if (j == FCGSY / 2 - 1) ang = PI * 1.25f;
                else if (j == FCGSY / 2) ang = PI * 0.75f;
                else ang = PI * 0.5f;
            } else if (i == FCGSX / 2) {
                if (j < FCGSY / 2 - 1) ang = PI * 1.5f;
                else if (j == FCGSY / 2 - 1) ang = PI * 1.75f;
                else if (j == FCGSY / 2) ang = PI * 0.25f;
                else ang = PI * 0.5f;
            } else if (j == FCGSY / 2 - 1) {
                if (i < FCGSX / 2 - 1) ang = PI * 1.0f;
                else if (i == FCGSX / 2 - 1) ang = PI * 1.25f;
                else if (i == FCGSX / 2) ang = PI * 1.75f;
                else ang = PI * 2.0f;
            } else if (j == FCGSY / 2) {
                if (i < FCGSX / 2 - 1) ang = PI * 1.0f;
                else if (i == FCGSX / 2 - 1) ang = PI * 0.75f;
                else if (i == FCGSX / 2) ang = PI * 0.25f;
                else ang = PI * 0.0f;
            }
            p->tu = u;
            p->tv = v;
            p->tu_orig = u;
            p->tv_orig = v;
            p->rad = rad;
            p->ang = ang;
            p->Diffuse = 0xFFFFFFFF;
        }
    }

    // build index list for final composite blit -
    // order should be friendly for interpolation of 'ang' value!
    int *cur_index = &m_comp_indices[0];
    for (int y = 0; y < FCGSY - 1; y++) {
        if (y == FCGSY / 2 - 1)
            continue;
        for (int x = 0; x < FCGSX - 1; x++) {
            if (x == FCGSX / 2 - 1)
                continue;
            bool left_half = (x < FCGSX / 2);
            bool top_half = (y < FCGSY / 2);
            bool center_4 = ((x == FCGSX / 2 || x == FCGSX / 2 - 1) && (y == FCGSY / 2 || y == FCGSY / 2 - 1));
            if (((int)left_half + (int)top_half + (int)center_4) % 2) {
                cur_index[0] = (y) * FCGSX + (x);
                cur_index[1] = (y) * FCGSX + (x + 1);
                cur_index[2] = (y + 1) * FCGSX + (x + 1);
                cur_index[3] = (y + 1) * FCGSX + (x + 1);
                cur_index[4] = (y + 1) * FCGSX + (x);
                cur_index[5] = (y) * FCGSX + (x);
            } else {
                cur_index[0] = (y + 1) * FCGSX + (x);
                cur_index[1] = (y) * FCGSX + (x);
                cur_index[2] = (y) * FCGSX + (x + 1);
                cur_index[3] = (y) * FCGSX + (x + 1);
                cur_index[4] = (y + 1) * FCGSX + (x + 1);
                cur_index[5] = (y + 1) * FCGSX + (x);
            }
            cur_index += 6;
        }
    }
}

// ------------------------------------------------------------------ loading shaders
bool Engine::RecompilePShader(const char *text, PShaderInfo *si, int kind, std::string &err)
{
    si->Release();
    std::string hlsl;
    ShaderBuildOpts bo;
    if (m_pState) bo.common = m_pState->m_szCommon;
    if (!BuildShaderHLSL(text, (ShaderKind)kind, hlsl, err, &bo))
        return false;
    TranslatedShader ts;
    if (!TranslateShader(hlsl, ts)) {
        err = ts.error;
        return false;
    }
    if (const char *dump = getenv("WAVEDECK_MD3_DUMP")) {
        // debugging aid: write the wrapped HLSL and the translated GLSL
        std::string base = std::string(dump) + "/" + (kind == SK_WARP ? "warp" : kind == SK_COMP ? "comp" : "buf");
        if (FILE *f = fopen((base + ".hlsl").c_str(), "wb")) { fwrite(hlsl.data(), 1, hlsl.size(), f); fclose(f); }
        if (FILE *f = fopen((base + ".glsl").c_str(), "wb")) { fwrite(ts.glsl.data(), 1, ts.glsl.size(), f); fclose(f); }
    }
    std::string log;
    GLuint prog = LinkProgram(kind == SK_WARP ? kWarpVS : kCompVS, ts.glsl.c_str(), log);   // (buffers: comp VS)
    if (!prog) {
        err = "GLSL: " + log;
        return false;
    }
    si->prog = prog;
    CacheParams(si, ts, nullptr, m_pState->m_szDesc.c_str(), std::string(), nullptr);
    return true;
}

static std::string FirstLine(const std::string &s)
{
    std::string e = s;
    size_t p = e.find("ERROR:");
    if (p != std::string::npos) e = e.substr(p);
    size_t nl = e.find('\n');
    if (nl != std::string::npos) e = e.substr(0, nl);
    return e.substr(0, 300);
}

void Engine::LoadShaders(PShaderSet *sh, CState *pState)
{
    PinLiveTextures();
    sh->pending = false;
    if (!pState)
        return;
    char gen[MAX_BIGSTRING_LEN];
    for (int kind = 0; kind < 2; kind++) {
        PShaderInfo *si = kind == 0 ? &sh->warp : &sh->comp;
        int ver = kind == 0 ? pState->m_nWarpPSVersion : pState->m_nCompPSVersion;
        si->Release();
        if (ver <= 0)
            continue;
        const char *text = kind == 0 ? pState->m_szWarpShadersText : pState->m_szCompShadersText;
        std::string err;
        if (RecompilePShader(text, si, kind, err))
            continue;
        // switch to fallback shader: MilkDrop's generated shader for this preset's settings
        char msg[512];
        snprintf(msg, sizeof(msg), "preset \"%s\": error compiling %s shader: %s", pState->m_szDesc.c_str(),
                 kind == 0 ? "warp" : "composite", FormatShaderError(err, kind == 0 ? "warp" : "comp").c_str());
        (void)FirstLine;
        AddError(msg);
        m_shaderLog = err;
        if (kind == 0)
            GenWarpPShaderText(gen, pState->m_fDecay.eval(-1), pState->m_bTexWrap);
        else
            GenCompPShaderText(gen, pState->m_fGammaAdj.eval(-1), pState->m_fVideoEchoAlpha.eval(-1), pState->m_fVideoEchoZoom.eval(-1),
                               pState->m_nVideoEchoOrientation, pState->m_fShader.eval(-1), pState->m_bBrighten, pState->m_bDarken,
                               pState->m_bSolarize, pState->m_bInvert);
        std::string err2;
        if (RecompilePShader(gen, si, kind, err2))
            si->fallback = true;
        else
            si->Release();
    }
    for (int b = 0; b < NUM_BUFFERS; b++) {
        sh->buf[b].Release();
        if (pState->m_szBuf[b].empty()) continue;
        std::string err;
        CState *keep = m_pState;
        m_pState = pState;   // (RecompilePShader takes the Common code from m_pState)
        bool ok = RecompilePShader(pState->m_szBuf[b].c_str(), &sh->buf[b], SK_BUF, err);
        m_pState = keep;
        if (!ok) {
            char lbl[8];
            snprintf(lbl, sizeof(lbl), "buf%c", 'A' + b);
            char msg[512];
            snprintf(msg, sizeof(msg), "preset \"%s\": error compiling buffer %c: %s", pState->m_szDesc.c_str(), 'A' + b,
                     FormatShaderError(err, lbl).c_str());
            AddError(msg);
            m_shaderLog = err;
        }
    }
}

void Engine::LoadPendingShaders()
{
    if (!m_shadersReady) return;
    if (m_OldShaders.pending) LoadShaders(&m_OldShaders, m_pOldState);
    if (m_shaders.pending) {
        if (!m_currentPath.empty()) {
            size_t s = m_currentPath.find_last_of('/');
            m_tex.SetPresetDir(s == std::string::npos ? std::string(".") : m_currentPath.substr(0, s));
        }
        LoadShaders(&m_shaders, m_pState);
        m_tex.OnPresetLoaded();
    }
    m_shaderStatus = 0;
    if (m_pState->m_nWarpPSVersion > 0) m_shaderStatus |= 1 | (m_shaders.warp.fallback || !m_shaders.warp.prog ? 2 : 0);
    if (m_pState->m_nCompPSVersion > 0) m_shaderStatus |= 4 | (m_shaders.comp.fallback || !m_shaders.comp.prog ? 8 : 0);
}

static bool IsNumericChar(char c) { return c >= '0' && c <= '9'; }

void Engine::CacheParams(PShaderInfo *si, const TranslatedShader &ts, const std::string *randPick, const char *desc,
                         const std::string &presetDir, std::vector<std::string> *errs,
                         const std::map<std::string, std::string> *resolved)
{
    std::string RandTexName[16];
    glUseProgram(si->prog);
    si->locG = glGetUniformLocation(si->prog, "md3_G");
    si->locYMul = glGetUniformLocation(si->prog, "md3_yMul");
    si->numVec4 = ts.numVec4;
    si->consts.assign((size_t)std::max(1, ts.numVec4) * 4, 0.0f);

    // pass 1: find all the samplers (and texture bindings).
    int unit = 0;
    for (const ShaderSampler &ss : ts.samplers) {
        if (unit >= 16) break;
        ShaderTexBinding b;
        b.sampler = ss.name;
        b.dim = ss.dim;
        b.loc = glGetUniformLocation(si->prog, ss.name.c_str());
        if (b.loc < 0) continue;

        // remove "sampler_" prefix to create root file name.  could still have "FW_" prefix or something like that.
        std::string root = ss.name.compare(0, 8, "sampler_") == 0 ? ss.name.substr(8) : ss.name;
        // also peel off "XY_" prefix, if it's there, to specify filtering & wrap mode.
        bool bBilinear = true, bWrap = true, bWrapFilterSpecified = false;
        if (root.size() > 3 && root[2] == '_') {
            char t0 = (char)toupper((unsigned char)root[0]), t1 = (char)toupper((unsigned char)root[1]);
            std::string t = {t0, t1};
            if (t == "FW" || t == "WF") { bWrapFilterSpecified = true; bBilinear = true; bWrap = true; }
            else if (t == "FC" || t == "CF") { bWrapFilterSpecified = true; bBilinear = true; bWrap = false; }
            else if (t == "PW" || t == "WP") { bWrapFilterSpecified = true; bBilinear = false; bWrap = true; }
            else if (t == "PC" || t == "CP") { bWrapFilterSpecified = true; bBilinear = false; bWrap = false; }
            // peel off the prefix (MilkDrop does this for any "XY_")
            root = root.substr(3);
        }
        b.wrap = bWrap;
        b.bilinear = bBilinear;

        if (root == "md3_main_") root = "main";   // (hlsl.cpp renames the identifier "main")
        if (root == "bufA" || root == "bufB" || root == "bufC" || root == "bufD") {
            b.texcode = TEX_BUF0 + (root[3] - 'A');
        } else if (root == "fft" || root == "wave") {
            b.texcode = root == "fft" ? TEX_FFT : TEX_WAVE;
            if (!bWrapFilterSpecified) { b.wrap = false; b.bilinear = true; }
        } else if (root == "webcam") {
            b.texcode = TEX_WEBCAM;
        } else if (root == "main") {
            b.texcode = TEX_VS;
        } else if (root == "blur1" || root == "blur2" || root == "blur3") {
            int n = root[4] - '1';
            b.texcode = TEX_BLUR1 + n;
            b.tex = m_blurTex[n * 2 + 1];
            if (!bWrapFilterSpecified) {   // when sampling blur textures, default is CLAMP
                b.wrap = false;
                b.bilinear = true;
            }
        } else {
            b.texcode = TEX_DISK;
            // check for request for random texture.
            if (root.size() >= 6 && root.compare(0, 4, "rand") == 0 && IsNumericChar(root[4]) && IsNumericChar(root[5]) &&
                (root.size() == 6 || root[6] == '_')) {
                int rand_slot = (root[4] - '0') * 10 + (root[5] - '0');
                std::string prefix = root.size() > 7 ? root.substr(7) : "";
                if (rand_slot >= 0 && rand_slot <= 15) {
                    std::string picked;
                    if (randPick && !randPick[rand_slot].empty()) {
                        picked = randPick[rand_slot];
                    } else if (!m_tex.PickRandom(prefix, picked)) {
                        char buf[64];
                        snprintf(buf, sizeof(buf), "[rand%02d] %s*", rand_slot, prefix.c_str());
                        picked = buf;
                    }
                    root = picked;
                    RandTexName[rand_slot] = picked;   // we'll need to remember this for texsize_ params!
                }
            }
            std::string err;
            const std::string *known = nullptr;
            if (resolved) {
                auto rit = resolved->find(root);
                if (rit != resolved->end()) known = &rit->second;
            }
            TexInfo *t = m_tex.Acquire(root, err, presetDir, known);
            if (t && t->is3D != (ss.dim == 3)) t = nullptr;
            if (!t) {
                char msg[512];
                snprintf(msg, sizeof(msg), "preset \"%s\": %s", desc ? desc : "", err.empty() ? "texture type mismatch" : err.c_str());
                if (errs) errs->push_back(msg); else AddError(msg);
                // like MilkDrop, the sampler stays unbound (reads black)
                b.tex = 0;
            } else {
                b.tex = t->tex;
            }
        }
        glUniform1i(b.loc, unit);
        si->tex.push_back(b);
        unit++;
    }

    // pass 2: the float4's.  "texsize_XYZ" params are filled out via knowledge of loaded texture sizes.
    for (const ShaderUniform &u : ts.uniforms) {
        const std::string &n = u.name;
        if (n.compare(0, 6, "_md3U_") == 0) {
            std::string k = n.substr(6);
            if (k == "rand_frame") si->idxRandFrame = u.vec4Index;
            else if (k == "rand_preset") si->idxRandPreset = u.vec4Index;
            else if (k.size() >= 2 && k[0] == 'c') {
                int z = atoi(k.c_str() + 1);
                if (z >= 0 && z < 29) si->idxC[z] = u.vec4Index;
            } else if (k.size() == 2 && k[0] == 'q') {
                int z = k[1] - 'a';
                if (z >= 0 && z < 16) si->idxQ[z] = u.vec4Index;
            }
        } else if (n == "_md3_misc") {
            si->idxMisc = u.vec4Index;
        } else if (n == "_md3_rot") {
            si->idxRot = u.vec4Index;
        } else if (n.compare(0, 8, "texsize_") == 0) {
            std::string root = n.substr(8);
            int code = -1;
            if (root == "bufA" || root == "bufB" || root == "bufC" || root == "bufD") code = TEX_BUF0 + (root[3] - 'A');
            else if (root == "fft") code = TEX_FFT;
            else if (root == "wave") code = TEX_WAVE;
            else if (root == "webcam") code = TEX_WEBCAM;
            if (code >= 0) {
                PShaderInfo::TexSize q;
                q.idx = u.vec4Index; q.w = 1; q.h = 1; q.code = code;
                si->texsize.push_back(q);
                continue;
            }
            // a previously-seen random slot: fetch/reuse the name
            if (root.size() >= 6 && root.compare(0, 4, "rand") == 0 && IsNumericChar(root[4]) && IsNumericChar(root[5]) &&
                (root.size() == 6 || root[6] == '_')) {
                int rand_slot = (root[4] - '0') * 10 + (root[5] - '0');
                if (rand_slot <= 15 && !RandTexName[rand_slot].empty())
                    root = RandTexName[rand_slot];
                else
                    root = root.substr(0, 6);
            }
            TexInfo *t = m_tex.Find(root);
            if (t) { PShaderInfo::TexSize q; q.idx = u.vec4Index; q.w = t->w; q.h = t->h; si->texsize.push_back(q); }
            // (else: "unable to resolve texsize for a texture not in use" - left at 0, as in MilkDrop)
        }
    }
}

void Engine::GetSafeBlurMinMax(CState *pState, float *blur_min, float *blur_max)
{
    blur_min[0] = (float)*pState->var_pf_blur1min;
    blur_min[1] = (float)*pState->var_pf_blur2min;
    blur_min[2] = (float)*pState->var_pf_blur3min;
    blur_max[0] = (float)*pState->var_pf_blur1max;
    blur_max[1] = (float)*pState->var_pf_blur2max;
    blur_max[2] = (float)*pState->var_pf_blur3max;

    // check that precision isn't wasted in later blur passes [...min-max gap can't grow!]
    // also, if min-max are close to each other, push them apart:
    const float fMinDist = 0.1f;
    if (blur_max[0] - blur_min[0] < fMinDist) {
        float avg = (blur_min[0] + blur_max[0]) * 0.5f;
        blur_min[0] = avg - fMinDist * 0.5f;
        blur_max[0] = avg - fMinDist * 0.5f;   // [sic]
    }
    blur_max[1] = std::min(blur_max[0], blur_max[1]);
    blur_min[1] = std::max(blur_min[0], blur_min[1]);
    if (blur_max[1] - blur_min[1] < fMinDist) {
        float avg = (blur_min[1] + blur_max[1]) * 0.5f;
        blur_min[1] = avg - fMinDist * 0.5f;
        blur_max[1] = avg - fMinDist * 0.5f;
    }
    blur_max[2] = std::min(blur_max[1], blur_max[2]);
    blur_min[2] = std::max(blur_min[1], blur_min[2]);
    if (blur_max[2] - blur_min[2] < fMinDist) {
        float avg = (blur_min[2] + blur_max[2]) * 0.5f;
        blur_min[2] = avg - fMinDist * 0.5f;
        blur_max[2] = avg - fMinDist * 0.5f;
    }
}

// D3DX row-vector matrices, as used for the rot_* constants
struct Mat4 { float m[4][4]; };
static Mat4 MatMul(const Mat4 &a, const Mat4 &b)
{
    Mat4 r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a.m[i][k] * b.m[k][j];
            r.m[i][j] = s;
        }
    return r;
}
static Mat4 MatIdentity()
{
    Mat4 r;
    memset(&r, 0, sizeof(r));
    for (int i = 0; i < 4; i++) r.m[i][i] = 1;
    return r;
}
static Mat4 RotX(float a) { Mat4 r = MatIdentity(); float c = cosf(a), s = sinf(a); r.m[1][1] = c; r.m[1][2] = s; r.m[2][1] = -s; r.m[2][2] = c; return r; }
static Mat4 RotY(float a) { Mat4 r = MatIdentity(); float c = cosf(a), s = sinf(a); r.m[0][0] = c; r.m[0][2] = -s; r.m[2][0] = s; r.m[2][2] = c; return r; }
static Mat4 RotZ(float a) { Mat4 r = MatIdentity(); float c = cosf(a), s = sinf(a); r.m[0][0] = c; r.m[0][1] = s; r.m[1][0] = -s; r.m[1][1] = c; return r; }
static Mat4 Xlate(float x, float y, float z) { Mat4 r = MatIdentity(); r.m[3][0] = x; r.m[3][1] = y; r.m[3][2] = z; return r; }

void Engine::ApplyShaderParams(PShaderInfo *p, CState *pState, float outBias)
{
    // bind textures
    for (size_t i = 0; i < p->tex.size(); i++) {
        ShaderTexBinding &b = p->tex[i];
        GLuint tex = b.tex;
        if (b.texcode == TEX_VS) tex = m_useCompCanvas ? m_compCanvasTex : m_vsTex[0];
        else if (b.texcode >= TEX_BUF0) tex = BufferTexture(b.texcode, pState);
        GLenum target = (b.dim == 3) ? GL_TEXTURE_3D : GL_TEXTURE_2D;
        glActiveTexture(GL_TEXTURE0 + (GLenum)i);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindTexture(GL_TEXTURE_3D, 0);
        glBindTexture(target, tex);
        static const bool s_glcheck = getenv("WAVEDECK_MD3_GLCHECK") != nullptr;
        if (s_glcheck && glGetError())
            fprintf(stderr, "md3 GL error: bad texture %u for %s (texcode %d, canvas %d)\n", tex, b.sampler.c_str(), b.texcode,
                    (int)m_useCompCanvas);
        glBindSampler((GLuint)i, m_samplers[b.bilinear ? 1 : 0][b.wrap ? 1 : 0]);
        // finally, if it was a blur texture, note that
        if (b.texcode >= TEX_BLUR1 && b.texcode <= TEX_BLUR3)
            m_nHighestBlurTexUsedThisFrame = std::max(m_nHighestBlurTexUsedThisFrame, (b.texcode - TEX_BLUR1) + 1);
    }
    glActiveTexture(GL_TEXTURE0);

    float *C = p->consts.data();
    auto set4 = [&](int idx, float a, float b, float c, float d) {
        if (idx < 0 || idx >= p->numVec4) return;
        C[idx * 4 + 0] = a; C[idx * 4 + 1] = b; C[idx * 4 + 2] = c; C[idx * 4 + 3] = d;
    };

    // bind "texsize_XYZ" params
    for (auto &q : p->texsize) {
        int w = q.w, h = q.h;
        if (q.code >= 0) BufferTexture(q.code, pState, &w, &h);
        set4(q.idx, (float)w, (float)h, 1.0f / w, 1.0f / h);
    }

    float time_since_preset_start = GetTime() - pState->m_fPresetStartTime;
    float time_since_preset_start_wrapped = time_since_preset_start - (int)(time_since_preset_start / 10000) * 10000;
    float time = (float)PresetTime(pState);
    float progress = (GetTime() - m_fPresetStartTime) / (m_fNextPresetTime - m_fPresetStartTime);
    float mip_x = logf((float)GetWidth()) / logf(2.0f);
    float mip_y = logf((float)GetWidth()) / logf(2.0f);   // [sic]
    float mip_avg = 0.5f * (mip_x + mip_y);
    float aspect_x = 1, aspect_y = 1;
    if (GetWidth() > GetHeight())
        aspect_y = GetHeight() / (float)GetWidth();
    else
        aspect_x = GetWidth() / (float)GetHeight();

    float blur_min[3], blur_max[3];
    GetSafeBlurMinMax(pState, blur_min, blur_max);

    set4(p->idxRandFrame, m_rand_frame[0], m_rand_frame[1], m_rand_frame[2], m_rand_frame[3]);
    set4(p->idxRandPreset, pState->m_rand_preset[0], pState->m_rand_preset[1], pState->m_rand_preset[2], pState->m_rand_preset[3]);
    int *h = p->idxC;
    set4(h[0], aspect_x, aspect_y, 1.0f / aspect_x, 1.0f / aspect_y);
    set4(h[1], 0, 0, 0, 0);
    set4(h[2], time_since_preset_start_wrapped, GetFps(), (float)GetFrame(), progress);
    // (vol = 0.3333*treb: MilkDrop's "0.3333f*(a, b, c)" is a comma expression)
    set4(h[3], mysound.imm_rel[0], mysound.imm_rel[1], mysound.imm_rel[2], 0.3333f * mysound.imm_rel[2]);
    set4(h[4], mysound.avg_rel[0], mysound.avg_rel[1], mysound.avg_rel[2], 0.3333f * mysound.avg_rel[2]);
    set4(h[5], blur_max[0] - blur_min[0], blur_min[0], blur_max[1] - blur_min[1], blur_min[1]);
    set4(h[6], blur_max[2] - blur_min[2], blur_min[2], blur_min[0], blur_max[0]);
    {
        // (a buffer pass: the buffer's own size)
        float tw = (float)(m_passW > 0 ? m_passW : m_nTexSizeX), th = (float)(m_passH > 0 ? m_passH : m_nTexSizeY);
        set4(h[7], tw, th, 1.0f / tw, 1.0f / th);
    }
    set4(h[8], 0.5f + 0.5f * cosf(time * 0.329f + 1.2f), 0.5f + 0.5f * cosf(time * 1.293f + 3.9f),
         0.5f + 0.5f * cosf(time * 5.070f + 2.5f), 0.5f + 0.5f * cosf(time * 20.051f + 5.4f));
    set4(h[9], 0.5f + 0.5f * sinf(time * 0.329f + 1.2f), 0.5f + 0.5f * sinf(time * 1.293f + 3.9f),
         0.5f + 0.5f * sinf(time * 5.070f + 2.5f), 0.5f + 0.5f * sinf(time * 20.051f + 5.4f));
    set4(h[10], 0.5f + 0.5f * cosf(time * 0.0050f + 2.7f), 0.5f + 0.5f * cosf(time * 0.0085f + 5.3f),
         0.5f + 0.5f * cosf(time * 0.0133f + 4.5f), 0.5f + 0.5f * cosf(time * 0.0217f + 3.8f));
    set4(h[11], 0.5f + 0.5f * sinf(time * 0.0050f + 2.7f), 0.5f + 0.5f * sinf(time * 0.0085f + 5.3f),
         0.5f + 0.5f * sinf(time * 0.0133f + 4.5f), 0.5f + 0.5f * sinf(time * 0.0217f + 3.8f));
    set4(h[12], mip_x, mip_y, mip_avg, 0);
    set4(h[13], blur_min[1], blur_max[1], blur_min[2], blur_max[2]);

    // MilkDrop 3 values (layout: kMD3Names in hlsl.cpp)
    {
        bool inside = m_mouseX >= 0;
        set4(h[14], inside ? m_mouseX : -1.0f, inside ? m_mouseY : -1.0f, (m_mouseButtons & 1) ? 1.0f : 0.0f,
             m_mouseRelFrame ? 1.0f : 0.0f);
        set4(h[15], m_frameDt, (float)(GetFrame() - pState->m_nStartFrame), time_since_preset_start,
             (float)m_audio.SampleRate());
        struct timeval tv;
        gettimeofday(&tv, nullptr);
        struct tm lt;
        time_t tt = tv.tv_sec;
        localtime_r(&tt, &lt);
        set4(h[16], (float)(lt.tm_year + 1900), (float)lt.tm_mon, (float)lt.tm_mday,
             (float)(lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec) + tv.tv_usec * 1e-6f);
        float sd = (m_mouseButtons & 1) ? 1.0f : -1.0f;
        set4(h[17], m_dragX, m_dragY, sd * m_clickX, sd * m_clickY);
        const double *e = m_extra;
        set4(h[18], (float)e[0], (float)e[1], (float)e[2], (float)e[3]);
        set4(h[19], (float)e[4], (float)e[5], (float)e[6], (float)e[7]);
        set4(h[20], (float)e[8], (float)e[9], (float)e[26], (float)e[27]);
        set4(h[21], (float)e[10], (float)e[11], (float)e[12], (float)e[13]);
        set4(h[22], (float)e[14], (float)e[15], (float)e[16], (float)e[17]);
        set4(h[23], (float)e[18], (float)e[19], (float)e[20], (float)e[21]);
        set4(h[24], (float)e[22], (float)e[23], (float)e[24], (float)e[25]);
        set4(h[25], (float)e[28], (float)e[29], (float)e[30], (float)e[31]);
        set4(h[26], (float)e[32], (float)e[33], (float)e[34], 0);
        set4(h[27], (float)e[38], (float)e[39], (float)e[40], (float)e[41]);
        set4(h[28], (float)e[42], 0, 0, 0);
    }

    // write q vars
    for (int i = 0; i < 16; i++)
        set4(p->idxQ[i], (float)*pState->var_pf_q[i * 4 + 0], (float)*pState->var_pf_q[i * 4 + 1],
             (float)*pState->var_pf_q[i * 4 + 2], (float)*pState->var_pf_q[i * 4 + 3]);

    // write matrices (as 4 rows of the HLSL float4x3: element [r][c] = D3DXMATRIX m[r][c])
    if (p->idxRot >= 0 && p->idxRot + 96 <= p->numVec4) {
        for (int i = 0; i < 24; i++) {
            Mat4 mx, my, mz, mxlate;
            if (i < 20) {
                mx = RotX(pState->m_rot_base[i][0] + pState->m_rot_speed[i][0] * time);
                my = RotY(pState->m_rot_base[i][1] + pState->m_rot_speed[i][1] * time);
                mz = RotZ(pState->m_rot_base[i][2] + pState->m_rot_speed[i][2] * time);
                mxlate = Xlate(pState->m_xlate[i][0], pState->m_xlate[i][1], pState->m_xlate[i][2]);
            } else {
                // the last 4 are totally random, each frame
                mx = RotX(FRAND * 6.28f);
                my = RotY(FRAND * 6.28f);
                mz = RotZ(FRAND * 6.28f);
                mxlate = Xlate(FRAND, FRAND, FRAND);
            }
            Mat4 temp = MatMul(mx, mxlate);
            temp = MatMul(temp, mz);
            temp = MatMul(temp, my);
            for (int r = 0; r < 4; r++)
                set4(p->idxRot + i * 4 + r, temp.m[r][0], temp.m[r][1], temp.m[r][2], 0);
        }
    }

    // the warp pass emulates D3D9-era 8-bit truncation of its output (see Renderer::SetTruncate)
    set4(p->idxMisc, outBias, 0, 0, 0);

    glUniform4fv(p->locG, p->numVec4, C);
}

void Engine::UploadMyVerts(const MYVERTEX *v, int n)
{
    glBindBuffer(GL_ARRAY_BUFFER, m_shVbo);
    glBufferData(GL_ARRAY_BUFFER, n * sizeof(MYVERTEX), v, GL_STREAM_DRAW);
}

// ------------------------------------------------------------------ passes
void Engine::WarpedBlit_Shaders(int nPass, bool bAlphaBlend, bool bFlipAlpha)
{
    // if nPass==0, it draws old preset (blending 1 of 2).
    // if nPass==1, it draws new preset (blending 2 of 2, OR done blending)
    if (m_pState->m_szDesc.empty()) {
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        return;
    }
    PShaderInfo *si = (nPass == 0) ? &m_OldShaders.warp : &m_shaders.warp;
    CState *state = (nPass == 0) ? m_pOldState : m_pState;
    if (!si->prog) {
        // no usable shader at all: draw this pass the fixed-function way
        WarpedBlit_NoShaders(nPass, bAlphaBlend, bFlipAlpha);
        return;
    }

    if (bAlphaBlend) {
        glEnable(GL_BLEND);
        if (bFlipAlpha) glBlendFunc(GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA);
        else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        glDisable(GL_BLEND);
    }

    glUseProgram(si->prog);
    glUniform1f(si->locYMul, R.FinalTarget() ? 1.0f : -1.0f);
    // (with the warp pass' output bias: emulated 8-bit truncation, like the fixed-function warp)
    ApplyShaderParams(si, state, -0.5f / 255.0f);

    glBindVertexArray(m_shVao);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_shIbo);
    // We divide it into the two halves of the screen (top/bottom) so we can hack
    //  the 'ang' values along the angle-wrap seam, halfway through the draw.
    int nIdx = (int)m_indices_list.size();
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, nIdx * sizeof(int), m_indices_list.data(), GL_STREAM_DRAW);
    for (int half = 0; half < 2; half++) {
        // hack / restore the ang values along the angle-wrap [0 <-> 2pi] seam...
        float new_ang = half ? 3.1415926535897932384626433832795f : -3.1415926535897932384626433832795f;
        int y_offset = (m_nGridY / 2) * (m_nGridX + 1);
        for (int x = 0; x < m_nGridX / 2; x++)
            m_verts[y_offset + x].ang = new_ang;
        UploadMyVerts(m_verts.data(), (int)m_verts.size());
        int halfCount = nIdx / 2;
        glDrawElements(GL_TRIANGLES, halfCount, GL_UNSIGNED_INT, (void *)(size_t)(half * halfCount * sizeof(int)));
    }
    glBindVertexArray(0);
    glDisable(GL_BLEND);
    R.SetAlphaBlend(false);
}

void Engine::ShowToUser_Shaders(int nPass, bool bAlphaBlend, bool bFlipAlpha)
{
    float shade[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
    float fShaderAmount = 1;   // since we don't know if shader uses it or not!
    float t = GetTime();
    if (fShaderAmount > 0.001f || m_pState->m_bBlending) {
        // pick 4 colors for the 4 corners
        for (int i = 0; i < 4; i++) {
            shade[i][0] = 0.6f + 0.3f * sinf(t * 30.0f * 0.0143f + 3 + i * 21 + m_fRandStart[3]);
            shade[i][1] = 0.6f + 0.3f * sinf(t * 30.0f * 0.0107f + 1 + i * 13 + m_fRandStart[1]);
            shade[i][2] = 0.6f + 0.3f * sinf(t * 30.0f * 0.0129f + 6 + i * 9 + m_fRandStart[2]);
            float max = ((shade[i][0] > shade[i][1]) ? shade[i][0] : shade[i][1]);
            if (shade[i][2] > max) max = shade[i][2];
            for (int k = 0; k < 3; k++) {
                shade[i][k] /= max;
                shade[i][k] = 0.5f + 0.5f * shade[i][k];
            }
        }
        // interpolate the 4 colors & apply to all the verts
        for (int j = 0; j < FCGSY; j++) {
            for (int i = 0; i < FCGSX; i++) {
                MYVERTEX *p = &m_comp_verts[i + j * FCGSX];
                float x = p->x * 0.5f + 0.5f;
                float y = p->y * 0.5f + 0.5f;
                float col[3] = {1, 1, 1};
                if (fShaderAmount > 0.001f) {
                    for (int c = 0; c < 3; c++)
                        col[c] = shade[0][c] * (x) * (y) + shade[1][c] * (1 - x) * (y) + shade[2][c] * (x) * (1 - y) +
                                 shade[3][c] * (1 - x) * (1 - y);
                }
                // if blending, also set up the alpha values - pull them from the alphas used for the Warped Blit
                double alpha = 1;
                if (m_pState->m_bBlending) {
                    x *= (m_nGridX + 1);
                    y *= (m_nGridY + 1);
                    x = std::max(std::min(x, (float)m_nGridX - 1), 0.0f);
                    y = std::max(std::min(y, (float)m_nGridY - 1), 0.0f);
                    int nx = (int)x;
                    int ny = (int)y;
                    double dx = x - nx;
                    double dy = y - ny;
                    double alpha00 = (m_verts[(ny) * (m_nGridX + 1) + (nx)].Diffuse >> 24);
                    double alpha01 = (m_verts[(ny) * (m_nGridX + 1) + (nx + 1)].Diffuse >> 24);
                    double alpha10 = (m_verts[(ny + 1) * (m_nGridX + 1) + (nx)].Diffuse >> 24);
                    double alpha11 = (m_verts[(ny + 1) * (m_nGridX + 1) + (nx + 1)].Diffuse >> 24);
                    alpha = alpha00 * (1 - dx) * (1 - dy) + alpha01 * (dx) * (1 - dy) + alpha10 * (1 - dx) * (dy) + alpha11 * (dx) * (dy);
                    alpha /= 255.0f;
                }
                p->Diffuse = D3DCOLOR_RGBA_01(col[0], col[1], col[2], alpha);
            }
        }
    }

    PShaderInfo *si = (nPass == 0) ? &m_OldShaders.comp : &m_shaders.comp;
    CState *state = (nPass == 0) ? m_pOldState : m_pState;
    if (!si->prog) {
        if (nPass == 1 && !bAlphaBlend) ShowToUser_NoShaders();
        return;
    }
    if (bAlphaBlend) {
        glEnable(GL_BLEND);
        if (bFlipAlpha) glBlendFunc(GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA);
        else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        glDisable(GL_BLEND);
    }
    glUseProgram(si->prog);
    glUniform1f(si->locYMul, R.FinalTarget() ? 1.0f : -1.0f);
    ApplyShaderParams(si, state, 0.0f);

    glBindVertexArray(m_shVao);
    UploadMyVerts(m_comp_verts, FCGSX * FCGSY);
    int nIdx = (FCGSX - 2) * (FCGSY - 2) * 2 * 3;
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_shIbo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, nIdx * sizeof(int), m_comp_indices, GL_STREAM_DRAW);
    glDrawElements(GL_TRIANGLES, nIdx, GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
    glDisable(GL_BLEND);
    R.SetAlphaBlend(false);
}

void Engine::BlurPasses()
{
    // Note: Blur is currently a little funky.  It blurs the *current* frame after warp;
    //   this way, it lines up well with the composite pass.  However, if you switch
    //   presets instantly, to one whose *warp* shader uses the blur texture,
    //   it will be outdated (just for one frame).  Oh well.
    int passes = std::min(NUM_BLUR_TEX, m_nHighestBlurTexUsedThisFrame * 2);
    if (passes == 0)
        return;

    glDisable(GL_BLEND);
    // set up fullscreen quad
    MYVERTEX v[4];
    memset(v, 0, sizeof(v));
    v[0].x = -1; v[0].y = -1; v[0].tu = 0; v[0].tv = 0;
    v[1].x = 1;  v[1].y = -1; v[1].tu = 1; v[1].tv = 0;
    v[2].x = -1; v[2].y = 1;  v[2].tu = 0; v[2].tv = 1;
    v[3].x = 1;  v[3].y = 1;  v[3].tu = 1; v[3].tv = 1;

    const float w[8] = {4.0f, 3.8f, 3.5f, 2.9f, 1.9f, 1.2f, 0.7f, 0.3f};   //<- user can specify these
    float edge_darken = (float)*m_pState->var_pf_blur1_edge_darken;
    float blur_min[3], blur_max[3];
    GetSafeBlurMinMax(m_pState, blur_min, blur_max);

    float fscale[3], fbias[3];
    // figure out the progressive scale & bias needed, at each step,
    // to go from one [min..max] range to the next.
    float temp_min, temp_max;
    fscale[0] = 1.0f / (blur_max[0] - blur_min[0]);
    fbias[0] = -blur_min[0] * fscale[0];
    temp_min = (blur_min[1] - blur_min[0]) / (blur_max[0] - blur_min[0]);
    temp_max = (blur_max[1] - blur_min[0]) / (blur_max[0] - blur_min[0]);
    fscale[1] = 1.0f / (temp_max - temp_min);
    fbias[1] = -temp_min * fscale[1];
    temp_min = (blur_min[2] - blur_min[1]) / (blur_max[1] - blur_min[1]);
    temp_max = (blur_max[2] - blur_min[1]) / (blur_max[1] - blur_min[1]);
    fscale[2] = 1.0f / (temp_max - temp_min);
    fbias[2] = -temp_min * fscale[2];

    glBindVertexArray(m_shVao);
    UploadMyVerts(v, 4);
    glActiveTexture(GL_TEXTURE0);
    glBindSampler(0, m_samplers[1][0]);   // bilinear, clamp

    // note: warped blit just rendered from VS0 to VS1.
    for (int i = 0; i < passes; i++) {
        glBindFramebuffer(GL_FRAMEBUFFER, m_blurFbo[i]);
        glViewport(0, 0, m_nBlurTexW[i], m_nBlurTexH[i]);
        glBindTexture(GL_TEXTURE_2D, (i == 0) ? m_vsTex[0] : m_blurTex[i - 1]);
        int pidx = i % 2;
        glUseProgram(m_blurProg[pidx]);
        GLint *L = m_blurLoc[pidx];
        glUniform1i(L[6], 0);
        glUniform2f(L[7], 0.5f / m_nBlurTexW[i], 0.5f / m_nBlurTexH[i]);
        int srcw = (i == 0) ? GetWidth() : m_nBlurTexW[i - 1];
        int srch = (i == 0) ? GetHeight() : m_nBlurTexH[i - 1];
        float fscale_now = fscale[i / 2];
        float fbias_now = fbias[i / 2];
        glUniform4f(L[0], (float)srcw, (float)srch, 1.0f / (float)srcw, 1.0f / (float)srch);
        if (i % 2 == 0) {
            // pass 1 (long horizontal pass)
            const float w1 = w[0] + w[1];
            const float w2 = w[2] + w[3];
            const float w3 = w[4] + w[5];
            const float w4 = w[6] + w[7];
            const float d1 = 0 + 2 * w[1] / w1;
            const float d2 = 2 + 2 * w[3] / w2;
            const float d3 = 4 + 2 * w[5] / w3;
            const float d4 = 6 + 2 * w[7] / w4;
            const float w_div = 0.5f / (w1 + w2 + w3 + w4);
            glUniform4f(L[1], w1, w2, w3, w4);
            glUniform4f(L[2], d1, d2, d3, d4);
            glUniform4f(L[3], fscale_now, fbias_now, w_div, 0);
        } else {
            // pass 2 (short vertical pass)
            const float w1 = w[0] + w[1] + w[2] + w[3];
            const float w2 = w[4] + w[5] + w[6] + w[7];
            const float d1 = 0 + 2 * ((w[2] + w[3]) / w1);
            const float d2 = 2 + 2 * ((w[6] + w[7]) / w2);
            const float w_div = 1.0f / ((w1 + w2) * 2);
            glUniform4f(L[4], w1, w2, d1, d2);
            // note: only do this first time; if you do it many times,
            // then the super-blurred levels will have big black lines along the top & left sides.
            if (i == 1)
                glUniform4f(L[5], w_div, (1 - edge_darken), edge_darken, 5.0f);   // darken edges
            else
                glUniform4f(L[5], w_div, 1.0f, 0.0f, 5.0f);                       // don't darken
        }
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindVertexArray(0);
    m_nHighestBlurTexUsedThisFrame = 0;
}

} // namespace md3
