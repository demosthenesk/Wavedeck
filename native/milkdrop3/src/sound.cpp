/*
  Wavedeck MilkDrop 3 engine - audio input and analysis.

  Ported from vis_milk2/pluginshell.cpp (AnalyzeNewSound, AlignWaves) and plugin.cpp
  (DoCustomSoundAnalysis) of the MilkDrop 3 sources. Copyright 2005-2013 Nullsoft, Inc.;
  MilkDrop 3 changes Copyright 2018 Maxim Volskiy and contributors. BSD 3-clause licence.
  Change for Wavedeck: input is float PCM pushed by the host instead of Winamp's 576 8-bit
  samples per channel; the most recent 576 stereo frames are converted to the same -128..127
  scale every frame.
*/
#include "engine.h"
#include <cmath>
#include <cstring>
#include <algorithm>

namespace md3 {

float AdjustRateToFPS(float per_frame_decay_rate_at_fps1, float fps1, float actual_fps)
{
    float per_second_decay_rate_at_fps1 = powf(per_frame_decay_rate_at_fps1, fps1);
    return powf(per_second_decay_rate_at_fps1, 1.0f / actual_fps);
}

void Engine::AddPCM(const float *stereo, int frames)
{
    if (!stereo || frames <= 0)
        return;
    m_audio.Push(stereo, frames);
    const size_t keep = 4096 * 2;
    if (frames * 2 >= (int)keep) {
        m_pcm.assign(stereo + (frames * 2 - keep), stereo + frames * 2);
        return;
    }
    m_pcm.insert(m_pcm.end(), stereo, stereo + frames * 2);
    if (m_pcm.size() > keep)
        m_pcm.erase(m_pcm.begin(), m_pcm.begin() + (m_pcm.size() - keep));
}

void Engine::AnalyzeNewSound()
{
    // we get 576 samples per channel (the most recent ones).
    float temp_wave[2][576];
    int have = (int)(m_pcm.size() / 2);
    int start = have - 576;
    int old_i = 0;
    for (int i = 0; i < 576; i++) {
        float l = 0, r = 0;
        int k = start + i;
        if (k >= 0) {
            l = m_pcm[k * 2] * 128.0f;
            r = m_pcm[k * 2 + 1] * 128.0f;
        }
        m_sound.fWaveform[0][i] = std::max(-128.0f, std::min(127.0f, l));
        m_sound.fWaveform[1][i] = std::max(-128.0f, std::min(127.0f, r));
        // damp the input into the FFT a bit, to reduce high-frequency noise:
        temp_wave[0][i] = 0.5f * (m_sound.fWaveform[0][i] + m_sound.fWaveform[0][old_i]);
        temp_wave[1][i] = 0.5f * (m_sound.fWaveform[1][i] + m_sound.fWaveform[1][old_i]);
        old_i = i;
    }

    m_fftobj.time_to_frequency_domain(temp_wave[0], m_sound.fSpectrum[0]);
    m_fftobj.time_to_frequency_domain(temp_wave[1], m_sound.fSpectrum[1]);

    // sum (left channel) spectrum up into 3 bands, equally spaced pitch-wise
    float min_freq = 200.0f;
    float max_freq = 11025.0f;
    float net_octaves = (logf(max_freq / min_freq) / logf(2.0f));
    float octaves_per_band = net_octaves / 3.0f;
    float mult = powf(2.0f, octaves_per_band);
    for (int ch = 0; ch < 2; ch++) {
        for (int i = 0; i < 3; i++) {
            int s = (int)(NUM_FREQUENCIES * min_freq * powf(mult, (float)i) / 11025.0f);
            int e = (int)(NUM_FREQUENCIES * min_freq * powf(mult, (float)(i + 1)) / 11025.0f);
            if (s < 0) s = 0;
            if (e > NUM_FREQUENCIES) e = NUM_FREQUENCIES;
            m_sound.imm[ch][i] = 0;
            for (int j = s; j < e; j++)
                m_sound.imm[ch][i] += m_sound.fSpectrum[ch][j];
            m_sound.imm[ch][i] /= (float)(e - s);
        }
    }
    // multiply by long-term, empirically-determined inverse averages
    for (int ch = 0; ch < 2; ch++) {
        m_sound.imm[ch][0] /= 0.326781557f;
        m_sound.imm[ch][1] /= 0.380873770f;
        m_sound.imm[ch][2] /= 0.199888934f;
    }
    // temporal blending to create attenuated and super-attenuated versions
    for (int ch = 0; ch < 2; ch++) {
        for (int i = 0; i < 3; i++) {
            float avg_mix = (m_sound.imm[ch][i] > m_sound.avg[ch][i]) ? AdjustRateToFPS(0.2f, 14.0f, m_fps)
                                                                      : AdjustRateToFPS(0.5f, 14.0f, m_fps);
            m_sound.avg[ch][i] = m_sound.avg[ch][i] * avg_mix + m_sound.imm[ch][i] * (1 - avg_mix);
            float med_mix = AdjustRateToFPS(0.91f, 14.0f, m_fps);
            float long_mix = AdjustRateToFPS(0.96f, 14.0f, m_fps);
            m_sound.med_avg[ch][i] = m_sound.med_avg[ch][i] * med_mix + m_sound.imm[ch][i] * (1 - med_mix);
            m_sound.long_avg[ch][i] = m_sound.long_avg[ch][i] * long_mix + m_sound.imm[ch][i] * (1 - long_mix);
        }
    }
}

void Engine::AlignWaves()
{
    // align waves, using recursive (mipmap-style) least-error matching
    int align_offset[2] = {0, 0};
    const int nSamples = NUM_WAVEFORM_SAMPLES;
    const int MAX_OCTAVES = 10;

    int octaves = (int)floorf(logf((float)(576 - nSamples)) / logf(2.0f));
    if (octaves >= 4) {
        if (octaves > MAX_OCTAVES) octaves = MAX_OCTAVES;
        for (int ch = 0; ch < 2; ch++) {
            static float temp_new[MAX_OCTAVES][576];
            static float temp_old[MAX_OCTAVES][576];
            int spls[MAX_OCTAVES];
            int space[MAX_OCTAVES];

            memcpy(temp_new[0], m_sound.fWaveform[ch], sizeof(float) * 576);
            memcpy(temp_old[0], &m_oldwave[ch][m_prev_align_offset[ch]], sizeof(float) * nSamples);
            spls[0] = 576;
            space[0] = 576 - nSamples;
            for (int octave = 1; octave < octaves; octave++) {
                spls[octave] = spls[octave - 1] / 2;
                space[octave] = space[octave - 1] / 2;
                for (int n = 0; n < spls[octave]; n++) {
                    temp_new[octave][n] = 0.5f * (temp_new[octave - 1][n * 2] + temp_new[octave - 1][n * 2 + 1]);
                    temp_old[octave][n] = 0.5f * (temp_old[octave - 1][n * 2] + temp_old[octave - 1][n * 2 + 1]);
                }
            }

            if (!m_align_weights_ready) {
                m_align_weights_ready = 1;
                for (int octave = 0; octave < octaves; octave++) {
                    int compare_samples = spls[octave] - space[octave];
                    for (int n = 0; n < compare_samples; n++) {
                        float &w = m_temp_weight[octave][n];
                        if (n < compare_samples / 2)
                            w = n * 2 / (float)compare_samples;
                        else
                            w = (compare_samples - 1 - n) * 2 / (float)compare_samples;
                        w = (w - 0.8f) * 5.0f + 0.8f;
                        if (w > 1) w = 1;
                        if (w < 0) w = 0;
                    }
                    int n = 0;
                    while (n < compare_samples && m_temp_weight[octave][n] == 0) n++;
                    m_first_nonzero_weight[octave] = n;
                    n = compare_samples - 1;
                    while (n >= 0 && m_temp_weight[octave][n] == 0) n--;
                    m_last_nonzero_weight[octave] = n;
                }
            }

            int n1 = 0;
            int n2 = space[octaves - 1];
            for (int octave = octaves - 1; octave >= 0; octave--) {
                int lowest_err_offset = -1;
                float lowest_err_amount = 0;
                for (int n = n1; n < n2; n++) {
                    float err_sum = 0;
                    for (int i = m_first_nonzero_weight[octave]; i <= m_last_nonzero_weight[octave]; i++) {
                        float x = (temp_new[octave][i + n] - temp_old[octave][i]) * m_temp_weight[octave][i];
                        err_sum += (x > 0) ? x : -x;
                    }
                    if (lowest_err_offset == -1 || err_sum < lowest_err_amount) {
                        lowest_err_offset = n;
                        lowest_err_amount = err_sum;
                    }
                }
                if (lowest_err_offset < 0) lowest_err_offset = 0;
                if (octave > 0) {
                    n1 = lowest_err_offset * 2 - 1;
                    n2 = lowest_err_offset * 2 + 2 + 1;
                    if (n1 < 0) n1 = 0;
                    if (n2 > space[octave - 1]) n2 = space[octave - 1];
                } else
                    align_offset[ch] = lowest_err_offset;
            }
        }
    }
    memcpy(m_oldwave[0], m_sound.fWaveform[0], sizeof(float) * 576);
    memcpy(m_oldwave[1], m_sound.fWaveform[1], sizeof(float) * 576);
    m_prev_align_offset[0] = align_offset[0];
    m_prev_align_offset[1] = align_offset[1];

    // apply: scoot the aligned samples so that they start at fWaveform[ch][0]
    for (int ch = 0; ch < 2; ch++)
        if (align_offset[ch] > 0) {
            for (int i = 0; i < nSamples; i++)
                m_sound.fWaveform[ch][i] = m_sound.fWaveform[ch][i + align_offset[ch]];
            memset(&m_sound.fWaveform[ch][nSamples], 0, (576 - nSamples) * sizeof(float));
        }
}

void Engine::DoCustomSoundAnalysis()
{
    memcpy(mysound.fWave[0], m_sound.fWaveform[0], sizeof(float) * 576);
    memcpy(mysound.fWave[1], m_sound.fWaveform[1], sizeof(float) * 576);

    // do our own [UN-NORMALIZED] fft
    float fWaveLeft[576];
    for (int i = 0; i < 576; i++)
        fWaveLeft[i] = m_sound.fWaveform[0][i];
    memset(mysound.fSpecLeft, 0, sizeof(float) * MY_FFT_SAMPLES);
    myfft.time_to_frequency_domain(fWaveLeft, mysound.fSpecLeft);

    // sum spectrum up into 3 bands (only the bottom half of the spectrum)
    for (int i = 0; i < 3; i++) {
        int s = MY_FFT_SAMPLES * i / 6;
        int e = MY_FFT_SAMPLES * (i + 1) / 6;
        mysound.imm[i] = 0;
        for (int j = s; j < e; j++)
            mysound.imm[i] += mysound.fSpecLeft[j];
    }

    for (int i = 0; i < 3; i++) {
        float rate = (mysound.imm[i] > mysound.avg[i]) ? 0.2f : 0.5f;
        rate = AdjustRateToFPS(rate, 30.0f, m_fps);
        mysound.avg[i] = mysound.avg[i] * rate + mysound.imm[i] * (1 - rate);

        rate = (GetFrame() < 50) ? 0.9f : 0.992f;
        rate = AdjustRateToFPS(rate, 30.0f, m_fps);
        mysound.long_avg[i] = mysound.long_avg[i] * rate + mysound.imm[i] * (1 - rate);

        // bass/mid/treble levels relative to the past
        if (fabsf(mysound.long_avg[i]) < 0.001f)
            mysound.imm_rel[i] = 1.0f;
        else
            mysound.imm_rel[i] = mysound.imm[i] / mysound.long_avg[i];
        if (fabsf(mysound.long_avg[i]) < 0.001f)
            mysound.avg_rel[i] = 1.0f;
        else
            mysound.avg_rel[i] = mysound.avg[i] / mysound.long_avg[i];
    }
}

} // namespace md3
