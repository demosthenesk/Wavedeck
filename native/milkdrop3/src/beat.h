/*
  Wavedeck MilkDrop 3 engine - beat, onset, band and voice analysis (our own implementation).

  The MilkDrop 3.40 manual describes the values (beat_pulse, beat_phase, beat_bpm, beat_conf,
  beat_count, bar_phase, onset, onset_kick / _snare / _hat, band1..8 (+ _att), voice (+ _att))
  and the eight band ranges; how they are computed here is our own design:

   - an STFT of the mono input (1024-point Hann window, hop 256 samples at 44.1 kHz, ~5.8 ms);
   - onset detection functions from the half-wave rectified spectral flux of the log-compressed
     magnitude spectrum (whole range, and kick / snare / hi-hat bands), peak-picked against an
     adaptive threshold;
   - tempo from the autocorrelation of the onset function over the last 6 s, scored over
     the first four multiples of each candidate period (sharpens the estimate to fractions of
     a BPM) with a broad log-tempo prior around 120 BPM;
   - beat phase from a comb filter over the onset function, followed by a phase-locked beat
     clock (so beats keep coming between onsets);
   - bands = RMS level in each band relative to its long-term average; voice = harmonic energy
     (pitched partials, F0 100..800 Hz) in the 300 Hz..3.4 kHz range relative to its average.

  Also prepares the sampler_fft (smoothed spectrum + falling peaks, 0..22050 Hz) and
  sampler_wave data.
*/
#pragma once

#include <vector>
#include <cstdint>

namespace md3 {

class AudioAnalyzer
{
public:
    AudioAnalyzer();
    void SetSampleRate(int hz);
    int SampleRate() const { return m_rate; }
    void Push(const float *stereo, int frames);      // interleaved stereo float PCM
    void Update(float dt);                           // once per video frame

    // results (valid after Update)
    float beat_pulse = 0, beat_phase = 0, beat_bpm = 120, beat_conf = 0, beat_count = 0, bar_phase = 0;
    float onset = 0, onset_kick = 0, onset_snare = 0, onset_hat = 0;
    float band[8] = {1, 1, 1, 1, 1, 1, 1, 1}, band_att[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    float voice = 0, voice_att = 0;

    // sampler_fft rows (FFT_TEX_W bins over 0..22050 Hz): smoothed spectrum, falling peaks, 0..1
    enum { FFT_TEX_W = 512 };
    float fftRow[FFT_TEX_W], peakRow[FFT_TEX_W];
    void UpdateFFTRows(float dt, float attack, float decay, float peakFall, float peakHold);

private:
    void ProcessHop();
    void EstimateTempo();
    float OdfAt(int back) const;                      // onset function, 'back' hops ago

    int m_rate = 44100;
    int m_N = 1024, m_hop = 256;
    float m_hopRate = 44100.0f / 256.0f;
    std::vector<float> m_ring;                        // mono input ring
    size_t m_ringPos = 0;
    int m_newSamples = 0;
    std::vector<float> m_win, m_re, m_im, m_amp, m_logPrev;
    std::vector<int> m_bitrev;
    std::vector<float> m_cos, m_sin;
    std::vector<float> m_spec;                        // latest magnitude spectrum (amplitude units)

    // onset detection
    enum { HIST = 2048 };
    float m_odf[HIST];                                // whole-range flux, hop rate
    float m_odfW[HIST], m_odfK[HIST], m_odfS[HIST], m_odfH[HIST];
    int m_hist = 0;                                   // write index
    long m_hops = 0;
    long m_lastOn[4] = {-1000, -1000, -1000, -1000};
    float m_onEnv[4] = {0, 0, 0, 0};                  // event latches (set by ProcessHop)

    // tempo / beat clock
    float m_periodHops = 0;                           // 0 = no tempo yet
    float m_confRaw = 0, m_conf = 0;
    float m_clock = 0;                                // beat clock phase 0..1
    bool  m_clockRunning = false;
    float m_phaseTarget = -1;                         // comb estimate of the phase at the last update
    long  m_phaseHop = 0;
    int   m_tempoCountdown = 0;
    float m_activeSeconds = 0;                        // seconds of non-silent input
    float m_silence = 0;
    float m_odfEnergy = 0;

    // bands / voice
    float m_bandNow[8] = {0}, m_bandAvg[8] = {0};
    float m_voiceNow = 0, m_voiceAvg = 0;
    int   m_bandHops = 0;
    float m_bandAcc[8] = {0}, m_voiceAcc = 0, m_voiceRef = 0;
    bool  m_avgInit = false;

    float m_fftS[FFT_TEX_W], m_peakHoldT[FFT_TEX_W];
};

} // namespace md3
