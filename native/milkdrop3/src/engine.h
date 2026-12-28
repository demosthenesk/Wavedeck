/*
  Wavedeck MilkDrop 3 engine - the renderer and preset logic.

  Ported to Linux / C++17 / OpenGL 3.3 core from vis_milk2 (plugin.h/.cpp, milkdropfs.cpp,
  pluginshell.cpp) of the MilkDrop 3 sources. Original code: Copyright 2005-2013 Nullsoft, Inc.;
  MilkDrop 3 changes Copyright 2018 Maxim Volskiy and individual contributors.
  BSD 3-clause licence (see LICENSE in this directory).

  Phase 1: the fixed-function ("MilkDrop 1") pipeline - per-frame / per-vertex equations,
  the warp mesh, simple and custom waves, custom shapes, borders, motion vectors, darken-center,
  decay/gamma/echo/brighten/darken/solarize/invert/wrap, audio analysis and soft blends.
  Phase 2: pixel-shader presets - warp and composite shaders (HLSL translated to GLSL, see
  hlsl.h), blur1-3, noise / disk / random textures, and blending between any two presets.
  Phase 3: MilkDrop 3 features - blending patterns and double presets (patterns.cpp), loading
  without stalls (jobs.cpp), mash-ups, shader locks, colours and effects (effects.cpp), hard-cut
  modes, sprites (sprites.cpp).
  Phase 4: MilkDrop 3.40 presets - .milk3 Common code and buffers A..D, Shadertoy-style passes
  (buffers.cpp, hlsl.cpp), beat / onset / band / voice analysis (beat.cpp), audio and mouse in
  shaders, 3D camera, smooth thick lines and "draw into" for waves and shapes (draw3d.cpp).
*/
#pragma once

#include <string>
#include <vector>
#include <chrono>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <memory>
#include <atomic>
#include <functional>
#include <map>
#include "state.h"
#include "render.h"
#include "fft.h"
#include "hlsl.h"
#include "textures.h"
#include "beat.h"

#define NUM_WAVEFORM_SAMPLES 480   // # of samples of waveform data (range 32-576)
#define NUM_FREQUENCIES      512   // # of freq. samples out of the FFT, for 0-11kHz
#define MY_FFT_SAMPLES       512   // for old [pre-vms] milkdrop sound analysis
#define NUM_WAVES            8
#define MAX_GRID_X           192
#define MAX_GRID_Y           144
#define NUM_BLUR_TEX         6
#define FCGSX 32 // final composite gridsize - # verts - should be EVEN.
#define FCGSY 24 // final composite gridsize - # verts - should be EVEN.

namespace md3 {

#define MD3_NUM_PATTERNS 30
#define MD3_PATTERN_CLASSIC (-2)   // MilkDrop 2 blends (no pattern)
#define MD3_PATTERN_RANDOM  (-1)   // a random pattern for every blend
enum { JOB_LOAD = 0, JOB_DOUBLE, JOB_COMP };

struct PendingProgram { GLuint prog = 0, vs = 0, fs = 0; };
struct PresetJob;
struct ShaderWork;

// a .milk2 file
struct DoubleInfo {
    std::string text1, text2, name1, name2;
    int pattern = 5;
    float progress = 0.5f, direction = 1.0f;
    float rnd[5] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
};
struct UndoEntry { std::string text, name, path; };

// a sprite on screen (from the preset, from sprites.ini, or a loaded picture)
struct UserSprite {
    int num = -1;                // sprites.ini number, or -1
    bool fromPreset = false;
    int presetSlot = -1;         // index in the preset's m_sprites
    bool editable = false;       // the "current" sprite that the keys / mouse / menu change
    bool killAfterDraw = false;
    unsigned serial = 0;
    std::string imgPath;         // as written in the preset / ini (or the full path)
    GLuint tex = 0;
    int w = 0, h = 0;
    SpriteDef def;
    float t0 = 0;
    int f0 = 0;
    NSEEL_VMCTX vm = nullptr;
    NSEEL_CODEHANDLE code = nullptr;
    double *v_time = nullptr, *v_frame, *v_fps, *v_progress, *v_bass, *v_mid, *v_treb, *v_bass_att, *v_mid_att, *v_treb_att;
    double *v_x, *v_y, *v_sx, *v_sy, *v_repx, *v_repy, *v_rot, *v_flipx, *v_flipy, *v_r, *v_g, *v_b, *v_a;
    double *v_blend, *v_done, *v_burn;
};
struct SpriteTex { GLuint tex = 0; int w = 0, h = 0; unsigned age = 0; };

GLuint LinkProgramGL(const char *vs, const char *fs, std::string &log);
void GLCheck(const char *stage);   // WAVEDECK_MD3_GLCHECK=1: report GL errors by stage
std::string ResolveCaselessPath(const std::vector<std::string> &bases, const std::string &rel);
struct WorkerEGL;

typedef struct { float rad; float ang; float a; float c; } td_vertinfo; // blending: mix = max(0,min(1,a*t + c));

struct td_soundinfo {
    float imm[2][3], avg[2][3], med_avg[2][3], long_avg[2][3];
    float fWaveform[2][576];
    float fSpectrum[2][NUM_FREQUENCIES];
};

struct td_mysounddata {
    float imm[3], imm_rel[3], avg[3], avg_rel[3], long_avg[3];
    float fWave[2][576];
    float fSpecLeft[MY_FFT_SAMPLES];
};

// vis_milk2's CShaderParams / PShaderInfo, for one translated + linked shader
enum TexCode { TEX_DISK = 0, TEX_VS, TEX_BLUR1, TEX_BLUR2, TEX_BLUR3,
               TEX_BUF0, TEX_BUF1, TEX_BUF2, TEX_BUF3,       // MilkDrop 3 buffers A..D
               TEX_FFT, TEX_WAVE, TEX_WEBCAM };
struct ShaderTexBinding {
    std::string sampler;
    int texcode = TEX_DISK;
    GLuint tex = 0;
    int dim = 2;
    bool wrap = true, bilinear = true;
    GLint loc = -1;
};
struct PShaderInfo {
    GLuint prog = 0;
    bool fallback = false;     // the preset's own shader failed; its default shader is used
    GLint locG = -1, locYMul = -1;
    int numVec4 = 0;
    std::vector<float> consts;
    std::vector<ShaderTexBinding> tex;
    int idxC[29], idxQ[16], idxRot = -1, idxRandFrame = -1, idxRandPreset = -1, idxMisc = -1;
    struct TexSize { int idx; int w, h; int code = -1; };   // code >= 0: size of an engine texture
    std::vector<TexSize> texsize;
    PShaderInfo() {
        for (int &i : idxC) i = -1;
        for (int &i : idxQ) i = -1;
    }
    void Release();
};
// one MilkDrop 3 buffer's render targets (ping-pong: tex[front] = the latest image)
struct BufTarget {
    GLuint tex[2] = {0, 0}, fbo[2] = {0, 0};
    int w = 0, h = 0, fmt = 0;
    bool mip = false;
    int front = 0;
};
struct PShaderSet {
    PShaderInfo warp, comp;
    PShaderInfo buf[NUM_BUFFERS];       // .milk3 buffers A..D
    BufTarget bt[NUM_BUFFERS];
    bool pending = false;      // compile at the next frame (GL context is current then)
    void Release() { warp.Release(); comp.Release(); for (auto &b : buf) b.Release(); FreeTargets(); pending = false; }
    void FreeTargets();        // GL thread
};

class Engine
{
public:
    Engine();
    ~Engine();

    bool Init(std::string &err);       // needs a current OpenGL 3.3 core context
    void Render(int width, int height); // draws into the currently bound draw framebuffer

    // presets
    bool LoadPresetFile(const std::string &path, float fBlendTime);
    bool LoadPresetText(const std::string &text, const std::string &name, float fBlendTime);
    bool ApplyEdit(const std::string &text, const std::string &name, const std::string &path, int slot);
    bool SetPresetValues(const std::string &text, int slot);
    static std::string EffectListText();     // "name<TAB>top<TAB>body" lines
    void SetPlaylist(const std::vector<std::string> &paths);
    bool NextPreset(float fBlendTime);       // history forward, else random/sequential
    bool PrevPreset(float fBlendTime);
    bool LoadRandomPreset(float fBlendTime);

    void AddPCM(const float *stereo, int frames);
    void AddError(const char *msg);

    // used by CState while compiling
    void LoadPerFrameEvallibVars(CState *pState);
    void LoadCustomWavePerFrameEvallibVars(CState *pState, int i);
    void LoadCustomShapePerFrameEvallibVars(CState *pState, int i, int instance);

    // settings
    void SetMeshSize(int gx, int gy);
    void SetFpsHint(float fps) { m_fpsHint = fps > 1 ? fps : 60; }
    void SetTimeBetweenPresets(float secs, float randExtra);
    void SetBlendTimes(float autoSecs, float userSecs) { m_fBlendTimeAuto = autoSecs; m_fBlendTimeUser = userSecs; }
    void SetHardCuts(bool enabled, float thresh, float halflife);
    void SetLocked(bool locked) { m_bPresetLockedByUser = locked; }
    bool Locked() const { return m_bPresetLockedByUser; }
    void SetSequential(bool seq) { m_bSequentialPresetOrder = seq; }
    void SetSkipShaderPresets(bool on) { m_bSkipShaderPresets = on; }
    void SetTextureDirs(const std::vector<std::string> &dirs) { m_tex.SetTextureDirs(dirs); }
    void SetShaderCache(const std::string &dir);
    // bit 0: warp shader in use, 1: warp fell back to the default; bit 2: comp in use, 3: comp fell back
    int ShaderStatus() const { return m_shaderStatus; }
    const std::string &ShaderLog() const { return m_shaderLog; }

    // info
    std::string m_lastError;
    std::string m_presetErrors;           // every error since the last preset load, one per line
    unsigned m_errorSerial = 0;
    unsigned m_presetSerial = 0;          // incremented on every preset change
    std::string m_currentPath;
    int m_nCurrentPreset = -1;
    const CState *State() const { return m_pState; }
    const td_mysounddata &Sound() const { return mysound; }
    float GetFps() const { return m_fps; }
    float GetTime() const { return m_time; }
    // the preset's own clock: time since start, or the GlobalSpeed-scaled clock of the state
    double PresetTime(const CState *s) const
    {
        return (!s || s->m_fGlobalSpeed == 1.0f) ? (double)(m_time - m_fStartTime) : s->m_dAnimTime;
    }
    float BlendTimeUser() const { return m_fBlendTimeUser; }

    void *m_gram = nullptr;               // ns-eel2 gmegabuf, shared by all VMs of this engine

    // ---- phase 3: patterns and double presets (patterns.cpp)
    static const char *PatternName(int i);
    static int PatternIndex(const std::string &name);
    void SetDoubleMode(bool on);
    bool DoubleMode() const { return m_doubleMode; }
    bool DoubleShown() const { return m_doubleShown && m_pState->m_bBlending && !m_pOldState->m_szDesc.empty(); }
    void SetPatternMode(int m) { m_patternMode = m; if (m >= 0) m_curPattern = m; }
    int PatternMode() const { return m_patternMode; }
    int CurrentPattern() const { return m_curPattern; }
    void NextPattern(int dir);
    void SetReversePatterns(bool r) { m_bReversePatterns = r; }
    bool ReversePatterns() const { return m_bReversePatterns; }
    void StepForcedProgress();
    void ReleaseForcedProgress() { m_forcedProgress = -1; }
    void SetForcedProgress(float p) { m_forcedProgress = p < 0 ? -1.0f : (p > 1 ? 1.0f : p); }
    float ForcedProgress() const { return m_forcedProgress; }
    void SetDirectionMode(int m) { m_dirMode = (m % 3 + 3) % 3; if (m_dirMode == 0) m_curDir = -1; else if (m_dirMode == 1) m_curDir = 1; }
    int DirectionMode() const { return m_dirMode; }
    void SwapDoublePresets();
    void RerollPatternRandoms();
    void SetBlockedSlot(int s) { m_blockedSlot = s; }
    int BlockedSlot() const { return m_blockedSlot; }
    float PatternProgress() const;
    bool PatternBlendActive() const { return m_pState->m_bBlending && m_bPatternBlend; }
    std::string ExportDoubleText() const;
    std::string ExportPresetText(int slot) const;     // 1 = preset 1, 2 = current (a .milk2 in double mode)
    bool ParseDoubleText(const std::string &text, DoubleInfo &d);
    const CState *OldState() const { return m_pOldState; }
    const std::string &PathOld() const { return m_pathOld; }

    // ---- loading (jobs.cpp)
    bool LoadPresetTextPath(const std::string &text, const std::string &name, const std::string &path, float fBlendTime, int playlistIndex);
    bool LoadIndex(int idx, float fBlendTime);
    bool LoadPending() const;
    void SetPrefetch(bool on) { m_bPrefetch = on; if (!on) m_prefetch.reset(); }
    bool PrefetchReady() const;
    std::string m_requestPath;            // path for LoadPresetText() (API)
    bool ReadFileText(const std::string &path, std::string &out);

    // ---- shader locks, mash-ups (jobs.cpp)
    void SetShaderLock(int mode);         // bit 0 comp, bit 1 warp
    void CycleShaderLock();
    int ShaderLock() const { return m_shaderLock; }
    bool MiniMashup();
    bool DeepMashup();
    bool LoadMashup(const std::string paths[5]);
    bool Undo(int which);                 // 0 mini mash-up, 1 deep mash-up
    bool RandomShaderPart(bool warp);

    // ---- colours, effects, waves, hard cuts, values (effects.cpp)
    bool ToggleEffect(const std::string &name);
    bool EffectOn(const std::string &name) const;
    std::string EffectsOnText() const;
    int CycleF11();
    int F11Index() const { return m_f11Index; }
    static const char *F11Name(int i);
    bool ColorChange(bool soft);
    bool ColorUndo();
    bool AdjustBrightness(int dir);
    bool AdjustSharpness(int dir);
    void CycleWaveMode(int dir);
    int WaveMode() const;
    void SetHardCutMode(int m);
    int HardCutMode() const { return m_hardCutMode; }
    std::string ValuesText(int page) const;

    // ---- sprites (sprites.cpp)
    void SetSpriteDirs(const std::vector<std::string> &dirs);
    int LoadSpriteImage(const std::string &path);
    bool LaunchSpriteFromIni(const std::string &iniPath, int num);
    void KillSprites(int which);          // 0 newest, 1 oldest, 2 all
    bool UnblockSprite();
    int SetSpriteInPreset();
    bool SpriteProperty(const std::string &key, float value);
    std::string SpriteInfoText() const;
    int SpriteCount() const { return (int)m_userSprites.size(); }
    void TrashAsync(const std::vector<GLuint> &progs);   // any thread; deleted on the render thread

    // ---- phase 4 (buffers.cpp)
    void SetSampleRate(int hz) { m_audio.SetSampleRate(hz); }
    // x, y: 0..1 from the top left (-1 = outside the window); buttons: bit 0 = left
    void SetMouse(float x, float y, int buttons);
    bool PresetUsesMouse() const { return m_pState && m_pState->m_bUsesMouse; }
    const AudioAnalyzer &Audio() const { return m_audio; }
    const double *ExtraVars() const { return m_extra; }
    bool WorkerHasGL() const { return m_workerGL; }

private:
    int  GetFrame() const { return m_frame; }
    int  GetWidth() const { return m_nTexSizeX; }
    int  GetHeight() const { return m_nTexSizeY; }

    void DoTime();
    void AllocateTargets(int w, int h);
    void FreeTargets();
    void AllocateGrid();
    void BindTarget(int which);           // 0/1 = VS textures; -1 = the caller's framebuffer

    void AnalyzeNewSound();
    void AlignWaves();
    void DoCustomSoundAnalysis();

    void RunPerFrameEquations(int code);
    void RenderFrame();
    void DrawMotionVectors();
    bool ReversePropagatePoint(float fx, float fy, float *fx2, float *fy2);
    void ComputeGridAlphaValues();
    // target: MilkDrop 3 "draw into" (0 normal, 1..4 buffer A..D, 5 comp, 6 top); only: one preset
    void DrawCustomShapes(int target = 0, CState *only = nullptr);
    void DrawCustomWaves(int target = 0, CState *only = nullptr);
    void DrawWave(float *fL, float *fR, int target = 0);
    void DrawSprites();
    void ShowToUser_NoShaders();
    void WarpedBlit_NoShaders(int nPass, bool bAlphaBlend, bool bFlipAlpha);

    // pixel shaders (shaders.cpp)
    bool InitShaders(std::string &err);
    void ShutdownShaders();
    void AllocateBlurTargets();
    void FreeBlurTargets();
    void BuildCompGrid();
    void UvToMathSpace(float u, float v, float *rad, float *ang);
    void LoadPendingShaders();
    void LoadShaders(PShaderSet *sh, CState *pState);
    bool RecompilePShader(const char *text, PShaderInfo *si, int kind, std::string &err);
    void CacheParams(PShaderInfo *si, const TranslatedShader &ts, const std::string *randPick, const char *desc,
                     const std::string &presetDir, std::vector<std::string> *errs,
                     const std::map<std::string, std::string> *resolved = nullptr);
    void ApplyShaderParams(PShaderInfo *si, CState *pState, float outBias);
    // ---- phase 4 (buffers.cpp)
    void UpdateAudioTextures();
    void ComputeExtraVars();
    void LoadExtra(double **dst) const { for (int i = 0; i < NUM_EXTRA_VARS; i++) *dst[i] = m_extra[i]; }
    void EnsureBufTarget(BufTarget &t, int w, int h, int fmt, bool mip);
    void RenderBufferPasses(CState *st, PShaderSet &set);
    bool HasTargetObjects(CState *st, int target) const;
    void DrawTargetObjects(CState *st, int target);
    GLuint BufferTexture(int code, CState *st, int *w = nullptr, int *h = nullptr);
    void PrepareCompCanvas();
    void FreePhase4();
    void PinLiveTextures();
    // ---- phase 4 (draw3d.cpp): 3D camera and smooth lines
    struct Cam3D { bool on = false; float m[3][3]; float px, py, pz, zoom; };
    Cam3D m_cam;
    void SetupCamera(CState *st);
    bool Project(float x, float y, float z, float &ox, float &oy) const;   // camera units in/out
    void DrawSmoothLines(const WFVERTEX *v, const float *thick, int n, bool dots, bool closed);
    void GetSafeBlurMinMax(CState *pState, float *blur_min, float *blur_max);
    void WarpedBlit_Shaders(int nPass, bool bAlphaBlend, bool bFlipAlpha);
    void ShowToUser_Shaders(int nPass, bool bAlphaBlend, bool bFlipAlpha);
    void BlurPasses();
    void UploadMyVerts(const MYVERTEX *v, int n);
    void RandomizeBlendPattern();
    void GenPlasma(int x0, int x1, int y0, int y1, float dt);
    int  TexSizeBucket() const;

    Renderer R;
    bool m_ready = false;

    CState *m_pState = nullptr;
    CState *m_pOldState = nullptr;

    // timing
    std::chrono::steady_clock::time_point m_t0, m_tLast;
    float m_time = 0, m_fps = 30, m_fpsHint = 60;
    int m_frame = 0;
    float m_fStartTime = 0, m_fPresetStartTime = 0, m_fNextPresetTime = -1;
    float m_fTimeBetweenPresets = 16.0f, m_fTimeBetweenPresetsRand = 5.0f;
    float m_fBlendTimeAuto = 2.7f, m_fBlendTimeUser = 1.7f;
    bool  m_bHardCutsDisabled = true;
    float m_fHardCutLoudnessThresh = 2.5f, m_fHardCutHalflife = 60.0f, m_fHardCutThresh = 0;
    bool  m_bPresetLockedByUser = false;
    bool  m_bSequentialPresetOrder = false;
    bool  m_bSkipShaderPresets = false;
    float m_fSnapPoint = 0.5f;
    float m_fRandStart[4];

    // playlist + history
    std::vector<std::string> m_playlist;
    std::vector<int> m_history;
    int m_historyPos = -1;

    // targets
    int m_nTexSizeX = 0, m_nTexSizeY = 0;
    GLuint m_vsTex[2] = {0, 0};
    GLuint m_vsFbo[2] = {0, 0};
    GLint m_callerFbo = 0;
    int m_nFramesSinceResize = 0;
    float m_fAspectX = 1, m_fAspectY = 1, m_fInvAspectX = 1, m_fInvAspectY = 1;

    // mesh
    int m_nGridX = 48, m_nGridY = 36;
    std::vector<MYVERTEX> m_verts;
    std::vector<MYVERTEX> m_verts_draw;
    std::vector<td_vertinfo> m_vertinfo;
    std::vector<int> m_indices_list;

    // pixel shaders
    TextureManager m_tex;
    PShaderSet m_shaders, m_OldShaders;
    GLuint m_shVao = 0, m_shVbo = 0, m_shIbo = 0;
    GLuint m_samplers[2][2] = {{0, 0}, {0, 0}};   // [bilinear][wrap]
    GLuint m_blurProg[2] = {0, 0};
    GLint m_blurLoc[2][8];
    GLuint m_blurTex[NUM_BLUR_TEX] = {0}, m_blurFbo[NUM_BLUR_TEX] = {0};
    int m_nBlurTexW[NUM_BLUR_TEX] = {0}, m_nBlurTexH[NUM_BLUR_TEX] = {0};
    int m_nHighestBlurTexUsedThisFrame = 0;
    MYVERTEX m_comp_verts[FCGSX * FCGSY];
    int m_comp_indices[(FCGSX - 2) * (FCGSY - 2) * 2 * 3];
    float m_rand_frame[4] = {0, 0, 0, 0};
    int m_shaderStatus = 0;
    std::string m_shaderLog;
    bool m_shadersReady = false;
    bool m_cacheDirSet = false;
    std::vector<GLuint> m_progTrash;


    // ---- phase 3 (patterns.cpp)
    struct SoloScope;
    bool InitPatterns(std::string &err);
    void ShutdownPatterns();
    void FreePatternTargets();
    void EnsurePatternTargets();
    void BindPatternTarget(int i);
    void DrawPatternPass(int mode, GLuint texA, GLuint texB, bool finalTarget, float progress);
    void RenderPatternFrame();
    void PickPatternForBlend();
    GLuint m_patProg = 0, m_patVao = 0, m_patVbo = 0;
    GLint m_patLoc[10];
    GLuint m_patTex[3] = {0, 0, 0}, m_patFbo[3] = {0, 0, 0};
    int m_patW = 0, m_patH = 0;
    bool m_doubleMode = false;            // F9: new presets pair up with the current one
    bool m_doubleShown = false;           // a double preset is on screen (F9 pair or a .milk2)
    bool m_bPatternBlend = false;         // the running blend uses a pattern
    int m_patternMode = MD3_PATTERN_CLASSIC;
    int m_curPattern = -1;
    float m_curDir = 1.0f;
    int m_dirMode = 2;                    // 0 inward, 1 outward, 2 automatic
    float m_patRand[5] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
    float m_doubleProgress = 0.5f;
    float m_forcedProgress = -1.0f;
    bool m_bReversePatterns = false;
    int m_blockedSlot = 0;                // 0 none, 1 preset 1, 2 preset 2
    std::string m_pathCur, m_pathOld;

    // ---- jobs.cpp
    void StartWorker();
    void StopWorker();
    void WorkerMain();
    void Submit(const std::shared_ptr<PresetJob> &j);
    std::shared_ptr<PresetJob> NewLoadJob(const std::string &text, const std::string &name, const std::string &path,
                                          unsigned flags, CState *donor);
    void FillShaderWork(PresetJob *j, int s);
    void Request(const std::shared_ptr<PresetJob> &j);
    bool LoadDouble(const DoubleInfo &d, const std::string &name, const std::string &path, float fBlendTime, int playlistIndex);
    void ServiceJobs();
    void StartGLStage(PresetJob *j);
    bool GLStageReady(PresetJob *j);
    void FinishGLStage(PresetJob *j);
    void Commit(PresetJob *j);
    void CommitComp(PresetJob *j);
    void TrashSet(PShaderSet &s);
    void UpdateShaderStatus();
    bool PickNext(int &idx, std::string &text);
    void StartPrefetch();
    void PushHistory(int idx);
    unsigned LockFlags() const;
    void PushUndo(std::vector<UndoEntry> &stack);
    bool ReplaceCurrent(CState *ns, const std::string &path);
    bool RandomPresetText(std::string &text, std::string &name, std::string &path);
    PendingProgram StartShaderProgram(int kind, const std::string &fsSrc);
    bool ShaderProgramReady(const PendingProgram &p);
    GLuint FinishShaderProgram(PendingProgram &p, std::string &log);
    bool CreateWorkerContext();
    void DestroyWorkerContext();
    WorkerEGL *m_wegl = nullptr;
    std::atomic<bool> m_workerGL{false};
    std::mutex m_asyncTrashMx;
    std::vector<GLuint> m_asyncTrash;
    std::thread m_worker;
    bool m_workerRunning = false, m_workerStop = false;
    std::mutex m_jobMutex;
    std::condition_variable m_jobCv;
    std::deque<std::shared_ptr<PresetJob>> m_jobQueue;
    std::shared_ptr<PresetJob> m_activeJob, m_prefetch, m_compJob;
    unsigned m_jobIds = 0;
    int m_framesSinceCommit = 0;
    bool m_bPrefetch = true;
    bool m_parallelCompile = false;
    std::vector<std::string> *m_captureErrors = nullptr;
    std::vector<std::string> m_mashErrors;
    int m_shaderLock = 0;
    unsigned m_lockEpoch = 0;
    std::vector<UndoEntry> m_miniUndo, m_deepUndo;

    // ---- effects.cpp
    bool EditComp(const std::function<bool(std::string &, CState *)> &edit, bool pushColorUndo);
    void DoHardCutModes();
    void DrawFlash();
    int m_f11Index = -1;
    std::vector<std::string> m_colorUndo;
    int m_hardCutMode = 0;
    float m_lastHardCut = -100.0f;
    float m_flash = 0;
    std::string m_hc7Effect;

    // ---- sprites.cpp
    std::vector<std::string> SpriteBases(const std::string &presetPath) const;
    GLuint SpriteTexture(const std::string &path, int &w, int &h);
    bool StartSprite(UserSprite &s, const std::string &init, const std::string &code);
    void LoadSpriteVars(UserSprite &s);
    int AddUserSprite(UserSprite &&s, const std::string &init, const std::string &code);
    void KillSprite(int i);
    void LaunchPresetSprites();
    UserSprite *CurrentSprite();
    void SyncSpriteDef(UserSprite &s);
    void UpdateSprites();
    void DrawOneSprite(UserSprite &s, bool burnTarget);
    void DrawUserSprites(int layer);
    void ReapSprites();
    void FreeAllSprites();
    std::vector<UserSprite> m_userSprites;
    std::map<std::string, SpriteTex> m_spriteTex;
    unsigned m_spriteTexAge = 0, m_spriteSerial = 0;
    std::vector<std::string> m_spriteDirs;

    // ---- phase 4
    AudioAnalyzer m_audio;
    double m_extra[NUM_EXTRA_VARS] = {0};
    float m_mouseX = -1, m_mouseY = -1;
    int m_mouseButtons = 0, m_mousePrevButtons = 0;
    bool m_mouseReleased = false, m_mouseRelFrame = false;
    float m_clickX = 0, m_clickY = 0;     // Shadertoy iMouse.zw (pixels, bottom left)
    float m_dragX = 0, m_dragY = 0;       // Shadertoy iMouse.xy
    GLuint m_fftTex = 0, m_waveTex = 0, m_blackTex = 0;
    GLuint m_compCanvasTex = 0, m_compCanvasFbo = 0;
    int m_compCanvasW = 0, m_compCanvasH = 0;
    bool m_useCompCanvas = false;
    int m_passW = 0, m_passH = 0;         // texsize of the buffer pass being drawn (0 = the screen)
    float m_lastFrameTime = 0, m_frameDt = 1.0f / 60.0f;

    // sound
    std::vector<float> m_pcm;             // interleaved stereo ring (most recent at the end)
    td_soundinfo m_sound;
    td_mysounddata mysound;
    FFT m_fftobj, myfft;
    float m_oldwave[2][576];
    int m_prev_align_offset[2] = {0, 0};
    int m_align_weights_ready = 0;
    float m_temp_weight[10][576];
    int m_first_nonzero_weight[10], m_last_nonzero_weight[10];
};

float AdjustRateToFPS(float per_frame_decay_rate_at_fps1, float fps1, float actual_fps);

} // namespace md3
