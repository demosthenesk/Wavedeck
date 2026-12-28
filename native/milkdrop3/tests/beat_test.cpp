// Beat analysis test for libmilkdrop3 (no GL): feeds audio in 60 fps chunks like the player does.
// usage: md3_beat_test click BPM [seconds] [rate]   - generated click track
//        md3_beat_test drums BPM [seconds] [rate]   - kick / snare / hi-hat pattern
//        md3_beat_test raw FILE.f32 RATE [seconds]  - interleaved stereo float32 (e.g. from ffmpeg)
// prints the tempo estimate (median of the last half of the run) and the confidence.
#include "beat.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace md3;

static void Synth(std::vector<float> &out, const char *mode, float bpm, float secs, int rate)
{
    size_t n = (size_t)(secs * rate);
    out.assign(n * 2, 0.0f);
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> uni(-1, 1);
    double beat = 60.0 / bpm;
    for (size_t i = 0; i < n; i++) {
        double t = (double)i / rate;
        double bt = fmod(t, beat);
        int bi = (int)(t / beat);
        float v = 0;
        if (!strcmp(mode, "click")) {
            if (bt < 0.012) v = 0.8f * (float)sin(2 * M_PI * 1000 * bt) * (float)exp(-bt * 300) + 0.2f * uni(rng) * (float)exp(-bt * 400);
        } else {
            // kick on every beat, snare on 2 and 4, hi-hat on eighths, a little background pad
            if (bt < 0.25) v += 0.9f * (float)sin(2 * M_PI * (50 + 90 * exp(-bt * 30)) * bt) * (float)exp(-bt * 12);
            if ((bi % 2) == 1 && bt < 0.2) v += 0.35f * uni(rng) * (float)exp(-bt * 25);
            double et = fmod(t, beat / 2);
            static float prevN = 0;
            float nz = uni(rng);
            if (et < 0.05) v += 0.25f * (nz - prevN) * 0.5f * (float)exp(-et * 90);   // high-passed noise
            prevN = nz;
            v += 0.05f * (float)sin(2 * M_PI * 220 * t) * 0.5f;
        }
        out[i * 2] = out[i * 2 + 1] = v;
    }
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s click|drums BPM [seconds] [rate] | raw FILE RATE [seconds]\n", argv[0]);
        return 2;
    }
    std::vector<float> pcm;
    int rate = 44100;
    float secs = 20;
    float expect = 0;
    if (!strcmp(argv[1], "raw")) {
        rate = argc > 3 ? atoi(argv[3]) : 44100;
        FILE *f = fopen(argv[2], "rb");
        if (!f) { perror(argv[2]); return 1; }
        float buf[8192];
        size_t r;
        while ((r = fread(buf, sizeof(float), 8192, f)) > 0) pcm.insert(pcm.end(), buf, buf + r);
        fclose(f);
        if (argc > 4) secs = (float)atof(argv[4]); else secs = pcm.size() / 2.0f / rate;
        pcm.resize(std::min(pcm.size(), (size_t)(secs * rate) * 2));
        secs = pcm.size() / 2.0f / rate;
    } else {
        expect = (float)atof(argv[2]);
        if (argc > 3) secs = (float)atof(argv[3]);
        if (argc > 4) rate = atoi(argv[4]);
        Synth(pcm, argv[1], expect, secs, rate);
    }
    AudioAnalyzer a;
    a.SetSampleRate(rate);
    const int chunk = rate / 60;
    std::vector<float> bpms;
    int beats = 0;
    float lastCount = 0;
    int onsets = 0, kicks = 0, snares = 0, hats = 0;
    float prevOn[4] = {0, 0, 0, 0};
    size_t frames = pcm.size() / 2;
    int frame = 0;
    for (size_t p = 0; p + chunk <= frames; p += chunk, frame++) {
        a.Push(&pcm[p * 2], chunk);
        a.Update(1.0f / 60.0f);
        float t = (float)p / rate;
        if (t > secs * 0.5f) bpms.push_back(a.beat_bpm);
        if (a.beat_count != lastCount) { beats++; lastCount = a.beat_count; }
        float on[4] = {a.onset, a.onset_kick, a.onset_snare, a.onset_hat};
        int *cnt[4] = {&onsets, &kicks, &snares, &hats};
        for (int c = 0; c < 4; c++) { if (on[c] >= 0.999f && prevOn[c] < 0.999f) (*cnt[c])++; prevOn[c] = on[c]; }
        if (getenv("BEAT_TRACE") && frame % 30 == 0)
            printf("t=%6.2f bpm=%6.2f conf=%.2f phase=%.2f pulse=%.2f count=%.0f bands=%.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f voice=%.2f\n",
                   t, a.beat_bpm, a.beat_conf, a.beat_phase, a.beat_pulse, a.beat_count, a.band[0], a.band[1], a.band[2],
                   a.band[3], a.band[4], a.band[5], a.band[6], a.band[7], a.voice);
    }
    std::sort(bpms.begin(), bpms.end());
    float med = bpms.empty() ? 0 : bpms[bpms.size() / 2];
    float lo = bpms.empty() ? 0 : bpms[bpms.size() / 10], hi = bpms.empty() ? 0 : bpms[bpms.size() * 9 / 10];
    printf("bpm median %.2f (10%%..90%%: %.2f..%.2f) conf %.2f, beats counted %d in %.1f s, onsets %d (kick %d snare %d hat %d)",
           med, lo, hi, a.beat_conf, beats, secs, onsets, kicks, snares, hats);
    if (expect > 0) {
        bool ok = fabsf(med - expect) <= 2.0f && fabsf(lo - expect) <= 2.0f && fabsf(hi - expect) <= 2.0f;
        printf("  expected %.1f: %s\n", expect, ok ? "PASS" : "FAIL");
        return ok ? 0 : 1;
    }
    printf("\n");
    return 0;
}
