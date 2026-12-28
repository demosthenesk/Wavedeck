// Wavedeck MilkDrop 3 engine - preset jobs (see jobs.cpp).
#pragma once
#include "engine.h"

namespace md3 {

struct ShaderWork {
    bool active = false;
    int kind = SK_WARP;
    std::string text, fallbackText;
    std::string common;              // MilkDrop 3: the preset's Common code
    TranslatedShader ts;
    bool ok = false, fallback = false;
    std::string err;
    std::string randPick[16];
    std::map<std::string, std::string> resolved;   // texture root -> file ("" = not found)
    PendingProgram pp;
    bool compiled = false;           // linked by the worker (shared GL context)
    GLuint prog = 0;
    std::string linkLog;
};

struct PresetJob {
    unsigned id = 0;
    int kind = JOB_LOAD;
    bool requested = false;          // false: prefetch (kept ready until it is asked for)
    bool queued = false;             // handed to the worker
    bool replaceCurrent = false;     // mash-ups, undo, shader swaps: the current preset is replaced
    bool replaceOld = false;         // editor: preset 1 of the double preset on screen is replaced
    CState *st[2] = {nullptr, nullptr};
    std::string path, name;
    std::string presetDir;
    float blend = 0;
    int playlistIndex = -1;
    unsigned lockEpoch = 0;
    unsigned serialAtStart = 0;
    ShaderWork work[2][2 + NUM_BUFFERS];   // [state][warp, comp, buffers A..D]
    std::atomic<bool> translated{false};
    std::atomic<bool> cancelled{false};
    int glStage = 0;                 // 0 = waiting for the worker, 1 = linking, 2 = ready
    PShaderSet set[2];
    std::vector<std::string> errors;
    DoubleInfo dbl;
    // JOB_COMP: new composite shader text for the current preset (and preset 1 in double mode)
    CState *target[2] = {nullptr, nullptr};
    std::string newComp[2];
    // sprite pictures of the new preset(s), loaded by the worker
    std::vector<std::string> spriteNames;
    std::vector<std::string> spriteBases;
    Engine *engine = nullptr;
    ~PresetJob()
    {
        for (CState *s : st) delete s;
        // programs that were never handed over
        if (engine) {
            std::vector<GLuint> p;
            for (int s = 0; s < 2; s++) {
                if (set[s].warp.prog) p.push_back(set[s].warp.prog);
                if (set[s].comp.prog) p.push_back(set[s].comp.prog);
                for (auto &b : set[s].buf) if (b.prog) p.push_back(b.prog);
                for (int k = 0; k < 2 + NUM_BUFFERS; k++) {
                    if (work[s][k].prog) p.push_back(work[s][k].prog);
                    if (work[s][k].pp.prog) p.push_back(work[s][k].pp.prog);
                }
            }
            if (!p.empty()) engine->TrashAsync(p);
        }
    }
};

} // namespace md3
