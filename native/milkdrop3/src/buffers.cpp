/*
  Wavedeck MilkDrop 3 engine - phase 4: .milk3 buffers A..D, the audio textures (sampler_fft,
  sampler_wave), the MilkDrop 3 read-only values (beat, bands, voice, DAW, mouse, webcam) and
  the "draw into" targets of waves and shapes.

  Behaviour follows the MilkDrop 3.40 manual (clean-room, our own code):
   - order of one frame: per-frame -> per-vertex -> buffers A, B, C, D -> warp -> waves/shapes ->
     comp; a buffer reads an earlier buffer of the same frame, itself and later buffers from the
     last frame; warp and comp read this frame's buffers;
   - bufX_format 16 (half float, default) / 32 (float), bufX_mipmap, bufX_scale 0.125 .. 4;
   - draw into: Normal (the main picture), Buffer A..D (right after that buffer's pass), Comp
     (only the picture the comp reads), Top (over the finished picture);
   - webcam: no capture here - the values stay 0 and sampler_webcam is black.
*/
#include "engine.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <sys/time.h>

namespace md3 {

void PShaderSet::FreeTargets()
{
    for (auto &t : bt) {
        if (t.fbo[0] || t.fbo[1]) glDeleteFramebuffers(2, t.fbo);
        if (t.tex[0] || t.tex[1]) glDeleteTextures(2, t.tex);
        t = BufTarget();
    }
}

void Engine::SetMouse(float x, float y, int buttons)
{
    bool inside = x >= 0 && y >= 0 && x <= 1 && y <= 1;
    m_mouseX = inside ? x : -1.0f;
    m_mouseY = inside ? y : -1.0f;
    int prev = m_mouseButtons;
    m_mouseButtons = buttons;
    float W = (float)std::max(1, m_nTexSizeX), H = (float)std::max(1, m_nTexSizeY);
    if ((buttons & 1) && !(prev & 1) && inside) {
        m_clickX = x * W;
        m_clickY = (1.0f - y) * H;
    }
    if ((prev & 1) && !(buttons & 1)) m_mouseReleased = true;
    if ((buttons & 1) && inside) {
        m_dragX = x * W;
        m_dragY = (1.0f - y) * H;
    }
}

void Engine::ComputeExtraVars()
{
    const AudioAnalyzer &a = m_audio;
    double *e = m_extra;
    e[0] = a.beat_pulse; e[1] = a.beat_phase; e[2] = a.beat_bpm; e[3] = a.beat_conf;
    e[4] = a.beat_count; e[5] = a.bar_phase;
    e[6] = a.onset; e[7] = a.onset_kick; e[8] = a.onset_snare; e[9] = a.onset_hat;
    for (int i = 0; i < 8; i++) { e[10 + i] = a.band[i]; e[18 + i] = a.band_att[i]; }
    e[26] = a.voice; e[27] = a.voice_att;
    // DAW (MilkDrop3 Send plug-in): not available here - 0, except the 4/4 signature
    e[28] = 0; e[29] = 0; e[30] = 0; e[31] = 0; e[32] = 0; e[33] = 4; e[34] = 4;
    // mouse: x 0..1, y 0..1 pointing up, z = left button; -1 outside the window
    bool inside = m_mouseX >= 0;
    e[35] = inside ? m_mouseX : -1.0;
    e[36] = inside ? 1.0 - m_mouseY : -1.0;
    e[37] = (m_mouseButtons & 1) ? 1.0 : 0.0;
    // webcam: no capture
    e[38] = e[39] = e[40] = e[41] = e[42] = 0;
}

void Engine::UpdateAudioTextures()
{
    if (!m_shadersReady) return;
    if (!m_fftTex) {
        GLuint t[3];
        glGenTextures(3, t);
        m_fftTex = t[0];
        m_waveTex = t[1];
        m_blackTex = t[2];
        std::vector<float> z(AudioAnalyzer::FFT_TEX_W * 2, 0.0f);
        glBindTexture(GL_TEXTURE_2D, m_fftTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, AudioAnalyzer::FFT_TEX_W, 2, 0, GL_RED, GL_FLOAT, z.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glBindTexture(GL_TEXTURE_2D, m_waveTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, NUM_WAVEFORM_SAMPLES, 2, 0, GL_RED, GL_FLOAT, z.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        const unsigned char black[4] = {0, 0, 0, 255};
        glBindTexture(GL_TEXTURE_2D, m_blackTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, black);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    }
    CState *s = m_pState;
    m_audio.UpdateFFTRows(m_frameDt, s->m_fFFTAttack, s->m_fFFTDecay, s->m_fFFTPeak, s->m_fFFTPeakHold);
    glBindTexture(GL_TEXTURE_2D, m_fftTex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, AudioAnalyzer::FFT_TEX_W, 1, GL_RED, GL_FLOAT, m_audio.fftRow);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 1, AudioAnalyzer::FFT_TEX_W, 1, GL_RED, GL_FLOAT, m_audio.peakRow);
    // sampler_wave: 480 samples per channel, -1..1 (row 0 left, row 1 right)
    float w[2][NUM_WAVEFORM_SAMPLES];
    for (int ch = 0; ch < 2; ch++)
        for (int i = 0; i < NUM_WAVEFORM_SAMPLES; i++)
            w[ch][i] = std::max(-1.0f, std::min(1.0f, m_sound.fWaveform[ch][i] / 128.0f));
    glBindTexture(GL_TEXTURE_2D, m_waveTex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, NUM_WAVEFORM_SAMPLES, 1, GL_RED, GL_FLOAT, w[0]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 1, NUM_WAVEFORM_SAMPLES, 1, GL_RED, GL_FLOAT, w[1]);
    glBindTexture(GL_TEXTURE_2D, 0);
}

GLuint Engine::BufferTexture(int code, CState *st, int *w, int *h)
{
    int W = 1, H = 1;
    GLuint tex = 0;
    if (code >= TEX_BUF0 && code <= TEX_BUF3) {
        PShaderSet &set = (st == m_pOldState && st != m_pState) ? m_OldShaders : m_shaders;
        BufTarget &t = set.bt[code - TEX_BUF0];
        tex = t.tex[t.front];
        W = t.w; H = t.h;
        if (!tex) {
            // a buffer without code (or not drawn yet) reads black, at the size it would have
            int k = code - TEX_BUF0;
            float sc = st ? st->m_bufScale[k] : 1.0f;
            W = std::max(1, (int)lroundf(m_nTexSizeX * sc));
            H = std::max(1, (int)lroundf(m_nTexSizeY * sc));
        }
    } else if (code == TEX_FFT) {
        tex = m_fftTex; W = AudioAnalyzer::FFT_TEX_W; H = 2;
    } else if (code == TEX_WAVE) {
        tex = m_waveTex; W = NUM_WAVEFORM_SAMPLES; H = 2;
    }
    if (!tex) tex = m_blackTex;
    if (w) *w = W;
    if (h) *h = H;
    return tex;
}

void Engine::EnsureBufTarget(BufTarget &t, int w, int h, int fmt, bool mip)
{
    if (t.tex[0] && t.w == w && t.h == h && t.fmt == fmt && t.mip == mip) return;
    if (t.fbo[0] || t.fbo[1]) glDeleteFramebuffers(2, t.fbo);
    if (t.tex[0] || t.tex[1]) glDeleteTextures(2, t.tex);
    t = BufTarget();
    t.w = w; t.h = h; t.fmt = fmt; t.mip = mip;
    int levels = 0;
    if (mip) { int m = std::max(w, h); while (m > 1) { m >>= 1; levels++; } }
    glGenTextures(2, t.tex);
    glGenFramebuffers(2, t.fbo);
    for (int i = 0; i < 2; i++) {
        glBindTexture(GL_TEXTURE_2D, t.tex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, fmt >= 32 ? GL_RGBA32F : GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, levels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mip ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glBindFramebuffer(GL_FRAMEBUFFER, t.fbo[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex[i], 0);
        glViewport(0, 0, w, h);
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        if (mip) glGenerateMipmap(GL_TEXTURE_2D);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

// effective "draw into" target: a buffer that has no code draws into the main picture
static int EffTarget(const CState *st, int t)
{
    if (t >= 1 && t <= 4 && st->m_szBuf[t - 1].empty()) return 0;
    if (t < 0 || t > 6) return 0;
    return t;
}

bool Engine::HasTargetObjects(CState *st, int target) const
{
    if (!st || st->m_szDesc.empty()) return false;
    for (int i = 0; i < MAX_CUSTOM_SHAPES; i++)
        if (st->m_shape[i].enabled && EffTarget(st, st->m_shape[i].target) == target) return true;
    for (int i = 0; i < MAX_CUSTOM_WAVES; i++)
        if (st->m_wave[i].enabled && EffTarget(st, st->m_wave[i].target) == target) return true;
    if (st == m_pState && EffTarget(st, st->m_nWaveTarget) == target) return true;
    return false;
}

void Engine::DrawTargetObjects(CState *st, int target)
{
    R.Use();
    R.SetTexture(0);
    DrawCustomShapes(target, st);
    DrawCustomWaves(target, st);
    if (st == m_pState && EffTarget(st, st->m_nWaveTarget) == target && target != 0)
        DrawWave(mysound.fWave[0], mysound.fWave[1], target);
    R.SetAlphaBlend(false);
}

void Engine::RenderBufferPasses(CState *st, PShaderSet &set)
{
    if (!st || st->m_szDesc.empty() || !m_shadersReady) return;
    bool any = false;
    for (auto &b : set.buf) if (b.prog) any = true;
    if (!any) return;
    for (int b = 0; b < NUM_BUFFERS; b++) {
        PShaderInfo &si = set.buf[b];
        if (!si.prog) continue;
        int w = std::max(1, std::min(8192, (int)lroundf(m_nTexSizeX * st->m_bufScale[b])));
        int h = std::max(1, std::min(8192, (int)lroundf(m_nTexSizeY * st->m_bufScale[b])));
        BufTarget &t = set.bt[b];
        GLCheck("buf: before target");
        EnsureBufTarget(t, w, h, st->m_bufFormat[b], st->m_bufMipmap[b]);
        GLCheck("buf: target");
        int dst = 1 - t.front;
        glBindFramebuffer(GL_FRAMEBUFFER, t.fbo[dst]);
        glViewport(0, 0, w, h);
        R.SetFinalTarget(false);
        glDisable(GL_BLEND);
        glUseProgram(si.prog);
        glUniform1f(si.locYMul, -1.0f);
        m_passW = w;
        m_passH = h;
        GLCheck("buf: use program");
        ApplyShaderParams(&si, st, 0.0f);
        GLCheck("buf: params");
        m_passW = m_passH = 0;
        glBindVertexArray(m_shVao);
        UploadMyVerts(m_comp_verts, FCGSX * FCGSY);
        int nIdx = (FCGSX - 2) * (FCGSY - 2) * 2 * 3;
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_shIbo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, nIdx * sizeof(int), m_comp_indices, GL_STREAM_DRAW);
        glDrawElements(GL_TRIANGLES, nIdx, GL_UNSIGNED_INT, nullptr);
        GLCheck("buf: draw");
        glBindVertexArray(0);
        // unbind the textures this pass read (the next pass may render into one of them)
        for (int u = 0; u < (int)si.tex.size(); u++) {
            glActiveTexture(GL_TEXTURE0 + u);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        glActiveTexture(GL_TEXTURE0);
        t.front = dst;
        if (HasTargetObjects(st, 1 + b)) {
            glViewport(0, 0, w, h);
            int sx = m_nTexSizeX, sy = m_nTexSizeY;
            DrawTargetObjects(st, 1 + b);
            (void)sx; (void)sy;
        }
        GLCheck("buf: objects");
        if (t.mip) {
            glBindTexture(GL_TEXTURE_2D, t.tex[t.front]);
            glGenerateMipmap(GL_TEXTURE_2D);
            static const bool s_glcheck = getenv("WAVEDECK_MD3_GLCHECK") != nullptr;
            if (s_glcheck) {
                GLenum ge = glGetError();
                GLint act = 0, bound = 0;
                glGetIntegerv(GL_ACTIVE_TEXTURE, &act);
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
                if (ge) fprintf(stderr, "md3 GL error 0x%x at mipmap: buf %d tex %u (bound %d, unit 0x%x) %dx%d fmt %d\n", ge, b,
                                t.tex[t.front], bound, act, t.w, t.h, t.fmt);
            }
            glBindTexture(GL_TEXTURE_2D, 0);
        }
    }
    R.Use();
}

void Engine::PrepareCompCanvas()
{
    m_useCompCanvas = false;
    bool cur = HasTargetObjects(m_pState, 5);
    bool old = m_pState->m_bBlending && HasTargetObjects(m_pOldState, 5);
    if (!cur && !old) return;
    if (m_compCanvasW != m_nTexSizeX || m_compCanvasH != m_nTexSizeY || !m_compCanvasTex) {
        if (m_compCanvasFbo) glDeleteFramebuffers(1, &m_compCanvasFbo);
        if (m_compCanvasTex) glDeleteTextures(1, &m_compCanvasTex);
        glGenTextures(1, &m_compCanvasTex);
        glBindTexture(GL_TEXTURE_2D, m_compCanvasTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, m_nTexSizeX, m_nTexSizeY, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glGenFramebuffers(1, &m_compCanvasFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, m_compCanvasFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_compCanvasTex, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        m_compCanvasW = m_nTexSizeX;
        m_compCanvasH = m_nTexSizeY;
    }
    // the comp reads VS0 (as in MilkDrop): copy it, then draw the "comp" objects on the copy
    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_vsFbo[0]);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_compCanvasFbo);
    glBlitFramebuffer(0, 0, m_nTexSizeX, m_nTexSizeY, 0, 0, m_nTexSizeX, m_nTexSizeY, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, m_compCanvasFbo);
    glViewport(0, 0, m_nTexSizeX, m_nTexSizeY);
    R.SetFinalTarget(false);
    if (cur) DrawTargetObjects(m_pState, 5);
    if (old) DrawTargetObjects(m_pOldState, 5);
    m_useCompCanvas = true;
}

// a texture still bound by a preset on screen must not be evicted (double presets keep preset 1
// for many loads; the age rule alone kept only the last blend-from preset's images)
void Engine::PinLiveTextures()
{
    std::unordered_set<GLuint> pin;
    for (PShaderSet *set : {&m_shaders, &m_OldShaders})
        for (PShaderInfo *si : {&set->warp, &set->comp, &set->buf[0], &set->buf[1], &set->buf[2], &set->buf[3]})
            for (auto &b : si->tex)
                if (b.texcode == TEX_DISK && b.tex) pin.insert(b.tex);
    m_tex.SetPinned(std::move(pin));
}

void Engine::FreePhase4()
{
    if (m_fftTex) { GLuint t[3] = {m_fftTex, m_waveTex, m_blackTex}; glDeleteTextures(3, t); }
    m_fftTex = m_waveTex = m_blackTex = 0;
    if (m_compCanvasFbo) glDeleteFramebuffers(1, &m_compCanvasFbo);
    if (m_compCanvasTex) glDeleteTextures(1, &m_compCanvasTex);
    m_compCanvasFbo = m_compCanvasTex = 0;
    m_compCanvasW = m_compCanvasH = 0;
}

} // namespace md3
