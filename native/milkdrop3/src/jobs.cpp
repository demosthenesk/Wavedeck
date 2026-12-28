/*
  Wavedeck MilkDrop 3 engine - preset loading without stalls (phase 3).

  A preset change is a "job": the preset is parsed and its ns-eel code compiled on the render
  thread (fast), its shaders are translated HLSL -> GLSL and its textures decoded on a worker
  thread, and the GLSL programs are compiled and linked by the driver (in the background where
  GL_KHR_parallel_shader_compile is available).  The switch happens only when everything is
  ready, so the picture never stops.  The next random or sequential preset is prepared the same
  way in advance ("prefetch") and kept warm, so automatic changes and hard cuts are instant.

  Also here: the preset list logic (random / sequential / history), double presets, shader locks,
  mash-ups and their undo steps.  Our own code; the preset-list and mash-up behaviour follows
  vis_milk2 (BSD, see LICENSE) and the MilkDrop 3 manual.
*/
#include "engine.h"
#include "jobs.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>
#include <dlfcn.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <chrono>
#include <cstdio>

namespace md3 {

#define FRAND ((rand() % 7381)/7380.0f)

static double NowMs()
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static bool TimingOn()
{
    static int on = -1;
    if (on < 0) { const char *t = getenv("WAVEDECK_MD3_TIMING"); on = (t && *t && *t != '0') ? 1 : 0; }
    return on == 1;
}
#define MD3_TIMING(label, stmt) do { double _t0 = TimingOn() ? NowMs() : 0; stmt; if (TimingOn()) { double _d = NowMs() - _t0; if (_d > 2.0) fprintf(stderr, "md3 timing: %s %.1f ms\n", label, _d); } } while (0)



// ------------------------------------------------------------------ worker thread
// The worker gets its own GL context, shared with the render thread's EGL context, so that the
// driver's shader compiler and the texture uploads run there and never stop a frame.
struct WorkerEGL {
    EGLDisplay dpy = EGL_NO_DISPLAY;
    EGLContext ctx = EGL_NO_CONTEXT;
    PFNEGLMAKECURRENTPROC MakeCurrent = nullptr;
    PFNEGLBINDAPIPROC BindAPI = nullptr;
    PFNEGLDESTROYCONTEXTPROC DestroyContext = nullptr;
};

bool Engine::CreateWorkerContext()
{
    const char *off = getenv("WAVEDECK_MD3_NO_WORKER_GL");
    if (off && *off && *off != '0') return false;
    void *lib = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!lib) return false;
    auto GetCurrentDisplay = (PFNEGLGETCURRENTDISPLAYPROC)dlsym(lib, "eglGetCurrentDisplay");
    auto GetCurrentContext = (PFNEGLGETCURRENTCONTEXTPROC)dlsym(lib, "eglGetCurrentContext");
    auto QueryContext = (PFNEGLQUERYCONTEXTPROC)dlsym(lib, "eglQueryContext");
    auto ChooseConfig = (PFNEGLCHOOSECONFIGPROC)dlsym(lib, "eglChooseConfig");
    auto CreateContext = (PFNEGLCREATECONTEXTPROC)dlsym(lib, "eglCreateContext");
    auto QueryString = (PFNEGLQUERYSTRINGPROC)dlsym(lib, "eglQueryString");
    auto QueryAPI = (PFNEGLQUERYAPIPROC)dlsym(lib, "eglQueryAPI");
    WorkerEGL w;
    w.MakeCurrent = (PFNEGLMAKECURRENTPROC)dlsym(lib, "eglMakeCurrent");
    w.BindAPI = (PFNEGLBINDAPIPROC)dlsym(lib, "eglBindAPI");
    w.DestroyContext = (PFNEGLDESTROYCONTEXTPROC)dlsym(lib, "eglDestroyContext");
    if (!GetCurrentDisplay || !GetCurrentContext || !QueryContext || !ChooseConfig || !CreateContext || !QueryString ||
        !QueryAPI || !w.MakeCurrent || !w.BindAPI || !w.DestroyContext)
        return false;
    EGLDisplay dpy = GetCurrentDisplay();
    EGLContext cur = GetCurrentContext();
    if (dpy == EGL_NO_DISPLAY || cur == EGL_NO_CONTEXT || QueryAPI() != EGL_OPENGL_API) return false;
    const char *ext = QueryString(dpy, EGL_EXTENSIONS);
    if (!ext || !strstr(ext, "EGL_KHR_surfaceless_context")) return false;
    EGLint cfgId = 0;
    if (!QueryContext(dpy, cur, EGL_CONFIG_ID, &cfgId)) return false;
    EGLint ca[] = {EGL_CONFIG_ID, cfgId, EGL_NONE};
    EGLConfig cfg = nullptr;
    EGLint n = 0;
    if (!ChooseConfig(dpy, ca, &cfg, 1, &n) || n < 1) return false;
    EGLint attrs[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                      EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    EGLContext ctx = CreateContext(dpy, cfg, cur, attrs);
    if (ctx == EGL_NO_CONTEXT) return false;
    w.dpy = dpy;
    w.ctx = ctx;
    m_wegl = new WorkerEGL(w);
    return true;
}

void Engine::DestroyWorkerContext()
{
    if (!m_wegl) return;
    m_wegl->DestroyContext(m_wegl->dpy, m_wegl->ctx);
    delete m_wegl;
    m_wegl = nullptr;
}

void Engine::TrashAsync(const std::vector<GLuint> &progs)
{
    std::lock_guard<std::mutex> lk(m_asyncTrashMx);
    m_asyncTrash.insert(m_asyncTrash.end(), progs.begin(), progs.end());
}

void Engine::StartWorker()
{
    if (m_workerRunning) return;
    if (!m_wegl) CreateWorkerContext();
    m_workerStop = false;
    m_workerRunning = true;
    m_worker = std::thread([this] { WorkerMain(); });
}

void Engine::StopWorker()
{
    if (!m_workerRunning) return;
    {
        std::lock_guard<std::mutex> lk(m_jobMutex);
        m_workerStop = true;
    }
    m_jobCv.notify_all();
    if (m_worker.joinable()) m_worker.join();
    m_workerRunning = false;
    DestroyWorkerContext();
}

static std::string SamplerRoot(const std::string &sampler, bool *isRand, int *randSlot, std::string *randPrefix)
{
    std::string root = sampler.compare(0, 8, "sampler_") == 0 ? sampler.substr(8) : sampler;
    if (root.size() > 3 && root[2] == '_') {
        char t0 = (char)toupper((unsigned char)root[0]), t1 = (char)toupper((unsigned char)root[1]);
        std::string t = {t0, t1};
        if (t == "FW" || t == "WF" || t == "FC" || t == "CF" || t == "PW" || t == "WP" || t == "PC" || t == "CP")
            root = root.substr(3);
        else
            root = root.substr(3);   // (MilkDrop peels any "XY_")
    }
    *isRand = false;
    if (root.size() >= 6 && root.compare(0, 4, "rand") == 0 && isdigit((unsigned char)root[4]) &&
        isdigit((unsigned char)root[5]) && (root.size() == 6 || root[6] == '_')) {
        int slot = (root[4] - '0') * 10 + (root[5] - '0');
        if (slot <= 15) {
            *isRand = true;
            *randSlot = slot;
            *randPrefix = root.size() > 7 ? root.substr(7) : "";
        }
    }
    return root;
}

void Engine::WorkerMain()
{
    if (m_wegl) {
        m_wegl->BindAPI(EGL_OPENGL_API);
        m_workerGL = m_wegl->MakeCurrent(m_wegl->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, m_wegl->ctx) == EGL_TRUE;
    }
    for (;;) {
        std::shared_ptr<PresetJob> job;
        {
            std::unique_lock<std::mutex> lk(m_jobMutex);
            m_jobCv.wait(lk, [this] { return m_workerStop || !m_jobQueue.empty(); });
            if (m_workerStop) {
                if (m_workerGL) m_wegl->MakeCurrent(m_wegl->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
                m_workerGL = false;
                return;
            }
            job = m_jobQueue.front();
            m_jobQueue.pop_front();
        }
        if (!job->cancelled) m_tex.WarmIndex(job->presetDir);
        for (int s = 0; s < 2; s++)
            for (int k = 0; k < 2 + NUM_BUFFERS; k++) {
                ShaderWork &w = job->work[s][k];
                if (!w.active || job->cancelled) continue;
                std::string hlsl, err;
                ShaderBuildOpts bo;
                bo.common = w.common;
                bool ok = BuildShaderHLSL(w.text.c_str(), (ShaderKind)w.kind, hlsl, err, &bo);
                if (ok) {
                    ok = TranslateShader(hlsl, w.ts);
                    if (!ok) err = w.ts.error;
                }
                if (!ok) {
                    w.err = err;
                    std::string h2, e2;
                    TranslatedShader t2;
                    if (!w.fallbackText.empty() && BuildShaderHLSL(w.fallbackText.c_str(), (ShaderKind)w.kind, h2, e2) &&
                        TranslateShader(h2, t2)) {
                        w.ts = t2;
                        w.fallback = true;
                        ok = true;
                    }
                }
                w.ok = ok;
                if (!ok) continue;
                if (m_workerGL) {
                    // compile and link here, in the shared context
                    w.pp = StartShaderProgram(w.kind, w.ts.glsl);
                    w.prog = FinishShaderProgram(w.pp, w.linkLog);
                    w.compiled = true;
                }
                // decode the textures now, so that the render thread only uploads them
                for (const ShaderSampler &ss : w.ts.samplers) {
                    bool isRand = false;
                    int slot = 0;
                    std::string prefix;
                    std::string root = SamplerRoot(ss.name, &isRand, &slot, &prefix);
                    if (root == "main" || root == "md3_main_" || root == "blur1" || root == "blur2" || root == "blur3")
                        continue;
                    if (root == "bufA" || root == "bufB" || root == "bufC" || root == "bufD" || root == "fft" ||
                        root == "wave" || root == "webcam")
                        continue;
                    if (root.compare(0, 6, "noise_") == 0 || root.compare(0, 8, "noisevol") == 0)
                        continue;
                    if (isRand) {
                        std::string picked;
                        if (m_tex.PickRandom(prefix, picked)) w.randPick[slot] = picked;
                        root = picked;
                    }
                    if (!root.empty()) {
                        std::string path;
                        m_tex.Resolve(root, job->presetDir, path);
                        w.resolved[root] = path;
                        if (!path.empty()) m_tex.Predecode(root, job->presetDir, m_workerGL);
                    }
                }
            }
        for (const std::string &nm : job->spriteNames) {
            if (job->cancelled) break;
            std::string p = ResolveCaselessPath(job->spriteBases, nm);
            if (!p.empty()) m_tex.PreloadImage(p, m_workerGL);
        }
        if (m_workerGL) glFinish();   // everything made here is complete before the render thread uses it
        job->translated = true;
    }
}

// ------------------------------------------------------------------ job creation
static std::string DirOf(const std::string &path)
{
    size_t s = path.find_last_of('/');
    return (s == std::string::npos) ? std::string(".") : path.substr(0, s);
}

static std::string BaseNameNoExt(const std::string &path)
{
    size_t s = path.find_last_of('/');
    std::string b = (s == std::string::npos) ? path : path.substr(s + 1);
    size_t d = b.find_last_of('.');
    if (d != std::string::npos && d > 0)
        b = b.substr(0, d);
    return b;
}

void Engine::FillShaderWork(PresetJob *j, int s)
{
    CState *st = j->st[s];
    j->engine = this;
    for (const SpriteDef &d : st->m_sprites) j->spriteNames.push_back(d.name);
    if (!st->m_sprites.empty() && j->spriteBases.empty()) j->spriteBases = SpriteBases(j->path);
    char gen[MAX_BIGSTRING_LEN];
    for (int k = 0; k < 2; k++) {
        ShaderWork &w = j->work[s][k];
        w.kind = k;
        int ver = k == 0 ? st->m_nWarpPSVersion : st->m_nCompPSVersion;
        w.active = (ver > 0) && m_shadersReady;
        if (!w.active) continue;
        w.text = k == 0 ? st->m_szWarpShadersText : st->m_szCompShadersText;
        if (k == 0)
            GenWarpPShaderText(gen, st->m_fDecay.eval(-1), st->m_bTexWrap);
        else
            GenCompPShaderText(gen, st->m_fGammaAdj.eval(-1), st->m_fVideoEchoAlpha.eval(-1), st->m_fVideoEchoZoom.eval(-1),
                               st->m_nVideoEchoOrientation, st->m_fShader.eval(-1), st->m_bBrighten, st->m_bDarken,
                               st->m_bSolarize, st->m_bInvert);
        w.fallbackText = gen;
        w.common = st->m_szCommon;
    }
    // MilkDrop 3 buffers: no fallback (a failing buffer stays black)
    for (int b = 0; b < NUM_BUFFERS; b++) {
        ShaderWork &w = j->work[s][2 + b];
        w.kind = SK_BUF;
        w.active = !st->m_szBuf[b].empty() && m_shadersReady;
        if (!w.active) continue;
        w.text = st->m_szBuf[b];
        w.fallbackText.clear();
        w.common = st->m_szCommon;
    }
}

void Engine::Submit(const std::shared_ptr<PresetJob> &j)
{
    StartWorker();
    {
        std::lock_guard<std::mutex> lk(m_jobMutex);
        m_jobQueue.push_back(j);
    }
    m_jobCv.notify_one();
}

std::shared_ptr<PresetJob> Engine::NewLoadJob(const std::string &text, const std::string &name, const std::string &path,
                                              unsigned flags, CState *donor)
{
    auto j = std::make_shared<PresetJob>();
    j->id = ++m_jobIds;
    j->kind = JOB_LOAD;
    j->path = path;
    j->name = name;
    j->presetDir = path.empty() ? std::string() : DirOf(path);
    j->lockEpoch = m_lockEpoch;
    j->serialAtStart = m_presetSerial;
    j->st[0] = new CState(this);
    m_captureErrors = &j->errors;
    MD3_TIMING("import", j->st[0]->Import(text, name, GetTime(), flags, donor));
    m_captureErrors = nullptr;
    FillShaderWork(j.get(), 0);
    return j;
}

unsigned Engine::LockFlags() const
{
    unsigned f = STATE_ALL;
    if (m_shaderLock & 1) f &= ~STATE_COMP;
    if (m_shaderLock & 2) f &= ~STATE_WARP;
    return f;
}

void Engine::Request(const std::shared_ptr<PresetJob> &j)
{
    j->requested = true;
    if (m_activeJob) m_activeJob->cancelled = true;
    m_activeJob = j;
    if (!j->translated && j->glStage == 0 && !j->queued) {
        j->queued = true;
        Submit(j);
    }
}

bool Engine::LoadPresetText(const std::string &text, const std::string &name, float fBlendTime)
{
    return LoadPresetTextPath(text, name, m_requestPath, fBlendTime, -1);
}

bool Engine::LoadPresetTextPath(const std::string &text, const std::string &name, const std::string &path, float fBlendTime,
                                int playlistIndex)
{
    DoubleInfo d;
    if (ParseDoubleText(text, d))
        return LoadDouble(d, name, path, fBlendTime, playlistIndex);
    bool locked = (m_shaderLock != 0) && !m_pState->m_szDesc.empty();
    auto j = NewLoadJob(text, name, path, locked ? LockFlags() : STATE_ALL, locked ? m_pState : nullptr);
    j->blend = fBlendTime;
    j->playlistIndex = playlistIndex;
    Request(j);
    return true;
}

bool Engine::LoadDouble(const DoubleInfo &d, const std::string &name, const std::string &path, float fBlendTime, int playlistIndex)
{
    auto j = std::make_shared<PresetJob>();
    j->id = ++m_jobIds;
    j->kind = JOB_DOUBLE;
    j->path = path;
    j->name = name;
    j->presetDir = path.empty() ? std::string() : DirOf(path);
    j->blend = fBlendTime;
    j->playlistIndex = playlistIndex;
    j->dbl = d;
    m_captureErrors = &j->errors;
    for (int s = 0; s < 2; s++) {
        j->st[s] = new CState(this);
        const std::string &t = s == 0 ? d.text1 : d.text2;
        std::string nm = s == 0 ? d.name1 : d.name2;
        if (nm.empty()) nm = name + (s == 0 ? " (1)" : " (2)");
        j->st[s]->Import(t, nm, GetTime());
        FillShaderWork(j.get(), s);
    }
    m_captureErrors = nullptr;
    Request(j);
    return true;
}

bool Engine::LoadPresetFile(const std::string &path, float fBlendTime)
{
    std::string text;
    if (!ReadFileText(path, text)) {
        AddError(("preset not found: " + BaseNameNoExt(path)).c_str());
        return false;
    }
    return LoadPresetTextPath(text, BaseNameNoExt(path), path, fBlendTime, -1);
}

bool Engine::ReadFileText(const std::string &path, std::string &out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

bool Engine::LoadPending() const
{
    return m_activeJob != nullptr || m_compJob != nullptr;
}

// ------------------------------------------------------------------ render-thread service
void Engine::StartGLStage(PresetJob *j)
{
    for (int s = 0; s < 2; s++)
        for (int k = 0; k < 2 + NUM_BUFFERS; k++) {
            ShaderWork &w = j->work[s][k];
            if (!w.active || !w.ok || w.compiled) continue;
            w.pp = StartShaderProgram(w.kind, w.ts.glsl);
        }
    j->glStage = 1;
}

bool Engine::GLStageReady(PresetJob *j)
{
    for (int s = 0; s < 2; s++)
        for (int k = 0; k < 2 + NUM_BUFFERS; k++) {
            ShaderWork &w = j->work[s][k];
            if (w.active && w.ok && !w.compiled && !ShaderProgramReady(w.pp)) return false;
        }
    return true;
}

void Engine::FinishGLStage(PresetJob *j)
{
    PinLiveTextures();
    for (int s = 0; s < 2; s++) {
        CState *st = j->kind == JOB_COMP ? j->target[s] : j->st[s];
        for (int k = 0; k < 2 + NUM_BUFFERS; k++) {
            ShaderWork &w = j->work[s][k];
            if (!w.active) continue;
            PShaderInfo *si = k == 0 ? &j->set[s].warp : k == 1 ? &j->set[s].comp : &j->set[s].buf[k - 2];
            si->Release();
            const char *desc = st ? st->m_szDesc.c_str() : "";
            if (w.ok) {
                std::string log;
                GLuint prog;
                if (w.compiled) {
                    prog = w.prog;
                    w.prog = 0;
                    log = w.linkLog;
                } else {
                    prog = FinishShaderProgram(w.pp, log);
                }
                if (prog) {
                    si->prog = prog;
                    si->fallback = w.fallback;
                    CacheParams(si, w.ts, w.randPick, desc, j->presetDir, &j->errors, &w.resolved);
                } else {
                    w.err = "GLSL: " + log;
                    w.fallback = false;
                }
            }
            if (!w.err.empty()) {
                static const char *labels[] = {"warp", "comp", "bufA", "bufB", "bufC", "bufD"};
                std::string e = FormatShaderError(w.err, labels[k]);
                char msg[512];
                if (k < 2)
                    snprintf(msg, sizeof(msg), "preset \"%s\": error compiling %s shader: %s", desc,
                             k == 0 ? "warp" : "composite", e.substr(0, 300).c_str());
                else
                    snprintf(msg, sizeof(msg), "preset \"%s\": error compiling buffer %c: %s", desc, 'A' + (k - 2),
                             e.substr(0, 300).c_str());
                j->errors.push_back(msg);
                m_shaderLog = w.err;
            }
        }
    }
    j->glStage = 2;
}

void Engine::ServiceJobs()
{
    {
        std::lock_guard<std::mutex> lk(m_asyncTrashMx);
        for (GLuint p : m_asyncTrash) glDeleteProgram(p);
        m_asyncTrash.clear();
    }
    for (int pass = 0; pass < 3; pass++) {
        PresetJob *j = pass == 0 ? m_activeJob.get() : pass == 1 ? m_prefetch.get() : m_compJob.get();
        if (!j) continue;
        if (j->glStage == 0 && j->translated) MD3_TIMING("start GL", StartGLStage(j));
        if (j->glStage == 1 && GLStageReady(j)) MD3_TIMING("finish GL", FinishGLStage(j));
    }
    if (m_compJob && m_compJob->glStage == 2) {
        CommitComp(m_compJob.get());
        m_compJob.reset();
    }
    if (m_activeJob && m_activeJob->glStage == 2) {
        auto j = m_activeJob;
        m_activeJob.reset();
        MD3_TIMING("commit", Commit(j.get()));
        m_framesSinceCommit = 0;
    }
    m_framesSinceCommit++;
    // prepare the next preset, a few frames after a change
    if (!m_activeJob && !m_prefetch && m_bPrefetch && m_framesSinceCommit > 2 && !m_playlist.empty())
        MD3_TIMING("prefetch", StartPrefetch());
    if (m_prefetch && m_shaderLock != 0 && m_prefetch->lockEpoch != m_lockEpoch)
        m_prefetch.reset();
}

void Engine::TrashSet(PShaderSet &s)
{
    for (PShaderInfo *si : {&s.warp, &s.comp, &s.buf[0], &s.buf[1], &s.buf[2], &s.buf[3]}) {
        if (si->prog) m_progTrash.push_back(si->prog);
        si->prog = 0;
        si->Release();
    }
    s.FreeTargets();
}

void Engine::UpdateShaderStatus()
{
    m_shaderStatus = 0;
    if (m_pState->m_nWarpPSVersion > 0) m_shaderStatus |= 1 | (m_shaders.warp.fallback || !m_shaders.warp.prog ? 2 : 0);
    if (m_pState->m_nCompPSVersion > 0) m_shaderStatus |= 4 | (m_shaders.comp.fallback || !m_shaders.comp.prog ? 8 : 0);
}

void Engine::Commit(PresetJob *j)
{
    float now = GetTime();
    m_presetErrors.clear();
    for (const std::string &e : j->errors) AddError(e.c_str());
    bool haveOld = !m_pState->m_szDesc.empty() && m_nTexSizeX > 0;
    float blend = haveOld ? j->blend : 0.0f;

    if (j->kind == JOB_DOUBLE) {
        delete m_pOldState;
        delete m_pState;
        TrashSet(m_OldShaders);
        TrashSet(m_shaders);
        m_pOldState = j->st[0];
        m_pState = j->st[1];
        j->st[0] = j->st[1] = nullptr;
        m_OldShaders = std::move(j->set[0]);
        m_shaders = std::move(j->set[1]);
        j->set[0] = PShaderSet();
        j->set[1] = PShaderSet();
        m_pOldState->m_fPresetStartTime = now;
        m_pState->m_fPresetStartTime = now;
        m_pOldState->m_nStartFrame = m_frame;
        m_pState->m_nStartFrame = m_frame;
        m_pOldState->m_dAnimTime = m_pState->m_dAnimTime = now - m_fStartTime;
        m_doubleShown = true;
        m_bPatternBlend = true;
        m_curPattern = j->dbl.pattern;
        m_doubleProgress = j->dbl.progress;
        m_curDir = j->dbl.direction;
        for (int i = 0; i < 5; i++) m_patRand[i] = j->dbl.rnd[i];
        m_forcedProgress = -1;
        m_pState->m_bBlending = true;
        m_pState->m_fBlendStartTime = now - 1000.0f;   // already at its progress
        m_pState->m_fBlendDuration = 1.0f;
        m_pState->m_fBlendProgress = 1.0f;
        m_pOldState->m_bBlending = false;
        m_pathOld = j->path;
        m_pathCur = j->path;
    } else {
        CState *ns = j->st[0];
        j->st[0] = nullptr;
        ns->m_fPresetStartTime = now;
        ns->m_nStartFrame = m_frame;
        ns->m_dAnimTime = now - m_fStartTime;
        bool replOld = j->replaceOld && m_pOldState && !m_pOldState->m_szDesc.empty();
        if (j->replaceCurrent || replOld) {
            CState *&tgt = replOld ? m_pOldState : m_pState;
            PShaderSet &set = replOld ? m_OldShaders : m_shaders;
            bool b = tgt->m_bBlending;
            float st = tgt->m_fBlendStartTime, du = tgt->m_fBlendDuration, pr = tgt->m_fBlendProgress;
            ns->m_dAnimTime = tgt->m_dAnimTime;        // the preset's clock goes on
            // phase 5: the .milk3 buffers keep their picture (EnsureBufTarget re-creates them only
            // when the size, format or mipmapping changed), as the main feedback picture does
            for (int i = 0; i < NUM_BUFFERS; i++)
                if (!j->set[0].bt[i].tex[0] && set.bt[i].tex[0]) { j->set[0].bt[i] = set.bt[i]; set.bt[i] = BufTarget(); }
            delete tgt;
            TrashSet(set);
            tgt = ns;
            set = std::move(j->set[0]);
            j->set[0] = PShaderSet();
            tgt->m_bBlending = b;
            tgt->m_fBlendStartTime = st;
            tgt->m_fBlendDuration = du;
            tgt->m_fBlendProgress = pr;
            if (!j->path.empty()) (replOld ? m_pathOld : m_pathCur) = j->path;
        } else if (m_doubleMode && haveOld) {
            m_doubleShown = true;
            if (m_blockedSlot == 2) {
                // preset 2 stays; the new one replaces preset 1
                delete m_pOldState;
                TrashSet(m_OldShaders);
                m_pOldState = ns;
                m_OldShaders = std::move(j->set[0]);
                j->set[0] = PShaderSet();
                m_pathOld = j->path;
            } else {
                if (m_blockedSlot == 1) {
                    // preset 1 stays; the new one replaces preset 2
                    delete m_pState;
                    TrashSet(m_shaders);
                } else {
                    delete m_pOldState;
                    TrashSet(m_OldShaders);
                    m_pOldState = m_pState;
                    m_OldShaders = std::move(m_shaders);
                    m_pathOld = m_pathCur;
                }
                m_pState = ns;
                m_shaders = std::move(j->set[0]);
                j->set[0] = PShaderSet();
                m_pathCur = j->path;
                m_pOldState->m_bBlending = false;
                // the new preset grows to the double preset's progress
                if (m_curPattern < 0 || m_patternMode == MD3_PATTERN_RANDOM) PickPatternForBlend();
                m_bPatternBlend = true;
                m_pState->m_bBlending = true;
                m_pState->m_fBlendStartTime = now;
                m_pState->m_fBlendDuration = std::max(0.001f, blend);
                m_pState->m_fBlendProgress = blend < 0.001f ? 1.0f : 0.0f;
            }
            if (m_blockedSlot == 2) {
                m_pOldState->m_bBlending = false;
            }
        } else {
            delete m_pOldState;
            TrashSet(m_OldShaders);
            m_pOldState = m_pState;
            m_OldShaders = std::move(m_shaders);
            m_pathOld = m_pathCur;
            m_pState = ns;
            m_shaders = std::move(j->set[0]);
            j->set[0] = PShaderSet();
            m_pathCur = j->path;
            m_pOldState->m_bBlending = false;
            m_doubleShown = false;
            if (m_doubleMode) {
                // first preset of a double preset: nothing to pair it with yet
                m_pState->m_bBlending = false;
            } else if (blend >= 0.001f) {
                PickPatternForBlend();
                if (m_bPatternBlend) {
                    m_pState->m_bBlending = true;
                    m_pState->m_fBlendStartTime = now;
                    m_pState->m_fBlendDuration = blend;
                    m_pState->m_fBlendProgress = 0;
                } else {
                    RandomizeBlendPattern();
                    m_pState->StartBlendFrom(m_pOldState, now, blend);
                }
            }
        }
    }
    if (j->playlistIndex >= 0) m_nCurrentPreset = j->playlistIndex;
    m_currentPath = m_pathCur;
    m_fPresetStartTime = now;
    m_fNextPresetTime = -1.0f;   // recomputed on the next frame
    if (!j->replaceCurrent && !j->replaceOld) {
        m_f11Index = -1;
        m_colorUndo.clear();
    }
    m_presetSerial++;
    m_tex.OnPresetLoaded();
    UpdateShaderStatus();
    LaunchPresetSprites();
}

void Engine::CommitComp(PresetJob *j)
{
    for (int s = 0; s < 2; s++) {
        CState *t = j->target[s];
        if (!t) continue;
        bool isCur = (t == m_pState), isOld = (t == m_pOldState);
        if (!isCur && !isOld) continue;
        strncpy(t->m_szCompShadersText, j->newComp[s].c_str(), MAX_BIGSTRING_LEN - 1);
        t->m_szCompShadersText[MAX_BIGSTRING_LEN - 1] = 0;
        if (t->m_nCompPSVersion < 2) t->m_nCompPSVersion = 2;
        t->m_nMaxPSVersion = std::max(t->m_nWarpPSVersion, t->m_nCompPSVersion);
        t->m_nMinPSVersion = std::min(t->m_nWarpPSVersion, t->m_nCompPSVersion);
        PShaderSet &dst = isCur ? m_shaders : m_OldShaders;
        if (dst.comp.prog) m_progTrash.push_back(dst.comp.prog);
        dst.comp.prog = 0;
        dst.comp.Release();
        dst.comp = std::move(j->set[s].comp);
        j->set[s].comp = PShaderInfo();
    }
    for (const std::string &e : j->errors) AddError(e.c_str());
    m_lockEpoch++;
    UpdateShaderStatus();
}

// ------------------------------------------------------------------ preset list
void Engine::SetPlaylist(const std::vector<std::string> &paths)
{
    m_playlist = paths;
    m_history.clear();
    m_historyPos = -1;
    m_nCurrentPreset = -1;
    m_prefetch.reset();
}

static bool HasPixelShaders(const std::string &text)
{
    for (const char *key : {"warp_1=", "comp_1="}) {
        size_t p = text.find(key);
        while (p != std::string::npos) {
            if (p == 0 || text[p - 1] == '\n' || text[p - 1] == '\r')
                return true;
            p = text.find(key, p + 1);
        }
    }
    return false;
}

bool Engine::PickNext(int &idx, std::string &text)
{
    int n = (int)m_playlist.size();
    if (n == 0) return false;
    idx = m_nCurrentPreset;
    for (int attempt = 0; attempt < 64; attempt++) {
        if (m_bSequentialPresetOrder) {
            idx = (idx + 1) % n;
        } else {
            idx = rand() % n;
            if (n > 1)
                while (idx == m_nCurrentPreset) idx = rand() % n;
        }
        if (!ReadFileText(m_playlist[idx], text))
            continue;
        if (m_bSkipShaderPresets && n > 1 && HasPixelShaders(text))
            continue;
        return true;
    }
    return false;
}

void Engine::StartPrefetch()
{
    int idx;
    std::string text;
    if (!PickNext(idx, text)) return;
    DoubleInfo d;
    std::shared_ptr<PresetJob> j;
    const std::string &path = m_playlist[idx];
    if (ParseDoubleText(text, d)) {
        // double presets are not kept warm (they replace both presets)
        return;
    }
    bool locked = (m_shaderLock != 0) && !m_pState->m_szDesc.empty();
    j = NewLoadJob(text, BaseNameNoExt(path), path, locked ? LockFlags() : STATE_ALL, locked ? m_pState : nullptr);
    j->playlistIndex = idx;
    j->queued = true;
    m_prefetch = j;
    Submit(j);
}

void Engine::PushHistory(int idx)
{
    if (m_historyPos + 1 < (int)m_history.size())
        m_history.resize(m_historyPos + 1);
    m_history.push_back(idx);
    if (m_history.size() > 1000)
        m_history.erase(m_history.begin(), m_history.begin() + (m_history.size() - 1000));
    m_historyPos = (int)m_history.size() - 1;
}

bool Engine::LoadRandomPreset(float fBlendTime)
{
    if (m_playlist.empty())
        return false;
    if (m_prefetch && (m_shaderLock == 0 || m_prefetch->lockEpoch == m_lockEpoch)) {
        auto j = m_prefetch;
        m_prefetch.reset();
        j->blend = fBlendTime;
        PushHistory(j->playlistIndex);
        Request(j);
        return true;
    }
    int idx;
    std::string text;
    if (!PickNext(idx, text)) {
        AddError("no usable preset found");
        m_fNextPresetTime = -1;
        return false;
    }
    PushHistory(idx);
    m_prefetch.reset();
    return LoadPresetTextPath(text, BaseNameNoExt(m_playlist[idx]), m_playlist[idx], fBlendTime, idx);
}

bool Engine::LoadIndex(int idx, float fBlendTime)
{
    if (idx < 0 || idx >= (int)m_playlist.size()) return false;
    std::string text;
    if (!ReadFileText(m_playlist[idx], text)) {
        AddError(("preset not found: " + BaseNameNoExt(m_playlist[idx])).c_str());
        return false;
    }
    return LoadPresetTextPath(text, BaseNameNoExt(m_playlist[idx]), m_playlist[idx], fBlendTime, idx);
}

bool Engine::NextPreset(float fBlendTime)
{
    if (!m_bSequentialPresetOrder && m_historyPos + 1 < (int)m_history.size()) {
        m_historyPos++;
        return LoadIndex(m_history[m_historyPos], fBlendTime);
    }
    return LoadRandomPreset(fBlendTime);
}

bool Engine::PrevPreset(float fBlendTime)
{
    int n = (int)m_playlist.size();
    if (n == 0)
        return false;
    if (m_bSequentialPresetOrder) {
        int idx = (m_nCurrentPreset - 1 + n) % n;
        m_prefetch.reset();
        return LoadIndex(idx, fBlendTime);
    }
    if (m_historyPos > 0) {
        m_historyPos--;
        return LoadIndex(m_history[m_historyPos], fBlendTime);
    }
    return false;
}

// ------------------------------------------------------------------ locks, mash-ups, undo
void Engine::SetShaderLock(int mode)
{
    m_shaderLock = mode & 3;
    m_lockEpoch++;
    m_prefetch.reset();
}

void Engine::CycleShaderLock()
{
    // vis_milk2 order: comp, warp, both, none
    int next = (m_shaderLock == 0) ? 1 : (m_shaderLock == 1) ? 2 : (m_shaderLock == 2) ? 3 : 0;
    SetShaderLock(next);
}

void Engine::PushUndo(std::vector<UndoEntry> &stack)
{
    UndoEntry u;
    u.text = m_pState->ExportText(true);
    u.name = m_pState->m_szDesc;
    u.path = m_pathCur;
    stack.push_back(u);
    if (stack.size() > 3) stack.erase(stack.begin());
}

bool Engine::ReplaceCurrent(CState *ns, const std::string &path)
{
    auto j = std::make_shared<PresetJob>();
    j->id = ++m_jobIds;
    j->kind = JOB_LOAD;
    j->replaceCurrent = true;
    j->path = path;
    j->presetDir = path.empty() ? std::string() : DirOf(path);
    j->st[0] = ns;
    FillShaderWork(j.get(), 0);
    m_lockEpoch++;
    m_prefetch.reset();
    Request(j);
    return true;
}

// phase 5 (editor): the edited preset replaces the one on screen at once, without a blend; the
// feedback picture and the buffers stay. slot 1 = preset 1 of a double preset (when one is shown)
bool Engine::ApplyEdit(const std::string &text, const std::string &name, const std::string &path, int slot)
{
    DoubleInfo d;
    if (ParseDoubleText(text, d)) return LoadDouble(d, name, path, 0.0f, -1);
    if (m_pState->m_szDesc.empty()) return LoadPresetTextPath(text, name, path, 0.0f, -1);
    bool old = (slot == 1) && DoubleShown();
    auto j = std::make_shared<PresetJob>();
    j->id = ++m_jobIds;
    j->kind = JOB_LOAD;
    j->replaceCurrent = !old;
    j->replaceOld = old;
    j->path = path;
    j->name = name;
    j->presetDir = path.empty() ? std::string() : DirOf(path);
    j->st[0] = new CState(this);
    m_captureErrors = &j->errors;
    j->st[0]->Import(text, name, GetTime());
    m_captureErrors = nullptr;
    FillShaderWork(j.get(), 0);
    m_lockEpoch++;
    m_prefetch.reset();
    Request(j);
    return true;
}

bool Engine::SetPresetValues(const std::string &text, int slot)
{
    CState *s = (slot == 1 && DoubleShown()) ? m_pOldState : m_pState;
    if (!s || s->m_szDesc.empty()) return false;
    s->ApplyValues(text);
    return true;
}

bool Engine::RandomPresetText(std::string &text, std::string &name, std::string &path)
{
    int n = (int)m_playlist.size();
    if (n == 0) return false;
    for (int attempt = 0; attempt < 16; attempt++) {
        int idx = rand() % n;
        if (!ReadFileText(m_playlist[idx], text)) continue;
        DoubleInfo d;
        if (ParseDoubleText(text, d)) text = d.text2;   // (a part of a double preset)
        name = BaseNameNoExt(m_playlist[idx]);
        path = m_playlist[idx];
        return true;
    }
    return false;
}

bool Engine::MiniMashup()
{
    // vis_milk2 'a': a random preset, with the warp shader of another and the comp shader of a third
    std::string t1, n1, p1, t2, n2, p2, t3, n3, p3;
    if (!RandomPresetText(t1, n1, p1) || !RandomPresetText(t2, n2, p2) || !RandomPresetText(t3, n3, p3))
        return false;
    if (!m_pState->m_szDesc.empty()) PushUndo(m_miniUndo);
    CState *ns = new CState(this);
    m_captureErrors = &m_mashErrors;
    ns->Import(t1, n1, GetTime());
    ns->Import(t2, n1, GetTime(), STATE_WARP, ns);
    ns->Import(t3, n1, GetTime(), STATE_COMP, ns);
    m_captureErrors = nullptr;
    ns->m_szDesc = n1 + " (mini mash-up)";
    return ReplaceCurrent(ns, p1);
}

bool Engine::DeepMashup()
{
    // all five parts (general, motion + equations, waves / shapes, warp shader, comp shader)
    // from five random presets
    std::string t[5], n[5], p[5];
    for (int i = 0; i < 5; i++)
        if (!RandomPresetText(t[i], n[i], p[i])) return false;
    if (!m_pState->m_szDesc.empty()) PushUndo(m_deepUndo);
    CState *ns = new CState(this);
    m_captureErrors = &m_mashErrors;
    ns->Import(t[0], n[0], GetTime());
    const unsigned parts[4] = {STATE_MOTION, STATE_WAVE, STATE_WARP, STATE_COMP};
    for (int i = 0; i < 4; i++)
        ns->Import(t[i + 1], n[0], GetTime(), parts[i], ns);
    m_captureErrors = nullptr;
    ns->m_szDesc = n[0] + " (deep mash-up)";
    return ReplaceCurrent(ns, p[0]);
}

bool Engine::LoadMashup(const std::string paths[5])
{
    // the M menu: for each part, a preset file ("" = keep the current preset's part)
    if (m_pState->m_szDesc.empty()) return false;
    PushUndo(m_deepUndo);
    CState *ns = new CState(this);
    std::string cur = m_pState->ExportText(true);
    m_captureErrors = &m_mashErrors;
    ns->Import(cur, m_pState->m_szDesc, GetTime());
    const unsigned parts[5] = {STATE_GENERAL, STATE_MOTION, STATE_WAVE, STATE_WARP, STATE_COMP};
    bool any = false;
    for (int i = 0; i < 5; i++) {
        if (paths[i].empty()) continue;
        std::string text;
        if (!ReadFileText(paths[i], text)) continue;
        DoubleInfo d;
        if (ParseDoubleText(text, d)) text = d.text2;
        ns->Import(text, ns->m_szDesc, GetTime(), parts[i], ns);
        any = true;
    }
    m_captureErrors = nullptr;
    if (!any) { delete ns; m_deepUndo.pop_back(); return false; }
    std::string base = m_pState->m_szDesc;
    size_t k = base.find(" (mash-up)");
    if (k != std::string::npos) base = base.substr(0, k);
    ns->m_szDesc = base + " (mash-up)";
    return ReplaceCurrent(ns, m_pathCur);
}

bool Engine::Undo(int which)
{
    std::vector<UndoEntry> &s = which == 0 ? m_miniUndo : m_deepUndo;
    if (s.empty()) return false;
    UndoEntry u = s.back();
    s.pop_back();
    CState *ns = new CState(this);
    m_captureErrors = &m_mashErrors;
    ns->Import(u.text, u.name, GetTime());
    m_captureErrors = nullptr;
    return ReplaceCurrent(ns, u.path);
}

bool Engine::RandomShaderPart(bool warp)
{
    // vis_milk2 '!' / '@': the current preset with the warp / comp shader of a random preset
    std::string t, n, p;
    if (!RandomPresetText(t, n, p) || m_pState->m_szDesc.empty()) return false;
    CState *ns = new CState(this);
    std::string cur = m_pState->ExportText(true);
    m_captureErrors = &m_mashErrors;
    ns->Import(cur, m_pState->m_szDesc, GetTime());
    ns->Import(t, m_pState->m_szDesc, GetTime(), warp ? STATE_WARP : STATE_COMP, ns);
    m_captureErrors = nullptr;
    return ReplaceCurrent(ns, m_pathCur);
}

std::string Engine::ExportPresetText(int slot) const
{
    if (slot == 2 && DoubleShown())
        return ExportDoubleText();
    const CState *s = (slot == 1) ? m_pOldState : m_pState;
    return s->ExportText(false);
}

} // namespace md3

namespace md3 {
bool Engine::PrefetchReady() const { return m_prefetch && m_prefetch->glStage == 2; }
}
