// libmilkdrop3 test driver: headless EGL (surfaceless Mesa or pbuffer), synthetic music,
// timing, PPM screenshots and a stress mode.
//
//   md3_render_test [-w W] [-h H] [-n frames] [-s every_n_frames_switch] [-b blend]
//                   [-o out_prefix] [-shot f1,f2,..] [-list file_with_paths] [-time secs]
//                   [-tex texture_dir]... [-nocache] [-cache dir] preset...
//   -script FILE: actions at given frames, one per line: "<frame> <command> [args]" (see RunAction)
//   batch mode (one line per preset, for the acceptance runs):
//   md3_render_test -batch LIST [-bframes N] [-tex dir]... [-nocache]
//     prints "R <shader_status> <gl_error> <ms_load> <ms_frames> <path>" and "E <path>\t<error>"
#include "milkdrop3.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#define GL_GLEXT_PROTOTYPES 1
#include <GL/glcorearb.h>
#include <dlfcn.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <map>
#include <algorithm>
#include <string>
#include <vector>
#include <thread>

#define LOAD(lib, name) auto name = (decltype(&::name))dlsym(lib, #name)

int main(int argc, char **argv)
{
    int W = 1280, H = 720, frames = 600, switchEvery = 0;
    float blend = 2.0f, maxTime = 0;
    bool seq = false, skip = false;
    std::string out = "/tmp/md3shot";
    std::set<int> shots;
    std::vector<std::string> presets;
    std::vector<std::string> texdirs;
    std::string batchList, cacheDir = "\x01", scriptFile;
    int doubleMode = 0;
    bool realtime = false;
    int bframes = 3;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto nxt = [&]() { return std::string(i + 1 < argc ? argv[++i] : ""); };
        if (a == "-w") W = atoi(nxt().c_str());
        else if (a == "-h") H = atoi(nxt().c_str());
        else if (a == "-n") frames = atoi(nxt().c_str());
        else if (a == "-s") switchEvery = atoi(nxt().c_str());
        else if (a == "-b") blend = atof(nxt().c_str());
        else if (a == "-o") out = nxt();
        else if (a == "-time") maxTime = atof(nxt().c_str());
        else if (a == "-seq") seq = true;
        else if (a == "-skip") skip = true;
        else if (a == "-tex") texdirs.push_back(nxt());
        else if (a == "-nocache") cacheDir = "";
        else if (a == "-cache") cacheDir = nxt();
        else if (a == "-batch") batchList = nxt();
        else if (a == "-bframes") bframes = atoi(nxt().c_str());
        else if (a == "-script") scriptFile = nxt();
        else if (a == "-double") doubleMode = 1;
        else if (a == "-realtime") realtime = true;   // pace frames at 60 fps (engine time = audio time)
        else if (a == "-shot") {
            std::string s = nxt();
            size_t p = 0;
            while (p < s.size()) {
                size_t q = s.find(',', p);
                shots.insert(atoi(s.substr(p, q - p).c_str()));
                if (q == std::string::npos) break;
                p = q + 1;
            }
        } else if (a == "-list") {
            std::ifstream f(nxt());
            std::string line;
            while (std::getline(f, line))
                if (!line.empty()) presets.push_back(line);
        } else presets.push_back(a);
    }

    void *egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    void *gl = dlopen("libOpenGL.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (!gl) gl = dlopen("libGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!egl || !gl) { fprintf(stderr, "no EGL/GL\n"); return 2; }
    LOAD(egl, eglGetProcAddress); LOAD(egl, eglGetDisplay); LOAD(egl, eglInitialize); LOAD(egl, eglBindAPI);
    LOAD(egl, eglChooseConfig); LOAD(egl, eglCreateContext); LOAD(egl, eglMakeCurrent);
    LOAD(egl, eglCreatePbufferSurface);
    auto getPlat = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay dpy = getPlat ? getPlat(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr) : EGL_NO_DISPLAY;
    bool pbuf = false;
    if (!dpy || !eglInitialize(dpy, nullptr, nullptr)) {
        dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        eglInitialize(dpy, nullptr, nullptr);
        pbuf = true;
    }
    eglBindAPI(EGL_OPENGL_API);
    EGLint cattr[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_SURFACE_TYPE, pbuf ? EGL_PBUFFER_BIT : 0,
                      EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    EGLConfig cfg = nullptr;
    EGLint n = 0;
    eglChooseConfig(dpy, cattr, &cfg, 1, &n);
    EGLint xattr[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                      EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xattr);
    EGLSurface surf = EGL_NO_SURFACE;
    if (pbuf) { EGLint pa[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE}; surf = eglCreatePbufferSurface(dpy, cfg, pa); }
    if (!ctx || !eglMakeCurrent(dpy, surf, surf, ctx)) { fprintf(stderr, "no GL 3.3 context\n"); return 2; }

    LOAD(gl, glGenFramebuffers); LOAD(gl, glBindFramebuffer); LOAD(gl, glGenRenderbuffers);
    LOAD(gl, glBindRenderbuffer); LOAD(gl, glRenderbufferStorage); LOAD(gl, glFramebufferRenderbuffer);
    LOAD(gl, glReadPixels); LOAD(gl, glFinish); LOAD(gl, glGetString); LOAD(gl, glGetError);
    GLuint fbo, rbo;
    glGenFramebuffers(1, &fbo);
    glGenRenderbuffers(1, &rbo);
    glBindRenderbuffer(GL_RENDERBUFFER, rbo);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rbo);
    printf("renderer: %s | %s\n", glGetString(GL_RENDERER), md3_version());

    md3_engine *e = md3_create();
    if (!e) { fprintf(stderr, "md3_create failed: %s\n", md3_create_error()); return 3; }
    md3_set_fps(e, 60);
    md3_set_time_between_presets(e, 0, 0);
    md3_set_random_order(e, seq ? 0 : 1);
    md3_set_skip_shader_presets(e, skip ? 1 : 0);
    {
        std::string td;
        for (auto &d : texdirs) td += d + "\n";
        md3_set_texture_dirs(e, td.c_str());
        if (cacheDir != "\x01") md3_set_shader_cache_dir(e, cacheDir.c_str());
    }
    auto synth = [](std::vector<float> &b, long &clock, double &phase) {
        const int SR = 44100;
        int nfr = SR / 60;
        b.resize(nfr * 2);
        for (int i = 0; i < nfr; i++, clock++) {
            double t = clock / (double)SR;
            double beat = fmod(t, 0.5);
            double kick = sin(2 * M_PI * (60 + 90 * exp(-beat * 30)) * beat) * exp(-beat * 8) * 0.8;
            double hat = ((rand() % 2001) / 1000.0 - 1.0) * exp(-fmod(t + 0.25, 0.5) * 40) * 0.25;
            phase += 2 * M_PI * (220 + 110 * sin(t * 0.3)) / SR;
            double chord = 0.15 * (sin(phase) + sin(phase * 1.25) + sin(phase * 1.5));
            b[i * 2] = (float)(kick + hat + chord);
            b[i * 2 + 1] = (float)(kick + hat * 0.7 + chord * 0.9);
        }
        return nfr;
    };
    if (!batchList.empty()) {
        std::ifstream lf(batchList);
        std::string path;
        std::vector<float> b;
        long clk = 0;
        double phs = 0;
        while (std::getline(lf, path)) {
            if (path.empty()) continue;
            unsigned errSer = md3_get_error_serial(e);
            auto t0 = std::chrono::steady_clock::now();
            unsigned ser0 = md3_get_preset_serial(e);
            md3_set_double_mode(e, 0);   // (a .milk2 turns it on again by itself)
            int ok = md3_load_preset_file(e, path.c_str(), 0.0f);
            int nfr;
            // the switch happens when the new preset's shaders are ready; frames keep coming meanwhile
            double worstFrame = 0;
            for (int w = 0; w < 4000; w++) {
                nfr = synth(b, clk, phs);
                md3_add_pcm(e, b.data(), nfr);
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                auto f0 = std::chrono::steady_clock::now();
                md3_render(e, W, H);
                glFinish();
                double fm = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - f0).count();
                worstFrame = std::max(worstFrame, fm);
                if (!ok || (md3_get_preset_serial(e) != ser0 && !md3_load_pending(e))) break;
            }
            auto t1 = std::chrono::steady_clock::now();
            int status = md3_get_shader_status(e);
            unsigned glerr = glGetError();
            for (int k = 1; k < bframes; k++) {
                nfr = synth(b, clk, phs);
                md3_add_pcm(e, b.data(), nfr);
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                md3_render(e, W, H);
                unsigned g2 = glGetError();
                if (!glerr) glerr = g2;
            }
            unsigned char one[4];
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, one);   // sync
            auto t2 = std::chrono::steady_clock::now();
            if (!ok) status |= 0x100;
            printf("R %d %u %.1f %.1f %s\n", status, glerr, std::chrono::duration<double, std::milli>(t1 - t0).count(),
                   std::chrono::duration<double, std::milli>(t2 - t1).count(), path.c_str());
            printf("W %.1f %s\n", worstFrame, path.c_str());
            if (md3_get_double_mode(e)) {
                std::string s1 = md3_get_slot_name(e, 1), s2 = md3_get_slot_name(e, 2);
                printf("D %s %.2f %s | %s\n", md3_pattern_name(md3_get_current_pattern(e)), md3_get_blend_progress(e),
                       s1.c_str(), s2.c_str());
            }
            if (status & 10) {
                // first error line of the shader failure log
                std::string log = md3_get_shader_log(e), first;
                size_t pos = 0;
                while (pos < log.size()) {
                    size_t nl = log.find('\n', pos);
                    std::string ln = log.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
                    if (ln.find("ERROR") != std::string::npos || ln.find("error") != std::string::npos) { first = ln; break; }
                    if (first.empty() && !ln.empty() && ln.find("warning") == std::string::npos) first = ln;
                    if (nl == std::string::npos) break;
                    pos = nl + 1;
                }
                for (auto &c : first) if (c == '\t') c = ' ';
                printf("L %s\t%s\n", path.c_str(), first.c_str());
            }
            if (md3_get_error_serial(e) != errSer) {
                std::string all = md3_get_preset_errors(e);
                size_t p0 = 0;
                while (p0 < all.size()) {
                    size_t nl = all.find('\n', p0);
                    std::string one = all.substr(p0, nl == std::string::npos ? std::string::npos : nl - p0);
                    for (auto &c : one) if (c == '\t') c = ' ';
                    if (!one.empty()) printf("E %s\t%s\n", path.c_str(), one.c_str());
                    if (nl == std::string::npos) break;
                    p0 = nl + 1;
                }
            }
            fflush(stdout);
        }
        printf("DONE\n");
        md3_destroy(e);
        return 0;
    }
    std::multimap<int, std::string> script;
    if (!scriptFile.empty()) {
        std::ifstream sf(scriptFile);
        std::string line;
        while (std::getline(sf, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream is(line);
            int fr;
            if (is >> fr) {
                std::string rest;
                std::getline(is, rest);
                size_t s0 = rest.find_first_not_of(' ');
                script.emplace(fr, s0 == std::string::npos ? std::string() : rest.substr(s0));
            }
        }
    }
    if (doubleMode) md3_set_double_mode(e, 1);
    std::vector<const char *> pp;
    for (auto &s : presets) pp.push_back(s.c_str());
    md3_set_playlist(e, pp.data(), (int)pp.size());
    if (!presets.empty())
        md3_next(e, 1);

    // synthetic music: kick every 0.5 s, hats, a moving chord
    const int SR = 44100;
    double ph = 0;
    long sampleClock = 0;
    std::vector<float> buf;
    std::vector<unsigned char> px((size_t)W * H * 4);
    unsigned lastErr = 0;
    auto t0 = std::chrono::steady_clock::now();
    double renderSecs = 0, worst = 0;
    int slowFrames = 0;
    int f;
    for (f = 0; f < frames; f++) {
        int nfr = SR / 60;
        buf.resize(nfr * 2);
        for (int i = 0; i < nfr; i++, sampleClock++) {
            double t = sampleClock / (double)SR;
            double beat = fmod(t, 0.5);
            double kick = sin(2 * M_PI * (60 + 90 * exp(-beat * 30)) * beat) * exp(-beat * 8) * 0.8;
            double hat = ((rand() % 2001) / 1000.0 - 1.0) * exp(-fmod(t + 0.25, 0.5) * 40) * 0.25;
            ph += 2 * M_PI * (220 + 110 * sin(t * 0.3)) / SR;
            double chord = 0.15 * (sin(ph) + sin(ph * 1.25) + sin(ph * 1.5));
            buf[i * 2] = (float)(kick + hat + chord);
            buf[i * 2 + 1] = (float)(kick + hat * 0.7 + chord * 0.9);
        }
        md3_add_pcm(e, buf.data(), nfr);
        if (switchEvery > 0 && f > 0 && f % switchEvery == 0)
            md3_next(e, blend <= 0);
        bool shotNow = shots.count(f) > 0;
        std::string shotName;
        auto range = script.equal_range(f);
        for (auto it = range.first; it != range.second; ++it) {
            std::istringstream is(it->second);
            std::string cmd, a1, a2;
            is >> cmd;
            std::getline(is, a1);
            size_t s0 = a1.find_first_not_of(' ');
            a1 = (s0 == std::string::npos) ? std::string() : a1.substr(s0);
            std::string first = a1.substr(0, a1.find(' '));
            std::string second = a1.find(' ') == std::string::npos ? std::string() : a1.substr(a1.find(' ') + 1);
            float v = (float)atof(first.c_str());
            int ret = 1;
            if (cmd == "load") ret = md3_load_preset_file(e, a1.c_str(), 0.0f);
            else if (cmd == "loadb") ret = md3_load_preset_file(e, second.c_str(), v);
            else if (cmd == "double") md3_set_double_mode(e, (int)v);
            else if (cmd == "pattern") md3_set_pattern_mode(e, (int)v);
            else if (cmd == "nextpattern") md3_next_pattern(e, (int)v);
            else if (cmd == "force") md3_set_forced_progress(e, v);
            else if (cmd == "stepforce") md3_step_forced_progress(e);
            else if (cmd == "release") md3_release_forced_progress(e);
            else if (cmd == "reverse") md3_set_reverse_patterns(e, (int)v);
            else if (cmd == "dir") md3_set_direction_mode(e, (int)v);
            else if (cmd == "swap") md3_swap_double(e);
            else if (cmd == "reroll") md3_reroll_pattern(e);
            else if (cmd == "block") md3_set_blocked_slot(e, (int)v);
            else if (cmd == "next") ret = md3_next(e, v <= 0);
            else if (cmd == "prev") ret = md3_prev(e);
            else if (cmd == "random") ret = md3_random(e, v <= 0);
            else if (cmd == "lock") md3_set_shader_lock(e, (int)v);
            else if (cmd == "cyclelock") md3_cycle_shader_lock(e);
            else if (cmd == "mini") ret = md3_mini_mashup(e);
            else if (cmd == "deep") ret = md3_deep_mashup(e);
            else if (cmd == "undo") ret = md3_undo(e, (int)v);
            else if (cmd == "randwarp") ret = md3_random_shader(e, 1);
            else if (cmd == "randcomp") ret = md3_random_shader(e, 0);
            else if (cmd == "effect") ret = md3_toggle_effect(e, a1.c_str());
            else if (cmd == "f11") ret = md3_cycle_f11(e) >= -1;
            else if (cmd == "color") ret = md3_color(e, (int)v);
            else if (cmd == "colorundo") ret = md3_color_undo(e);
            else if (cmd == "bright") ret = md3_brightness(e, (int)v);
            else if (cmd == "sharp") ret = md3_sharpness(e, (int)v);
            else if (cmd == "wave") md3_cycle_wave_mode(e, (int)v);
            else if (cmd == "hardcut") md3_set_hard_cut_mode(e, (int)v);
            else if (cmd == "sprite") ret = md3_sprite_load_image(e, a1.c_str()) >= 0;
            else if (cmd == "spriteini") ret = md3_sprite_launch(e, second.c_str(), (int)v);
            else if (cmd == "spriteprop") ret = md3_sprite_prop(e, first.c_str(), (float)atof(second.c_str()));
            else if (cmd == "spritekill") md3_sprite_kill(e, (int)v);
            else if (cmd == "spriteset") ret = md3_sprite_set(e);
            else if (cmd == "spriteunblock") ret = md3_sprite_unblock(e);
            else if (cmd == "export") {
                std::string txt = md3_export_preset(e, (int)v);
                std::ofstream o(second, std::ios::binary);
                o << txt;
                ret = !txt.empty();
            } else if (cmd == "applyedit") {
                // phase 5: what the editor does on Ctrl+Enter: the preset text (here: the export,
                // with zoom nudged) replaces slot v at once
                std::string txt = md3_export_preset(e, (int)v == 1 ? 1 : 2);
                size_t zp = txt.find("\nzoom=");
                if (zp != std::string::npos) txt.insert(zp + 6, "1.0");
                ret = md3_apply_edit(e, txt.c_str(), "edited", md3_get_preset_path(e), (int)v);
            } else if (cmd == "setvalues") {
                ret = md3_set_preset_values(e, a1.c_str(), 2);
            } else if (cmd == "values") printf("values:\n%s\n", md3_get_values(e, (int)v));
            else if (cmd == "info") printf("info: preset=%s | slot1=%s | double=%d pattern=%s progress=%.2f lock=%d effects=%s wave=%d sprites=%d pending=%d\n",
                       md3_get_preset_name(e), md3_get_slot_name(e, 1), md3_get_double_mode(e),
                       md3_pattern_name(md3_get_current_pattern(e)), md3_get_blend_progress(e), md3_get_shader_lock(e),
                       md3_effects_on(e), md3_get_wave_mode(e), md3_sprite_count(e), md3_load_pending(e));
            else if (cmd == "shot") { shotNow = true; shotName = a1; }
            else if (cmd == "mouse") {   // mouse X Y BUTTONS (0..1 from the top left)
                float x = 0, y = 0; int bt = 0;
                sscanf(a1.c_str(), "%f %f %d", &x, &y, &bt);
                md3_set_mouse(e, x, y, bt);
            } else if (cmd == "extra") {
                double ex[64];
                int ne = md3_get_extra(e, ex, 64);
                std::string o;
                for (int k = 0; k < ne; k++) { char b2[64]; snprintf(b2, sizeof(b2), "%s=%.3f ", md3_extra_name(k), ex[k]); o += b2; }
                printf("extra %d %s\n", f, o.c_str());
            }
            else ret = -1;
            printf("action %d %s -> %d\n", f, it->second.c_str(), ret);
        }
        auto r0 = std::chrono::steady_clock::now();
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        md3_render(e, W, H);
        glFinish();
        double ft = std::chrono::duration<double>(std::chrono::steady_clock::now() - r0).count();
        renderSecs += ft;
        if (f > 2) { worst = std::max(worst, ft * 1000.0); if (ft > 1.0 / 30.0) slowFrames++; }
        if (getenv("MD3_FRAMELOG") && ft > 0.015) printf("slow frame %d %.1f ms serial=%u\n", f, ft * 1000.0, md3_get_preset_serial(e));
        if (md3_get_error_serial(e) != lastErr) {
            lastErr = md3_get_error_serial(e);
            printf("frame %d: %s | %s\n", f, md3_get_last_error(e), md3_get_preset_path(e));
        }
        if (realtime) {
            auto due = t0 + std::chrono::microseconds((long long)((f + 1) * 1e6 / 60.0));
            std::this_thread::sleep_until(due);
        }
        if (shotNow) {
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            glReadPixels(0, 0, W, H, GL_RGB, GL_UNSIGNED_BYTE, px.data());
            char name[512];
            if (!shotName.empty()) snprintf(name, sizeof(name), "%s", shotName.c_str());
            else snprintf(name, sizeof(name), "%s_%05d.ppm", out.c_str(), f);
            FILE *o = fopen(name, "wb");
            fprintf(o, "P6\n%d %d\n255\n", W, H);
            for (int y = H - 1; y >= 0; y--) fwrite(&px[(size_t)y * W * 3], 1, W * 3, o);
            fclose(o);
            printf("shot %s preset=%s shaders=%d\n", name, md3_get_preset_name(e), md3_preset_uses_shaders(e));
        }
        unsigned ge = glGetError();
        if (ge) printf("frame %d: GL error 0x%x preset=%s old=%s double=%d blending=%d\n", f, ge, md3_get_preset_path(e), md3_get_slot_path(e, 1), md3_get_double_shown(e), md3_is_blending(e));
        if (maxTime > 0 && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > maxTime) {
            f++;
            break;
        }
    }
    double total = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("DONE frames=%d presets=%zu total=%.2fs render-only fps=%.1f wall fps=%.1f worst-frame=%.1fms frames>33ms=%d\n", f,
           presets.size(), total, f / renderSecs, f / total, worst, slowFrames);
    md3_destroy(e);
    return 0;
}
