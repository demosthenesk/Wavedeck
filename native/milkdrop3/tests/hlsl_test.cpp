// Batch test for the HLSL -> GLSL translation (no GL needed).
// usage: md3_hlsl_test LISTFILE [threads] [-v] [-dump N]
//   LISTFILE: one preset path per line.  Prints a summary and the most common errors.
#include "../src/hlsl.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace md3;

static bool ReadFile(const std::string &p, std::string &out)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

// first-occurrence-wins key=value map (keys lower-cased), like the engine's PresetText
static void ParseIni(const std::string &t, std::unordered_map<std::string, std::string> &kv)
{
    size_t i = 0, n = t.size();
    while (i < n) {
        size_t e = t.find_first_of("\r\n", i);
        if (e == std::string::npos) e = n;
        size_t eq = t.find('=', i);
        if (eq != std::string::npos && eq < e) {
            std::string k = t.substr(i, eq - i);
            while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
            size_t s = 0;
            while (s < k.size() && (k[s] == ' ' || k[s] == '\t')) s++;
            k = k.substr(s);
            for (auto &c : k) c = (char)tolower((unsigned char)c);
            if (!kv.count(k)) kv[k] = t.substr(eq + 1, e - eq - 1);
        }
        i = e + 1;
    }
}

static std::string ReadCode(std::unordered_map<std::string, std::string> &kv, const char *prefix)
{
    std::string out;
    for (int line = 1;; line++) {
        auto it = kv.find(std::string(prefix) + std::to_string(line));
        if (it == kv.end()) break;
        std::string v = it->second;
        if (!v.empty() && v[0] == '`') v = v.substr(1);
        out += v;
        out += (char)1;
    }
    return out;
}

static std::string Category(const std::string &err)
{
    // first error line, with names/numbers squashed so that similar errors group together
    std::string e = err;
    size_t p = e.find("ERROR:");
    if (p != std::string::npos) e = e.substr(p);
    size_t nl = e.find('\n');
    if (nl != std::string::npos) e = e.substr(0, nl);
    // drop "ERROR: 0:123: "
    size_t c2 = e.find(": ", 7);
    if (e.compare(0, 6, "ERROR:") == 0 && c2 != std::string::npos) e = e.substr(c2 + 2);
    // squash quoted identifiers
    std::string out;
    bool inq = false;
    for (char c : e) {
        if (c == '\'') { inq = !inq; out += inq ? "'X" : "'"; continue; }
        if (!inq) out += c;
    }
    return out.substr(0, 110);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s LIST [threads] [-v]\n", argv[0]);
        return 2;
    }
    int threads = argc > 2 ? atoi(argv[2]) : 8;
    bool verbose = false;
    int dump = 0;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) verbose = true;
        if (!strcmp(argv[i], "-dump") && i + 1 < argc) dump = atoi(argv[++i]);
    }
    std::vector<std::string> files;
    {
        std::ifstream f(argv[1]);
        std::string l;
        while (std::getline(f, l))
            if (!l.empty()) files.push_back(l);
    }
    SetShaderCacheDir("");
    SetTranslatorIsolation(false);   // (worker threads; a crash here just ends the test)

    std::atomic<size_t> next{0};
    std::mutex mu;
    std::map<std::string, int> cats;
    std::map<std::string, std::string> catExample;
    long nPresets = 0, nShaderPresets = 0, nOkPreset = 0, nShaders = 0, nOkShaders = 0, nNoBody = 0;
    double tSum = 0;
    int dumped = 0;

    auto worker = [&]() {
        char gen[65536];
        while (true) {
            size_t idx = next++;
            if (idx >= files.size()) break;
            std::string text;
            if (!ReadFile(files[idx], text)) continue;
            std::unordered_map<std::string, std::string> kv;
            ParseIni(text, kv);
            int ver = kv.count("milkdrop_preset_version") ? atoi(kv["milkdrop_preset_version"].c_str()) : 100;
            int wv = 0, cv = 0;
            if (ver >= 200 && ver == 200) { wv = cv = kv.count("psversion") ? atoi(kv["psversion"].c_str()) : 2; }
            else if (ver > 200) {
                wv = kv.count("psversion_warp") ? atoi(kv["psversion_warp"].c_str()) : 2;
                cv = kv.count("psversion_comp") ? atoi(kv["psversion_comp"].c_str()) : 2;
            }
            bool presetOk = true;
            int shadersHere = 0, okHere = 0;
            std::string common = ReadCode(kv, "common_");
            static const char *labels[] = {"warp", "comp", "bufA", "bufB", "bufC", "bufD"};
            for (int k = 0; k < 6; k++) {
                int v = k == 0 ? wv : k == 1 ? cv : 3;
                if (v <= 0) continue;
                static const char *pfx[] = {"warp_", "comp_", "bufa_", "bufb_", "bufc_", "bufd_"};
                std::string code = ReadCode(kv, pfx[k]);
                if (k >= 2 && code.find_first_not_of(" \t\x01") == std::string::npos) continue;
                if (code.empty()) {
                    if (k == 0) GenWarpPShaderText(gen, 0.98f, true);
                    else GenCompPShaderText(gen, 2.0f, 0.0f, 1.0f, 0, 0.0f, false, false, false, false);
                    code = gen;
                }
                std::string hlsl, err;
                TranslatedShader ts;
                auto t0 = std::chrono::steady_clock::now();
                ShaderBuildOpts bo;
                bo.common = common;
                bool ok = BuildShaderHLSL(code.c_str(), k == 0 ? SK_WARP : k == 1 ? SK_COMP : SK_BUF, hlsl, err, &bo);
                if (ok) {
                    ok = TranslateShader(hlsl, ts);
                    err = ts.error;
                }
                if (!ok && verbose) printf("  %s\n", FormatShaderError(err, labels[k]).c_str());
                double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                shadersHere++;
                if (ok) okHere++;
                std::lock_guard<std::mutex> lk(mu);
                tSum += dt;
                if (!ok) {
                    presetOk = false;
                    std::string c = Category(err);
                    cats[c]++;
                    if (!catExample.count(c)) catExample[c] = files[idx] + (std::string(" [") + labels[k] + "]");
                    if (verbose) printf("FAIL %s [%s]: %s\n", files[idx].c_str(), labels[k], c.c_str());
                    if (dumped < dump) {
                        dumped++;
                        printf("===== %s [%s]\n%s\n----- error:\n%s\n", files[idx].c_str(), labels[k], hlsl.c_str(), err.c_str());
                    }
                }
            }
            std::lock_guard<std::mutex> lk(mu);
            nPresets++;
            nShaders += shadersHere;
            nOkShaders += okHere;
            if (shadersHere) {
                nShaderPresets++;
                if (presetOk) nOkPreset++;
            }
        }
    };
    auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> th;
    for (int i = 0; i < threads; i++) th.emplace_back(worker);
    for (auto &t : th) t.join();
    double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    printf("presets: %ld, with pixel shaders: %ld, all shaders translated: %ld (%.2f%%)\n",
           nPresets, nShaderPresets, nOkPreset, nShaderPresets ? 100.0 * nOkPreset / nShaderPresets : 0.0);
    printf("shaders: %ld, translated: %ld (%.2f%%), avg %.2f ms/shader (cpu), wall %.1f s\n",
           nShaders, nOkShaders, nShaders ? 100.0 * nOkShaders / nShaders : 0.0, nShaders ? 1000.0 * tSum / nShaders : 0.0, wall);
    std::vector<std::pair<int, std::string>> v;
    for (auto &kv : cats) v.push_back({kv.second, kv.first});
    std::sort(v.rbegin(), v.rend());
    printf("top failure categories:\n");
    for (size_t i = 0; i < v.size() && i < 40; i++)
        printf("%7d  %s   e.g. %s\n", v[i].first, v[i].second.c_str(), catExample[v[i].second].c_str());
    (void)nNoBody;
    return 0;
}
