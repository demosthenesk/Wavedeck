/*
  Wavedeck MilkDrop 3 engine - renderer and preset logic.

  Ported to Linux / C++17 / OpenGL 3.3 core from vis_milk2/milkdropfs.cpp (RenderFrame,
  RunPerFrameEquations, ComputeGridAlphaValues, WarpedBlit_NoShaders, DrawCustomShapes,
  DrawCustomWaves, DrawWave, DrawSprites, DrawMotionVectors, ShowToUser_NoShaders) and
  vis_milk2/plugin.cpp (grid allocation, RandomizeBlendPattern, GenPlasma, LoadPreset,
  Next/Prev/LoadRandomPreset) of the MilkDrop 3 sources.
  Original code: Copyright 2005-2013 Nullsoft, Inc.; MilkDrop 3 changes Copyright 2018
  Maxim Volskiy and individual contributors. BSD 3-clause licence (see LICENSE).

  Changes for Wavedeck:
   - Direct3D 9 calls go through md3::Renderer (render.h); textures are GL FBO textures;
   - the D3D9 half-texel offsets are removed (GL samples texel centres already);
   - render-target size == output size, so the 256/512/1024/2048 texture-size cases used by
     wave modes 2, 3 and 5 are mapped to the nearest of those buckets;
   - preset files come from the host (playlist) instead of a scanned directory; shaders are
     compiled at the start of the next frame (where the GL context is current) instead of by
     the multi-frame LoadPresetTick() state machine;
   - song titles, sprites, menus and text are left to the host.
*/
#include "engine.h"
#include "jobs.h"
#include "ns-eel-addfuncs.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <algorithm>
#include <fstream>
#include <mutex>
#include <sstream>

namespace md3 {

#define FRAND ((rand() % 7381)/7380.0f)
#define CosineInterp(x) (0.5f - 0.5f*cosf((x) * 3.1415926535898f))

static DWORD PackColor(double r, double g, double b, double a)
{
    // same packing (and wrap-around for values > 1) as the original D3DCOLOR expressions
    return ((((int)(a * 255)) & 0xFF) << 24) | ((((int)(r * 255)) & 0xFF) << 16) |
           ((((int)(g * 255)) & 0xFF) << 8) | ((((int)(b * 255)) & 0xFF));
}

// ------------------------------------------------------------------ ns-eel2 extras
static EEL_F NSEEL_CGEN_CALL eel_int(void *, EEL_F *a)
{
    // vis_milk2's ns-eel2 maps "int" to "floor" (nseel-eval.c: if (!strcasecmp(nptr,"int")) nptr="floor")
    return (EEL_F)floor(*a);
}

// ns-eel2 asks the host for a lock around its global tables
static std::recursive_mutex g_eel_mutex;
extern "C" void NSEEL_HOSTSTUB_EnterMutex() { g_eel_mutex.lock(); }
extern "C" void NSEEL_HOSTSTUB_LeaveMutex() { g_eel_mutex.unlock(); }

static void InitEELOnce()
{
    static std::once_flag once;
    std::call_once(once, [] {
        NSEEL_init();
        NSEEL_addfunc_retval("int", 1, NSEEL_PProc_THIS, &eel_int);
    });
}

// ------------------------------------------------------------------ life cycle
Engine::Engine()
{
    InitEELOnce();
    memset(&m_sound, 0, sizeof(m_sound));
    memset(&mysound, 0, sizeof(mysound));
    memset(m_oldwave, 0, sizeof(m_oldwave));
    memset(m_temp_weight, 0, sizeof(m_temp_weight));
    for (int i = 0; i < 4; i++)
        m_fRandStart[i] = FRAND * 6.28f;
    m_pState = new CState(this);
    m_pOldState = new CState(this);
    m_t0 = m_tLast = std::chrono::steady_clock::now();
}

Engine::~Engine()
{
    StopWorker();
    m_activeJob.reset();
    m_prefetch.reset();
    m_compJob.reset();
    m_jobQueue.clear();
    if (m_ready) FreeAllSprites();
    delete m_pState;
    delete m_pOldState;
    if (m_ready) {
        ShutdownPatterns();
        FreePhase4();
        ShutdownShaders();
        for (GLuint p : m_progTrash) glDeleteProgram(p);
        FreeTargets();
        R.Shutdown();
    }
    NSEEL_VM_FreeGRAM(&m_gram);
}

bool Engine::Init(std::string &err)
{
    const char *missing = nullptr;
    if (!md3gl::load(&missing)) {
        err = std::string("OpenGL function not found: ") + (missing ? missing : "?");
        return false;
    }
    const char *e = nullptr;
    if (!R.Init(&e)) {
        err = std::string("could not build the GL program: ") + (e ? e : "?");
        return false;
    }
    if (!InitShaders(err))
        return false;
    if (!InitPatterns(err))
        return false;
    if (!m_cacheDirSet) {
        const char *nc = getenv("WAVEDECK_MD3_NO_CACHE");
        SetShaderCache((nc && *nc && *nc != '0') ? std::string() : DefaultShaderCacheDir());
    }
    m_fftobj.Init(576, NUM_FREQUENCIES);
    myfft.Init(576, MY_FFT_SAMPLES, -1);
    m_ready = true;
    return true;
}

void Engine::AddError(const char *msg)
{
    if (m_captureErrors) {
        m_captureErrors->push_back(msg);
        return;
    }
    m_lastError = msg ? msg : "";
    m_errorSerial++;
    // all errors since the last preset load (for md3_get_preset_errors)
    if (m_presetErrors.size() < 8192) {
        m_presetErrors += m_lastError;
        m_presetErrors += '\n';
    }
}

// ------------------------------------------------------------------ settings
void Engine::SetMeshSize(int gx, int gy)
{
    gx = std::max(8, std::min(MAX_GRID_X, gx)) & ~1;
    gy = std::max(6, std::min(MAX_GRID_Y, gy)) & ~1;
    if (gx == m_nGridX && gy == m_nGridY)
        return;
    m_nGridX = gx;
    m_nGridY = gy;
    if (m_nTexSizeX > 0)
        AllocateGrid();
}

void Engine::SetTimeBetweenPresets(float secs, float randExtra)
{
    m_fTimeBetweenPresets = std::max(0.0f, secs);
    m_fTimeBetweenPresetsRand = std::max(0.0f, randExtra);
    m_fNextPresetTime = -1;
}

void Engine::SetHardCuts(bool enabled, float thresh, float halflife)
{
    m_bHardCutsDisabled = !enabled;
    if (thresh > 0) m_fHardCutLoudnessThresh = thresh;
    if (halflife > 0) m_fHardCutHalflife = halflife;
}

// ------------------------------------------------------------------ targets & mesh
void Engine::FreeTargets()
{
    if (m_vsFbo[0]) glDeleteFramebuffers(2, m_vsFbo);
    if (m_vsTex[0]) glDeleteTextures(2, m_vsTex);
    m_vsFbo[0] = m_vsFbo[1] = m_vsTex[0] = m_vsTex[1] = 0;
}

void Engine::AllocateTargets(int w, int h)
{
    FreeTargets();
    glGenTextures(2, m_vsTex);
    glGenFramebuffers(2, m_vsFbo);
    for (int i = 0; i < 2; i++) {
        glBindTexture(GL_TEXTURE_2D, m_vsTex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);   // render targets have no mips
        glBindFramebuffer(GL_FRAMEBUFFER, m_vsFbo[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_vsTex[i], 0);
        glViewport(0, 0, w, h);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, m_callerFbo);
    m_nTexSizeX = w;
    m_nTexSizeY = h;
    m_fAspectX = (m_nTexSizeY > m_nTexSizeX) ? m_nTexSizeX / (float)m_nTexSizeY : 1.0f;
    m_fAspectY = (m_nTexSizeX > m_nTexSizeY) ? m_nTexSizeY / (float)m_nTexSizeX : 1.0f;
    m_fInvAspectX = 1.0f / m_fAspectX;
    m_fInvAspectY = 1.0f / m_fAspectY;
    AllocateGrid();
    AllocateBlurTargets();
    BuildCompGrid();
    m_nFramesSinceResize = 0;
}

void Engine::AllocateGrid()
{
    int nv = (m_nGridX + 1) * (m_nGridY + 1);
    m_verts.assign(nv, MYVERTEX());
    m_verts_draw.assign(nv, MYVERTEX());
    m_vertinfo.assign(nv, td_vertinfo());

    int nVert = 0;
    for (int y = 0; y <= m_nGridY; y++) {
        for (int x = 0; x <= m_nGridX; x++) {
            MYVERTEX &v = m_verts[nVert];
            td_vertinfo &vi = m_vertinfo[nVert];
            v.x = x / (float)m_nGridX * 2.0f - 1.0f;
            v.y = y / (float)m_nGridY * 2.0f - 1.0f;
            v.z = 0.0f;
            vi.rad = sqrtf(v.x * v.x * m_fAspectX * m_fAspectX + v.y * v.y * m_fAspectY * m_fAspectY);
            if (y == m_nGridY / 2 && x == m_nGridX / 2)
                vi.ang = 0.0f;
            else
                vi.ang = atan2f(v.y * m_fAspectY, v.x * m_fAspectX);
            vi.a = 1;
            vi.c = 0;
            v.rad = vi.rad;
            v.ang = vi.ang;
            v.tu_orig = v.x * 0.5f + 0.5f;
            v.tv_orig = -v.y * 0.5f + 0.5f;
            v.Diffuse = 0xFFFFFFFF;
            nVert++;
        }
    }

    // triangle lists for drawing the main warp mesh (4 quadrants, as in the original)
    m_indices_list.clear();
    m_indices_list.reserve(m_nGridX * m_nGridY * 6);
    for (int quadrant = 0; quadrant < 4; quadrant++) {
        for (int slice = 0; slice < m_nGridY / 2; slice++) {
            for (int i = 0; i < m_nGridX / 2; i++) {
                int xref = i, yref = slice;
                if (quadrant & 1) xref = m_nGridX - 1 - xref;
                if (quadrant & 2) yref = m_nGridY - 1 - yref;
                int v = xref + yref * (m_nGridX + 1);
                m_indices_list.push_back(v);
                m_indices_list.push_back(v + 1);
                m_indices_list.push_back(v + m_nGridX + 1);
                m_indices_list.push_back(v + 1);
                m_indices_list.push_back(v + m_nGridX + 1);
                m_indices_list.push_back(v + m_nGridX + 1 + 1);
            }
        }
    }
}

void Engine::BindTarget(int which)
{
    glBindFramebuffer(GL_FRAMEBUFFER, which < 0 ? (GLuint)m_callerFbo : m_vsFbo[which]);
    glViewport(0, 0, m_nTexSizeX, m_nTexSizeY);
    R.SetFinalTarget(which < 0);
}

int Engine::TexSizeBucket() const
{
    int t = m_nTexSizeX;
    if (t < 384) return 256;
    if (t < 768) return 512;
    if (t < 1536) return 1024;
    return 2048;
}

// ------------------------------------------------------------------ frame
void Engine::DoTime()
{
    auto now = std::chrono::steady_clock::now();
    float dt = std::chrono::duration<float>(now - m_tLast).count();
    m_tLast = now;
    m_time = std::chrono::duration<float>(now - m_t0).count();
    if (m_frame == 0 || dt <= 0) {
        m_fps = m_fpsHint;
    } else {
        float inst = 1.0f / std::max(dt, 0.0005f);
        m_fps = m_fps * 0.9f + inst * 0.1f;
        m_fps = std::max(2.0f, std::min(1000.0f, m_fps));
    }
    if (m_bPresetLockedByUser && m_frame > 0 && dt > 0 && dt < 5) {
        // progress stops while the preset is locked
        m_fPresetStartTime += dt;
        if (m_fNextPresetTime > 0)
            m_fNextPresetTime += dt;
    }
}

void Engine::Render(int width, int height)
{
    if (!m_ready || width <= 0 || height <= 0)
        return;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &m_callerFbo);
    if (width != m_nTexSizeX || height != m_nTexSizeY)
        AllocateTargets(width, height);
    DoTime();
    m_frameDt = std::max(0.0005f, std::min(0.25f, m_time - m_lastFrameTime));
    if (m_frame == 0) m_frameDt = 1.0f / std::max(1.0f, m_fpsHint);
    m_lastFrameTime = m_time;
    m_mouseRelFrame = m_mouseReleased;
    m_mouseReleased = false;
    AnalyzeNewSound();
    AlignWaves();
    DoCustomSoundAnalysis();
    m_audio.Update(m_frameDt);
    ComputeExtraVars();
    // GlobalSpeed clocks of the presets on screen
    for (CState *s : {m_pState, m_pOldState})
        if (s) s->m_dAnimTime += (double)m_frameDt * s->m_fGlobalSpeed;

    for (GLuint p : m_progTrash) glDeleteProgram(p);
    m_progTrash.clear();
    R.BeginFrame();
    static const bool s_timing = getenv("WAVEDECK_MD3_TIMING") && *getenv("WAVEDECK_MD3_TIMING") != '0';
    auto t0 = std::chrono::steady_clock::now();
    LoadPendingShaders();
    auto t1 = std::chrono::steady_clock::now();
    ServiceJobs();
    auto t2 = std::chrono::steady_clock::now();
    RenderFrame();
    if (s_timing) {
        auto t3 = std::chrono::steady_clock::now();
        auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
        if (ms(t0, t3) > 30)
            fprintf(stderr, "md3 frame timing: pending %.1f service %.1f render %.1f ms\n", ms(t0, t1), ms(t1, t2), ms(t2, t3));
    }

    glBindFramebuffer(GL_FRAMEBUFFER, m_callerFbo);
    glBindVertexArray(0);
    for (int u = 15; u >= 0; u--) {
        glActiveTexture(GL_TEXTURE0 + u);
        glBindSampler(u, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindTexture(GL_TEXTURE_3D, 0);
    }
    glUseProgram(0);
    glDisable(GL_BLEND);
    m_frame++;
    m_nFramesSinceResize++;
}

void Engine::LoadPerFrameEvallibVars(CState *pState)
{
    float t = GetTime();
    // 1. vars that affect pixel motion: (eval at time==-1)
    *pState->var_pf_zoom = (double)pState->m_fZoom.eval(-1);
    *pState->var_pf_zoomexp = (double)pState->m_fZoomExponent.eval(-1);
    *pState->var_pf_rot = (double)pState->m_fRot.eval(-1);
    *pState->var_pf_warp = (double)pState->m_fWarpAmount.eval(-1);
    *pState->var_pf_cx = (double)pState->m_fRotCX.eval(-1);
    *pState->var_pf_cy = (double)pState->m_fRotCY.eval(-1);
    *pState->var_pf_dx = (double)pState->m_fXPush.eval(-1);
    *pState->var_pf_dy = (double)pState->m_fYPush.eval(-1);
    *pState->var_pf_sx = (double)pState->m_fStretchX.eval(-1);
    *pState->var_pf_sy = (double)pState->m_fStretchY.eval(-1);
    // read-only:
    *pState->var_pf_time = PresetTime(pState);
    *pState->var_pf_fps = (double)GetFps();
    *pState->var_pf_bass = (double)mysound.imm_rel[0];
    *pState->var_pf_mid = (double)mysound.imm_rel[1];
    *pState->var_pf_treb = (double)mysound.imm_rel[2];
    *pState->var_pf_bass_att = (double)mysound.avg_rel[0];
    *pState->var_pf_mid_att = (double)mysound.avg_rel[1];
    *pState->var_pf_treb_att = (double)mysound.avg_rel[2];
    *pState->var_pf_frame = (double)GetFrame();
    for (int vi = 0; vi < NUM_Q_VAR; vi++)
        *pState->var_pf_q[vi] = pState->q_values_after_init_code[vi];
    *pState->var_pf_monitor = pState->monitor_after_init_code;
    float span = m_fNextPresetTime - m_fPresetStartTime;
    *pState->var_pf_progress = (span > 0.001f) ? (t - m_fPresetStartTime) / span : 0.0;

    // 2. vars that do NOT affect pixel motion: (eval at time==now)
    *pState->var_pf_decay = (double)pState->m_fDecay.eval(t);
    *pState->var_pf_wave_a = (double)pState->m_fWaveAlpha.eval(t);
    *pState->var_pf_wave_r = (double)pState->m_fWaveR.eval(t);
    *pState->var_pf_wave_g = (double)pState->m_fWaveG.eval(t);
    *pState->var_pf_wave_b = (double)pState->m_fWaveB.eval(t);
    *pState->var_pf_wave_x = (double)pState->m_fWaveX.eval(t);
    *pState->var_pf_wave_y = (double)pState->m_fWaveY.eval(t);
    *pState->var_pf_wave_mystery = (double)pState->m_fWaveParam.eval(t);
    *pState->var_pf_wave_mode = (double)pState->m_nWaveMode;
    *pState->var_pf_ob_size = (double)pState->m_fOuterBorderSize.eval(t);
    *pState->var_pf_ob_r = (double)pState->m_fOuterBorderR.eval(t);
    *pState->var_pf_ob_g = (double)pState->m_fOuterBorderG.eval(t);
    *pState->var_pf_ob_b = (double)pState->m_fOuterBorderB.eval(t);
    *pState->var_pf_ob_a = (double)pState->m_fOuterBorderA.eval(t);
    *pState->var_pf_ib_size = (double)pState->m_fInnerBorderSize.eval(t);
    *pState->var_pf_ib_r = (double)pState->m_fInnerBorderR.eval(t);
    *pState->var_pf_ib_g = (double)pState->m_fInnerBorderG.eval(t);
    *pState->var_pf_ib_b = (double)pState->m_fInnerBorderB.eval(t);
    *pState->var_pf_ib_a = (double)pState->m_fInnerBorderA.eval(t);
    *pState->var_pf_mv_x = (double)pState->m_fMvX.eval(t);
    *pState->var_pf_mv_y = (double)pState->m_fMvY.eval(t);
    *pState->var_pf_mv_dx = (double)pState->m_fMvDX.eval(t);
    *pState->var_pf_mv_dy = (double)pState->m_fMvDY.eval(t);
    *pState->var_pf_mv_l = (double)pState->m_fMvL.eval(t);
    *pState->var_pf_mv_r = (double)pState->m_fMvR.eval(t);
    *pState->var_pf_mv_g = (double)pState->m_fMvG.eval(t);
    *pState->var_pf_mv_b = (double)pState->m_fMvB.eval(t);
    *pState->var_pf_mv_a = (double)pState->m_fMvA.eval(t);
    *pState->var_pf_echo_zoom = (double)pState->m_fVideoEchoZoom.eval(t);
    *pState->var_pf_echo_alpha = (double)pState->m_fVideoEchoAlpha.eval(t);
    *pState->var_pf_echo_orient = (double)pState->m_nVideoEchoOrientation;
    *pState->var_pf_wave_usedots = (double)pState->m_bWaveDots;
    *pState->var_pf_wave_thick = (double)pState->m_bWaveThick;
    *pState->var_pf_wave_additive = (double)pState->m_bAdditiveWaves;
    *pState->var_pf_wave_brighten = (double)pState->m_bMaximizeWaveColor;
    *pState->var_pf_darken_center = (double)pState->m_bDarkenCenter;
    *pState->var_pf_gamma = (double)pState->m_fGammaAdj.eval(t);
    *pState->var_pf_wrap = (double)pState->m_bTexWrap;
    *pState->var_pf_invert = (double)pState->m_bInvert;
    *pState->var_pf_brighten = (double)pState->m_bBrighten;
    *pState->var_pf_darken = (double)pState->m_bDarken;
    *pState->var_pf_solarize = (double)pState->m_bSolarize;
    *pState->var_pf_meshx = (double)m_nGridX;
    *pState->var_pf_meshy = (double)m_nGridY;
    *pState->var_pf_pixelsx = (double)GetWidth();
    *pState->var_pf_pixelsy = (double)GetHeight();
    *pState->var_pf_aspectx = (double)m_fInvAspectX;
    *pState->var_pf_aspecty = (double)m_fInvAspectY;
    *pState->var_pf_blur1min = (double)pState->m_fBlur1Min.eval(t);
    *pState->var_pf_blur2min = (double)pState->m_fBlur2Min.eval(t);
    *pState->var_pf_blur3min = (double)pState->m_fBlur3Min.eval(t);
    *pState->var_pf_blur1max = (double)pState->m_fBlur1Max.eval(t);
    *pState->var_pf_blur2max = (double)pState->m_fBlur2Max.eval(t);
    *pState->var_pf_blur3max = (double)pState->m_fBlur3Max.eval(t);
    *pState->var_pf_blur1_edge_darken = (double)pState->m_fBlur1EdgeDarken.eval(t);
    // MilkDrop 3
    *pState->var_pf_wave_thickness = (double)pState->m_fWaveThickness;
    *pState->var_pf_cam3d = 0;
    *pState->var_pf_cam_x = *pState->var_pf_cam_y = *pState->var_pf_cam_z = 0;
    *pState->var_pf_cam_yaw = *pState->var_pf_cam_pitch = *pState->var_pf_cam_roll = 0;
    *pState->var_pf_cam_dist = *pState->var_pf_cam_zoom = 0;
    LoadExtra(pState->var_pf_extra);
}

void Engine::RunPerFrameEquations(int code)
{
    m_fSnapPoint = 0.5f;
    const bool patternBlend = m_pState->m_bBlending && m_bPatternBlend;
    if (m_pState->m_bBlending && !patternBlend) {
        switch (code) {
        case 4: case 6: case 12: case 14: m_fSnapPoint = -0.01f; break;  // old preset (only) had a comp shader
        case 1: case 3: case 9: case 11:  m_fSnapPoint = 1.01f; break;   // new preset (only) has a comp shader
        default: m_fSnapPoint = 0.5f; break;
        }
    }

    int num_reps = (m_pState->m_bBlending) ? 2 : 1;
    for (int rep = 0; rep < num_reps; rep++) {
        CState *pState = (rep == 0) ? m_pState : m_pOldState;
        LoadPerFrameEvallibVars(pState);

        *pState->var_pv_time = *pState->var_pf_time;
        *pState->var_pv_fps = *pState->var_pf_fps;
        *pState->var_pv_frame = *pState->var_pf_frame;
        *pState->var_pv_progress = *pState->var_pf_progress;
        *pState->var_pv_bass = *pState->var_pf_bass;
        *pState->var_pv_mid = *pState->var_pf_mid;
        *pState->var_pv_treb = *pState->var_pf_treb;
        *pState->var_pv_bass_att = *pState->var_pf_bass_att;
        *pState->var_pv_mid_att = *pState->var_pf_mid_att;
        *pState->var_pv_treb_att = *pState->var_pf_treb_att;
        *pState->var_pv_meshx = (double)m_nGridX;
        *pState->var_pv_meshy = (double)m_nGridY;
        *pState->var_pv_pixelsx = (double)GetWidth();
        *pState->var_pv_pixelsy = (double)GetHeight();
        *pState->var_pv_aspectx = (double)m_fInvAspectX;
        *pState->var_pv_aspecty = (double)m_fInvAspectY;
        LoadExtra(pState->var_pv_extra);

        if (pState->m_pf_codehandle)
            md3_eel_exec(pState->m_pf_codehandle, MD3_BUDGET_FRAME);

        pState->monitor_after_init_code = *pState->var_pf_monitor;
        for (int vi = 0; vi < NUM_Q_VAR; vi++)
            *pState->var_pv_q[vi] = *pState->var_pf_q[vi];

        *pState->var_pf_gamma = std::max(0.0, std::min(8.0, *pState->var_pf_gamma));
        *pState->var_pf_echo_zoom = std::max(0.001, std::min(1000.0, *pState->var_pf_echo_zoom));
    }

    if (m_pState->m_bBlending && !patternBlend) {
        double mix = (double)CosineInterp(m_pState->m_fBlendProgress);
        double mix2 = 1.0 - mix;
        CState *s = m_pState, *o = m_pOldState;
#define BLENDV(v) *s->v = mix * (*s->v) + mix2 * (*o->v)
#define SNAPV(v) *s->v = (mix < m_fSnapPoint) ? *o->v : *s->v
        BLENDV(var_pf_decay); BLENDV(var_pf_wave_a); BLENDV(var_pf_wave_r); BLENDV(var_pf_wave_g);
        BLENDV(var_pf_wave_b); BLENDV(var_pf_wave_x); BLENDV(var_pf_wave_y); BLENDV(var_pf_wave_mystery);
        BLENDV(var_pf_ob_size); BLENDV(var_pf_ob_r); BLENDV(var_pf_ob_g); BLENDV(var_pf_ob_b); BLENDV(var_pf_ob_a);
        BLENDV(var_pf_ib_size); BLENDV(var_pf_ib_r); BLENDV(var_pf_ib_g); BLENDV(var_pf_ib_b); BLENDV(var_pf_ib_a);
        BLENDV(var_pf_mv_x); BLENDV(var_pf_mv_y); BLENDV(var_pf_mv_dx); BLENDV(var_pf_mv_dy); BLENDV(var_pf_mv_l);
        BLENDV(var_pf_mv_r); BLENDV(var_pf_mv_g); BLENDV(var_pf_mv_b); BLENDV(var_pf_mv_a);
        BLENDV(var_pf_echo_zoom); BLENDV(var_pf_echo_alpha);
        SNAPV(var_pf_echo_orient);
        SNAPV(var_pf_wave_usedots); SNAPV(var_pf_wave_thick); SNAPV(var_pf_wave_additive);
        SNAPV(var_pf_wave_brighten); SNAPV(var_pf_darken_center);
        BLENDV(var_pf_gamma);
        SNAPV(var_pf_wrap); SNAPV(var_pf_invert); SNAPV(var_pf_brighten); SNAPV(var_pf_darken); SNAPV(var_pf_solarize);
        BLENDV(var_pf_blur1min); BLENDV(var_pf_blur2min); BLENDV(var_pf_blur3min);
        BLENDV(var_pf_blur1max); BLENDV(var_pf_blur2max); BLENDV(var_pf_blur3max); BLENDV(var_pf_blur1_edge_darken);
#undef BLENDV
#undef SNAPV
    }
}

void GLCheck(const char *stage)
{
    static const bool on = getenv("WAVEDECK_MD3_GLCHECK") != nullptr;
    if (!on) return;
    GLenum e = glGetError();
    if (e) fprintf(stderr, "md3 GL error 0x%x at %s\n", e, stage);
}

void Engine::RenderFrame()
{
    if (GetFrame() == 0) {
        m_fStartTime = GetTime();
        m_fPresetStartTime = GetTime();
    }

    if (m_fNextPresetTime < 0) {
        if (m_fTimeBetweenPresets <= 0) {
            m_fNextPresetTime = GetTime() + 1.0e7f;   // "never"
        } else {
            float dt = m_fTimeBetweenPresetsRand * (rand() % 1000) * 0.001f;
            m_fNextPresetTime = GetTime() + m_fBlendTimeAuto + m_fTimeBetweenPresets + dt;
        }
    }

    // change the preset, if it's time
    if (m_fNextPresetTime < GetTime() && !m_bPresetLockedByUser) {
        if (!m_playlist.empty())
            NextPreset(m_fBlendTimeAuto);
        else
            m_fNextPresetTime = -1;
    }

    // update m_fBlendProgress
    if (m_pState->m_bBlending) {
        m_pState->m_fBlendProgress = (GetTime() - m_pState->m_fBlendStartTime) / m_pState->m_fBlendDuration;
        if (m_pState->m_fBlendProgress > 1.0f) {
            if (m_doubleShown && m_bPatternBlend && !m_pOldState->m_szDesc.empty())
                m_pState->m_fBlendProgress = 1.0f;     // a double preset stays
            else
                m_pState->m_bBlending = false;
        }
    }

    // hard cuts (just after new sound analysis)
    if (GetFrame() == 0)
        m_fHardCutThresh = m_fHardCutLoudnessThresh * 2.0f;
    if (m_hardCutMode > 0) {
        DoHardCutModes();
    } else if (GetFps() > 1.0f && !m_bHardCutsDisabled && !m_bPresetLockedByUser && !m_playlist.empty()) {
        if (mysound.imm_rel[0] + mysound.imm_rel[1] + mysound.imm_rel[2] > m_fHardCutThresh * 3.0f) {
            LoadRandomPreset(0.0f);
            m_fHardCutThresh *= 2.0f;
        } else {
            float k = -1.3863f / (m_fHardCutHalflife * GetFps());
            float single_frame_multiplier = expf(k);
            m_fHardCutThresh = (m_fHardCutThresh - m_fHardCutLoudnessThresh) * single_frame_multiplier + m_fHardCutLoudnessThresh;
        }
    }

    // smooth & scale the audio data, according to m_state, for display purposes
    float scale = m_pState->m_fWaveScale.eval(GetTime()) / 128.0f;
    mysound.fWave[0][0] *= scale;
    mysound.fWave[1][0] *= scale;
    float mix2 = m_pState->m_fWaveSmoothing.eval(GetTime());
    float mix1 = scale * (1.0f - mix2);
    for (int i = 1; i < 576; i++) {
        mysound.fWave[0][i] = mysound.fWave[0][i] * mix1 + mysound.fWave[0][i - 1] * mix2;
        mysound.fWave[1][i] = mysound.fWave[1][i] * mix1 + mysound.fWave[1][i - 1] * mix2;
    }

    // a preset loaded above (auto-change / hard cut) is switched to as soon as it is ready
    LoadPendingShaders();
    ServiceJobs();
    GLCheck("before audio textures");
    UpdateAudioTextures();
    GLCheck("audio textures");

    bool bOldPresetUsesWarpShader = (m_pOldState->m_nWarpPSVersion > 0);
    bool bNewPresetUsesWarpShader = (m_pState->m_nWarpPSVersion > 0);
    bool bOldPresetUsesCompShader = (m_pOldState->m_nCompPSVersion > 0);
    bool bNewPresetUsesCompShader = (m_pState->m_nCompPSVersion > 0);

    // note: 'code' is only meaningful if we are BLENDING.
    int code = (bOldPresetUsesWarpShader ? 8 : 0) |
               (bOldPresetUsesCompShader ? 4 : 0) |
               (bNewPresetUsesWarpShader ? 2 : 0) |
               (bNewPresetUsesCompShader ? 1 : 0);

    for (int k = 0; k < 4; k++)
        m_rand_frame[k] = FRAND;

    RunPerFrameEquations(code);
    UpdateSprites();

    if (m_pState->m_bBlending && m_bPatternBlend) {
    GLCheck("before pattern frame");
        RenderPatternFrame();
    GLCheck("pattern frame");
        DrawUserSprites(4);
        DrawFlash();
        R.Use();
        std::swap(m_vsTex[0], m_vsTex[1]);
        std::swap(m_vsFbo[0], m_vsFbo[1]);
        ReapSprites();
        return;
    }

    // draw motion vectors to VS0 (they are then warped with the rest of the image)
    BindTarget(0);
    R.SetTexture(0);
    DrawMotionVectors();
    DrawUserSprites(0);

    // on first frame, clear OLD VS.
    if (m_nFramesSinceResize == 0) {
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
    }

    // set up to render [from VS0] to VS1.
    BindTarget(1);
    ComputeGridAlphaValues();

    // MilkDrop 3: buffers A..D (after the per-vertex equations, before the warp)
    GLCheck("before buffers");
    RenderBufferPasses(m_pState, m_shaders);
    GLCheck("buffers");
    if (m_pState->m_bBlending) RenderBufferPasses(m_pOldState, m_OldShaders);
    GLCheck("old buffers");
    BindTarget(1);
    R.Use();

    // do the warping for this frame [warp shader]
    if (!m_pState->m_bBlending) {
        // no blend
        if (bNewPresetUsesWarpShader)
            WarpedBlit_Shaders(1, false, false);
        else
            WarpedBlit_NoShaders(1, false, false);
    } else {
        // blending.  (MilkDrop also culls the tiles that are fully transparent in a pass;
        // drawing them changes nothing, so this port draws them all.)
        if (bOldPresetUsesWarpShader && bNewPresetUsesWarpShader) {
            WarpedBlit_Shaders(0, false, false);
            WarpedBlit_Shaders(1, true, false);
        } else if (!bOldPresetUsesWarpShader && bNewPresetUsesWarpShader) {
            WarpedBlit_NoShaders(0, false, false);
            WarpedBlit_Shaders(1, true, false);
        } else if (bOldPresetUsesWarpShader && !bNewPresetUsesWarpShader) {
            WarpedBlit_Shaders(0, false, false);
            WarpedBlit_NoShaders(1, true, false);
        } else {
            // special case - all the blending just happens in the vertex UV's, so just pretend there's no blend.
            WarpedBlit_NoShaders(1, false, false);
        }
    }

    GLCheck("before warp+blur");
    BlurPasses();
    GLCheck("warp+blur");
    BindTarget(1);

    DrawCustomShapes();       // first; better for feedback if the waves draw *over* them
    DrawUserSprites(1);
    DrawCustomWaves();
    DrawUserSprites(2);
    DrawWave(mysound.fWave[0], mysound.fWave[1]);
    DrawSprites();
    DrawUserSprites(3);
    DrawUserSprites(5);

    // MilkDrop 3 "draw into: comp": a copy of the picture the comp reads
    GLCheck("before shapes/waves/canvas");
    PrepareCompCanvas();
    GLCheck("shapes/waves/canvas");

    // show it to the user [composite shader]
    BindTarget(-1);
    if (!m_pState->m_bBlending) {
        // no blend
        if (bNewPresetUsesCompShader)
            ShowToUser_Shaders(1, false, false);
        else
            ShowToUser_NoShaders();
    } else {
        // NOTE: ShowToUser_NoShaders() must always come before ShowToUser_Shaders(),
        //        because it always draws the full quad (it can't do tile culling or alpha blending).
        if (bOldPresetUsesCompShader && bNewPresetUsesCompShader) {
            ShowToUser_Shaders(0, false, false);
            ShowToUser_Shaders(1, true, false);
        } else if (!bOldPresetUsesCompShader && bNewPresetUsesCompShader) {
            ShowToUser_NoShaders();
            ShowToUser_Shaders(1, true, false);
        } else if (bOldPresetUsesCompShader && !bNewPresetUsesCompShader) {
            // THA FUNKY REVERSAL
            ShowToUser_NoShaders();
            ShowToUser_Shaders(0, true, true);
        } else {
            // special case - all the blending just happens in the blended state vars, so just pretend there's no blend.
            ShowToUser_NoShaders();
        }
    }
    m_useCompCanvas = false;
    // MilkDrop 3 "draw into: top": over the finished picture
    R.Use();
    if (HasTargetObjects(m_pState, 6)) DrawTargetObjects(m_pState, 6);
    if (m_pState->m_bBlending && HasTargetObjects(m_pOldState, 6)) DrawTargetObjects(m_pOldState, 6);
    GLCheck("comp/top");
    DrawUserSprites(4);
    DrawFlash();
    R.Use();

    std::swap(m_vsTex[0], m_vsTex[1]);
    std::swap(m_vsFbo[0], m_vsFbo[1]);
    ReapSprites();
}

void Engine::DrawMotionVectors()
{
    if ((float)*m_pState->var_pf_mv_a < 0.001f)
        return;
    int nX = (int)(*m_pState->var_pf_mv_x);
    int nY = (int)(*m_pState->var_pf_mv_y);
    float dx = (float)*m_pState->var_pf_mv_x - nX;
    float dy = (float)*m_pState->var_pf_mv_y - nY;
    if (nX > 64) { nX = 64; dx = 0; }
    if (nY > 48) { nY = 48; dy = 0; }
    if (nX <= 0 || nY <= 0)
        return;

    float dx2 = (float)(*m_pState->var_pf_mv_dx);
    float dy2 = (float)(*m_pState->var_pf_mv_dy);
    float len_mult = (float)*m_pState->var_pf_mv_l;
    if (dx < 0) dx = 0;
    if (dy < 0) dy = 0;
    if (dx > 1) dx = 1;
    if (dy > 1) dy = 1;
    float inv_texsize = 1.0f / (float)m_nTexSizeX;
    float min_len = 1.0f * inv_texsize;

    WFVERTEX v[(64 + 1) * 2];
    memset(v, 0, sizeof(v));
    DWORD col = D3DCOLOR_RGBA_01((float)*m_pState->var_pf_mv_r, (float)*m_pState->var_pf_mv_g,
                                 (float)*m_pState->var_pf_mv_b, (float)*m_pState->var_pf_mv_a);
    for (int x = 0; x < (64 + 1) * 2; x++)
        v[x].Diffuse = col;

    R.SetAlphaBlend(true);
    R.SetBlendFunc(BL_SRCALPHA, BL_INVSRCALPHA);

    for (int y = 0; y < nY; y++) {
        float fy = (y + 0.25f) / (float)(nY + dy + 0.25f - 1.0f);
        fy -= dy2;
        if (fy > 0.0001f && fy < 0.9999f) {
            int n = 0;
            for (int x = 0; x < nX; x++) {
                float fx = (x + 0.25f) / (float)(nX + dx + 0.25f - 1.0f);
                fx += dx2;
                if (fx > 0.0001f && fx < 0.9999f) {
                    float fx2 = fx, fy2 = fy;
                    ReversePropagatePoint(fx, fy, &fx2, &fy2);
                    // enforce minimum trail lengths:
                    float ddx = (fx2 - fx) * len_mult;
                    float ddy = (fy2 - fy) * len_mult;
                    float len = sqrtf(ddx * ddx + ddy * ddy);
                    if (len > min_len) {
                    } else if (len > 0.00000001f) {
                        len = min_len / len;
                        ddx *= len;
                        ddy *= len;
                    } else {
                        ddx = min_len;
                        ddy = min_len;
                    }
                    fx2 = fx + ddx;
                    fy2 = fy + ddy;
                    v[n].x = fx * 2.0f - 1.0f;
                    v[n].y = fy * 2.0f - 1.0f;
                    v[n + 1].x = fx2 * 2.0f - 1.0f;
                    v[n + 1].y = fy2 * 2.0f - 1.0f;
                    n += 2;
                }
            }
            R.Draw(PT_LINELIST, n / 2, v);
        }
    }
    R.SetAlphaBlend(false);
}

bool Engine::ReversePropagatePoint(float fx, float fy, float *fx2, float *fy2)
{
    int y0 = (int)(fy * m_nGridY);
    float dy = fy * m_nGridY - y0;
    int x0 = (int)(fx * m_nGridX);
    float dx = fx * m_nGridX - x0;
    int x1 = x0 + 1;
    int y1 = y0 + 1;
    if (x0 < 0 || y0 < 0 || x1 > m_nGridX || y1 > m_nGridY)
        return false;
    const int W = m_nGridX + 1;
    float tu, tv;
    tu = m_verts[y0 * W + x0].tu * (1 - dx) * (1 - dy);
    tv = m_verts[y0 * W + x0].tv * (1 - dx) * (1 - dy);
    tu += m_verts[y0 * W + x1].tu * (dx) * (1 - dy);
    tv += m_verts[y0 * W + x1].tv * (dx) * (1 - dy);
    tu += m_verts[y1 * W + x0].tu * (1 - dx) * (dy);
    tv += m_verts[y1 * W + x0].tv * (1 - dx) * (dy);
    tu += m_verts[y1 * W + x1].tu * (dx) * (dy);
    tv += m_verts[y1 * W + x1].tv * (dx) * (dy);
    *fx2 = tu;
    *fy2 = 1.0f - tv;
    return true;
}

void Engine::ComputeGridAlphaValues()
{
    float fBlend = m_pState->m_fBlendProgress;
    float t = GetTime();

    // warp stuff
    float fWarpTime = t * m_pState->m_fWarpAnimSpeed;
    float fWarpScaleInv = 1.0f / m_pState->m_fWarpScale.eval(t);
    float f[4];
    f[0] = 11.68f + 4.0f * cosf(fWarpTime * 1.413f + 10);
    f[1] = 8.77f + 3.0f * cosf(fWarpTime * 1.113f + 7);
    f[2] = 10.54f + 3.0f * cosf(fWarpTime * 1.233f + 3);
    f[3] = 11.49f + 4.0f * cosf(fWarpTime * 0.933f + 5);

    // (no half-texel offset on OpenGL)
    const float texel_offset_x = 0.0f, texel_offset_y = 0.0f;

    int num_reps = (m_pState->m_bBlending) ? 2 : 1;
    for (int rep = 0; rep < num_reps; rep++) {
        CState *pState = (rep == 0) ? m_pState : m_pOldState;

        float fZoom = (float)(*pState->var_pf_zoom);
        float fZoomExp = (float)(*pState->var_pf_zoomexp);
        float fRot = (float)(*pState->var_pf_rot);
        float fWarp = (float)(*pState->var_pf_warp);
        float fCX = (float)(*pState->var_pf_cx);
        float fCY = (float)(*pState->var_pf_cy);
        float fDX = (float)(*pState->var_pf_dx);
        float fDY = (float)(*pState->var_pf_dy);
        float fSX = (float)(*pState->var_pf_sx);
        float fSY = (float)(*pState->var_pf_sy);

        int n = 0;
        for (int y = 0; y <= m_nGridY; y++) {
            for (int x = 0; x <= m_nGridX; x++) {
                MYVERTEX &mv = m_verts[n];
                if (pState->m_pp_codehandle) {
                    *pState->var_pv_x = (double)(mv.x * 0.5f * m_fAspectX + 0.5f);
                    *pState->var_pv_y = (double)(mv.y * -0.5f * m_fAspectY + 0.5f);
                    *pState->var_pv_rad = (double)m_vertinfo[n].rad;
                    *pState->var_pv_ang = (double)m_vertinfo[n].ang;
                    *pState->var_pv_zoom = *pState->var_pf_zoom;
                    *pState->var_pv_zoomexp = *pState->var_pf_zoomexp;
                    *pState->var_pv_rot = *pState->var_pf_rot;
                    *pState->var_pv_warp = *pState->var_pf_warp;
                    *pState->var_pv_cx = *pState->var_pf_cx;
                    *pState->var_pv_cy = *pState->var_pf_cy;
                    *pState->var_pv_dx = *pState->var_pf_dx;
                    *pState->var_pv_dy = *pState->var_pf_dy;
                    *pState->var_pv_sx = *pState->var_pf_sx;
                    *pState->var_pv_sy = *pState->var_pf_sy;
                    md3_eel_exec(pState->m_pp_codehandle, MD3_BUDGET_POINT);
                    fZoom = (float)(*pState->var_pv_zoom);
                    fZoomExp = (float)(*pState->var_pv_zoomexp);
                    fRot = (float)(*pState->var_pv_rot);
                    fWarp = (float)(*pState->var_pv_warp);
                    fCX = (float)(*pState->var_pv_cx);
                    fCY = (float)(*pState->var_pv_cy);
                    fDX = (float)(*pState->var_pv_dx);
                    fDY = (float)(*pState->var_pv_dy);
                    fSX = (float)(*pState->var_pv_sx);
                    fSY = (float)(*pState->var_pv_sy);
                }

                float fZoom2 = powf(fZoom, powf(fZoomExp, m_vertinfo[n].rad * 2.0f - 1.0f));

                // initial texcoords, w/built-in zoom factor
                float fZoom2Inv = 1.0f / fZoom2;
                float u = mv.x * m_fAspectX * 0.5f * fZoom2Inv + 0.5f;
                float v = -mv.y * m_fAspectY * 0.5f * fZoom2Inv + 0.5f;

                // stretch on X, Y:
                u = (u - fCX) / fSX + fCX;
                v = (v - fCY) / fSY + fCY;

                // warping:
                u += fWarp * 0.0035f * sinf(fWarpTime * 0.333f + fWarpScaleInv * (mv.x * f[0] - mv.y * f[3]));
                v += fWarp * 0.0035f * cosf(fWarpTime * 0.375f - fWarpScaleInv * (mv.x * f[2] + mv.y * f[1]));
                u += fWarp * 0.0035f * cosf(fWarpTime * 0.753f - fWarpScaleInv * (mv.x * f[1] - mv.y * f[2]));
                v += fWarp * 0.0035f * sinf(fWarpTime * 0.825f + fWarpScaleInv * (mv.x * f[0] + mv.y * f[3]));

                // rotation:
                float u2 = u - fCX;
                float v2 = v - fCY;
                float cos_rot = cosf(fRot);
                float sin_rot = sinf(fRot);
                u = u2 * cos_rot - v2 * sin_rot + fCX;
                v = u2 * sin_rot + v2 * cos_rot + fCY;

                // translation:
                u -= fDX;
                v -= fDY;

                // undo aspect ratio fix:
                u = (u - 0.5f) * m_fInvAspectX + 0.5f;
                v = (v - 0.5f) * m_fInvAspectY + 0.5f;

                u += texel_offset_x;
                v += texel_offset_y;

                if (rep == 0) {
                    mv.tu = u;
                    mv.tv = v;
                    mv.Diffuse = 0xFFFFFFFF;
                } else {
                    float mix2 = m_vertinfo[n].a * fBlend + m_vertinfo[n].c;
                    mix2 = std::max(0.0f, std::min(1.0f, mix2));
                    mv.tu = mv.tu * (mix2) + u * (1 - mix2);
                    mv.tv = mv.tv * (mix2) + v * (1 - mix2);
                    mv.Diffuse = 0x00FFFFFF | (((DWORD)(mix2 * 255)) << 24);
                }
                n++;
            }
        }
    }
}

void Engine::WarpedBlit_NoShaders(int nPass, bool bAlphaBlend, bool bFlipAlpha)
{
    if (m_pState->m_szDesc.empty()) {
        // if no valid preset loaded, clear the target to black, and return
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        return;
    }
    R.SetTexture(m_vsTex[0]);
    R.SetWrap(*m_pState->var_pf_wrap > m_fSnapPoint);
    if (bAlphaBlend) {
        R.SetAlphaBlend(true);
        if (bFlipAlpha) R.SetBlendFunc(BL_INVSRCALPHA, BL_SRCALPHA);
        else R.SetBlendFunc(BL_SRCALPHA, BL_INVSRCALPHA);
    } else {
        R.SetAlphaBlend(false);
    }

    float fDecay = (float)(*m_pState->var_pf_decay);
    DWORD cDecay = D3DCOLOR_RGBA_01(fDecay, fDecay, fDecay, 1);

    size_t nv = m_verts.size();
    for (size_t i = 0; i < nv; i++) {
        MYVERTEX v = m_verts[i];
        v.y *= -1;   // flip sign on Y and factor in the decay color
        v.Diffuse = (cDecay & 0x00FFFFFF) | (v.Diffuse & 0xFF000000);
        m_verts_draw[i] = v;
    }
    R.DrawIndexed(m_verts_draw.data(), (int)nv, m_indices_list.data(), (int)m_indices_list.size());
    R.SetAlphaBlend(false);
}

static int ObjTarget(const CState *st, int t)
{
    if (t >= 1 && t <= 4 && st->m_szBuf[t - 1].empty()) return 0;   // no such buffer: the main picture
    return (t < 0 || t > 6) ? 0 : t;
}

void Engine::DrawCustomShapes(int target, CState *only)
{
    const float PI = 3.1415927f;
    int num_reps = (m_pState->m_bBlending && !only) ? 2 : 1;
    for (int rep = 0; rep < num_reps; rep++) {
        CState *pState = only ? only : (rep == 0) ? m_pState : m_pOldState;
        float alpha_mult = 1;
        if (num_reps == 2)
            alpha_mult = (rep == 0) ? m_pState->m_fBlendProgress : (1 - m_pState->m_fBlendProgress);
        SetupCamera(pState);

        for (int i = 0; i < MAX_CUSTOM_SHAPES; i++) {
            CShape &sh = pState->m_shape[i];
            if (!sh.enabled || ObjTarget(pState, sh.target) != target)
                continue;
            for (int instance = 0; instance < sh.instances; instance++) {
                // 1. execute per-frame code
                LoadCustomShapePerFrameEvallibVars(pState, i, instance);
                if (sh.m_pf_codehandle)
                    md3_eel_exec(sh.m_pf_codehandle, MD3_BUDGET_OBJECT);

                int sides = (int)(*sh.var_pf_sides);
                if (sides < 3) sides = 3;
                if (sides > 500) sides = 500;   // (MilkDrop 3: 3..500; MilkDrop 2: 100)

                R.SetAlphaBlend(true);
                R.SetBlendFunc(BL_SRCALPHA, ((int)(*sh.var_pf_additive) != 0) ? BL_ONE : BL_INVSRCALPHA);

                SPRITEVERTEX v[504];
                WFVERTEX v2[504];
                v[0].x = (float)(*sh.var_pf_x * 2 - 1);
                v[0].y = (float)(*sh.var_pf_y * -2 + 1);
                v[0].z = 0;
                v[0].tu = 0.5f;
                v[0].tv = 0.5f;
                v[0].Diffuse = PackColor(*sh.var_pf_r, *sh.var_pf_g, *sh.var_pf_b, *sh.var_pf_a * alpha_mult);
                v[1].Diffuse = PackColor(*sh.var_pf_r2, *sh.var_pf_g2, *sh.var_pf_b2, *sh.var_pf_a2 * alpha_mult);

                float rad = (float)*sh.var_pf_rad, ang = (float)*sh.var_pf_ang;
                float tex_ang = (float)*sh.var_pf_tex_ang, tex_zoom = (float)*sh.var_pf_tex_zoom;
                for (int j = 1; j < sides + 1; j++) {
                    float tt = (j - 1) / (float)sides;
                    v[j].x = v[0].x + rad * cosf(tt * PI * 2 + ang + PI * 0.25f) * m_fAspectY;  // DON'T TOUCH!
                    v[j].y = v[0].y + rad * sinf(tt * PI * 2 + ang + PI * 0.25f);              // DON'T TOUCH!
                    v[j].z = 0;
                    v[j].tu = 0.5f + 0.5f * cosf(tt * PI * 2 + tex_ang + PI * 0.25f) / tex_zoom * m_fAspectY;
                    v[j].tv = 0.5f + 0.5f * sinf(tt * PI * 2 + tex_ang + PI * 0.25f) / tex_zoom;
                    v[j].Diffuse = v[1].Diffuse;
                }
                v[sides + 1] = v[1];
                if (m_cam.on) {
                    // MilkDrop 3: the shape at depth z, tilted by ang_x / ang_y, through the camera
                    float cx = (float)(*sh.var_pf_x * 2 - 1), cy = (float)(*sh.var_pf_y * 2 - 1), cz = (float)*sh.var_pf_z;
                    float ax = (float)*sh.var_pf_ang_x, ay = (float)*sh.var_pf_ang_y;
                    float cax = cosf(ax), sax = sinf(ax), cay = cosf(ay), say = sinf(ay);
                    bool vis = true;
                    const float v0x = v[0].x, v0y = v[0].y;
                    for (int j = 0; j < sides + 2; j++) {
                        // offset from the centre, y up
                        float ox = v[j].x - v0x;
                        float oy = -(v[j].y - v0y);
                        float y1 = oy * cax, z1 = oy * sax;
                        float x2 = ox * cay + z1 * say, z2 = -ox * say + z1 * cay;
                        float px, py;
                        if (!Project(cx + x2, cy + y1, cz + z2, px, py)) vis = false;
                        v[j].x = px;
                        v[j].y = -py;
                    }
                    if (!vis) continue;
                }

                if ((int)(*sh.var_pf_textured) != 0) {
                    R.SetTexture(m_vsTex[0]);
                    R.Draw(PT_TRIANGLEFAN, sides, v);
                } else {
                    for (int j = 0; j < sides + 2; j++) {
                        v2[j].x = v[j].x;
                        v2[j].y = v[j].y;
                        v2[j].z = v[j].z;
                        v2[j].Diffuse = v[j].Diffuse;
                    }
                    R.Draw(PT_TRIANGLEFAN, sides, v2);
                }

                // DRAW BORDER
                if (*sh.var_pf_border_a > 0) {
                    DWORD bc = PackColor(*sh.var_pf_border_r, *sh.var_pf_border_g, *sh.var_pf_border_b,
                                         *sh.var_pf_border_a * alpha_mult);
                    for (int j = 0; j < sides + 2; j++) {
                        v2[j].x = v[j].x;
                        v2[j].y = v[j].y;
                        v2[j].z = v[j].z;
                        v2[j].Diffuse = bc;
                    }
                    int its = ((int)(*sh.var_pf_thick) != 0) ? 4 : 1;
                    float x_inc = 2.0f / (float)m_nTexSizeX;
                    float y_inc = 2.0f / (float)m_nTexSizeY;
                    for (int it = 0; it < its; it++) {
                        switch (it) {
                        case 0: break;
                        case 1: for (int j = 0; j < sides + 2; j++) v2[j].x += x_inc; break;
                        case 2: for (int j = 0; j < sides + 2; j++) v2[j].y += y_inc; break;
                        case 3: for (int j = 0; j < sides + 2; j++) v2[j].x -= x_inc; break;
                        }
                        R.Draw(PT_LINESTRIP, sides, &v2[1]);
                    }
                }
            }
        }
    }
    R.SetAlphaBlend(false);
    R.SetBlendFunc(BL_SRCALPHA, BL_INVSRCALPHA);
}

void Engine::LoadCustomShapePerFrameEvallibVars(CState *pState, int i, int instance)
{
    CShape &s = pState->m_shape[i];
    float t = GetTime();
    float span = m_fNextPresetTime - m_fPresetStartTime;
    *s.var_pf_time = PresetTime(pState);
    *s.var_pf_frame = (double)GetFrame();
    *s.var_pf_fps = (double)GetFps();
    *s.var_pf_progress = (span > 0.001f) ? (t - m_fPresetStartTime) / span : 0.0;
    *s.var_pf_bass = (double)mysound.imm_rel[0];
    *s.var_pf_mid = (double)mysound.imm_rel[1];
    *s.var_pf_treb = (double)mysound.imm_rel[2];
    *s.var_pf_bass_att = (double)mysound.avg_rel[0];
    *s.var_pf_mid_att = (double)mysound.avg_rel[1];
    *s.var_pf_treb_att = (double)mysound.avg_rel[2];
    for (int vi = 0; vi < NUM_Q_VAR; vi++)
        *s.var_pf_q[vi] = *pState->var_pf_q[vi];
    for (int vi = 0; vi < NUM_T_VAR; vi++)
        *s.var_pf_t[vi] = s.t_values_after_init_code[vi];
    *s.var_pf_x = s.x;
    *s.var_pf_y = s.y;
    *s.var_pf_rad = s.rad;
    *s.var_pf_ang = s.ang;
    *s.var_pf_tex_zoom = s.tex_zoom;
    *s.var_pf_tex_ang = s.tex_ang;
    *s.var_pf_sides = s.sides;
    *s.var_pf_additive = s.additive;
    *s.var_pf_textured = s.textured;
    *s.var_pf_instances = s.instances;
    *s.var_pf_instance = instance;
    *s.var_pf_thick = s.thickOutline;
    *s.var_pf_r = s.r;
    *s.var_pf_g = s.g;
    *s.var_pf_b = s.b;
    *s.var_pf_a = s.a;
    *s.var_pf_r2 = s.r2;
    *s.var_pf_g2 = s.g2;
    *s.var_pf_b2 = s.b2;
    *s.var_pf_a2 = s.a2;
    *s.var_pf_border_r = s.border_r;
    *s.var_pf_border_g = s.border_g;
    *s.var_pf_border_b = s.border_b;
    *s.var_pf_border_a = s.border_a;
    *s.var_pf_z = 0;
    *s.var_pf_ang_x = 0;
    *s.var_pf_ang_y = 0;
    LoadExtra(s.var_pf_extra);
}

void Engine::LoadCustomWavePerFrameEvallibVars(CState *pState, int i)
{
    CWave &w = pState->m_wave[i];
    float t = GetTime();
    float span = m_fNextPresetTime - m_fPresetStartTime;
    *w.var_pf_time = PresetTime(pState);
    *w.var_pf_frame = (double)GetFrame();
    *w.var_pf_fps = (double)GetFps();
    *w.var_pf_progress = (span > 0.001f) ? (t - m_fPresetStartTime) / span : 0.0;
    *w.var_pf_bass = (double)mysound.imm_rel[0];
    *w.var_pf_mid = (double)mysound.imm_rel[1];
    *w.var_pf_treb = (double)mysound.imm_rel[2];
    *w.var_pf_bass_att = (double)mysound.avg_rel[0];
    *w.var_pf_mid_att = (double)mysound.avg_rel[1];
    *w.var_pf_treb_att = (double)mysound.avg_rel[2];
    for (int vi = 0; vi < NUM_Q_VAR; vi++)
        *w.var_pf_q[vi] = *pState->var_pf_q[vi];
    for (int vi = 0; vi < NUM_T_VAR; vi++)
        *w.var_pf_t[vi] = w.t_values_after_init_code[vi];
    *w.var_pf_r = w.r;
    *w.var_pf_g = w.g;
    *w.var_pf_b = w.b;
    *w.var_pf_a = w.a;
    *w.var_pf_samples = w.samples;
    *w.var_pf_thickness = w.thickness;
    LoadExtra(w.var_pf_extra);
}

// does a better-than-linear smooth on a wave.  Roughly doubles the # of points.
static int SmoothWave(WFVERTEX *vi, int nVertsIn, WFVERTEX *vo)
{
    const float c1 = -0.15f, c2 = 1.15f, c3 = 1.15f, c4 = -0.15f;
    const float inv_sum = 1.0f / (c1 + c2 + c3 + c4);
    int j = 0;
    int i_below = 0;
    int i_above;
    int i_above2 = 1;
    if (nVertsIn <= 0) return 0;
    for (int i = 0; i < nVertsIn - 1; i++) {
        i_above = i_above2;
        i_above2 = std::min(nVertsIn - 1, i + 2);
        vo[j] = vi[i];
        vo[j + 1].x = (c1 * vi[i_below].x + c2 * vi[i].x + c3 * vi[i_above].x + c4 * vi[i_above2].x) * inv_sum;
        vo[j + 1].y = (c1 * vi[i_below].y + c2 * vi[i].y + c3 * vi[i_above].y + c4 * vi[i_above2].y) * inv_sum;
        vo[j + 1].z = 0;
        vo[j + 1].Diffuse = vi[i].Diffuse;
        i_below = i;
        j += 2;
    }
    vo[j++] = vi[nVertsIn - 1];
    return j;
}

void Engine::DrawCustomWaves(int target, CState *only)
{
    R.SetTexture(0);
    int num_reps = (m_pState->m_bBlending && !only) ? 2 : 1;
    for (int rep = 0; rep < num_reps; rep++) {
        CState *pState = only ? only : (rep == 0) ? m_pState : m_pOldState;
        float alpha_mult = 1;
        if (num_reps == 2)
            alpha_mult = (rep == 0) ? m_pState->m_fBlendProgress : (1 - m_pState->m_fBlendProgress);
        SetupCamera(pState);

        for (int i = 0; i < MAX_CUSTOM_WAVES; i++) {
            CWave &w = pState->m_wave[i];
            if (!w.enabled || ObjTarget(pState, w.target) != target)
                continue;
            int max_samples = w.bSpectrum ? 512 : NUM_WAVEFORM_SAMPLES;

            // 1. execute per-frame code
            LoadCustomWavePerFrameEvallibVars(pState, i);
            *w.var_pp_time = *w.var_pf_time;
            *w.var_pp_fps = *w.var_pf_fps;
            *w.var_pp_frame = *w.var_pf_frame;
            *w.var_pp_progress = *w.var_pf_progress;
            *w.var_pp_bass = *w.var_pf_bass;
            *w.var_pp_mid = *w.var_pf_mid;
            *w.var_pp_treb = *w.var_pf_treb;
            *w.var_pp_bass_att = *w.var_pf_bass_att;
            *w.var_pp_mid_att = *w.var_pf_mid_att;
            *w.var_pp_treb_att = *w.var_pf_treb_att;
            if (w.m_pf_codehandle)
                md3_eel_exec(w.m_pf_codehandle, MD3_BUDGET_OBJECT);
            for (int vi = 0; vi < NUM_Q_VAR; vi++)
                *w.var_pp_q[vi] = *w.var_pf_q[vi];
            for (int vi = 0; vi < NUM_T_VAR; vi++)
                *w.var_pp_t[vi] = *w.var_pf_t[vi];
            LoadExtra(w.var_pp_extra);
            const double waveThick = *w.var_pf_thickness;

            int nSamples = (int)*w.var_pf_samples;
            nSamples = std::min(512, nSamples);
            if (!((nSamples >= 2) || (w.bUseDots && nSamples >= 1)))
                continue;

            float tempdata[2][512];
            float mult = ((w.bSpectrum) ? 0.15f : 0.004f) * w.scaling * pState->m_fWaveScale.eval(-1);
            float *pdata1 = (w.bSpectrum) ? m_sound.fSpectrum[0] : m_sound.fWaveform[0];
            float *pdata2 = (w.bSpectrum) ? m_sound.fSpectrum[1] : m_sound.fWaveform[1];
            int limit = (w.bSpectrum) ? NUM_FREQUENCIES - 1 : 575;
            auto at = [limit](float *p, int k) { return p[std::max(0, std::min(limit, k))]; };

            int j0 = (w.bSpectrum) ? 0 : (max_samples - nSamples) / 2 - w.sep / 2;
            int j1 = (w.bSpectrum) ? 0 : (max_samples - nSamples) / 2 + w.sep / 2;
            float t = (w.bSpectrum) ? (max_samples - w.sep) / (float)nSamples : 1;
            float mix1 = powf(w.smoothing * 0.98f, 0.5f);
            float mix2 = 1 - mix1;
            tempdata[0][0] = at(pdata1, j0);
            tempdata[1][0] = at(pdata2, j1);
            for (int j = 1; j < nSamples; j++) {
                tempdata[0][j] = at(pdata1, (int)(j * t) + j0) * mix2 + tempdata[0][j - 1] * mix1;
                tempdata[1][j] = at(pdata2, (int)(j * t) + j1) * mix2 + tempdata[1][j - 1] * mix1;
            }
            for (int j = nSamples - 2; j >= 0; j--) {
                tempdata[0][j] = tempdata[0][j] * mix2 + tempdata[0][j + 1] * mix1;
                tempdata[1][j] = tempdata[1][j] * mix2 + tempdata[1][j + 1] * mix1;
            }
            for (int j = 0; j < nSamples; j++) {
                tempdata[0][j] *= mult;
                tempdata[1][j] *= mult;
            }

            // 2. for each point, execute per-point code
            WFVERTEX v[1024];
            float thick[1024];
            bool anyThick = false;
            float j_mult = (nSamples > 1) ? 1.0f / (float)(nSamples - 1) : 0.0f;
            for (int j = 0; j < nSamples; j++) {
                float tt = j * j_mult;
                float value1 = tempdata[0][j];
                float value2 = tempdata[1][j];
                *w.var_pp_sample = tt;
                *w.var_pp_value1 = value1;
                *w.var_pp_value2 = value2;
                *w.var_pp_x = 0.5f + value1;
                *w.var_pp_y = 0.5f + value2;
                *w.var_pp_r = *w.var_pf_r;
                *w.var_pp_g = *w.var_pf_g;
                *w.var_pp_b = *w.var_pf_b;
                *w.var_pp_a = *w.var_pf_a;
                *w.var_pp_z = 0;
                *w.var_pp_thickness = waveThick;
                if (w.m_pp_codehandle)
                    md3_eel_exec(w.m_pp_codehandle, MD3_BUDGET_POINT);
                double a = *w.var_pp_a * alpha_mult;
                if (m_cam.on) {
                    float px, py;
                    if (!Project((float)(*w.var_pp_x * 2 - 1), (float)(*w.var_pp_y * 2 - 1), (float)*w.var_pp_z, px, py)) a = 0;
                    v[j].x = px * m_fInvAspectX;
                    v[j].y = -py * m_fInvAspectY;
                } else {
                    v[j].x = (float)(*w.var_pp_x * 2 - 1) * m_fInvAspectX;
                    v[j].y = (float)(*w.var_pp_y * -2 + 1) * m_fInvAspectY;
                }
                v[j].z = 0;
                v[j].Diffuse = PackColor(*w.var_pp_r, *w.var_pp_g, *w.var_pp_b, a);
                thick[j] = (float)std::max(0.0, std::min(50.0, *w.var_pp_thickness));
                if (thick[j] > 0) anyThick = true;
            }
            if (anyThick) {
                // MilkDrop 3: smooth lines (or dots) of 'thickness' pixels
                R.SetAlphaBlend(true);
                R.SetBlendFunc(BL_SRCALPHA, w.bAdditive ? BL_ONE : BL_INVSRCALPHA);
                if (!w.bUseDots && nSamples > 2) {
                    // the classic 2x smoothing, with the thickness carried along
                    WFVERTEX vs[2048];
                    float ts[2048];
                    int ns = SmoothWave(v, nSamples, vs);
                    for (int k = 0; k < ns; k++) ts[k] = thick[std::min(nSamples - 1, k / 2)];
                    DrawSmoothLines(vs, ts, ns, false, false);
                } else {
                    DrawSmoothLines(v, thick, nSamples, w.bUseDots != 0, false);
                }
                continue;
            }

            // 3. smooth it
            WFVERTEX v2[2048];
            WFVERTEX *pVerts = v;
            if (!w.bUseDots) {
                nSamples = SmoothWave(v, nSamples, v2);
                pVerts = v2;
            }

            // 4. draw it
            R.SetAlphaBlend(true);
            R.SetBlendFunc(BL_SRCALPHA, w.bAdditive ? BL_ONE : BL_INVSRCALPHA);
            float ptsize = (float)((m_nTexSizeX >= 1024) ? 2 : 1) + (w.bDrawThick ? 1 : 0);
            if (w.bUseDots)
                R.SetPointSize(ptsize);
            int its = (w.bDrawThick && !w.bUseDots) ? 4 : 1;
            float x_inc = 2.0f / (float)m_nTexSizeX;
            float y_inc = 2.0f / (float)m_nTexSizeY;
            for (int it = 0; it < its; it++) {
                switch (it) {
                case 0: break;
                case 1: for (int j = 0; j < nSamples; j++) pVerts[j].x += x_inc; break;
                case 2: for (int j = 0; j < nSamples; j++) pVerts[j].y += y_inc; break;
                case 3: for (int j = 0; j < nSamples; j++) pVerts[j].x -= x_inc; break;
                }
                R.Draw(w.bUseDots ? PT_POINTLIST : PT_LINESTRIP, nSamples - (w.bUseDots ? 0 : 1), pVerts);
            }
            R.SetPointSize(1.0f);
        }
    }
    R.SetAlphaBlend(false);
    R.SetBlendFunc(BL_SRCALPHA, BL_INVSRCALPHA);
}

void Engine::DrawWave(float *fL, float *fR, int target)
{
    if (ObjTarget(m_pState, m_pState->m_nWaveTarget) != target) return;
    R.SetTexture(0);
    WFVERTEX v1[576 + 1], v2[576 + 1];

    R.SetAlphaBlend(true);
    R.SetBlendFunc(BL_SRCALPHA, (*m_pState->var_pf_wave_additive) ? BL_ONE : BL_INVSRCALPHA);

    float cr = (float)(*m_pState->var_pf_wave_r);
    float cg = (float)(*m_pState->var_pf_wave_g);
    float cb = (float)(*m_pState->var_pf_wave_b);
    float cx = (float)(*m_pState->var_pf_wave_x);
    float cy = (float)(*m_pState->var_pf_wave_y); // note: it was backwards (top==1) in the original milkdrop
    float fWaveParam = (float)(*m_pState->var_pf_wave_mystery);

    cr = std::max(0.0f, std::min(1.0f, cr));
    cg = std::max(0.0f, std::min(1.0f, cg));
    cb = std::max(0.0f, std::min(1.0f, cb));

    // maximize color:
    if (*m_pState->var_pf_wave_brighten) {
        float fMaximizeWaveColorAmount = 1.0f;
        float mx = cr;
        if (mx < cg) mx = cg;
        if (mx < cb) mx = cb;
        if (mx > 0.01f) {
            cr = cr / mx * fMaximizeWaveColorAmount + cr * (1.0f - fMaximizeWaveColorAmount);
            cg = cg / mx * fMaximizeWaveColorAmount + cg * (1.0f - fMaximizeWaveColorAmount);
            cb = cb / mx * fMaximizeWaveColorAmount + cb * (1.0f - fMaximizeWaveColorAmount);
        }
    }

    float fWavePosX = cx * 2.0f - 1.0f;
    float fWavePosY = cy * 2.0f - 1.0f;
    float treble_rel = mysound.imm[2];
    float t = GetTime();

    int sample_offset = 0;
    int new_wavemode = (int)(*m_pState->var_pf_wave_mode) % NUM_WAVES;
    if (new_wavemode < 0) new_wavemode += NUM_WAVES;

    int its = (m_pState->m_bBlending && (new_wavemode != m_pState->m_nOldWaveMode)) ? 2 : 1;
    int nVerts1 = 0, nVerts2 = 0;
    int nBreak1 = -1, nBreak2 = -1;
    float alpha1 = 0, alpha2 = 0;

    auto modAlpha = [&](float alpha) {
        if (m_pState->m_bModWaveAlphaByVolume)
            alpha *= ((mysound.imm_rel[0] + mysound.imm_rel[1] + mysound.imm_rel[2]) * 0.333f -
                      m_pState->m_fModWaveAlphaStart.eval(t)) /
                     (m_pState->m_fModWaveAlphaEnd.eval(t) - m_pState->m_fModWaveAlphaStart.eval(t));
        if (alpha < 0) alpha = 0;
        if (alpha > 1) alpha = 1;
        return alpha;
    };

    for (int it = 0; it < its; it++) {
        int wave = (it == 0) ? new_wavemode : m_pState->m_nOldWaveMode;
        if (wave < 0 || wave >= NUM_WAVES) wave = 0;
        int nVerts = NUM_WAVEFORM_SAMPLES;   // allowed to peek ahead 64
        int nBreak = -1;

        float fWaveParam2 = fWaveParam;
        if ((wave == 0 || wave == 1 || wave == 4) && (fWaveParam2 < -1 || fWaveParam2 > 1)) {
            fWaveParam2 = fWaveParam2 * 0.5f + 0.5f;
            fWaveParam2 -= floorf(fWaveParam2);
            fWaveParam2 = fabsf(fWaveParam2);
            fWaveParam2 = fWaveParam2 * 2 - 1;
        }

        WFVERTEX *v = (it == 0) ? v1 : v2;
        memset(v, 0, sizeof(WFVERTEX) * (576 + 1));

        float alpha = (float)(*m_pState->var_pf_wave_a);
        int bucket = TexSizeBucket();

        switch (wave) {
        case 0: {   // circular wave
            nVerts /= 2;
            sample_offset = (NUM_WAVEFORM_SAMPLES - nVerts) / 2;
            alpha = modAlpha(alpha);
            float inv_nverts_minus_one = 1.0f / (float)(nVerts - 1);
            for (int i = 0; i < nVerts; i++) {
                float rad = 0.5f + 0.4f * fR[i + sample_offset] + fWaveParam2;
                float ang = (i) * inv_nverts_minus_one * 6.28f + t * 0.2f;
                if (i < nVerts / 10) {
                    float mix = i / (nVerts * 0.1f);
                    mix = 0.5f - 0.5f * cosf(mix * 3.1416f);
                    float rad_2 = 0.5f + 0.4f * fR[i + nVerts + sample_offset] + fWaveParam2;
                    rad = rad_2 * (1.0f - mix) + rad * (mix);
                }
                v[i].x = rad * cosf(ang) * m_fAspectY + fWavePosX;
                v[i].y = rad * sinf(ang) * m_fAspectX + fWavePosY;
            }
            // dupe last vertex to connect the lines; skip if blending
            if (!m_pState->m_bBlending) {
                nVerts++;
                v[nVerts - 1] = v[0];
            }
            break;
        }
        case 1:     // x-y osc. that goes around in a spiral, in time
            alpha *= 1.25f;
            alpha = modAlpha(alpha);
            nVerts /= 2;
            for (int i = 0; i < nVerts; i++) {
                float rad = 0.53f + 0.43f * fR[i] + fWaveParam2;
                float ang = fL[i + 32] * 1.57f + t * 2.3f;
                v[i].x = rad * cosf(ang) * m_fAspectY + fWavePosX;
                v[i].y = rad * sinf(ang) * m_fAspectX + fWavePosY;
            }
            break;
        case 2:     // centered spiro (alpha constant)
            switch (bucket) {
            case 256: alpha *= 0.07f; break;
            case 512: alpha *= 0.09f; break;
            case 1024: alpha *= 0.11f; break;
            case 2048: alpha *= 0.13f; break;
            }
            alpha = modAlpha(alpha);
            for (int i = 0; i < nVerts; i++) {
                v[i].x = fR[i] * m_fAspectY + fWavePosX;
                v[i].y = fL[i + 32] * m_fAspectX + fWavePosY;
            }
            break;
        case 3:     // centered spiro (alpha tied to volume)
            switch (bucket) {
            case 256: alpha = 0.075f; break;
            case 512: alpha = 0.150f; break;
            case 1024: alpha = 0.220f; break;
            case 2048: alpha = 0.330f; break;
            }
            alpha *= 1.3f;
            alpha *= powf(treble_rel, 2.0f);
            alpha = modAlpha(alpha);
            for (int i = 0; i < nVerts; i++) {
                v[i].x = fR[i] * m_fAspectY + fWavePosX;
                v[i].y = fL[i + 32] * m_fAspectX + fWavePosY;
            }
            break;
        case 4: {   // horizontal "script", left channel
            if (nVerts > m_nTexSizeX / 3)
                nVerts = m_nTexSizeX / 3;
            sample_offset = (NUM_WAVEFORM_SAMPLES - nVerts) / 2;
            alpha = modAlpha(alpha);
            float w1 = 0.45f + 0.5f * (fWaveParam2 * 0.5f + 0.5f);   // 0.1 - 0.9
            float w2 = 1.0f - w1;
            float inv_nverts = 1.0f / (float)(nVerts);
            for (int i = 0; i < nVerts; i++) {
                v[i].x = -1.0f + 2.0f * (i * inv_nverts) + fWavePosX;
                v[i].y = fL[i + sample_offset] * 0.47f + fWavePosY;
                v[i].x += fR[i + 25 + sample_offset] * 0.44f;
                // momentum
                if (i > 1) {
                    v[i].x = v[i].x * w2 + w1 * (v[i - 1].x * 2.0f - v[i - 2].x);
                    v[i].y = v[i].y * w2 + w1 * (v[i - 1].y * 2.0f - v[i - 2].y);
                }
            }
            break;
        }
        case 5: {   // weird explosive complex # thingy
            switch (bucket) {
            case 256: alpha *= 0.07f; break;
            case 512: alpha *= 0.09f; break;
            case 1024: alpha *= 0.11f; break;
            case 2048: alpha *= 0.13f; break;
            }
            alpha = modAlpha(alpha);
            float cos_rot = cosf(t * 0.3f);
            float sin_rot = sinf(t * 0.3f);
            for (int i = 0; i < nVerts; i++) {
                float x0 = (fR[i] * fL[i + 32] + fL[i] * fR[i + 32]);
                float y0 = (fR[i] * fR[i] - fL[i + 32] * fL[i + 32]);
                v[i].x = (x0 * cos_rot - y0 * sin_rot) * m_fAspectY + fWavePosX;
                v[i].y = (x0 * sin_rot + y0 * cos_rot) * m_fAspectX + fWavePosY;
            }
            break;
        }
        case 6:
        case 7: {
            // 6: angle-adjustable left channel, with temporal wave alignment;
            // 7: same, except there are two channels shown, and fWavePosY determines separation.
            nVerts /= 2;
            if (nVerts > m_nTexSizeX / 3)
                nVerts = m_nTexSizeX / 3;
            sample_offset = (NUM_WAVEFORM_SAMPLES - nVerts) / 2;
            alpha = modAlpha(alpha);
            float ang = 1.57f * fWaveParam2;   // from -PI/2 to PI/2
            float dx = cosf(ang);
            float dy = sinf(ang);
            float edge_x[2], edge_y[2];
            edge_x[0] = fWavePosX * cosf(ang + 1.57f) - dx * 3.0f;
            edge_y[0] = fWavePosX * sinf(ang + 1.57f) - dy * 3.0f;
            edge_x[1] = fWavePosX * cosf(ang + 1.57f) + dx * 3.0f;
            edge_y[1] = fWavePosX * sinf(ang + 1.57f) + dy * 3.0f;
            for (int i = 0; i < 2; i++) {   // clip the points against 4 edges of screen (lenient: +/-1.1)
                for (int j = 0; j < 4; j++) {
                    float tt = 0;
                    bool bClip = false;
                    switch (j) {
                    case 0: if (edge_x[i] > 1.1f) { tt = (1.1f - edge_x[1 - i]) / (edge_x[i] - edge_x[1 - i]); bClip = true; } break;
                    case 1: if (edge_x[i] < -1.1f) { tt = (-1.1f - edge_x[1 - i]) / (edge_x[i] - edge_x[1 - i]); bClip = true; } break;
                    case 2: if (edge_y[i] > 1.1f) { tt = (1.1f - edge_y[1 - i]) / (edge_y[i] - edge_y[1 - i]); bClip = true; } break;
                    case 3: if (edge_y[i] < -1.1f) { tt = (-1.1f - edge_y[1 - i]) / (edge_y[i] - edge_y[1 - i]); bClip = true; } break;
                    }
                    if (bClip) {
                        float ddx = edge_x[i] - edge_x[1 - i];
                        float ddy = edge_y[i] - edge_y[1 - i];
                        edge_x[i] = edge_x[1 - i] + ddx * tt;
                        edge_y[i] = edge_y[1 - i] + ddy * tt;
                    }
                }
            }
            dx = (edge_x[1] - edge_x[0]) / (float)nVerts;
            dy = (edge_y[1] - edge_y[0]) / (float)nVerts;
            float ang2 = atan2f(dy, dx);
            float perp_dx = cosf(ang2 + 1.57f);
            float perp_dy = sinf(ang2 + 1.57f);
            if (wave == 6) {
                for (int i = 0; i < nVerts; i++) {
                    v[i].x = edge_x[0] + dx * i + perp_dx * 0.25f * fL[i + sample_offset];
                    v[i].y = edge_y[0] + dy * i + perp_dy * 0.25f * fL[i + sample_offset];
                }
            } else {
                float sep = powf(fWavePosY * 0.5f + 0.5f, 2.0f);
                for (int i = 0; i < nVerts; i++) {
                    v[i].x = edge_x[0] + dx * i + perp_dx * (0.25f * fL[i + sample_offset] + sep);
                    v[i].y = edge_y[0] + dy * i + perp_dy * (0.25f * fL[i + sample_offset] + sep);
                }
                for (int i = 0; i < nVerts; i++) {
                    v[i + nVerts].x = edge_x[0] + dx * i + perp_dx * (0.25f * fR[i + sample_offset] - sep);
                    v[i + nVerts].y = edge_y[0] + dy * i + perp_dy * (0.25f * fR[i + sample_offset] - sep);
                }
                nBreak = nVerts;
                nVerts *= 2;
            }
            break;
        }
        }

        if (it == 0) {
            nVerts1 = nVerts;
            nBreak1 = nBreak;
            alpha1 = alpha;
        } else {
            nVerts2 = nVerts;
            nBreak2 = nBreak;
            alpha2 = alpha;
        }
    }

    float mix = CosineInterp(m_pState->m_fBlendProgress);
    float mix2 = 1.0f - mix;

    // blend 2 waveforms
    if (nVerts2 > 0) {
        float m = (nVerts2 - 1) / (float)nVerts1;
        float x, y;
        for (int i = 0; i < nVerts1; i++) {
            float fIdx = i * m;
            int nIdx = (int)fIdx;
            float tt = fIdx - nIdx;
            if (nIdx == nBreak2 - 1) {
                x = v2[nIdx].x;
                y = v2[nIdx].y;
                nBreak1 = i + 1;
            } else {
                x = v2[nIdx].x * (1 - tt) + v2[nIdx + 1].x * (tt);
                y = v2[nIdx].y * (1 - tt) + v2[nIdx + 1].y * (tt);
            }
            v1[i].x = v1[i].x * (mix) + x * (mix2);
            v1[i].y = v1[i].y * (mix) + y * (mix2);
        }
        alpha1 = alpha1 * (mix) + alpha2 * (1.0f - mix);
    }

    // apply color & alpha; ALSO reverse all y values, to stay consistent with the pre-VMS milkdrop
    DWORD col = D3DCOLOR_RGBA_01(cr, cg, cb, alpha1);
    for (int i = 0; i < nVerts1; i++) {
        v1[i].Diffuse = col;
        v1[i].y = -v1[i].y;
    }

    // don't draw wave if (possibly blended) alpha is less than zero.
    if (alpha1 >= 0.004f && nVerts1 > 1) {
        // TESSELLATE - smooth the wave, one time.
        WFVERTEX vTess[(576 + 3) * 2];
        WFVERTEX *pVerts = vTess;
        if (nBreak1 == -1) {
            nVerts1 = SmoothWave(v1, nVerts1, vTess);
        } else {
            int oldBreak = nBreak1;
            nBreak1 = SmoothWave(v1, nBreak1, vTess);
            nVerts1 = SmoothWave(&v1[oldBreak], nVerts1 - oldBreak, &vTess[nBreak1]) + nBreak1;
        }

        float thk = (float)std::max(0.0, std::min(50.0, *m_pState->var_pf_wave_thickness));
        if (thk > 0) {
            // MilkDrop 3: smooth line of wave_thickness pixels
            std::vector<float> th((size_t)nVerts1, thk);
            bool dots = *m_pState->var_pf_wave_usedots != 0;
            if (nBreak1 == -1) {
                DrawSmoothLines(pVerts, th.data(), nVerts1, dots, false);
            } else {
                DrawSmoothLines(pVerts, th.data(), nBreak1, dots, false);
                DrawSmoothLines(&pVerts[nBreak1], th.data(), nVerts1 - nBreak1, dots, false);
            }
            R.SetAlphaBlend(false);
            return;
        }
        float x_inc = 2.0f / (float)m_nTexSizeX;
        float y_inc = 2.0f / (float)m_nTexSizeY;
        int drawing_its = ((*m_pState->var_pf_wave_thick || *m_pState->var_pf_wave_usedots) && (m_nTexSizeX >= 512)) ? 4 : 1;
        for (int it = 0; it < drawing_its; it++) {
            switch (it) {
            case 0: break;
            case 1: for (int j = 0; j < nVerts1; j++) pVerts[j].x += x_inc; break;
            case 2: for (int j = 0; j < nVerts1; j++) pVerts[j].y += y_inc; break;
            case 3: for (int j = 0; j < nVerts1; j++) pVerts[j].x -= x_inc; break;
            }
            if (nBreak1 == -1) {
                if (*m_pState->var_pf_wave_usedots)
                    R.Draw(PT_POINTLIST, nVerts1, pVerts);
                else
                    R.Draw(PT_LINESTRIP, nVerts1 - 1, pVerts);
            } else {
                if (*m_pState->var_pf_wave_usedots) {
                    R.Draw(PT_POINTLIST, nBreak1, pVerts);
                    R.Draw(PT_POINTLIST, nVerts1 - nBreak1, &pVerts[nBreak1]);
                } else {
                    R.Draw(PT_LINESTRIP, nBreak1 - 1, pVerts);
                    R.Draw(PT_LINESTRIP, nVerts1 - nBreak1 - 1, &pVerts[nBreak1]);
                }
            }
        }
    }
    R.SetAlphaBlend(false);
}

void Engine::DrawSprites()
{
    // (user sprites are a phase-3 feature; this draws darken-center and the borders)
    R.SetTexture(0);
    if (*m_pState->var_pf_darken_center) {
        R.SetAlphaBlend(true);
        R.SetBlendFunc(BL_SRCALPHA, BL_INVSRCALPHA);
        WFVERTEX v3[6];
        memset(v3, 0, sizeof(v3));
        v3[0].Diffuse = D3DCOLOR_RGBA_01(0, 0, 0, 3.0f / 32.0f);
        v3[1].Diffuse = D3DCOLOR_RGBA_01(0, 0, 0, 0.0f / 32.0f);
        for (int i = 2; i < 6; i++) v3[i].Diffuse = v3[1].Diffuse;
        float fHalfSize = 0.05f;
        v3[0].x = 0.0f;
        v3[1].x = 0.0f - fHalfSize * m_fAspectY;
        v3[2].x = 0.0f;
        v3[3].x = 0.0f + fHalfSize * m_fAspectY;
        v3[4].x = 0.0f;
        v3[5].x = v3[1].x;
        v3[0].y = 0.0f;
        v3[1].y = 0.0f;
        v3[2].y = 0.0f - fHalfSize;
        v3[3].y = 0.0f;
        v3[4].y = 0.0f + fHalfSize;
        v3[5].y = v3[1].y;
        R.Draw(PT_TRIANGLEFAN, 4, v3);
        R.SetAlphaBlend(false);
    }

    // do borders
    float fOuterBorderSize = (float)*m_pState->var_pf_ob_size;
    float fInnerBorderSize = (float)*m_pState->var_pf_ib_size;
    R.SetAlphaBlend(true);
    R.SetBlendFunc(BL_SRCALPHA, BL_INVSRCALPHA);
    for (int it = 0; it < 2; it++) {
        WFVERTEX v3[4];
        memset(v3, 0, sizeof(v3));
        float r = (it == 0) ? (float)*m_pState->var_pf_ob_r : (float)*m_pState->var_pf_ib_r;
        float g = (it == 0) ? (float)*m_pState->var_pf_ob_g : (float)*m_pState->var_pf_ib_g;
        float b = (it == 0) ? (float)*m_pState->var_pf_ob_b : (float)*m_pState->var_pf_ib_b;
        float a = (it == 0) ? (float)*m_pState->var_pf_ob_a : (float)*m_pState->var_pf_ib_a;
        if (a > 0.001f) {
            v3[0].Diffuse = D3DCOLOR_RGBA_01(r, g, b, a);
            v3[1].Diffuse = v3[2].Diffuse = v3[3].Diffuse = v3[0].Diffuse;
            float fInnerRad = (it == 0) ? 1.0f - fOuterBorderSize : 1.0f - fOuterBorderSize - fInnerBorderSize;
            float fOuterRad = (it == 0) ? 1.0f : 1.0f - fOuterBorderSize;
            v3[0].x = fInnerRad;
            v3[1].x = fOuterRad;
            v3[2].x = fOuterRad;
            v3[3].x = fInnerRad;
            v3[0].y = fInnerRad;
            v3[1].y = fOuterRad;
            v3[2].y = -fOuterRad;
            v3[3].y = -fInnerRad;
            for (int rot = 0; rot < 4; rot++) {
                R.Draw(PT_TRIANGLEFAN, 2, v3);
                // rotate by 90 degrees
                for (int vv = 0; vv < 4; vv++) {
                    float tt = 1.570796327f;
                    float x = v3[vv].x;
                    float y = v3[vv].y;
                    v3[vv].x = x * cosf(tt) - y * sinf(tt);
                    v3[vv].y = x * sinf(tt) + y * cosf(tt);
                }
            }
        }
    }
    R.SetAlphaBlend(false);
}

void Engine::ShowToUser_NoShaders()
{
    R.SetTexture(m_vsTex[1]);
    float fZoom = 1.0f;
    float t = GetTime();
    SPRITEVERTEX v3[4];
    memset(v3, 0, sizeof(v3));

    // extend the poly we draw by 1 pixel around the viewable image area
    float fOnePlusInvWidth = 1.0f + 1.0f / (float)GetWidth();
    float fOnePlusInvHeight = 1.0f + 1.0f / (float)GetHeight();
    v3[0].x = -fOnePlusInvWidth;
    v3[1].x = fOnePlusInvWidth;
    v3[2].x = -fOnePlusInvWidth;
    v3[3].x = fOnePlusInvWidth;
    v3[0].y = fOnePlusInvHeight;
    v3[1].y = fOnePlusInvHeight;
    v3[2].y = -fOnePlusInvHeight;
    v3[3].y = -fOnePlusInvHeight;

    float aspect = GetWidth() / (float)(GetHeight() * m_fInvAspectY);
    float x_aspect_mult = 1.0f;
    float y_aspect_mult = 1.0f;
    if (aspect > 1)
        y_aspect_mult = aspect;
    else
        x_aspect_mult = 1.0f / aspect;
    for (int n = 0; n < 4; n++) {
        v3[n].x *= x_aspect_mult;
        v3[n].y *= y_aspect_mult;
    }

    float shade[4][3] = {{1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}};
    float fShaderAmount = m_pState->m_fShader.eval(t);
    if (fShaderAmount > 0.001f) {
        for (int i = 0; i < 4; i++) {
            shade[i][0] = 0.6f + 0.3f * sinf(t * 30.0f * 0.0143f + 3 + i * 21 + m_fRandStart[3]);
            shade[i][1] = 0.6f + 0.3f * sinf(t * 30.0f * 0.0107f + 1 + i * 13 + m_fRandStart[1]);
            shade[i][2] = 0.6f + 0.3f * sinf(t * 30.0f * 0.0129f + 6 + i * 9 + m_fRandStart[2]);
            float mx = ((shade[i][0] > shade[i][1]) ? shade[i][0] : shade[i][1]);
            if (shade[i][2] > mx) mx = shade[i][2];
            for (int k = 0; k < 3; k++) {
                shade[i][k] /= mx;
                shade[i][k] = 0.5f + 0.5f * shade[i][k];
            }
            for (int k = 0; k < 3; k++)
                shade[i][k] = shade[i][k] * (fShaderAmount) + 1.0f * (1.0f - fShaderAmount);
            v3[i].Diffuse = D3DCOLOR_RGBA_01(shade[i][0], shade[i][1], shade[i][2], 1);
        }
    }

    float fVideoEchoZoom = (float)(*m_pState->var_pf_echo_zoom);
    float fVideoEchoAlpha = (float)(*m_pState->var_pf_echo_alpha);
    int nVideoEchoOrientation = (int)(*m_pState->var_pf_echo_orient) % 4;
    if (nVideoEchoOrientation < 0) nVideoEchoOrientation += 4;
    float fGammaAdj = (float)(*m_pState->var_pf_gamma);

    if (m_pState->m_bBlending && m_pState->m_fVideoEchoAlpha.eval(t) > 0.01f && m_pState->m_fVideoEchoAlphaOld > 0.01f &&
        m_pState->m_nVideoEchoOrientation != m_pState->m_nVideoEchoOrientationOld) {
        if (m_pState->m_fBlendProgress < m_fSnapPoint) {
            nVideoEchoOrientation = m_pState->m_nVideoEchoOrientationOld;
            fVideoEchoAlpha *= 1.0f - 2.0f * CosineInterp(m_pState->m_fBlendProgress);
        } else {
            fVideoEchoAlpha *= 2.0f * CosineInterp(m_pState->m_fBlendProgress) - 1.0f;
        }
    }

    if (fVideoEchoAlpha > 0.001f) {
        // video echo
        R.SetAlphaBlend(true);
        R.SetBlendFunc(BL_ONE, BL_ZERO);
        for (int i = 0; i < 2; i++) {
            fZoom = (i == 0) ? 1.0f : fVideoEchoZoom;
            float temp_lo = 0.5f - 0.5f / fZoom;
            float temp_hi = 0.5f + 0.5f / fZoom;
            v3[0].tu = temp_lo; v3[0].tv = temp_hi;
            v3[1].tu = temp_hi; v3[1].tv = temp_hi;
            v3[2].tu = temp_lo; v3[2].tv = temp_lo;
            v3[3].tu = temp_hi; v3[3].tv = temp_lo;
            // flipping
            if (i == 1) {
                for (int j = 0; j < 4; j++) {
                    if (nVideoEchoOrientation % 2)
                        v3[j].tu = 1.0f - v3[j].tu;
                    if (nVideoEchoOrientation >= 2)
                        v3[j].tv = 1.0f - v3[j].tv;
                }
            }
            float mix = (i == 1) ? fVideoEchoAlpha : 1.0f - fVideoEchoAlpha;
            for (int k = 0; k < 4; k++)
                v3[k].Diffuse = D3DCOLOR_RGBA_01(mix * shade[k][0], mix * shade[k][1], mix * shade[k][2], 1);
            R.Draw(PT_TRIANGLESTRIP, 2, v3);
            if (i == 0)
                R.SetBlendFunc(BL_ONE, BL_ONE);
            if (fGammaAdj > 0.001f) {
                // draw layer 'i' a 2nd (or 3rd, or 4th...) time, additively
                int nRedraws = (int)(fGammaAdj - 0.0001f);
                float gamma;
                for (int nRedraw = 0; nRedraw < nRedraws; nRedraw++) {
                    if (nRedraw == nRedraws - 1)
                        gamma = fGammaAdj - (int)(fGammaAdj - 0.0001f);
                    else
                        gamma = 1.0f;
                    for (int k = 0; k < 4; k++)
                        v3[k].Diffuse = D3DCOLOR_RGBA_01(gamma * mix * shade[k][0], gamma * mix * shade[k][1],
                                                         gamma * mix * shade[k][2], 1);
                    R.Draw(PT_TRIANGLESTRIP, 2, v3);
                }
            }
        }
    } else {
        // no video echo
        v3[0].tu = 0; v3[1].tu = 1; v3[2].tu = 0; v3[3].tu = 1;
        v3[0].tv = 1; v3[1].tv = 1; v3[2].tv = 0; v3[3].tv = 0;
        R.SetAlphaBlend(false);
        R.SetBlendFunc(BL_ONE, BL_ZERO);
        // draw it iteratively, solid the first time, and additively after that
        int nPasses = (int)(fGammaAdj - 0.001f) + 1;
        float gamma;
        for (int nPass = 0; nPass < nPasses; nPass++) {
            if (nPass == nPasses - 1)
                gamma = fGammaAdj - (float)nPass;
            else
                gamma = 1.0f;
            for (int k = 0; k < 4; k++)
                v3[k].Diffuse = D3DCOLOR_RGBA_01(gamma * shade[k][0], gamma * shade[k][1], gamma * shade[k][2], 1);
            R.Draw(PT_TRIANGLESTRIP, 2, v3);
            if (nPass == 0) {
                R.SetAlphaBlend(true);
                R.SetBlendFunc(BL_ONE, BL_ONE);
            }
        }
    }

    SPRITEVERTEX q[4];
    memset(q, 0, sizeof(q));
    q[0].x = -fOnePlusInvWidth;
    q[1].x = fOnePlusInvWidth;
    q[2].x = -fOnePlusInvWidth;
    q[3].x = fOnePlusInvWidth;
    q[0].y = fOnePlusInvHeight;
    q[1].y = fOnePlusInvHeight;
    q[2].y = -fOnePlusInvHeight;
    q[3].y = -fOnePlusInvHeight;
    for (int i = 0; i < 4; i++) q[i].Diffuse = D3DCOLOR_RGBA_01(1, 1, 1, 1);

    R.SetTexture(0);
    if (*m_pState->var_pf_brighten) {
        // square root filter
        R.SetAlphaBlend(true);
        R.SetBlendFunc(BL_INVDESTCOLOR, BL_ZERO);   // first, a perfect invert
        R.Draw(PT_TRIANGLESTRIP, 2, q);
        R.SetBlendFunc(BL_ZERO, BL_DESTCOLOR);      // then modulate by self (square it)
        R.Draw(PT_TRIANGLESTRIP, 2, q);
        R.SetBlendFunc(BL_INVDESTCOLOR, BL_ZERO);   // then another perfect invert
        R.Draw(PT_TRIANGLESTRIP, 2, q);
    }
    if (*m_pState->var_pf_darken) {
        // squaring filter
        R.SetAlphaBlend(true);
        R.SetBlendFunc(BL_ZERO, BL_DESTCOLOR);
        R.Draw(PT_TRIANGLESTRIP, 2, q);
    }
    if (*m_pState->var_pf_solarize) {
        R.SetAlphaBlend(true);
        R.SetBlendFunc(BL_ZERO, BL_INVDESTCOLOR);
        R.Draw(PT_TRIANGLESTRIP, 2, q);
        R.SetBlendFunc(BL_DESTCOLOR, BL_ONE);
        R.Draw(PT_TRIANGLESTRIP, 2, q);
    }
    if (*m_pState->var_pf_invert) {
        R.SetAlphaBlend(true);
        R.SetBlendFunc(BL_INVDESTCOLOR, BL_ZERO);
        R.Draw(PT_TRIANGLESTRIP, 2, q);
    }
    R.SetAlphaBlend(false);
}

void Engine::RandomizeBlendPattern()
{
    if (m_vertinfo.empty())
        return;
    int mixtype = 1 + (rand() % 3);
    const int W = m_nGridX + 1;
    if (mixtype == 1) {
        // directional wipe
        float ang = FRAND * 6.28f;
        float vx = cosf(ang);
        float vy = sinf(ang);
        float band = 0.1f + 0.2f * FRAND;
        float inv_band = 1.0f / band;
        int nVert = 0;
        for (int y = 0; y <= m_nGridY; y++) {
            float fy = (y / (float)m_nGridY) * m_fAspectY;
            for (int x = 0; x <= m_nGridX; x++) {
                float fx = (x / (float)m_nGridX) * m_fAspectX;
                float t = (fx - 0.5f) * vx + (fy - 0.5f) * vy + 0.5f;
                t = (t - 0.5f) / sqrtf(2.0f) + 0.5f;
                m_vertinfo[nVert].a = inv_band * (1 + band);
                m_vertinfo[nVert].c = -inv_band + inv_band * t;
                nVert++;
            }
        }
    } else if (mixtype == 2) {
        // plasma transition
        float band = 0.12f + 0.13f * FRAND;
        float inv_band = 1.0f / band;
        m_vertinfo[0].c = FRAND;
        m_vertinfo[m_nGridX].c = FRAND;
        m_vertinfo[m_nGridY * W].c = FRAND;
        m_vertinfo[m_nGridY * W + m_nGridX].c = FRAND;
        GenPlasma(0, m_nGridX, 0, m_nGridY, 0.25f);
        float minc = m_vertinfo[0].c, maxc = m_vertinfo[0].c;
        for (auto &vi : m_vertinfo) {
            minc = std::min(minc, vi.c);
            maxc = std::max(maxc, vi.c);
        }
        float mult = 1.0f / std::max(1e-6f, maxc - minc);
        for (auto &vi : m_vertinfo) {
            float t = (vi.c - minc) * mult;
            vi.a = inv_band * (1 + band);
            vi.c = -inv_band + inv_band * t;
        }
    } else {
        // radial blend
        float band = 0.02f + 0.14f * FRAND + 0.34f * FRAND;
        float inv_band = 1.0f / band;
        float dir = (float)((rand() % 2) * 2 - 1);   // 1=outside-in, -1=inside-out
        int nVert = 0;
        for (int y = 0; y <= m_nGridY; y++) {
            float dy = (y / (float)m_nGridY - 0.5f) * m_fAspectY;
            for (int x = 0; x <= m_nGridX; x++) {
                float dx = (x / (float)m_nGridX - 0.5f) * m_fAspectX;
                float t = sqrtf(dx * dx + dy * dy) * 1.41421f;
                if (dir == -1)
                    t = 1 - t;
                m_vertinfo[nVert].a = inv_band * (1 + band);
                m_vertinfo[nVert].c = -inv_band + inv_band * t;
                nVert++;
            }
        }
    }
}

void Engine::GenPlasma(int x0, int x1, int y0, int y1, float dt)
{
    const int W = m_nGridX + 1;
    int midx = (x0 + x1) / 2;
    int midy = (y0 + y1) / 2;
    float t00 = m_vertinfo[y0 * W + x0].c;
    float t01 = m_vertinfo[y0 * W + x1].c;
    float t10 = m_vertinfo[y1 * W + x0].c;
    float t11 = m_vertinfo[y1 * W + x1].c;
    if (y1 - y0 >= 2) {
        if (x0 == 0)
            m_vertinfo[midy * W + x0].c = 0.5f * (t00 + t10) + (FRAND * 2 - 1) * dt * m_fAspectY;
        m_vertinfo[midy * W + x1].c = 0.5f * (t01 + t11) + (FRAND * 2 - 1) * dt * m_fAspectY;
    }
    if (x1 - x0 >= 2) {
        if (y0 == 0)
            m_vertinfo[y0 * W + midx].c = 0.5f * (t00 + t01) + (FRAND * 2 - 1) * dt * m_fAspectX;
        m_vertinfo[y1 * W + midx].c = 0.5f * (t10 + t11) + (FRAND * 2 - 1) * dt * m_fAspectX;
    }
    if (y1 - y0 >= 2 && x1 - x0 >= 2) {
        t00 = m_vertinfo[midy * W + x0].c;
        t01 = m_vertinfo[midy * W + x1].c;
        t10 = m_vertinfo[y0 * W + midx].c;
        t11 = m_vertinfo[y1 * W + midx].c;
        m_vertinfo[midy * W + midx].c = 0.25f * (t10 + t11 + t00 + t01) + (FRAND * 2 - 1) * dt;
        GenPlasma(x0, midx, y0, midy, dt * 0.5f);
        GenPlasma(midx, x1, y0, midy, dt * 0.5f);
        GenPlasma(x0, midx, midy, y1, dt * 0.5f);
        GenPlasma(midx, x1, midy, y1, dt * 0.5f);
    }
}

} // namespace md3
