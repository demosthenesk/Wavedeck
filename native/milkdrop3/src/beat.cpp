// Wavedeck MilkDrop 3 engine - beat, onset, band and voice analysis (see beat.h).
#include "beat.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>

namespace md3 {

// MilkDrop 3.40 manual: band1 20-60 Hz, band2 60-250, band3 250-500, band4 0.5-2 kHz, band5 2-4 kHz,
// band6 4-6 kHz, band7 6-12 kHz, band8 12-20 kHz
static const float kBandLo[8] = {20, 60, 250, 500, 2000, 4000, 6000, 12000};
static const float kBandHi[8] = {60, 250, 500, 2000, 4000, 6000, 12000, 20000};

AudioAnalyzer::AudioAnalyzer()
{
    memset(fftRow, 0, sizeof(fftRow));
    memset(peakRow, 0, sizeof(peakRow));
    memset(m_fftS, 0, sizeof(m_fftS));
    memset(m_peakHoldT, 0, sizeof(m_peakHoldT));
    SetSampleRate(44100);
}

void AudioAnalyzer::SetSampleRate(int hz)
{
    if (hz < 8000 || hz > 384000) hz = 44100;
    if (hz == m_rate && !m_win.empty()) return;
    m_rate = hz;
    m_N = (hz > 64000) ? 2048 : 1024;
    m_hop = m_N / 4;
    m_hopRate = (float)hz / (float)m_hop;
    m_ring.assign(m_N, 0.0f);
    m_ringPos = 0;
    m_newSamples = 0;
    m_win.resize(m_N);
    for (int i = 0; i < m_N; i++) m_win[i] = 0.5f - 0.5f * cosf(6.2831853f * i / (m_N - 1));
    m_re.assign(m_N, 0.0f);
    m_im.assign(m_N, 0.0f);
    m_amp.assign(m_N / 2 + 1, 0.0f);
    m_spec.assign(m_N / 2 + 1, 0.0f);
    m_logPrev.assign(m_N / 2 + 1, 0.0f);
    int bits = 0;
    while ((1 << bits) < m_N) bits++;
    m_bitrev.resize(m_N);
    for (int i = 0; i < m_N; i++) {
        int r = 0;
        for (int b = 0; b < bits; b++) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
        m_bitrev[i] = r;
    }
    m_cos.resize(m_N / 2);
    m_sin.resize(m_N / 2);
    for (int i = 0; i < m_N / 2; i++) {
        m_cos[i] = cosf(6.2831853f * i / m_N);
        m_sin[i] = -sinf(6.2831853f * i / m_N);
    }
    memset(m_odf, 0, sizeof(m_odf));
    memset(m_odfW, 0, sizeof(m_odfW));
    memset(m_odfK, 0, sizeof(m_odfK));
    memset(m_odfS, 0, sizeof(m_odfS));
    memset(m_odfH, 0, sizeof(m_odfH));
    m_hist = 0;
    m_hops = 0;
    m_periodHops = 0;
    m_clockRunning = false;
    m_phaseTarget = -1;
}

void AudioAnalyzer::Push(const float *stereo, int frames)
{
    for (int i = 0; i < frames; i++) {
        float m = 0.5f * (stereo[i * 2] + stereo[i * 2 + 1]);
        if (!std::isfinite(m)) m = 0;
        m_ring[m_ringPos] = m;
        m_ringPos = (m_ringPos + 1) % m_ring.size();
        if (++m_newSamples >= m_hop) {
            m_newSamples -= m_hop;
            ProcessHop();
        }
    }
}

float AudioAnalyzer::OdfAt(int back) const
{
    if (back < 0 || back >= HIST || back >= m_hops) return 0;
    return m_odf[(m_hist - 1 - back + HIST * 2) % HIST];
}

void AudioAnalyzer::ProcessHop()
{
    const int N = m_N;
    // windowed frame of the latest N samples (m_ringPos = the oldest)
    double e2 = 0;
    for (int i = 0; i < N; i++) {
        float x = m_ring[(m_ringPos + i) % N];
        e2 += (double)x * x;
        m_re[m_bitrev[i]] = x * m_win[i];
        m_im[m_bitrev[i]] = 0;
    }
    for (int len = 2; len <= N; len <<= 1) {
        int half = len >> 1, step = N / len;
        for (int i = 0; i < N; i += len)
            for (int j = 0; j < half; j++) {
                float wr = m_cos[j * step], wi = m_sin[j * step];
                int a = i + j, b = a + half;
                float tr = m_re[b] * wr - m_im[b] * wi;
                float ti = m_re[b] * wi + m_im[b] * wr;
                m_re[b] = m_re[a] - tr;
                m_im[b] = m_im[a] - ti;
                m_re[a] += tr;
                m_im[a] += ti;
            }
    }
    const float norm = 4.0f / N;   // 2 / sum(hann) : a full-scale sine -> amplitude ~1 at its bin
    const float binHz = (float)m_rate / N;
    float flux = 0, fk = 0, fs = 0, fh = 0;
    for (int k = 0; k <= N / 2; k++) {
        float a = sqrtf(m_re[k] * m_re[k] + m_im[k] * m_im[k]) * norm;
        m_amp[k] = a;
        float L = logf(1.0f + 1000.0f * a);
        float d = L - m_logPrev[k];
        m_logPrev[k] = L;
        if (d > 0 && k > 0) {
            float f = k * binHz;
            if (f >= 30 && f <= 16000) flux += d;
            if (f >= 30 && f < 150) fk += d;
            if (f >= 200 && f < 3500) fs += d;
            if (f >= 6000 && f < 16000) fh += d;
        }
    }
    m_spec = m_amp;
    // tempo / phase use the whole-range flux with the kick and snare bands emphasised (they carry
    // the beat; hi-hats in eighths would otherwise pull the tempo up an octave)
    m_odf[m_hist] = flux + 1.5f * fk + 0.5f * fs;
    m_odfW[m_hist] = flux;
    m_odfK[m_hist] = fk;
    m_odfS[m_hist] = fs;
    m_odfH[m_hist] = fh;
    m_hist = (m_hist + 1) % HIST;
    m_hops++;

    float rms = (float)sqrt(e2 / N);
    m_odfEnergy = m_odfEnergy * 0.99f + flux * 0.01f;
    // seconds of music since the last real silence (> 2 s)
    if (rms < 1e-4f) m_silence += 1.0f / m_hopRate; else m_silence = 0;
    if (m_silence > 2.0f) m_activeSeconds = 0;
    else if (m_silence < 1.0f) m_activeSeconds += 1.0f / m_hopRate;

    // onsets: a local maximum 2 hops ago above an adaptive threshold
    const int lag = 2;
    const float *src[4] = {m_odfW, m_odfK, m_odfS, m_odfH};
    const float minGap[4] = {0.05f, 0.10f, 0.10f, 0.05f};
    if (m_hops > 64 && m_silence <= 0) {
        for (int c = 0; c < 4; c++) {
            auto at = [&](int back) { return src[c][(m_hist - 1 - back + HIST * 2) % HIST]; };
            float v = at(lag);
            bool peak = true;
            for (int b = 0; b <= 2 * lag; b++) if (b != lag && at(b) > v) peak = false;
            if (!peak) continue;
            int W = (int)(0.4f * m_hopRate);
            double sum = 0, sq = 0;
            for (int b = lag + 1; b <= lag + W; b++) { float x = at(b); sum += x; sq += (double)x * x; }
            float mean = (float)(sum / W);
            float sd = (float)sqrt(std::max(0.0, sq / W - (double)mean * mean));
            float thr = mean + 1.5f * sd + 0.05f;
            if (v > thr && v > mean * 1.6f && (m_hops - m_lastOn[c]) > minGap[c] * m_hopRate) {
                m_lastOn[c] = m_hops;
                m_onEnv[c] = 1.0f;
            }
        }
    }

    // bands (energy) and voice (pitched energy in the voice range)
    for (int b = 0; b < 8; b++) {
        int k0 = std::max(1, (int)(kBandLo[b] / binHz + 0.5f));
        int k1 = std::min(N / 2, (int)(kBandHi[b] / binHz + 0.5f));
        float e = 0;
        for (int k = k0; k < std::max(k0 + 1, k1); k++) e += m_amp[std::min(k, N / 2)] * m_amp[std::min(k, N / 2)];
        m_bandAcc[b] += e;
    }
    {
        int k0 = (int)(300 / binHz), k1 = std::min(N / 2, (int)(3400 / binHz));
        float e = 0, meanA = 0;
        for (int k = k0; k <= k1; k++) { e += m_amp[k] * m_amp[k]; meanA += m_amp[k]; }
        meanA /= std::max(1, k1 - k0 + 1);
        float bestRatio = 0;
        for (float f0 = 100; f0 <= 800; f0 *= 1.035f) {
            float hs = 0;
            int nh = 0;
            for (int h = 1; h <= 10 && h * f0 < 3400; h++) {
                float kk = h * f0 / binHz;
                int ki = (int)(kk + 0.5f);
                if (ki < 1 || ki >= N / 2) break;
                hs += std::max(m_amp[ki], std::max(m_amp[ki - 1], m_amp[ki + 1]));
                nh++;
            }
            if (nh >= 3) bestRatio = std::max(bestRatio, hs / nh / (meanA + 1e-9f));
        }
        float g = std::max(0.0f, std::min(1.0f, (bestRatio - 2.0f) / 4.0f));
        m_voiceAcc += e * g * g;   // pitched energy
        m_voiceRef += e;           // all energy of the voice range (the reference level)
    }
    m_bandHops++;

    if (--m_tempoCountdown <= 0) {
        EstimateTempo();
        m_tempoCountdown = 32;
    }
}

void AudioAnalyzer::EstimateTempo()
{
    const int L = (int)std::min<long>(m_hops, std::min<long>(HIST - 1, (long)(6.0f * m_hopRate)));
    if (L < (int)(2.5f * m_hopRate) || m_silence > 1.0f) {
        if (m_silence > 1.0f) m_confRaw = 0;
        return;
    }
    std::vector<float> x(L);
    double mean = 0;
    for (int i = 0; i < L; i++) { x[i] = OdfAt(L - 1 - i); mean += x[i]; }
    mean /= L;
    for (int i = 0; i < L; i++) x[i] -= (float)mean;

    const float lagMin = 60.0f * m_hopRate / 200.0f, lagMax = 60.0f * m_hopRate / 60.0f;
    int maxL = std::min((int)(L * 0.75f), (int)(4 * lagMax) + 2);
    std::vector<float> acf(maxL + 2, 0.0f);
    for (int l = 0; l <= maxL + 1 && l < L; l++) {
        double s = 0;
        for (int i = l; i < L; i++) s += (double)x[i] * x[i - l];
        acf[l] = (float)(s / (L - l));
    }
    float r0 = acf[0];
    if (r0 <= 1e-9f) { m_confRaw = 0; return; }
    auto acfAt = [&](float l) {
        int i = (int)l;
        float f = l - i;
        if (i + 1 >= (int)acf.size()) return 0.0f;
        return acf[i] * (1 - f) + acf[i + 1] * f;
    };
    const float w[5] = {0, 1.0f, 0.5f, 0.33f, 0.25f};
    float bestScore = -1e30f, bestBpm = 120, bestRaw = 0;
    std::vector<float> scores;
    const float step = 0.2f;
    for (float bpm = 60.0f; bpm <= 200.0f + 1e-3f; bpm += step) {
        float lag = 60.0f * m_hopRate / bpm;
        float s = 0, ws = 0;
        for (int k = 1; k <= 4; k++) {
            float kl = k * lag;
            if (kl > maxL) break;
            s += w[k] * acfAt(kl);
            ws += w[k];
        }
        s = ws > 0 ? s / ws : 0;
        float raw = s;
        // octave pairs score almost alike; a log-tempo prior (centre 125 BPM) decides
        float lo = log2f(bpm / 125.0f);
        float prior = expf(-0.5f * lo * lo / (0.8f * 0.8f));
        float sc = s * (0.3f + 0.7f * prior);
        scores.push_back(sc);
        if (sc > bestScore) { bestScore = sc; bestBpm = bpm; bestRaw = raw; }
    }
    // parabolic refinement on the grid
    int bi = (int)((bestBpm - 60.0f) / step + 0.5f);
    if (bi > 0 && bi + 1 < (int)scores.size()) {
        float a = scores[bi - 1], b = scores[bi], c = scores[bi + 1];
        float den = a - 2 * b + c;
        if (den < 0) bestBpm += step * 0.5f * (a - c) / den;
    }
    float r = bestRaw / r0;

    // octave stage: the ACF scores octave pairs almost alike, so decide between T/2, T and 2T with
    // onset-strength evidence on the beat grid, weighted by a log-Gaussian tempo prior (120 BPM,
    // 0.6 octave). Evidence for the faster level = (strength at the in-between positions) /
    // (strength on the beats): ~1 when every fast beat carries an onset, low when the in-between
    // positions only carry hi-hats.
    {
        // evidence uses the kick + snare onset bands only: hi-hats on eighths must not count as beats
        std::vector<float> pos(L);
        double pm = 0;
        for (int i = 0; i < L; i++) {
            int back = L - 1 - i;
            int k = (m_hist - 1 - back + HIST * 2) % HIST;
            pos[i] = (back < m_hops) ? m_odfK[k] + 0.6f * m_odfS[k] : 0.0f;
            pm += pos[i];
        }
        pm /= L;
        for (int i = 0; i < L; i++) pos[i] = std::max(0.0f, pos[i] - (float)pm);   // positive part
        auto at = [&](float back) {
            int i = (int)back;
            float f = back - i;
            if (i < 0 || i + 1 >= L) return 0.0f;
            float v = pos[L - 1 - i] * (1 - f) + pos[L - 1 - (i + 1)] * f;
            float nb = 0;
            if (i - 1 >= 0) nb = std::max(nb, pos[L - 1 - (i - 1)]);
            if (i + 2 < L) nb = std::max(nb, pos[L - 1 - (i + 2)]);
            return std::max(v, 0.8f * nb);
        };
        auto comb = [&](float phase, float period) {
            float s = 0;
            int n = 0;
            for (float b = phase; b < L - 2; b += period) { s += at(b); n++; }
            return n ? s / n : 0.0f;
        };
        auto bestPhase = [&](float period) {
            float bc = -1, bp = 0;
            for (float p = 0; p < period; p += 0.5f) {
                float c = comb(p, period);
                if (c > bc) { bc = c; bp = p; }
            }
            return bp;
        };
        auto prior = [](float bpm) {
            float lo = log2f(bpm / 120.0f) / 0.6f;
            return expf(-0.5f * lo * lo);
        };
        // evidence that the level with period `period` is a real pulse level against its half
        // (period * 2): mean strength at the in-between beats over mean strength at the strong beats
        auto fastEvidence = [&](float slowPeriod) {
            float p = bestPhase(slowPeriod);
            float on = comb(p, slowPeriod), mid = comb(p + slowPeriod * 0.5f, slowPeriod);
            if (on <= 1e-9f) return 0.5f;
            return std::max(0.0f, std::min(1.0f, mid / on));
        };
        // the beat is the fastest level whose every beat carries a real kick/snare onset: in-between
        // onsets at >= ~45 % of the strong ones support the faster level, <= 25 % reject it
        auto support = [](float ev) { return std::max(0.0f, std::min(1.0f, (ev - 0.25f) / 0.20f)); };
        float T = bestBpm, P = 60.0f * m_hopRate / T;
        const char *why = "keep";
        if (T * 0.5f >= 60.0f && 2 * P < L * 0.5f) {
            float ev = fastEvidence(2 * P);          // is T real, or only T/2 with eighth notes?
            float Lf = support(ev);
            if (prior(T * 0.5f) * (0.1f + 0.9f * (1 - Lf)) > prior(T) * (0.1f + 0.9f * Lf)) { bestBpm = T * 0.5f; why = "half"; }
            if (getenv("MD3_BEAT_DEBUG")) fprintf(stderr, "  half? ev %.2f\n", ev);
        }
        if (bestBpm == T && T * 2 <= 200.0f) {
            float ev = fastEvidence(P);              // does every 2T beat carry an onset?
            float Lf = support(ev);
            if (prior(T * 2) * (0.1f + 0.9f * Lf) > prior(T) * (0.1f + 0.9f * (1 - Lf))) { bestBpm = T * 2; why = "double"; }
            if (getenv("MD3_BEAT_DEBUG")) fprintf(stderr, "  double? ev %.2f\n", ev);
        }
        if (getenv("MD3_BEAT_DEBUG")) fprintf(stderr, "  octave: %.2f -> %.2f (%s)\n", T, bestBpm, why);
    }
    if (getenv("MD3_BEAT_DEBUG")) fprintf(stderr, "tempo: bpm %.2f r %.3f\n", bestBpm, r);
    m_confRaw = std::max(0.0f, std::min(1.0f, (r - 0.06f) / 0.30f));
    if (bestRaw <= 0) m_confRaw = 0;

    float period = 60.0f * m_hopRate / bestBpm;
    if (m_periodHops > 0 && fabsf(period - m_periodHops) / m_periodHops < 0.04f)
        m_periodHops += (period - m_periodHops) * 0.35f;     // small drift: follow smoothly
    else if (m_periodHops <= 0 || m_confRaw > 0.15f)
        m_periodHops = period;
    (void)lagMin;

    // beat phase: comb over the onset function (raw, not de-meaned)
    const float P = m_periodHops;
    int K = std::max(1, std::min(8, (int)((L - P) / P)));
    float bestC = -1, bestP = 0;
    for (float p = 0; p < P; p += 0.5f) {
        float c = 0;
        for (int k = 0; k < K; k++) {
            float back = p + k * P;
            int i = (int)back;
            float f = back - i;
            float v = OdfAt(i) * (1 - f) + OdfAt(i + 1) * f;
            // a little tolerance around each beat
            v = std::max(v, 0.6f * std::max(OdfAt(i - 1), OdfAt(i + 2)));
            c += v * (1.0f - 0.04f * k);
        }
        if (c > bestC) { bestC = c; bestP = p; }
    }
    // the analysis window is centred N/2 samples (+ the picking lag) before the newest sample
    float latencyHops = (m_N * 0.5f) / m_hop;
    float ph = (bestP + latencyHops) / P;
    m_phaseTarget = ph - floorf(ph);
    m_phaseHop = m_hops;
}

void AudioAnalyzer::Update(float dt)
{
    if (dt <= 0) dt = 1.0f / 60.0f;
    dt = std::min(dt, 0.25f);
    // bands / voice: average of the hops since the last frame
    if (m_bandHops > 0) {
        for (int b = 0; b < 8; b++) {
            m_bandNow[b] = sqrtf(m_bandAcc[b] / m_bandHops);
            m_bandAcc[b] = 0;
        }
        m_voiceNow = sqrtf(m_voiceAcc / m_bandHops);
        float ref = sqrtf(m_voiceRef / m_bandHops);
        m_voiceAcc = 0;
        m_voiceRef = 0;
        m_bandHops = 0;
        bool loud = false;
        for (int b = 0; b < 8; b++) if (m_bandNow[b] > 1e-5f) loud = true;
        if (!m_avgInit && loud) {
            for (int b = 0; b < 8; b++) m_bandAvg[b] = std::max(m_bandNow[b], 1e-6f);
            m_voiceAvg = std::max(ref, 1e-6f);
            m_avgInit = true;
        }
        if (m_avgInit && loud) {
            float k = 1.0f - expf(-dt / 12.0f);
            for (int b = 0; b < 8; b++) m_bandAvg[b] += (m_bandNow[b] - m_bandAvg[b]) * k;
            m_voiceAvg += (ref - m_voiceAvg) * k;
        }
    }
    auto att = [&](float &a, float v) {
        float rate = v > a ? 0.2f : 0.5f;              // MilkDrop's attenuation rates (at 14 fps)
        float k = powf(rate, 14.0f * dt);
        a = a * k + v * (1 - k);
    };
    for (int b = 0; b < 8; b++) {
        float v = m_avgInit && m_bandAvg[b] > 1e-7f ? m_bandNow[b] / m_bandAvg[b] : 0.0f;
        band[b] = std::min(v, 6.0f);
        att(band_att[b], band[b]);
    }
    voice = m_avgInit && m_voiceAvg > 1e-7f ? std::min(3.0f, 1.5f * m_voiceNow / m_voiceAvg) : 0.0f;
    att(voice_att, voice);

    // onsets: latch -> 1, then a fast fade
    float *outs[4] = {&onset, &onset_kick, &onset_snare, &onset_hat};
    float fade = expf(-dt * 12.0f);
    for (int c = 0; c < 4; c++) {
        if (m_onEnv[c] > 0) { *outs[c] = 1.0f; m_onEnv[c] = 0; }
        else *outs[c] *= fade;
    }

    // beat clock
    float target = m_confRaw * std::min(1.0f, m_activeSeconds / 4.0f);
    if (m_silence > 1.0f) target = 0;
    m_conf += (target - m_conf) * (1.0f - expf(-dt / 0.8f));
    beat_conf = std::max(0.0f, std::min(1.0f, m_conf));
    if (m_periodHops > 0) {
        float periodS = m_periodHops / m_hopRate;
        beat_bpm = 60.0f / periodS;
        if (!m_clockRunning) {
            m_clockRunning = true;
            m_clock = m_phaseTarget >= 0 ? m_phaseTarget : 0.0f;
        }
        m_clock += dt / periodS;
        if (m_phaseTarget >= 0) {
            float tgt = m_phaseTarget + (float)(m_hops - m_phaseHop) / m_periodHops;
            tgt -= floorf(tgt);
            float cur = m_clock - floorf(m_clock);
            float e = tgt - cur;
            if (e > 0.5f) e -= 1.0f;
            if (e < -0.5f) e += 1.0f;
            m_clock += e * std::min(1.0f, dt * 2.5f);
        }
        while (m_clock >= 1.0f) { m_clock -= 1.0f; beat_count += 1.0f; }
        while (m_clock < 0.0f) m_clock += 1.0f;
        beat_phase = m_clock;
    }
    beat_pulse = beat_conf * expf(-6.0f * beat_phase);
    bar_phase = (fmodf(beat_count, 4.0f) + beat_phase) / 4.0f;
}

void AudioAnalyzer::UpdateFFTRows(float dt, float attack, float decay, float peakFall, float peakHold)
{
    const float binHz = (float)m_rate / m_N;
    const int nb = m_N / 2;
    for (int i = 0; i < FFT_TEX_W; i++) {
        float f = (i + 0.5f) / FFT_TEX_W * 22050.0f;
        float kk = f / binHz;
        int k = (int)kk;
        float fr = kk - k;
        float a = 0;
        if (k + 1 <= nb) a = m_spec[k] * (1 - fr) + m_spec[k + 1] * fr;
        float db = 20.0f * log10f(a + 1e-9f) + 3.0f * log2f(std::max(f, 20.0f) / 1000.0f);
        float v = std::max(0.0f, std::min(1.0f, (db + 72.0f) / 60.0f));
        float coef = v > m_fftS[i] ? attack : decay;
        coef = std::max(0.0f, std::min(0.995f, coef));
        float mix = 1.0f - powf(coef, dt * 60.0f);
        m_fftS[i] += (v - m_fftS[i]) * mix;
        fftRow[i] = m_fftS[i];
        if (m_fftS[i] >= peakRow[i]) {
            peakRow[i] = m_fftS[i];
            m_peakHoldT[i] = peakHold;
        } else if (m_peakHoldT[i] > 0) {
            m_peakHoldT[i] -= dt;
        } else {
            peakRow[i] = std::max(m_fftS[i], peakRow[i] - dt * peakFall);
        }
    }
}

} // namespace md3
