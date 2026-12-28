/*
  Wavedeck MilkDrop 3 engine - sprites (phase 3).

  The sprite code and drawing follow vis_milk2 (texmgr.cpp RunInitCode / RegisterBuiltInVariables,
  milkdropfs.cpp DrawSprites, plugin.cpp LaunchSprite; MilkDrop 3 sources, BSD 3-clause, see
  LICENSE): every sprite runs its own ns-eel code with x, y, sx, sy, rot, flipx, flipy, repeatx,
  repeaty, r, g, b, a, blendmode, done and burn.
  MilkDrop 3 additions, written from the manual and the observed preset format: up to three
  sprites stored in a preset ([SPRITEn_BEGIN]: layer, blend mode 0-10, opacity, burn, offset,
  size, rotation direction and speed, repeat), five layers, and the extra blend modes.
*/
#include "engine.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <dirent.h>
#include <sys/stat.h>

namespace md3 {

static std::string Lower(std::string s)
{
    for (char &c : s) c = (char)tolower((unsigned char)c);
    return s;
}

static bool IsDir(const std::string &p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

static bool IsFile(const std::string &p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

// finds "a\b\c.png" (Windows style, any case) below one of the base folders
std::string ResolveCaselessPath(const std::vector<std::string> &bases, const std::string &relIn)
{
    std::string rel = relIn;
    for (char &c : rel) if (c == '\\') c = '/';
    if (!rel.empty() && rel[0] == '/' && IsFile(rel)) return rel;
    std::vector<std::string> parts;
    size_t a = 0;
    while (a <= rel.size()) {
        size_t e = rel.find('/', a);
        if (e == std::string::npos) e = rel.size();
        if (e > a) parts.push_back(rel.substr(a, e - a));
        a = e + 1;
    }
    if (parts.empty()) return std::string();
    for (const std::string &base : bases) {
        if (base.empty()) continue;
        // try the whole path, then just the file name inside "sprites" / the base itself
        for (int variant = 0; variant < 3; variant++) {
            std::vector<std::string> pp = parts;
            std::string cur = base;
            if (variant == 1) pp = {parts.back()};
            if (variant == 2) { pp = {"sprites", parts.back()}; }
            bool ok = true;
            for (size_t i = 0; i < pp.size() && ok; i++) {
                std::string cand = cur + "/" + pp[i];
                bool last = (i + 1 == pp.size());
                if (last ? IsFile(cand) : IsDir(cand)) { cur = cand; continue; }
                ok = false;
                DIR *d = opendir(cur.c_str());
                if (!d) break;
                std::string want = Lower(pp[i]);
                while (struct dirent *de = readdir(d)) {
                    if (Lower(de->d_name) == want) {
                        std::string c2 = cur + "/" + de->d_name;
                        if (last ? IsFile(c2) : IsDir(c2)) { cur = c2; ok = true; break; }
                    }
                }
                closedir(d);
            }
            if (ok) return cur;
        }
    }
    return std::string();
}

void Engine::SetSpriteDirs(const std::vector<std::string> &dirs) { m_spriteDirs = dirs; }

std::vector<std::string> Engine::SpriteBases(const std::string &presetPath) const
{
    std::vector<std::string> b;
    if (!presetPath.empty()) {
        size_t s = presetPath.find_last_of('/');
        std::string dir = s == std::string::npos ? "." : presetPath.substr(0, s);
        b.push_back(dir);
        size_t s2 = dir.find_last_of('/');
        if (s2 != std::string::npos) b.push_back(dir.substr(0, s2));   // the "Milkdrop3" folder
    }
    for (const std::string &d : m_spriteDirs) b.push_back(d);
    return b;
}

GLuint Engine::SpriteTexture(const std::string &path, int &w, int &h)
{
    auto it = m_spriteTex.find(path);
    if (it != m_spriteTex.end()) {
        it->second.age = ++m_spriteTexAge;
        w = it->second.w;
        h = it->second.h;
        return it->second.tex;
    }
    std::string err;
    GLuint tex = m_tex.TakeImage(path, w, h);
    if (!tex) tex = m_tex.LoadImageTexture(path, w, h, err);
    if (!tex) {
        AddError(("sprite: " + err).c_str());
        return 0;
    }
    // keep at most 100 sprite pictures; the oldest unused one goes first
    if (m_spriteTex.size() >= 100) {
        auto oldest = m_spriteTex.end();
        for (auto i = m_spriteTex.begin(); i != m_spriteTex.end(); ++i) {
            bool inUse = false;
            for (auto &s : m_userSprites) if (s.tex == i->second.tex) inUse = true;
            if (!inUse && (oldest == m_spriteTex.end() || i->second.age < oldest->second.age)) oldest = i;
        }
        if (oldest != m_spriteTex.end()) {
            glDeleteTextures(1, &oldest->second.tex);
            m_spriteTex.erase(oldest);
        }
    }
    SpriteTex st;
    st.tex = tex;
    st.w = w;
    st.h = h;
    st.age = ++m_spriteTexAge;
    m_spriteTex[path] = st;
    return tex;
}

static void FreeSpriteCode(UserSprite &s)
{
    if (s.code) NSEEL_code_free(s.code);
    if (s.vm) NSEEL_VM_free(s.vm);
    s.code = nullptr;
    s.vm = nullptr;
}

bool Engine::StartSprite(UserSprite &s, const std::string &init, const std::string &code)
{
    s.vm = NSEEL_VM_alloc();
    NSEEL_VM_SetGRAM(s.vm, &m_gram);
    NSEEL_VM_SetCustomFuncThis(s.vm, this);
#define SV(v, n) s.v = NSEEL_VM_regvar(s.vm, n)
    SV(v_time, "time"); SV(v_frame, "frame"); SV(v_fps, "fps"); SV(v_progress, "progress");
    SV(v_bass, "bass"); SV(v_mid, "mid"); SV(v_treb, "treb");
    SV(v_bass_att, "bass_att"); SV(v_mid_att, "mid_att"); SV(v_treb_att, "treb_att");
    SV(v_x, "x"); SV(v_y, "y"); SV(v_sx, "sx"); SV(v_sy, "sy"); SV(v_repx, "repeatx"); SV(v_repy, "repeaty");
    SV(v_rot, "rot"); SV(v_flipx, "flipx"); SV(v_flipy, "flipy");
    SV(v_r, "r"); SV(v_g, "g"); SV(v_b, "b"); SV(v_a, "a");
    SV(v_blend, "blendmode"); SV(v_done, "done"); SV(v_burn, "burn");
#undef SV
    // default values of the output variables (they persist from frame to frame)
    *s.v_x = 0.5; *s.v_y = 0.5; *s.v_sx = 1; *s.v_sy = 1; *s.v_repx = 1; *s.v_repy = 1;
    *s.v_rot = 0; *s.v_flipx = 0; *s.v_flipy = 0;
    *s.v_r = 1; *s.v_g = 1; *s.v_b = 1; *s.v_a = 1;
    *s.v_blend = s.def.blend; *s.v_done = 0; *s.v_burn = s.def.burn;
    s.t0 = GetTime();
    s.f0 = m_frame;
    auto compile = [&](const std::string &src) -> NSEEL_CODEHANDLE {
        std::string flat;
        for (char c : src) flat += (c == '\n' || c == '\r') ? ' ' : c;
        std::vector<char> b(flat.size() * 2 + 16);
        // (strip // comments the way presets do)
        std::string clean;
        for (size_t i = 0; i < src.size(); i++) {
            if (src[i] == '/' && i + 1 < src.size() && src[i + 1] == '/') {
                while (i < src.size() && src[i] != '\n') i++;
                clean += ' ';
                continue;
            }
            clean += (src[i] == '\n' || src[i] == '\r') ? ' ' : src[i];
        }
        if (clean.find_first_not_of(" \t;") == std::string::npos) return nullptr;
        return NSEEL_code_compile(s.vm, clean.c_str(), 0);
    };
    if (!init.empty()) {
        NSEEL_CODEHANDLE h = compile(init);
        if (h) {
            LoadSpriteVars(s);
            md3_eel_exec(h, MD3_BUDGET_OBJECT);
            NSEEL_code_free(h);
        }
    }
    s.code = compile(code);
    return true;
}

void Engine::LoadSpriteVars(UserSprite &s)
{
    *s.v_time = GetTime() - s.t0;
    *s.v_frame = m_frame - s.f0;
    *s.v_fps = GetFps();
    *s.v_progress = m_pState->m_fBlendProgress;
    *s.v_bass = mysound.imm_rel[0];
    *s.v_mid = mysound.imm_rel[1];
    *s.v_treb = mysound.imm_rel[2];
    *s.v_bass_att = mysound.avg_rel[0];
    *s.v_mid_att = mysound.avg_rel[1];
    *s.v_treb_att = mysound.avg_rel[2];
}

int Engine::AddUserSprite(UserSprite &&s, const std::string &init, const std::string &code)
{
    if (!s.tex) return -1;
    // at most 16 sprites at once: drop the oldest that is not from the preset
    if (m_userSprites.size() >= 16) {
        for (size_t i = 0; i < m_userSprites.size(); i++)
            if (!m_userSprites[i].fromPreset) { KillSprite((int)i); break; }
        if (m_userSprites.size() >= 16) KillSprite(0);
    }
    s.serial = ++m_spriteSerial;
    m_userSprites.push_back(std::move(s));
    UserSprite &n = m_userSprites.back();
    StartSprite(n, init, code);
    return (int)m_userSprites.size() - 1;
}

void Engine::KillSprite(int i)
{
    if (i < 0 || i >= (int)m_userSprites.size()) return;
    FreeSpriteCode(m_userSprites[i]);
    m_userSprites.erase(m_userSprites.begin() + i);
}

void Engine::KillSprites(int which)
{
    // 0 newest, 1 oldest, 2 all
    if (m_userSprites.empty()) return;
    if (which == 0) KillSprite((int)m_userSprites.size() - 1);
    else if (which == 1) KillSprite(0);
    else while (!m_userSprites.empty()) KillSprite((int)m_userSprites.size() - 1);
}

void Engine::LaunchPresetSprites()
{
    for (int i = (int)m_userSprites.size() - 1; i >= 0; i--)
        if (m_userSprites[i].fromPreset) KillSprite(i);
    std::vector<std::string> bases = SpriteBases(m_pathCur);
    for (size_t k = 0; k < m_pState->m_sprites.size() && k < 3; k++) {
        const SpriteDef &d = m_pState->m_sprites[k];
        std::string path = ResolveCaselessPath(bases, d.name);
        if (path.empty()) {
            AddError(("sprite not found: " + d.name).c_str());
            continue;
        }
        UserSprite s;
        s.fromPreset = true;
        s.presetSlot = (int)k;
        s.def = d;
        s.imgPath = d.name;
        s.tex = SpriteTexture(path, s.w, s.h);
        AddUserSprite(std::move(s), d.init, d.code);
    }
}

int Engine::LoadSpriteImage(const std::string &path)
{
    UserSprite s;
    s.editable = true;
    s.def.layer = 4;
    s.def.blend = 0;
    s.def.burn = 0;
    s.imgPath = path;
    s.tex = SpriteTexture(path, s.w, s.h);
    if (!s.tex) return -1;
    int i = AddUserSprite(std::move(s), "", "");
    return i;
}

// sprites.ini (MilkDrop 2 milk_img.ini format): [imgNN] img=..., colorkey=..., init_N=..., code_N=...
bool Engine::LaunchSpriteFromIni(const std::string &iniPath, int num)
{
    std::string text;
    if (!ReadFileText(iniPath, text)) {
        AddError("sprites.ini not found");
        return false;
    }
    char sect[32];
    snprintf(sect, sizeof(sect), "[img%02d]", num);
    std::string lt = Lower(text);
    size_t p = lt.find(sect);
    if (p == std::string::npos) {
        char msg[64];
        snprintf(msg, sizeof(msg), "sprite %02d is not in sprites.ini", num);
        AddError(msg);
        return false;
    }
    size_t e = text.find("\n[", p + 1);
    std::string body = text.substr(p, (e == std::string::npos ? text.size() : e) - p);
    std::string img, init, code;
    unsigned colorkey = 0;
    std::vector<std::pair<int, std::string>> inits, codes;
    size_t a = 0;
    while (a < body.size()) {
        size_t le = body.find('\n', a);
        if (le == std::string::npos) le = body.size();
        std::string line = body.substr(a, le - a);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        size_t eq = line.find('=');
        if (eq != std::string::npos) {
            std::string k = Lower(line.substr(0, eq)), v = line.substr(eq + 1);
            while (!k.empty() && k.back() == ' ') k.pop_back();
            if (k == "img") img = v;
            else if (k == "colorkey") colorkey = (unsigned)strtoul(v.c_str(), nullptr, 0);
            else if (k.compare(0, 5, "init_") == 0) inits.push_back({atoi(k.c_str() + 5), v});
            else if (k.compare(0, 5, "code_") == 0) codes.push_back({atoi(k.c_str() + 5), v});
        }
        a = le + 1;
    }
    std::sort(inits.begin(), inits.end());
    std::sort(codes.begin(), codes.end());
    for (auto &x : inits) init += x.second + "\n";
    for (auto &x : codes) code += x.second + "\n";
    size_t s = iniPath.find_last_of('/');
    std::string dir = s == std::string::npos ? "." : iniPath.substr(0, s);
    std::vector<std::string> bases = {dir};
    size_t s2 = dir.find_last_of('/');
    if (s2 != std::string::npos) bases.push_back(dir.substr(0, s2));
    for (const std::string &d : m_spriteDirs) bases.push_back(d);
    std::string path = ResolveCaselessPath(bases, img);
    if (path.empty()) {
        AddError(("sprite picture not found: " + img).c_str());
        return false;
    }
    // a sprite with this number already running is replaced
    for (int i = (int)m_userSprites.size() - 1; i >= 0; i--)
        if (m_userSprites[i].num == num) KillSprite(i);
    UserSprite sp;
    sp.num = num;
    sp.editable = true;
    sp.def.layer = 4;
    sp.def.blend = 0;
    sp.def.burn = 0;
    sp.def.colorkey = colorkey;
    sp.imgPath = img;
    sp.tex = SpriteTexture(path, sp.w, sp.h);
    return AddUserSprite(std::move(sp), init, code) >= 0;
}

UserSprite *Engine::CurrentSprite()
{
    for (int i = (int)m_userSprites.size() - 1; i >= 0; i--)
        if (m_userSprites[i].editable) return &m_userSprites[i];
    return nullptr;
}

bool Engine::UnblockSprite()
{
    // 'g': the last stored (preset) sprite becomes editable
    for (int i = (int)m_userSprites.size() - 1; i >= 0; i--)
        if (m_userSprites[i].fromPreset && !m_userSprites[i].editable) {
            m_userSprites[i].editable = true;
            // move it to the end, so it is the current one
            UserSprite s = std::move(m_userSprites[i]);
            m_userSprites.erase(m_userSprites.begin() + i);
            m_userSprites.push_back(std::move(s));
            return true;
        }
    return false;
}

int Engine::SetSpriteInPreset()
{
    // "Set sprite": store the current sprite in the preset (slot 1-3) and free it
    UserSprite *s = CurrentSprite();
    if (!s) return 0;
    SpriteDef d = s->def;
    d.name = s->imgPath;
    if (d.code.empty() && s->presetSlot < 0) d.code = "";
    if (s->fromPreset && s->presetSlot >= 0 && s->presetSlot < (int)m_pState->m_sprites.size()) {
        m_pState->m_sprites[s->presetSlot] = d;
        s->editable = false;
        return s->presetSlot + 1;
    }
    if (m_pState->m_sprites.size() >= 3) return 0;
    m_pState->m_sprites.push_back(d);
    s->fromPreset = true;
    s->presetSlot = (int)m_pState->m_sprites.size() - 1;
    s->editable = false;
    return s->presetSlot + 1;
}

void Engine::SyncSpriteDef(UserSprite &s)
{
    if (s.fromPreset && s.presetSlot >= 0 && s.presetSlot < (int)m_pState->m_sprites.size()) {
        SpriteDef &d = m_pState->m_sprites[s.presetSlot];
        std::string name = d.name, init = d.init, code = d.code;
        d = s.def;
        d.name = name;
        d.init = init;
        d.code = code;
    }
}

bool Engine::SpriteProperty(const std::string &key, float value)
{
    UserSprite *s = CurrentSprite();
    if (!s) return false;
    SpriteDef &d = s->def;
    if (key == "layer") d.layer = std::max(0, std::min(4, (int)value));
    else if (key == "blend") { d.blend = std::max(0, std::min(10, (int)value)); *s->v_blend = d.blend; }
    else if (key == "blend_step") { d.blend = ((d.blend + (int)value) % 11 + 11) % 11; *s->v_blend = d.blend; }
    else if (key == "alpha") d.alpha = std::max(0.0f, std::min(1.0f, value));
    else if (key == "burn") { d.burn = value != 0; *s->v_burn = d.burn; }
    else if (key == "move_x") d.x += value;
    else if (key == "move_y") d.y += value;
    else if (key == "center") { d.x = 0; d.y = 0; }
    else if (key == "size") d.sx = d.sy = std::max(-1.9f, std::min(20.0f, d.sx + value));
    else if (key == "size_reset") d.sx = d.sy = 0;
    else if (key == "repeat") d.repx = d.repy = std::max(1.0f, std::min(16.0f, value));
    else if (key == "rot") d.rot = (float)std::max(0, std::min(2, (int)value));
    else if (key == "speed") d.speed = std::max(0.0f, std::min(8.0f, d.speed + value));
    else if (key == "rot_reset") { d.rot = 0; d.speed = 0; }
    else if (key == "colorkey") d.colorkey = (unsigned)value;
    else if (key == "fx") {
        // ready-made animations: 1 zoom, 2 beats, 3 cercles, 4-6 alpha 1-3, 0 none
        static const char *fx[] = {"",
            "sx = 1 + 0.12*sin(time*0.7); sy = sx;",
            "sx = 1 + 0.06*bass_att; sy = sx;",
            "x = 0.5 + 0.09*sin(time*1.7); y = 0.5 + 0.09*cos(time*1.7);",
            "a = min(1, 0.3*bass);",
            "a = min(1, 0.6*bass_att);",
            "a = 0.5 + 0.5*sin(time*2);"};
        int k = std::max(0, std::min(6, (int)value));
        d.code = fx[k];
        if (s->code) NSEEL_code_free(s->code);
        s->code = nullptr;
        if (!d.code.empty()) {
            std::string c = d.code;
            s->code = NSEEL_code_compile(s->vm, c.c_str(), 0);
        }
        *s->v_x = 0.5; *s->v_y = 0.5; *s->v_sx = 1; *s->v_sy = 1; *s->v_a = 1;
        if (s->fromPreset && s->presetSlot >= 0 && s->presetSlot < (int)m_pState->m_sprites.size())
            m_pState->m_sprites[s->presetSlot].code = d.code;
    } else return false;
    SyncSpriteDef(*s);
    return true;
}

std::string Engine::SpriteInfoText() const
{
    std::string o;
    char buf[512];
    static const char *blendNames[11] = {"blend", "decal", "additive", "srccolor", "colorkey", "multiplicative",
                                         "subtractive", "invert", "cut-off", "darken", "vivid"};
    for (size_t i = 0; i < m_userSprites.size(); i++) {
        const UserSprite &s = m_userSprites[i];
        snprintf(buf, sizeof(buf), "%s%s\tlayer %d\t%s\talpha %.2f\tburn %d\t%s\n", s.editable ? "*" : "",
                 s.imgPath.c_str(), s.def.layer + 1, blendNames[std::max(0, std::min(10, s.def.blend))], s.def.alpha,
                 s.def.burn, s.fromPreset ? "preset" : (s.num >= 0 ? "number" : "loaded"));
        o += buf;
    }
    return o;
}

// run every sprite's code once per frame
void Engine::UpdateSprites()
{
    for (int i = (int)m_userSprites.size() - 1; i >= 0; i--) {
        UserSprite &s = m_userSprites[i];
        LoadSpriteVars(s);
        if (s.code) md3_eel_exec(s.code, MD3_BUDGET_OBJECT);
        s.killAfterDraw = (*s.v_done != 0.0);
    }
}

void Engine::DrawOneSprite(UserSprite &s, bool burnTarget)
{
    float k1 = 1.0f + s.def.sx * 0.5f, k2 = 1.0f + s.def.sy * 0.5f;
    float x = std::min(1000.0f, std::max(-1000.0f, (float)(*s.v_x + s.def.x) * 2.0f - 1.0f));
    float y = std::min(1000.0f, std::max(-1000.0f, (float)(*s.v_y + s.def.y) * 2.0f - 1.0f));
    float sx = std::min(1000.0f, std::max(-1000.0f, (float)(*s.v_sx) * std::max(0.01f, k1)));
    float sy = std::min(1000.0f, std::max(-1000.0f, (float)(*s.v_sy) * std::max(0.01f, k2)));
    float rot = (float)(*s.v_rot);
    if (s.def.rot == 1) rot += s.def.speed * (GetTime() - s.t0);
    else if (s.def.rot == 2) rot -= s.def.speed * (GetTime() - s.t0);
    int flipx = (*s.v_flipx == 0.0) ? 0 : 1;
    int flipy = (*s.v_flipy == 0.0) ? 0 : 1;
    float repeatx = std::min(100.0f, std::max(0.01f, (float)(*s.v_repx) * s.def.repx));
    float repeaty = std::min(100.0f, std::max(0.01f, (float)(*s.v_repy) * s.def.repy));
    int blendmode = std::min(10, std::max(0, (int)(*s.v_blend)));
    float r = std::min(1.0f, std::max(0.0f, (float)*s.v_r));
    float g = std::min(1.0f, std::max(0.0f, (float)*s.v_g));
    float b = std::min(1.0f, std::max(0.0f, (float)*s.v_b));
    float a = std::min(1.0f, std::max(0.0f, (float)*s.v_a * s.def.alpha));

    SPRITEVERTEX v3[4];
    memset(v3, 0, sizeof(v3));
    v3[0 + flipx].x = -sx; v3[1 - flipx].x = sx; v3[2 + flipx].x = -sx; v3[3 - flipx].x = sx;
    v3[0 + flipy * 2].y = -sy; v3[1 + flipy * 2].y = -sy; v3[2 - flipy * 2].y = sy; v3[3 - flipy * 2].y = sy;
    // first aspect ratio: adjust for non-1:1 images
    float aspect = s.h / (float)std::max(1, s.w);
    if (aspect < 1) for (auto &q : v3) q.y *= aspect;
    else for (auto &q : v3) q.x /= aspect;
    // 2D rotation
    float cr = cosf(rot), sr = sinf(rot);
    for (auto &q : v3) {
        float x2 = q.x * cr - q.y * sr;
        float y2 = q.x * sr + q.y * cr;
        q.x = x2;
        q.y = y2;
    }
    for (auto &q : v3) { q.x += x; q.y += y; }
    // second aspect ratio: normalize to width of screen
    float sa = GetWidth() / (float)std::max(1, GetHeight());
    if (sa > 1) for (auto &q : v3) q.y *= sa;
    else for (auto &q : v3) q.x /= sa;
    // (the MilkDrop 2 sprite is drawn y-down in the same space as everything else here)
    const float tu[4] = {-0.5f, 0.5f, -0.5f, 0.5f}, tv[4] = {-0.5f, -0.5f, 0.5f, 0.5f};
    for (int k = 0; k < 4; k++) {
        v3[k].tu = tu[k] * repeatx + 0.5f;
        v3[k].tv = tv[k] * repeaty + 0.5f;
        v3[k].Diffuse = D3DCOLOR_RGBA_01(r, g, b, a);
    }
    // 2-triangle strip: 0 1 2 3 = TL TR BL BR
    R.Use();
    R.SetTexture(s.tex);
    R.SetWrap(true);
    R.SetAlphaBlend(true);
    int mode = 1;   // sprite shading: colour and alpha from the picture
    glBlendEquation(GL_FUNC_ADD);
    switch (blendmode) {
    default:
    case 0: R.SetBlendFunc(BL_SRCALPHA, BL_INVSRCALPHA); break;                   // blend
    case 1: R.SetBlendFunc(BL_ONE, BL_ZERO); break;                               // decal
    case 2: R.SetBlendFunc(BL_SRCALPHA, BL_ONE); break;                           // additive
    case 3: R.SetBlendFunc(BL_SRCCOLOR, BL_INVSRCCOLOR); break;                   // srccolor
    case 4: R.SetBlendFunc(BL_SRCALPHA, BL_INVSRCALPHA); mode = 2; break;         // colorkey
    case 5: R.SetBlendFunc(BL_DESTCOLOR, BL_ZERO); break;                         // multiplicative
    case 6: glBlendEquation(GL_FUNC_REVERSE_SUBTRACT); R.SetBlendFunc(BL_SRCALPHA, BL_ONE); break; // subtractive
    case 7: R.SetBlendFunc(BL_INVDESTCOLOR, BL_ZERO); break;                      // invert
    case 8: R.SetBlendFunc(BL_SRCALPHA, BL_INVSRCALPHA); mode = 3; break;         // cut-off
    case 9: glBlendEquation(GL_MIN); R.SetBlendFunc(BL_ONE, BL_ONE); break;       // darken
    case 10: R.SetBlendFunc(BL_ONE, BL_INVSRCCOLOR); break;                       // vivid (screen)
    }
    float kr = ((s.def.colorkey >> 16) & 255) / 255.0f, kg = ((s.def.colorkey >> 8) & 255) / 255.0f,
          kb = (s.def.colorkey & 255) / 255.0f;
    R.SetSpriteMode(mode, kr, kg, kb);
    R.Draw(PT_TRIANGLESTRIP, 2, v3);
    R.SetSpriteMode(0, 0, 0, 0);
    glBlendEquation(GL_FUNC_ADD);
    R.SetAlphaBlend(false);
    R.SetBlendFunc(BL_SRCALPHA, BL_INVSRCALPHA);
    (void)burnTarget;
}

// layer 0..3: into the image being built (VS); 4: on top of the final image; 5: the "burn" copies
// of the layer-4 sprites into the VS
void Engine::DrawUserSprites(int layer)
{
    for (auto &s : m_userSprites) {
        if (!s.tex) continue;
        int l = std::max(0, std::min(4, s.def.layer));
        if (layer == 5) {
            if (l == 4 && *s.v_burn != 0.0) DrawOneSprite(s, true);
        } else if (l == layer) {
            DrawOneSprite(s, false);
        }
    }
}

void Engine::ReapSprites()
{
    for (int i = (int)m_userSprites.size() - 1; i >= 0; i--)
        if (m_userSprites[i].killAfterDraw) KillSprite(i);
}

void Engine::FreeAllSprites()
{
    while (!m_userSprites.empty()) KillSprite((int)m_userSprites.size() - 1);
    for (auto &t : m_spriteTex) if (t.second.tex) glDeleteTextures(1, &t.second.tex);
    m_spriteTex.clear();
}

} // namespace md3
