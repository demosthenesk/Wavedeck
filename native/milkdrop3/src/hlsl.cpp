// Wavedeck MilkDrop 3 engine - pixel-shader translation (see hlsl.h).
#include "hlsl.h"
#include <set>
#include <algorithm>

#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/SPIRV/GlslangToSpv.h>
#include <spirv_cross/spirv_glsl.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#include <chrono>
#include <csignal>
#include <cerrno>
#include <poll.h>
#include <sys/wait.h>
#include <sys/socket.h>

#define LINEFEED_CONTROL_CHAR 1

namespace md3 {

// bump whenever the generated HLSL wrapper or the translation changes (invalidates the cache)
static const char *kTranslatorVersion = "md3-hlsl-14";

// ------------------------------------------------------------------ shared include
// Adapted from vis_milk2's data/include.fx.  Differences: the float4x3 rotation matrices are
// passed as four float4 rows (and rebuilt with a constructor, which keeps HLSL's mul() and
// [row] semantics), the sampler_state blocks are dropped (bindings are made by name), and one
// extra constant (_md3_misc) carries the warp pass' output bias.
static const char *kInclude =
    "#define  M_PI   3.14159265359\n"
    "#define  M_PI_2 6.28318530718\n"
    "#define  M_INV_PI_2  0.159154943091895\n"
    // MilkDrop's constants, as uniforms with an _md3U_ prefix; the shader sees writable static
    // copies (D3D9 HLSL lets a shader modify its constants locally, glslang does not)
    "float4 _md3U_rand_frame, _md3U_rand_preset;\n"
    "float4 _md3U_c0, _md3U_c1, _md3U_c2, _md3U_c3, _md3U_c4, _md3U_c5, _md3U_c6, _md3U_c7, _md3U_c8, _md3U_c9, _md3U_c10, _md3U_c11, _md3U_c12, _md3U_c13;\n"
    "float4 _md3U_qa, _md3U_qb, _md3U_qc, _md3U_qd, _md3U_qe, _md3U_qf, _md3U_qg, _md3U_qh;\n"
    "float4 _md3U_qi, _md3U_qj, _md3U_qk, _md3U_ql, _md3U_qm, _md3U_qn, _md3U_qo, _md3U_qp;\n"
    // MilkDrop 3: mouse, Shadertoy inputs, beat / bands / voice, DAW, webcam (layout: Engine::ApplyShaderParams)
    "float4 _md3U_c14, _md3U_c15, _md3U_c16, _md3U_c17, _md3U_c18, _md3U_c19, _md3U_c20, _md3U_c21;\n"
    "float4 _md3U_c22, _md3U_c23, _md3U_c24, _md3U_c25, _md3U_c26, _md3U_c27, _md3U_c28;\n"
    "static float4 rand_frame, rand_preset;\n"
    "static float4 _c0, _c1, _c2, _c3, _c4, _c5, _c6, _c7, _c8, _c9, _c10, _c11, _c12, _c13;\n"
    "static float4 _c14, _c15, _c16, _c17, _c18, _c19, _c20, _c21, _c22, _c23, _c24, _c25, _c26, _c27, _c28;\n"
    "static float4 _qa, _qb, _qc, _qd, _qe, _qf, _qg, _qh, _qi, _qj, _qk, _ql, _qm, _qn, _qo, _qp;\n"
    // Shadertoy helpers: bottom-left texture coordinates, GLSL mod()
    "#define _md3_st(p) float2((p).x, 1.0 - (p).y)\n"
    "#define _md3_mod(x, y) ((x) - (y) * floor((x) / (y)))\n"
    // D3DX accepts a few intrinsic calls with implicit vector->scalar truncation; glslang does not
    "float2 refract(float2 i, float2 n, float2 e) { return refract(i, n, e.x); }\n"
    "float3 refract(float3 i, float3 n, float3 e) { return refract(i, n, e.x); }\n"
    "float4 refract(float4 i, float4 n, float4 e) { return refract(i, n, e.x); }\n"
    "float normalize(float x) { return x / abs(x); }\n"
    "float faceforward(float n, float i, float ng) { return (i*ng < 0) ? n : -n; }\n"
    "float4 _md3_misc;\n"
    "float4 _md3_rot[96];\n"
    "#define _MD3_ROT(n) float4x3(_md3_rot[(n)*4+0].xyz, _md3_rot[(n)*4+1].xyz, _md3_rot[(n)*4+2].xyz, _md3_rot[(n)*4+3].xyz)\n"
    "#define rot_s1 _MD3_ROT(0)\n#define rot_s2 _MD3_ROT(1)\n#define rot_s3 _MD3_ROT(2)\n#define rot_s4 _MD3_ROT(3)\n"
    "#define rot_d1 _MD3_ROT(4)\n#define rot_d2 _MD3_ROT(5)\n#define rot_d3 _MD3_ROT(6)\n#define rot_d4 _MD3_ROT(7)\n"
    "#define rot_f1 _MD3_ROT(8)\n#define rot_f2 _MD3_ROT(9)\n#define rot_f3 _MD3_ROT(10)\n#define rot_f4 _MD3_ROT(11)\n"
    "#define rot_vf1 _MD3_ROT(12)\n#define rot_vf2 _MD3_ROT(13)\n#define rot_vf3 _MD3_ROT(14)\n#define rot_vf4 _MD3_ROT(15)\n"
    "#define rot_uf1 _MD3_ROT(16)\n#define rot_uf2 _MD3_ROT(17)\n#define rot_uf3 _MD3_ROT(18)\n#define rot_uf4 _MD3_ROT(19)\n"
    "#define rot_rand1 _MD3_ROT(20)\n#define rot_rand2 _MD3_ROT(21)\n#define rot_rand3 _MD3_ROT(22)\n#define rot_rand4 _MD3_ROT(23)\n"
    "#define time     _c2.x\n#define fps      _c2.y\n#define frame    _c2.z\n#define progress _c2.w\n"
    "#define bass _c3.x\n#define mid  _c3.y\n#define treb _c3.z\n#define vol  _c3.w\n"
    "#define bass_att _c4.x\n#define mid_att  _c4.y\n#define treb_att _c4.z\n#define vol_att  _c4.w\n"
    "#define q1 _qa.x\n#define q2 _qa.y\n#define q3 _qa.z\n#define q4 _qa.w\n"
    "#define q5 _qb.x\n#define q6 _qb.y\n#define q7 _qb.z\n#define q8 _qb.w\n"
    "#define q9 _qc.x\n#define q10 _qc.y\n#define q11 _qc.z\n#define q12 _qc.w\n"
    "#define q13 _qd.x\n#define q14 _qd.y\n#define q15 _qd.z\n#define q16 _qd.w\n"
    "#define q17 _qe.x\n#define q18 _qe.y\n#define q19 _qe.z\n#define q20 _qe.w\n"
    "#define q21 _qf.x\n#define q22 _qf.y\n#define q23 _qf.z\n#define q24 _qf.w\n"
    "#define q25 _qg.x\n#define q26 _qg.y\n#define q27 _qg.z\n#define q28 _qg.w\n"
    "#define q29 _qh.x\n#define q30 _qh.y\n#define q31 _qh.z\n#define q32 _qh.w\n"
    "#define aspect   _c0\n"
    "#define texsize  _c7\n"
    "#define roam_cos _c8\n#define roam_sin _c9\n"
    "#define slow_roam_cos _c10\n#define slow_roam_sin _c11\n"
    "#define mip_x   _c12.x\n#define mip_y   _c12.y\n#define mip_xy  _c12.xy\n#define mip_avg _c12.z\n"
    "#define blur1_min _c6.z\n#define blur1_max _c6.w\n"
    "#define blur2_min _c13.x\n#define blur2_max _c13.y\n"
    "#define blur3_min _c13.z\n#define blur3_max _c13.w\n"
    "#define GetMain(uv) (tex2D(sampler_main,uv).xyz)\n"
    "#define GetPixel(uv) (tex2D(sampler_main,uv).xyz)\n"
    "#define GetBlur1(uv) (tex2D(sampler_blur1,uv).xyz*_c5.x + _c5.y)\n"
    "#define GetBlur2(uv) (tex2D(sampler_blur2,uv).xyz*_c5.z + _c5.w)\n"
    "#define GetBlur3(uv) (tex2D(sampler_blur3,uv).xyz*_c6.x + _c6.y)\n"
    "#define lum(x) (dot(x,float3(0.32,0.49,0.29)))\n"
    "#define tex2d tex2D\n"
    "#define tex3d tex3D\n"
    "sampler2D sampler_main;\n"
    "sampler2D sampler_fc_main;\n"
    "sampler2D sampler_pc_main;\n"
    "sampler2D sampler_fw_main;\n"
    "sampler2D sampler_pw_main;\n"
    "#define sampler_FC_main sampler_fc_main\n"
    "#define sampler_PC_main sampler_pc_main\n"
    "#define sampler_FW_main sampler_fw_main\n"
    "#define sampler_PW_main sampler_pw_main\n"
    "sampler2D sampler_noise_lq;\n"
    "sampler2D sampler_noise_lq_lite;\n"
    "sampler2D sampler_noise_mq;\n"
    "sampler2D sampler_noise_hq;\n"
    "sampler3D sampler_noisevol_lq;\n"
    "sampler3D sampler_noisevol_hq;\n"
    "float4 texsize_noise_lq;\n"
    "float4 texsize_noise_lq_lite;\n"
    "float4 texsize_noise_mq;\n"
    "float4 texsize_noise_hq;\n"
    "float4 texsize_noisevol_lq;\n"
    "float4 texsize_noisevol_hq;\n"
    "sampler2D sampler_blur1;\n"
    "sampler2D sampler_blur2;\n"
    "sampler2D sampler_blur3;\n"
    // Direct3D 9 shader models compile sqrt/rsqrt/log/pow to the rsq/log instructions, which
    // work on the absolute value of their input; GLSL returns NaN for negative inputs instead.
    // Many presets depend on the D3D9 behaviour (e.g. sqrt(uv.y - 0.5)).
    "#define sqrt(x) sqrt(abs(x))\n"
    "#define rsqrt(x) rsqrt(abs(x))\n"
    "#define log(x) log(abs(x))\n"
    "#define log2(x) log2(abs(x))\n"
    "#define log10(x) log10(abs(x))\n"
    "#define pow(x, y) pow(abs(x), y)\n";

static const char *kWarpDefines =
    "#define rad _rad_ang.x\n"
    "#define ang _rad_ang.y\n"
    "#define uv _uv.xy\n"
    "#define uv_orig _uv.zw\n";
static const char *kCompDefines =
    "#define rad _rad_ang.x\n"
    "#define ang _rad_ang.y\n"
    "#define uv _uv.xy\n"
    "#define uv_orig _uv.xy\n"   // [sic], as in MilkDrop
    "#define hue_shader _vDiffuse.xyz\n";
static const char *kWarpParams = "float4 _vDiffuse : COLOR, float4 _uv : TEXCOORD0, float2 _rad_ang : TEXCOORD1, out float4 _return_value : COLOR0";
static const char *kCompParams = "float4 _vDiffuse : COLOR, float2 _uv : TEXCOORD0, float2 _rad_ang : TEXCOORD1, out float4 _return_value : COLOR0";
static const char *kFirstLine =
    "    rand_frame = _md3U_rand_frame; rand_preset = _md3U_rand_preset;\n"
    "    _c0 = _md3U_c0; _c1 = _md3U_c1; _c2 = _md3U_c2; _c3 = _md3U_c3; _c4 = _md3U_c4; _c5 = _md3U_c5; _c6 = _md3U_c6;\n"
    "    _c7 = _md3U_c7; _c8 = _md3U_c8; _c9 = _md3U_c9; _c10 = _md3U_c10; _c11 = _md3U_c11; _c12 = _md3U_c12; _c13 = _md3U_c13;\n"
    "    _qa = _md3U_qa; _qb = _md3U_qb; _qc = _md3U_qc; _qd = _md3U_qd; _qe = _md3U_qe; _qf = _md3U_qf; _qg = _md3U_qg; _qh = _md3U_qh;\n"
    "    _qi = _md3U_qi; _qj = _md3U_qj; _qk = _md3U_qk; _ql = _md3U_ql; _qm = _md3U_qm; _qn = _md3U_qn; _qo = _md3U_qo; _qp = _md3U_qp;\n"
    "    _c14 = _md3U_c14; _c15 = _md3U_c15; _c16 = _md3U_c16; _c17 = _md3U_c17; _c18 = _md3U_c18; _c19 = _md3U_c19; _c20 = _md3U_c20;\n"
    "    _c21 = _md3U_c21; _c22 = _md3U_c22; _c23 = _md3U_c23; _c24 = _md3U_c24; _c25 = _md3U_c25; _c26 = _md3U_c26; _c27 = _md3U_c27; _c28 = _md3U_c28;\n"
    "    float3 ret = 0;";
static const char *kLastLine = "    _return_value = float4(ret.xyz + _md3_misc.x, _vDiffuse.w);";
static const char *kLastLineBuf = "    _return_value = float4(ret.xyz, ret_a);";

// data/warp_ps.fx and data/comp_ps.fx (only the shader_body skeleton matters; the generators
// below replace everything after the last '{')
static const char *kDefaultWarpPS = "shader_body\n{\n    ret = tex2D( sampler_main, uv ).xyz;\n    ret -= 0.004;\n}\n";
static const char *kDefaultCompPS = "shader_body\n{\n    ret = tex2D(sampler_main, uv).xyz;\n}\n";

// ------------------------------------------------------------------ helpers
static void FixedStr(char *&p, double v, int decimals)
{
    // locale-independent "%.Nf"
    char buf[64];
    auto r = std::to_chars(buf, buf + sizeof(buf) - 1, v, std::chars_format::fixed, decimals);
    *r.ptr = 0;
    strcpy(p, buf);
    p += strlen(buf);
}

static void Put(char *&p, const char *s)
{
    size_t n = strlen(s);
    memcpy(p, s, n);
    p += n;
    *p = 0;
}

static void CopyWithLCC(char *dst, const char *src)
{
    // copies a text with '\n' line breaks, converting them to LINEFEED_CONTROL_CHAR
    while (*src) {
        *dst++ = (*src == '\n') ? (char)LINEFEED_CONTROL_CHAR : *src;
        src++;
    }
    *dst = 0;
}

void GenWarpPShaderText(char *szShaderText, float decay, bool bWrap)
{
    // find the pixel shader body and replace it with custom code.
    CopyWithLCC(szShaderText, kDefaultWarpPS);
    const char LF[2] = {(char)LINEFEED_CONTROL_CHAR, 0};
    char *p = strrchr(szShaderText, '{');
    if (!p)
        return;
    p++;
    *p = 0;
    Put(p, "\x01");
    Put(p, "    // sample previous frame"); Put(p, LF);
    Put(p, bWrap ? "    ret = tex2D( sampler_main, uv ).xyz;" : "    ret = tex2D( sampler_fc_main, uv ).xyz;"); Put(p, LF);
    Put(p, "    "); Put(p, LF);
    Put(p, "    // darken (decay) over time"); Put(p, LF);
    Put(p, "    ret *= "); FixedStr(p, decay, 2); Put(p, "; //or try: ret -= 0.004;"); Put(p, LF);
    Put(p, "}"); Put(p, LF);
}

void GenCompPShaderText(char *szShaderText, float brightness, float ve_alpha, float ve_zoom, int ve_orient,
                        float hue_shader, bool bBrighten, bool bDarken, bool bSolarize, bool bInvert)
{
    CopyWithLCC(szShaderText, kDefaultCompPS);
    const char LF[2] = {(char)LINEFEED_CONTROL_CHAR, 0};
    char *p = strrchr(szShaderText, '{');
    if (!p)
        return;
    p++;
    *p = 0;
    Put(p, "\x01");
    char num[32];
    if (ve_alpha > 0.001f) {
        int orient_x = (ve_orient % 2) ? -1 : 1;
        int orient_y = (ve_orient >= 2) ? -1 : 1;
        Put(p, "    float2 uv_echo = (uv - 0.5)*"); FixedStr(p, 1.0f / ve_zoom, 3);
        snprintf(num, sizeof(num), "*float2(%d,%d) + 0.5;", orient_x, orient_y);
        Put(p, num); Put(p, LF);
        Put(p, "    ret = lerp( tex2D(sampler_main, uv).xyz, "); Put(p, LF);
        Put(p, "                tex2D(sampler_main, uv_echo).xyz, "); Put(p, LF);
        Put(p, "                "); FixedStr(p, ve_alpha, 2); Put(p, " "); Put(p, LF);
        Put(p, "              ); //video echo"); Put(p, LF);
        Put(p, "    ret *= "); FixedStr(p, brightness, 2); Put(p, "; //gamma"); Put(p, LF);
    } else {
        Put(p, "    ret = tex2D(sampler_main, uv).xyz;"); Put(p, LF);
        Put(p, "    ret *= "); FixedStr(p, brightness, 2); Put(p, "; //gamma"); Put(p, LF);
    }
    if (hue_shader >= 1.0f) {
        Put(p, "    ret *= hue_shader; //old hue shader effect"); Put(p, LF);
    } else if (hue_shader > 0.001f) {
        Put(p, "    ret *= "); FixedStr(p, 1 - hue_shader, 2); Put(p, " + "); FixedStr(p, hue_shader, 2);
        Put(p, "*hue_shader; //old hue shader effect"); Put(p, LF);
    }
    if (bBrighten) { Put(p, "    ret = sqrt(ret); //brighten"); Put(p, LF); }
    if (bDarken)   { Put(p, "    ret *= ret; //darken"); Put(p, LF); }
    if (bSolarize) { Put(p, "    ret = ret*(1-ret)*4; //solarize"); Put(p, LF); }
    if (bInvert)   { Put(p, "    ret = 1 - ret; //invert"); Put(p, LF); }
    Put(p, "}"); Put(p, LF);
}

// vis_milk2/plugin.cpp StripComments()
static void StripComments(std::string &s)
{
    std::string out;
    out.reserve(s.size());
    size_t n = s.size();
    for (size_t i = 0; i < n;) {
        if (s[i] == '/' && i + 1 < n && s[i + 1] == '/') {
            while (i < n && s[i] != '\n' && s[i] != '\r')
                i++;
        } else if (s[i] == '/' && i + 1 < n && s[i + 1] == '*') {
            size_t e = s.find("*/", i + 2);
            if (e == std::string::npos)
                break;
            for (size_t k = i; k < e; k++)
                if (s[k] == '\n') out += '\n';
            out += ' ';
            i = e + 2;
        } else {
            out += s[i++];
        }
    }
    s.swap(out);
}

static bool IsIdent(char c) { return isalnum((unsigned char)c) || c == '_'; }

static std::string FirstWord(const std::string &s, size_t pos, size_t *wordStart = nullptr)
{
    while (pos < s.size() && isspace((unsigned char)s[pos]))
        pos++;
    if (wordStart)
        *wordStart = pos;
    size_t e = pos;
    while (e < s.size() && IsIdent(s[e]))
        e++;
    return s.substr(pos, e - pos);
}

static bool IsValueType(const std::string &w)
{
    static const char *types[] = {"float", "half", "int", "uint", "bool", "double", "min16float", "min10float", "min16int", "dword"};
    for (const char *t : types) {
        size_t n = strlen(t);
        if (w.compare(0, n, t) == 0) {
            std::string rest = w.substr(n);
            if (rest.empty())
                return true;
            // float2, float3x3, ...
            bool ok = true;
            for (char c : rest)
                if (!(isdigit((unsigned char)c) || c == 'x'))
                    ok = false;
            if (ok)
                return true;
        }
    }
    return w == "vector" || w == "matrix";
}

// Fix-ups on the part of a preset shader that comes before "shader_body" (globals, functions):
//  - a non-static global variable is a shader *constant* in HLSL.  MilkDrop never sets those,
//    and declaring them as constants would mix non-float4 members into the constant buffer, so
//    they become 'static' (their initializers then work as the authors expected);
//  - DX9 'sampler' declarations become sampler2D/sampler3D (by how they are sampled).
static std::string FixGlobals(const std::string &src, const std::string &wholeShader)
{
    struct Edit { size_t pos, len; std::string text; };
    std::vector<Edit> edits;
    size_t n = src.size();
    size_t i = 0;
    size_t stmtStart = 0;
    bool stmtHasEq = false;
    auto processStatement = [&](size_t start, size_t end) {
        size_t ws;
        std::string w = FirstWord(src, start, &ws);
        if (ws >= end || w.empty())
            return;
        if (w == "sampler" || w == "sampler2D" || w == "sampler3D" || w == "samplerCUBE") {
            // "= sampler_state { ... }" initializers are dropped: bindings are made by name
            size_t eq = src.find('=', ws);
            if (eq != std::string::npos && eq < end && src.find("sampler_state", eq) < end)
                edits.push_back({eq, end - eq, ""});
        }
        if (w == "sampler") {
            // sampler sampler_foo;  -> sampler2D / sampler3D
            size_t ns;
            std::string name = FirstWord(src, ws + 7, &ns);
            std::string rep = "sampler2D";
            if (!name.empty()) {
                std::string pat = "tex3D";
                size_t p = 0;
                while ((p = wholeShader.find(name, p)) != std::string::npos) {
                    size_t b = wholeShader.rfind("tex3", p);
                    if (b != std::string::npos && p - b < 16 && wholeShader.find('(', b) < p) {
                        rep = "sampler3D";
                        break;
                    }
                    p += name.size();
                }
            }
            edits.push_back({ws, 7, rep});
            return;
        }
        if (w == "const") {
            size_t ts2;
            std::string t2 = FirstWord(src, ws + 5, &ts2);
            if (IsValueType(t2)) edits.push_back({ws, 0, "static "});
            return;
        }
        if (!IsValueType(w))
            return;
        // the declared name
        size_t afterType = ws + w.size();
        std::string name = FirstWord(src, afterType);
        if (name.compare(0, 8, "texsize_") == 0)
            return;   // texture size constants are filled in by the engine
        edits.push_back({ws, 0, "static "});
    };

    while (i < n) {
        char c = src[i];
        if (c == '#') {
            // preprocessor line: skip it (with continuations)
            while (i < n && src[i] != '\n') {
                if (src[i] == '\\' && i + 1 < n && src[i + 1] == '\n')
                    i++;
                i++;
            }
            stmtStart = i;
            stmtHasEq = false;
            continue;
        }
        if (c == '=') stmtHasEq = true;
        if (c == ';') {
            processStatement(stmtStart, i);
            stmtStart = i + 1;
            stmtHasEq = false;
            i++;
            continue;
        }
        if (c == '{') {
            // function / struct body, or an array initializer
            int depth = 0;
            size_t j = i;
            for (; j < n; j++) {
                if (src[j] == '{') depth++;
                else if (src[j] == '}') { if (--depth == 0) break; }
            }
            if (stmtHasEq) {
                i = j + 1;   // part of the declaration statement; ';' follows
                continue;
            }
            // function: nothing to fix.  struct: the trailing ';' ends a harmless statement.
            i = j + 1;
            stmtStart = i;
            stmtHasEq = false;
            continue;
        }
        i++;
    }

    std::string out = src;
    // apply edits from the back
    std::stable_sort(edits.begin(), edits.end(), [](const Edit &a, const Edit &b) { return a.pos > b.pos; });
    for (auto &e : edits)
        out.replace(e.pos, e.len, e.text);
    return out;
}

// glslang's HLSL parser rejects a unary minus in front of a parenthesised comparison
// ("-(a < b)"); "(-1)*(...)" means the same and parses.
static void FixUnaryMinus(std::string &s)
{
    std::string out;
    out.reserve(s.size() + 64);
    size_t n = s.size();
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '-' && (i + 1 >= n || s[i + 1] != '-' ) && (i == 0 || s[i - 1] != '-')) {
            size_t j = i + 1;
            while (j < n && (s[j] == ' ' || s[j] == '\t')) j++;
            if (j < n && s[j] == '(') {
                // unary? look at the previous significant character / word
                size_t k = out.size();
                while (k > 0 && isspace((unsigned char)out[k - 1])) k--;
                bool unary = (k == 0) || strchr("=+-*/%(,?:<>!&|^[{;", out[k - 1]) != nullptr;
                if (!unary && k >= 6 && out.compare(k - 6, 6, "return") == 0 && (k == 6 || !IsIdent(out[k - 7])))
                    unary = true;
                if (unary) {
                    out += "(-1)*";
                    continue;
                }
            }
        }
        out += s[i];
    }
    s.swap(out);
}

// "float1" etc. are 1-component vectors that HLSL treats as scalars; glslang keeps them as
// vec1, which then fails in compound assignments to scalars ("x += float1").
static void FixVec1Types(std::string &s)
{
    static const char *types[] = {"float1", "half1", "int1", "uint1", "bool1", "double1"};
    for (const char *t : types) {
        size_t n = strlen(t), p = 0;
        while ((p = s.find(t, p)) != std::string::npos) {
            bool l = p == 0 || !IsIdent(s[p - 1]);
            bool r = p + n >= s.size() || !IsIdent(s[p + n]);
            if (l && r) {
                s.erase(p + n - 1, 1);
                p += n - 1;
            } else {
                p += n;
            }
        }
    }
}

// D3DX accepts flattened scalar initializer lists for arrays of vectors
// ("float4 a[2] = { 1,2,3,4, 5,6,7,8 };"); glslang wants one vector per element.
static void FixFlatArrayInitializers(std::string &s)
{
    size_t pos = 0;
    while (true) {
        size_t lb = s.find('[', pos);
        if (lb == std::string::npos) break;
        pos = lb + 1;
        // "<type><N> <name> [ <K> ] = {"
        size_t e = lb;
        while (e > 0 && isspace((unsigned char)s[e - 1])) e--;
        size_t ns = e;
        while (ns > 0 && IsIdent(s[ns - 1])) ns--;
        if (ns == e) continue;
        size_t te = ns;
        while (te > 0 && isspace((unsigned char)s[te - 1])) te--;
        size_t ts = te;
        while (ts > 0 && IsIdent(s[ts - 1])) ts--;
        std::string type = s.substr(ts, te - ts);
        if (type.size() < 2) continue;
        char last = type.back();
        std::string base = type.substr(0, type.size() - 1);
        if (!(last >= '2' && last <= '4') || !(base == "float" || base == "half" || base == "int")) continue;
        int N = last - '0';
        size_t rb = s.find(']', lb);
        if (rb == std::string::npos) continue;
        std::string kstr = s.substr(lb + 1, rb - lb - 1);
        int K = atoi(kstr.c_str());
        size_t q = rb + 1;
        while (q < s.size() && isspace((unsigned char)s[q])) q++;
        if (q >= s.size() || s[q] != '=') continue;
        q++;
        while (q < s.size() && isspace((unsigned char)s[q])) q++;
        if (q >= s.size() || s[q] != '{') continue;
        size_t open = q;
        // split the top-level elements
        std::vector<std::string> elems;
        int depth = 0;
        size_t start = open + 1, close = std::string::npos;
        bool nested = false;
        for (size_t i = open + 1; i < s.size(); i++) {
            char c = s[i];
            if (c == '(' || c == '[') depth++;
            else if (c == ')' || c == ']') depth--;
            else if (c == '{') { nested = true; depth++; }
            else if (c == '}') {
                if (depth == 0) { close = i; elems.push_back(s.substr(start, i - start)); break; }
                depth--;
            } else if (c == ',' && depth == 0) {
                elems.push_back(s.substr(start, i - start));
                start = i + 1;
            }
        }
        if (close == std::string::npos || nested) continue;
        // drop an empty trailing element ("{1,2,}")
        if (!elems.empty()) {
            std::string t = elems.back();
            t.erase(std::remove_if(t.begin(), t.end(), [](char c) { return isspace((unsigned char)c); }), t.end());
            if (t.empty()) elems.pop_back();
        }
        int count = (int)elems.size();
        if (K <= 0) K = (count % N == 0) ? count / N : 0;
        if (K <= 0 || count != K * N) continue;   // already one element per vector, or not flattenable
        std::string rep = "{";
        for (int k = 0; k < K; k++) {
            rep += (k ? ", " : " ");
            rep += type + "(";
            for (int c = 0; c < N; c++) {
                rep += (c ? "," : "");
                rep += elems[k * N + c];
            }
            rep += ")";
        }
        rep += " }";
        s.replace(open, close - open + 1, rep);
        pos = open + rep.size();
    }
}

// "main" as a variable or function name collides with GLSL's main()
static void FixReservedNames(std::string &s)
{
    static const char *names[] = {"main"};
    for (const char *nm : names) {
        size_t n = strlen(nm), p = 0;
        while ((p = s.find(nm, p)) != std::string::npos) {
            bool l = p == 0 || (!IsIdent(s[p - 1]) && s[p - 1] != '.');
            bool r = p + n >= s.size() || !IsIdent(s[p + n]);
            if (l && r) {
                s.replace(p, n, std::string("md3_") + nm + "_");
                p += n + 5;
            } else {
                p += n;
            }
        }
    }
}

// D3D9-era HLSL keeps a for-loop's variable visible after the loop ("for (int i=0;...) {...}
// x = i;"); glslang scopes it to the loop.  Variables that are only declared in for-headers (all
// with the same type) are declared once at the top of the body instead.
static void FixForLoopScope(std::string &s, const std::string &globals)
{
    struct Decl { size_t typePos, typeLen; std::string type; };
    std::map<std::string, std::vector<Decl>> fors;
    size_t p = 0;
    while ((p = s.find("for", p)) != std::string::npos) {
        if ((p > 0 && IsIdent(s[p - 1])) || (p + 3 < s.size() && IsIdent(s[p + 3]))) { p += 3; continue; }
        size_t q = p + 3;
        while (q < s.size() && isspace((unsigned char)s[q])) q++;
        if (q >= s.size() || s[q] != '(') { p += 3; continue; }
        q++;
        size_t ts;
        std::string type = FirstWord(s, q, &ts);
        if (type == "int" || type == "float" || type == "half" || type == "uint") {
            size_t ns;
            std::string name = FirstWord(s, ts + type.size(), &ns);
            // only "for (<type> name = ...;" with a single declarator
            size_t semi = s.find(';', ns);
            int depth = 0;
            bool multi = false;
            for (size_t k = ns; k < semi && k < s.size(); k++) {
                if (s[k] == '(') depth++;
                else if (s[k] == ')') depth--;
                else if (s[k] == ',' && depth == 0) multi = true;
            }
            if (!name.empty() && !multi && semi != std::string::npos) fors[name].push_back({ts, type.size(), type});
        }
        p = q;
    }
    std::vector<std::pair<size_t, size_t>> erase;
    std::string decls;
    for (auto &kv : fors) {
        const std::string &name = kv.first;
        bool same = true;
        for (auto &d : kv.second) if (d.type != kv.second[0].type) same = false;
        if (!same) continue;
        // declared anywhere else?  ("<type> name" outside the for-headers)
        bool elsewhere = false;
        size_t k = 0;
        while ((k = s.find(name, k)) != std::string::npos) {
            bool l = k == 0 || !IsIdent(s[k - 1]);
            bool r = k + name.size() >= s.size() || !IsIdent(s[k + name.size()]);
            if (l && r) {
                size_t b = k;
                while (b > 0 && isspace((unsigned char)s[b - 1])) b--;
                size_t a = b;
                while (a > 0 && IsIdent(s[a - 1])) a--;
                std::string prev = s.substr(a, b - a);
                if (IsValueType(prev)) {
                    bool inFor = false;
                    for (auto &d : kv.second) if (d.typePos == a) inFor = true;
                    if (!inFor) elsewhere = true;
                }
            }
            k += name.size();
        }
        // a global of that name (e.g. "static int n = 1;"): the body's other loops use the global,
        // so the loop keeps its own variable
        if (!elsewhere) {
            size_t g = 0;
            while ((g = globals.find(name, g)) != std::string::npos) {
                bool l = g == 0 || !IsIdent(globals[g - 1]);
                bool r = g + name.size() >= globals.size() || !IsIdent(globals[g + name.size()]);
                if (l && r) { elsewhere = true; break; }
                g += name.size();
            }
        }
        if (elsewhere) continue;
        for (auto &d : kv.second) erase.push_back({d.typePos, d.typeLen});
        decls += kv.second[0].type + " " + name + "; ";
    }
    std::sort(erase.begin(), erase.end(), [](auto &a, auto &b) { return a.first > b.first; });
    for (auto &e : erase) s.erase(e.first, e.second);
    s.insert(0, decls);
}

// "x %= y" on floats (HLSL: fmod) fails in glslang's HLSL front end; "(x = fmod(x, (y)))" works.
static void FixFloatModAssign(std::string &s)
{
    size_t p = 0;
    while ((p = s.find("%=", p)) != std::string::npos) {
        // left side: identifier with optional .swizzle
        size_t e = p;
        while (e > 0 && isspace((unsigned char)s[e - 1])) e--;
        size_t b = e;
        while (b > 0 && (IsIdent(s[b - 1]) || s[b - 1] == '.')) b--;
        if (b == e || !(isalpha((unsigned char)s[b]) || s[b] == '_')) { p += 2; continue; }
        std::string lhs = s.substr(b, e - b);
        // right side: up to ',' ')' ';' at depth 0
        size_t r = p + 2;
        int depth = 0;
        size_t end = r;
        for (; end < s.size(); end++) {
            char c = s[end];
            if (c == '(' || c == '[' || c == '{') depth++;
            else if (c == ')' || c == ']' || c == '}') { if (depth == 0) break; depth--; }
            else if ((c == ',' || c == ';') && depth == 0) break;
        }
        std::string rhs = s.substr(r, end - r);
        std::string rep = "(" + lhs + " = fmod(" + lhs + ", (" + rhs + ")))";
        s.replace(b, end - b, rep);
        p = b + rep.size();
    }
}

// ------------------------------------------------------------------ MilkDrop 3 additions
// Names MilkDrop 3 shaders may use, and what they stand for.  They are #defined only when a shader
// uses them and does not declare a variable of that name itself (MilkDrop 2 presets may).
struct MD3Name { const char *name, *expr; };
static const MD3Name kMD3Names[] = {
    {"mouse", "_c14"},
    {"iTimeDelta", "_c15.x"}, {"iFrame", "int(_c15.y)"}, {"iTime", "_c15.z"}, {"iSampleRate", "_c15.w"},
    {"iDate", "_c16"}, {"iMouse", "_c17"}, {"iResolution", "float3(_c7.xy, 1.0)"},
    {"iChannelTime", "float4(_c15.z, _c15.z, _c15.z, _c15.z)"},
    {"beat_pulse", "_c18.x"}, {"beat_phase", "_c18.y"}, {"beat_bpm", "_c18.z"}, {"beat_conf", "_c18.w"},
    {"beat_count", "_c19.x"}, {"bar_phase", "_c19.y"}, {"onset", "_c19.z"}, {"onset_kick", "_c19.w"},
    {"onset_snare", "_c20.x"}, {"onset_hat", "_c20.y"}, {"voice", "_c20.z"}, {"voice_att", "_c20.w"},
    {"band1", "_c21.x"}, {"band2", "_c21.y"}, {"band3", "_c21.z"}, {"band4", "_c21.w"},
    {"band5", "_c22.x"}, {"band6", "_c22.y"}, {"band7", "_c22.z"}, {"band8", "_c22.w"},
    {"band1_att", "_c23.x"}, {"band2_att", "_c23.y"}, {"band3_att", "_c23.z"}, {"band4_att", "_c23.w"},
    {"band5_att", "_c24.x"}, {"band6_att", "_c24.y"}, {"band7_att", "_c24.z"}, {"band8_att", "_c24.w"},
    {"daw_play", "_c25.x"}, {"daw_bpm", "_c25.y"}, {"daw_pos", "_c25.z"}, {"daw_time", "_c25.w"},
    {"daw_bar", "_c26.x"}, {"daw_sig_num", "_c26.y"}, {"daw_sig_den", "_c26.z"},
    {"webcam_on", "_c27.x"}, {"webcam_new", "_c27.y"}, {"webcam_motion", "_c27.z"}, {"webcam_motion_x", "_c27.w"},
    {"webcam_motion_y", "_c28.x"},
};

static bool IsIdentStart(char c) { return isalpha((unsigned char)c) || c == '_'; }

// whole-word search
static bool HasWord(const std::string &s, const char *w)
{
    size_t n = strlen(w), p = 0;
    while ((p = s.find(w, p)) != std::string::npos) {
        bool l = p == 0 || !IsIdent(s[p - 1]);
        bool r = p + n >= s.size() || !IsIdent(s[p + n]);
        if (l && r) return true;
        p += n;
    }
    return false;
}

// "<type> name" anywhere (a variable or parameter of that name)
static bool DeclaresName(const std::string &s, const std::string &name)
{
    size_t p = 0;
    while ((p = s.find(name, p)) != std::string::npos) {
        bool l = p == 0 || !IsIdent(s[p - 1]);
        bool r = p + name.size() >= s.size() || !IsIdent(s[p + name.size()]);
        if (l && r) {
            size_t b = p;
            while (b > 0 && isspace((unsigned char)s[b - 1])) b--;
            size_t a = b;
            while (a > 0 && IsIdent(s[a - 1])) a--;
            std::string prev = s.substr(a, b - a);
            if (IsValueType(prev) || prev == "sampler" || prev == "sampler2D" || prev == "sampler3D") return true;
        }
        p += name.size();
    }
    return false;
}

static std::string ToNewlines(const char *text)
{
    std::string body;
    for (const char *s = text; s && *s; s++) {
        if (*s == LINEFEED_CONTROL_CHAR) body += '\n';
        else if (*s == '\r') body += '\n';
        else body += *s;
    }
    return body;
}

static size_t MatchParen(const std::string &s, size_t open)
{
    int depth = 0;
    for (size_t i = open; i < s.size(); i++) {
        if (s[i] == '(') depth++;
        else if (s[i] == ')') { if (--depth == 0) return i; }
    }
    return std::string::npos;
}

static std::vector<std::string> SplitArgs(const std::string &s)
{
    std::vector<std::string> out;
    int depth = 0;
    size_t start = 0;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '(' || c == '[' || c == '{') depth++;
        else if (c == ')' || c == ']' || c == '}') depth--;
        else if (c == ',' && depth == 0) { out.push_back(s.substr(start, i - start)); start = i + 1; }
    }
    std::string last = s.substr(start);
    bool blank = true;
    for (char c : last) if (!isspace((unsigned char)c)) blank = false;
    if (!(blank && out.empty())) out.push_back(last);
    return out;
}

static std::string Trim(const std::string &s)
{
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

// sampler name -> texture root ("sampler_fc_bufA" -> "bufA")
static std::string SamplerRootName(const std::string &nm)
{
    std::string r = nm.compare(0, 8, "sampler_") == 0 ? nm.substr(8) : nm;
    if (r.size() > 3 && r[2] == '_') {
        std::string t = {(char)toupper((unsigned char)r[0]), (char)toupper((unsigned char)r[1])};
        if (t == "FW" || t == "WF" || t == "FC" || t == "CF" || t == "PW" || t == "WP" || t == "PC" || t == "CP")
            r = r.substr(3);
    }
    return r;
}

struct GLSLCtx {
    std::map<std::string, std::string> channels;   // iChannel0 -> sampler_fc_bufA
    std::set<std::string> texsizes;                // texsize_<root> the translation needs
};

// "texsize_<root>" for a sampler argument (iChannelN resolved)
static std::string TexsizeFor(const std::string &arg, GLSLCtx &cx)
{
    std::string a = Trim(arg);
    auto it = cx.channels.find(a);
    if (it != cx.channels.end()) a = it->second;
    if (a.compare(0, 8, "sampler_") != 0) return "_c7";
    std::string root = SamplerRootName(a);
    if (root == "main" || root == "md3_main_") return "_c7";
    std::string ts = "texsize_" + root;
    cx.texsizes.insert(ts);
    return ts;
}

// Shadertoy-style GLSL -> MilkDrop HLSL (the manual's "translated for you" list): types, mix,
// fract, mod, atan(y,x), texture / textureLod / texelFetch / textureSize (bottom-left origin),
// dFdx/dFdy, inversesqrt, single-value vector constructors.
static std::string XlateGLSL(const std::string &s, GLSLCtx &cx)
{
    static const std::map<std::string, std::string> simple = {
        {"vec2", "float2"}, {"vec3", "float3"}, {"vec4", "float4"},
        {"ivec2", "int2"}, {"ivec3", "int3"}, {"ivec4", "int4"},
        {"uvec2", "uint2"}, {"uvec3", "uint3"}, {"uvec4", "uint4"},
        {"bvec2", "bool2"}, {"bvec3", "bool3"}, {"bvec4", "bool4"},
        {"mat2", "float2x2"}, {"mat3", "float3x3"}, {"mat4", "float4x4"},
        {"mat2x2", "float2x2"}, {"mat3x3", "float3x3"}, {"mat4x4", "float4x4"},
        {"fract", "frac"}, {"mix", "lerp"}, {"inversesqrt", "rsqrt"}, {"dFdx", "ddx"}, {"dFdy", "ddy"},
        {"iGlobalTime", "iTime"}, {"highp", ""}, {"mediump", ""}, {"lowp", ""},
        // HLSL keywords that are ordinary names in GLSL
        {"point", "_md3_point"}, {"line", "_md3_line"}, {"lineadj", "_md3_lineadj"}, {"triangle", "_md3_triangle"},
        {"triangleadj", "_md3_triangleadj"}, {"sample", "_md3_sample"}, {"linear", "_md3_linear"},
        {"centroid", "_md3_centroid"}, {"nointerpolation", "_md3_nointerpolation"}, {"half", "_md3_half"},
        {"register", "_md3_register"}, {"string", "_md3_string"}, {"vector", "_md3_vector"},
        {"matrix", "_md3_matrix"}, {"technique", "_md3_technique"}, {"pass", "_md3_pass"},
        {"compile", "_md3_compile"}, {"cbuffer", "_md3_cbuffer"}, {"tbuffer", "_md3_tbuffer"},
        {"shared", "_md3_shared"}, {"snorm", "_md3_snorm"}, {"unorm", "_md3_unorm"},
        {"packoffset", "_md3_packoffset"}, {"dword", "_md3_dword"}, {"export", "_md3_export"},
        {"texture1D", "_md3_texture1D"}, {"texture3D", "_md3_texture3D"},
    };
    static const std::set<std::string> calls = {"atan", "mod", "texture", "texture2D", "textureLod", "texelFetch",
                                                "textureSize", "vec2", "vec3", "vec4", "ivec2", "ivec3", "ivec4"};
    std::string o;
    o.reserve(s.size() + s.size() / 8);
    size_t i = 0, n = s.size();
    while (i < n) {
        char c = s[i];
        if (c == '#' ) {
            // drop #version / #extension; translate the rest of other directives (macro bodies)
            size_t e = s.find('\n', i);
            if (e == std::string::npos) e = n;
            std::string line = s.substr(i, e - i);
            std::string kw = FirstWord(line, 1);
            if (kw == "version" || kw == "extension") { i = e; continue; }
        }
        if (isdigit((unsigned char)c) || (c == '.' && i + 1 < n && isdigit((unsigned char)s[i + 1]))) {
            // number literal (keep "1e5", "2.0f" intact)
            size_t e = i;
            while (e < n && (isalnum((unsigned char)s[e]) || s[e] == '.' ||
                             ((s[e] == '+' || s[e] == '-') && e > i && (s[e - 1] == 'e' || s[e - 1] == 'E'))))
                e++;
            o.append(s, i, e - i);
            i = e;
            continue;
        }
        if (IsIdentStart(c) && (i == 0 || (!IsIdent(s[i - 1]) && s[i - 1] != '.'))) {
            size_t e = i;
            while (e < n && IsIdent(s[e])) e++;
            std::string w = s.substr(i, e - i);
            if (calls.count(w)) {
                size_t q = e;
                while (q < n && isspace((unsigned char)s[q])) q++;
                if (q < n && s[q] == '(') {
                    size_t cl = MatchParen(s, q);
                    if (cl != std::string::npos) {
                        std::vector<std::string> a = SplitArgs(s.substr(q + 1, cl - q - 1));
                        for (auto &x : a) x = XlateGLSL(x, cx);
                        std::string r;
                        auto join = [&](size_t from) { std::string j; for (size_t k = from; k < a.size(); k++) { if (k > from) j += ","; j += a[k]; } return j; };
                        if (w == "atan") r = (a.size() == 2 ? "atan2(" : "atan(") + join(0) + ")";
                        else if (w == "mod" && a.size() == 2) r = "_md3_mod(" + a[0] + "," + a[1] + ")";
                        else if ((w == "texture" || w == "texture2D") && a.size() == 2) r = "tex2D(" + a[0] + ", _md3_st(" + a[1] + "))";
                        else if ((w == "texture" || w == "texture2D") && a.size() == 3)
                            r = "tex2Dbias(" + a[0] + ", float4(_md3_st(" + a[1] + "), 0, " + a[2] + "))";
                        else if (w == "textureLod" && a.size() == 3)
                            r = "tex2Dlod(" + a[0] + ", float4(_md3_st(" + a[1] + "), 0, " + a[2] + "))";
                        else if (w == "texelFetch" && a.size() >= 2) {
                            std::string ts = TexsizeFor(a[0], cx);
                            r = "tex2Dlod(" + a[0] + ", float4(_md3_st((float2(" + a[1] + ") + 0.5) * " + ts + ".zw), 0, " +
                                (a.size() > 2 ? a[2] : std::string("0")) + "))";
                        } else if (w == "textureSize" && a.size() >= 1)
                            r = "int2(" + TexsizeFor(a[0], cx) + ".xy)";
                        else if (w[0] == 'v' || w[0] == 'i') {
                            std::string t = simple.at(w);
                            r = (a.size() == 1) ? "((" + t + ")(" + a[0] + "))" : t + "(" + join(0) + ")";
                        } else
                            r = (simple.count(w) ? simple.at(w) : w) + "(" + join(0) + ")";
                        o += r;
                        i = cl + 1;
                        continue;
                    }
                }
            }
            auto it = simple.find(w);
            o += (it != simple.end()) ? it->second : w;
            i = e;
            continue;
        }
        o += c;
        i++;
    }
    return o;
}

static bool LooksGLSL(const std::string &s)
{
    return HasWord(s, "mainImage") || HasWord(s, "vec2") || HasWord(s, "vec3") || HasWord(s, "vec4") ||
           HasWord(s, "fract") || HasWord(s, "textureLod") || HasWord(s, "texelFetch");
}

// md_bass -> bass, md_q1 -> q1, md_get_fft -> get_fft ... (Shadertoy-style passes)
static void StripMdPrefix(std::string &s)
{
    static std::set<std::string> known;
    if (known.empty()) {
        const char *base[] = {"time", "fps", "frame", "progress", "bass", "mid", "treb", "vol", "bass_att", "mid_att",
                              "treb_att", "vol_att", "aspect", "texsize", "rand_frame", "rand_preset", "roam_cos",
                              "roam_sin", "slow_roam_cos", "slow_roam_sin", "get_fft", "get_fft_hz", "get_fft_peak",
                              "get_fft_peak_hz", "get_wave", "get_wave_left", "get_wave_right", "blur1_min",
                              "blur1_max", "blur2_min", "blur2_max", "blur3_min", "blur3_max", "GetMain", "GetPixel",
                              "GetBlur1", "GetBlur2", "GetBlur3", "lum", "rad", "ang", "uv", "uv_orig", "hue_shader",
                              "mip_x", "mip_y", "mip_xy", "mip_avg"};
        for (const char *b : base) known.insert(b);
        for (auto &m : kMD3Names) known.insert(m.name);
        for (int i = 1; i <= 64; i++) known.insert("q" + std::to_string(i));
        for (char c = 'a'; c <= 'p'; c++) known.insert(std::string("_q") + c);
    }
    size_t p = 0;
    while ((p = s.find("md_", p)) != std::string::npos) {
        if (p > 0 && (IsIdent(s[p - 1]) || s[p - 1] == '.')) { p += 3; continue; }
        size_t e = p + 3;
        while (e < s.size() && IsIdent(s[e])) e++;
        std::string rest = s.substr(p + 3, e - p - 3);
        if (known.count(rest) || rest.compare(0, 8, "sampler_") == 0 || rest.compare(0, 8, "texsize_") == 0) {
            s.erase(p, 3);
            p += rest.size();
        } else {
            p = e;
        }
    }
}

// a later duplicate "sampler2D x;" (Common and the pass both declare it) is removed
static void DedupeSamplerDecls(std::string &first, std::string &second)
{
    std::set<std::string> seen;
    for (std::string *str : {&first, &second}) {
        std::string &s = *str;
        size_t p = 0;
        while (p < s.size()) {
            size_t ws;
            std::string w = FirstWord(s, p, &ws);
            if (w.empty()) {
                // skip one character (operators etc.)
                p = (ws < s.size()) ? ws + 1 : s.size();
                continue;
            }
            size_t after = ws + w.size();
            if ((w == "sampler" || w == "sampler2D" || w == "sampler3D") && (ws == 0 || !IsIdent(s[ws - 1]))) {
                size_t ns;
                std::string nm = FirstWord(s, after, &ns);
                size_t semi = s.find(';', ns);
                if (!nm.empty() && semi != std::string::npos && s.find_first_of("{}(", ns) > semi) {
                    if (seen.count(nm)) {
                        for (size_t k = ws; k <= semi; k++) if (s[k] != '\n') s[k] = ' ';
                    } else {
                        seen.insert(nm);
                    }
                    p = semi + 1;
                    continue;
                }
            }
            p = after;
        }
    }
}

// removes a top-level declaration of 'name' ("float4 iChannelResolution[4];") - the engine
// provides that value
static bool RemoveGlobalDecl(std::string &s, const std::string &name)
{
    bool removed = false;
    int depth = 0;
    size_t stmt = 0;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '{') depth++;
        else if (c == '}') { depth--; stmt = i + 1; }
        else if (c == ';' && depth == 0) {
            std::string st = s.substr(stmt, i - stmt);
            size_t ws;
            std::string w = FirstWord(st, 0, &ws);
            if (w == "uniform" || w == "static" || w == "const") w = FirstWord(st, ws + w.size(), &ws);
            if (IsValueType(w)) {
                std::string nm = FirstWord(st, ws + w.size());
                if (nm == name) {
                    for (size_t k = stmt; k <= i; k++) if (s[k] != '\n') s[k] = ' ';
                    removed = true;
                }
            }
            stmt = i + 1;
        } else if (c == '#' && depth == 0) {
            while (i < s.size() && s[i] != '\n') i++;
            stmt = i + 1;
        }
    }
    return removed;
}

bool IsShadertoyText(const char *text)
{
    std::string b = ToNewlines(text);
    StripComments(b);
    return HasWord(b, "mainImage") && b.find("shader_body") == std::string::npos;
}

bool BuildShaderHLSL(const char *presetShaderText, ShaderKind kind, std::string &hlsl, std::string &err,
                     const ShaderBuildOpts *opts)
{
    std::string body = ToNewlines(presetShaderText);
    // MilkDrop 3 effects / colour changes on a Shadertoy-style comp ("//MilkDrop3 <Name> Mode:"
    // followed by one line, see effects.cpp): applied around mainImage()
    std::vector<std::string> fxTop, fxCol;
    if (body.find("shader_body") == std::string::npos && body.find("//MilkDrop3 ") != std::string::npos) {
        size_t p = 0;
        while ((p = body.find("//MilkDrop3 ", p)) != std::string::npos) {
            size_t e1 = body.find('\n', p);
            if (e1 == std::string::npos) break;
            std::string marker = body.substr(p, e1 - p);
            if (marker.size() < 6 || marker.compare(marker.size() - 5, 5, "Mode:") != 0) { p = e1; continue; }
            size_t e2 = body.find('\n', e1 + 1);
            if (e2 == std::string::npos) e2 = body.size();
            std::string fx = Trim(body.substr(e1 + 1, e2 - e1 - 1));
            (fx.compare(0, 2, "uv") == 0 ? fxTop : fxCol).push_back(fx);
            for (size_t k = p; k < e2; k++) if (body[k] != '\n') body[k] = ' ';
            p = e2;
        }
    }
    StripComments(body);
    std::string common;
    if (opts && !opts->common.empty()) {
        common = ToNewlines(opts->common.c_str());
        StripComments(common);
    }
    const bool toy = HasWord(body, "mainImage") && body.find("shader_body") == std::string::npos;
    // the Common code goes to the buffers, the warp and a Shadertoy-style comp (MilkDrop 3 manual:
    // "a comp written with shader_body does not receive the Common code")
    const bool useCommon = !common.empty() && (kind != SK_COMP || toy);
    if (!useCommon) common.clear();

    std::string pre, inner;
    int innerLine = 1;
    if (toy) {
        pre = body;
    } else {
        size_t p = body.find("shader_body");
        if (p == std::string::npos) {
            err = "error parsing shader (no shader_body)";
            return false;
        }
        pre = body.substr(0, p);
        std::string post = body.substr(p + 11);
        size_t lb = post.find('{');
        size_t rb = post.rfind('}');
        if (lb == std::string::npos || rb == std::string::npos || rb < lb) {
            err = "error parsing shader (shader_body has no {...} block)";
            return false;
        }
        inner = post.substr(lb + 1, rb - lb - 1);
        innerLine = 1 + (int)std::count(body.begin(), body.begin() + (p + 11 + lb + 1), '\n');
    }

    // MilkDrop 3: md_ prefixes, Shadertoy-style GLSL
    GLSLCtx cx;
    for (const std::string *t : {&common, &pre}) {
        size_t q = 0;
        while ((q = t->find("#define", q)) != std::string::npos) {
            size_t ns;
            std::string nm = FirstWord(*t, q + 7, &ns);
            if (nm.compare(0, 8, "iChannel") == 0 && nm.size() == 9) {
                std::string val = FirstWord(*t, ns + nm.size());
                if (!val.empty()) cx.channels[nm] = val;
            }
            q += 7;
        }
    }
    StripMdPrefix(common);
    StripMdPrefix(pre);
    StripMdPrefix(inner);
    if (!common.empty() && LooksGLSL(common)) common = XlateGLSL(common, cx);
    if (toy || LooksGLSL(pre)) pre = XlateGLSL(pre, cx);
    if (!inner.empty() && LooksGLSL(inner)) inner = XlateGLSL(inner, cx);
    DedupeSamplerDecls(common, pre);
    // MilkDrop 3 fills iChannelResolution; presets may declare it as a constant
    bool chanResDecl = RemoveGlobalDecl(common, "iChannelResolution");
    chanResDecl = RemoveGlobalDecl(pre, "iChannelResolution") || chanResDecl;

    std::string whole = common + "\n" + pre + "\n" + inner;
    if (!common.empty()) common = FixGlobals(common, whole);
    pre = FixGlobals(pre, whole);
    for (std::string *t : {&common, &pre, &inner}) {
        FixUnaryMinus(*t);
        FixVec1Types(*t);
        FixFlatArrayInitializers(*t);
        FixReservedNames(*t);
        FixFloatModAssign(*t);
    }
    FixForLoopScope(inner, common + "\n" + pre);
    whole = common + "\n" + pre + "\n" + inner;

    // automatic declarations: MilkDrop 3 names, buffer / audio / webcam samplers and their sizes
    std::ostringstream decl;
    for (auto &m : kMD3Names)
        if (HasWord(whole, m.name) && !DeclaresName(whole, m.name))
            decl << "#define " << m.name << " " << m.expr << "\n";
    for (int i = 33; i <= 64; i++) {
        std::string q = "q" + std::to_string(i);
        if (HasWord(whole, q.c_str()) && !DeclaresName(whole, q)) {
            int k = i - 1;
            decl << "#define " << q << " _q" << (char)('a' + k / 4) << "." << "xyzw"[k % 4] << "\n";
        }
    }
    bool needFft = false, needWave = false;
    static const char *fftFns[] = {"get_fft", "get_fft_hz", "get_fft_peak", "get_fft_peak_hz"};
    static const char *waveFns[] = {"get_wave", "get_wave_left", "get_wave_right"};
    bool defFft = false, defWave = false;
    for (const char *f : fftFns) if (HasWord(whole, f)) { needFft = true; if (DeclaresName(whole, f)) defFft = true; }
    for (const char *f : waveFns) if (HasWord(whole, f)) { needWave = true; if (DeclaresName(whole, f)) defWave = true; }
    std::set<std::string> declared;
    {
        // samplers declared by the preset (after FixGlobals: sampler2D / sampler3D)
        for (const std::string *t : {&common, &pre}) {
            size_t q = 0;
            while ((q = t->find("sampler", q)) != std::string::npos) {
                if (q > 0 && IsIdent((*t)[q - 1])) { q += 7; continue; }
                size_t ws;
                std::string w = FirstWord(*t, q, &ws);
                if (w == "sampler2D" || w == "sampler3D" || w == "sampler") {
                    std::string nm = FirstWord(*t, ws + w.size());
                    if (!nm.empty()) declared.insert(nm);
                }
                q += 7;
            }
        }
    }
    std::set<std::string> autoSamplers;
    {
        size_t q = 0;
        while ((q = whole.find("sampler_", q)) != std::string::npos) {
            if (q > 0 && IsIdent(whole[q - 1])) { q += 8; continue; }
            size_t e = q;
            while (e < whole.size() && IsIdent(whole[e])) e++;
            std::string nm = whole.substr(q, e - q);
            std::string root = SamplerRootName(nm);
            if ((root == "bufA" || root == "bufB" || root == "bufC" || root == "bufD" || root == "fft" ||
                 root == "wave" || root == "webcam") && !declared.count(nm))
                autoSamplers.insert(nm);
            q = e;
        }
    }
    if (needFft && !defFft && !declared.count("sampler_fft")) autoSamplers.insert("sampler_fft");
    if (needWave && !defWave && !declared.count("sampler_wave")) autoSamplers.insert("sampler_wave");
    for (const std::string &nm : autoSamplers) decl << "sampler2D " << nm << ";\n";
    // iChannelResolution
    std::string chanInit;
    if (HasWord(whole, "iChannelResolution") && (chanResDecl || !DeclaresName(whole, "iChannelResolution"))) {
        // channel N = the sampler of "#define iChannelN ...", else buffer A..D
        decl << "static float4 iChannelResolution[4];\n";
        for (int c = 0; c < 4; c++) {
            std::string ch = "iChannel" + std::to_string(c);
            std::string ts = TexsizeFor(cx.channels.count(ch) ? ch : std::string("sampler_buf") + (char)('A' + c), cx);
            chanInit += "    iChannelResolution[" + std::to_string(c) + "] = float4(" + ts + ".xy, 1.0, 0.0);\n";
        }
    }
    {
        // texsize_<buffer/audio/webcam> constants used by the preset or the translation
        std::set<std::string> ts = cx.texsizes;
        size_t q = 0;
        while ((q = whole.find("texsize_", q)) != std::string::npos) {
            if (q > 0 && IsIdent(whole[q - 1])) { q += 8; continue; }
            size_t e = q;
            while (e < whole.size() && IsIdent(whole[e])) e++;
            ts.insert(whole.substr(q, e - q));
            q = e;
        }
        static const char *inc[] = {"texsize_noise_lq", "texsize_noise_lq_lite", "texsize_noise_mq", "texsize_noise_hq",
                                    "texsize_noisevol_lq", "texsize_noisevol_hq"};
        for (const char *i2 : inc) ts.erase(i2);
        for (const std::string &t : ts) {
            std::string root = t.substr(8);
            bool special = root == "bufA" || root == "bufB" || root == "bufC" || root == "bufD" || root == "fft" ||
                           root == "wave" || root == "webcam";
            // other texsize_ names are declared by the preset itself (MilkDrop 2 rule); the
            // translation's own ones are declared when missing
            if ((special || cx.texsizes.count(t)) && !DeclaresName(whole, t))
                decl << "float4 " << t << ";\n";
        }
    }
    if (needFft && !defFft)
        decl << "float get_fft(float p) { return tex2Dlod(sampler_fft, float4(saturate(p), 0.25, 0, 0)).x; }\n"
                "float get_fft_hz(float f) { return get_fft(f / 22050.0); }\n"
                "float get_fft_peak(float p) { return tex2Dlod(sampler_fft, float4(saturate(p), 0.75, 0, 0)).x; }\n"
                "float get_fft_peak_hz(float f) { return get_fft_peak(f / 22050.0); }\n";
    if (needWave && !defWave)
        decl << "float get_wave_left(float p) { return tex2Dlod(sampler_wave, float4(saturate(p), 0.25, 0, 0)).x; }\n"
                "float get_wave_right(float p) { return tex2Dlod(sampler_wave, float4(saturate(p), 0.75, 0, 0)).x; }\n"
                "float get_wave(float p) { return 0.5 * (get_wave_left(p) + get_wave_right(p)); }\n";

    // the include's names that the preset declares itself (e.g. "float time" in a Shadertoy port)
    static const char *incNames[] = {"time", "fps", "frame", "progress", "bass", "mid", "treb", "vol", "bass_att",
                                     "mid_att", "treb_att", "vol_att", "aspect", "texsize", "roam_cos", "roam_sin",
                                     "slow_roam_cos", "slow_roam_sin", "mip_x", "mip_y", "mip_xy", "mip_avg",
                                     "blur1_min", "blur1_max", "blur2_min", "blur2_max", "blur3_min", "blur3_max"};
    // (only for Shadertoy-style code: MilkDrop 2 presets may use these names as parameters and
    // still mean MilkDrop's values elsewhere)
    const bool glslish = toy || LooksGLSL(common) || LooksGLSL(pre);
    for (const char *nm : incNames)
        if (glslish && DeclaresName(whole, nm)) decl << "#undef " << nm << "\n";
    for (int i = 1; i <= 32; i++) {
        std::string q = "q" + std::to_string(i);
        if (glslish && DeclaresName(whole, q)) decl << "#undef " << q << "\n";
    }
    // buffers write ret_a (alpha); warp / comp only if they declare nothing of that name
    const bool needRetA = (kind == SK_BUF || toy) && !DeclaresName(whole, "ret_a");

    std::ostringstream o;
    o << kInclude << decl.str();
    // source string numbers for error messages: 1 = Common, 2 = this shader, 3 = the wrapper
    if (!common.empty()) o << "#line 1 1\n" << common << "\n";
    o << "#line 1 2\n" << pre << "\n";
    o << "#line 1 3\n";
    // uv / rad / ang ... only inside the pixel shader body (Common functions may use these names)
    if (!toy) o << (kind == SK_WARP ? kWarpDefines : kCompDefines);
    o << "void PS( " << (kind == SK_WARP ? kWarpParams : kCompParams) << " )\n{\n";
    o << kFirstLine << "\n" << chanInit;
    if (needRetA) o << "    float ret_a = 1;\n";
    if (toy) {
        o << "    float2 uv = _uv.xy; float rad = _rad_ang.x; float ang = _rad_ang.y;\n";
        for (auto &fx : fxTop) o << "    " << fx << "\n";
        o << "    float4 _md3_fc = float4(0, 0, 0, 1);\n"
             "    mainImage(_md3_fc, float2(uv.x, 1.0 - uv.y) * _c7.xy);\n"
             "    ret = _md3_fc.xyz; ret_a = _md3_fc.w;\n";
        for (auto &fx : fxCol) o << "    " << fx << "\n";
    } else {
        o << "#line " << innerLine << " 2\n" << inner << "\n#line 900 3\n";
    }
    o << (kind == SK_BUF ? (needRetA || DeclaresName(whole, "ret_a") ? kLastLineBuf : "    _return_value = float4(ret.xyz, 1);")
                         : kLastLine) << "\n}\n";
    hlsl = o.str();
    return true;
}

std::string FormatShaderError(const std::string &log, const std::string &label)
{
    // glslang: "ERROR: <string>:<line>: message"
    size_t p = log.find("ERROR: ");
    if (p == std::string::npos) {
        std::string e = log;
        size_t nl = e.find('\n');
        return nl == std::string::npos ? e : e.substr(0, nl);
    }
    std::string e = log.substr(p + 7);
    size_t nl = e.find('\n');
    if (nl != std::string::npos) e = e.substr(0, nl);
    int src = -1, line = 0;
    int consumed = 0;
    if (sscanf(e.c_str(), "%d:%d:%n", &src, &line, &consumed) == 2 && consumed > 0) {
        std::string msg = Trim(e.substr(consumed));
        if (src == 2) return label + "(" + std::to_string(line) + "): " + msg;
        if (src == 1) return "common(" + std::to_string(line) + "): " + msg;
        return label + ": " + msg;
    }
    return "ERROR: " + e;
}

// ------------------------------------------------------------------ cache
static std::mutex g_cacheMutex;
static std::string g_cacheDir;
static const size_t kCacheMaxFiles = 6000;
static const size_t kCacheMaxBytes = 96u * 1024u * 1024u;

static void MkDirs(const std::string &path)
{
    std::string cur;
    for (size_t i = 0; i < path.size(); i++) {
        cur += path[i];
        if (path[i] == '/' && cur.size() > 1)
            mkdir(cur.c_str(), 0755);
    }
    mkdir(path.c_str(), 0755);
}

std::string DefaultShaderCacheDir()
{
    const char *x = getenv("XDG_CACHE_HOME");
    std::string base;
    if (x && *x) base = x;
    else {
        const char *h = getenv("HOME");
        if (!h || !*h) return "";
        base = std::string(h) + "/.cache";
    }
    return base + "/wavedeck/md3/shaders";
}

static void PruneCache(const std::string &dir)
{
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    struct Ent { std::string path; time_t t; off_t sz; };
    std::vector<Ent> ents;
    size_t total = 0;
    while (dirent *e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::string pth = dir + "/" + e->d_name;
        struct stat st;
        if (stat(pth.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
            ents.push_back({pth, st.st_mtime, st.st_size});
            total += st.st_size;
        }
    }
    closedir(d);
    if (ents.size() <= kCacheMaxFiles && total <= kCacheMaxBytes)
        return;
    std::sort(ents.begin(), ents.end(), [](const Ent &a, const Ent &b) { return a.t < b.t; });
    size_t count = ents.size();
    for (auto &e : ents) {
        if (count <= kCacheMaxFiles * 3 / 4 && total <= kCacheMaxBytes * 3 / 4)
            break;
        unlink(e.path.c_str());
        count--;
        total -= e.sz;
    }
}

void SetShaderCacheDir(const std::string &dir)
{
    std::lock_guard<std::mutex> lk(g_cacheMutex);
    g_cacheDir = dir;
    if (!dir.empty()) {
        MkDirs(dir);
        PruneCache(dir);
    }
}

static uint64_t Fnv1a(const std::string &s, uint64_t h = 1469598103934665603ull)
{
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

static std::string CachePath(const std::string &hlsl)
{
    if (g_cacheDir.empty()) return "";
    uint64_t h1 = Fnv1a(hlsl, Fnv1a(kTranslatorVersion));
    uint64_t h2 = Fnv1a(hlsl, 0x9e3779b97f4a7c15ull);
    char name[64];
    snprintf(name, sizeof(name), "%016llx%08llx.md3s", (unsigned long long)h1, (unsigned long long)(h2 & 0xffffffffull));
    return g_cacheDir + "/" + name;
}

static std::string Serialize(const TranslatedShader &t)
{
    std::ostringstream f;
    f << kTranslatorVersion << "\n";
    f << "N " << t.numVec4 << "\n";
    for (auto &u : t.uniforms) f << "U " << u.name << " " << u.vec4Index << " " << u.vec4Count << "\n";
    for (auto &sm : t.samplers) f << "S " << sm.name << " " << sm.dim << "\n";
    f << "GLSL\n" << t.glsl;
    return f.str();
}

static bool Deserialize(const std::string &data, TranslatedShader &out)
{
    std::istringstream f(data);
    std::string line;
    if (!std::getline(f, line) || line != kTranslatorVersion) return false;
    TranslatedShader t;
    while (std::getline(f, line)) {
        if (line == "GLSL") break;
        std::istringstream ls(line);
        std::string tag;
        ls >> tag;
        if (tag == "N") ls >> t.numVec4;
        else if (tag == "U") { ShaderUniform u; ls >> u.name >> u.vec4Index >> u.vec4Count; t.uniforms.push_back(u); }
        else if (tag == "S") { ShaderSampler s; ls >> s.name >> s.dim; t.samplers.push_back(s); }
        else return false;
    }
    std::stringstream rest;
    rest << f.rdbuf();
    t.glsl = rest.str();
    if (t.glsl.empty()) return false;
    t.ok = true;
    out = std::move(t);
    return true;
}

static bool LoadCached(const std::string &path, TranslatedShader &out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    if (!Deserialize(ss.str(), out)) return false;
    out.fromCache = true;
    utime(path.c_str(), nullptr);   // LRU
    return true;
}

static void StoreCached(const std::string &path, const TranslatedShader &t)
{
    std::string tmp = path + ".tmp" + std::to_string(getpid());
    {
        std::ofstream f(tmp, std::ios::binary);
        if (!f) return;
        f << Serialize(t);
    }
    rename(tmp.c_str(), path.c_str());
}

// ------------------------------------------------------------------ glslang + SPIRV-Cross
static std::once_flag g_glslangOnce;

static bool HlslToSpirv(const std::string &hlsl, std::vector<uint32_t> &spv, std::string &err)
{
    std::call_once(g_glslangOnce, [] { glslang::InitializeProcess(); });
    glslang::TShader sh(EShLangFragment);
    const char *src = hlsl.c_str();
    sh.setStrings(&src, 1);
    sh.setEntryPoint("PS");
    sh.setSourceEntryPoint("PS");
    sh.setEnvInput(glslang::EShSourceHlsl, EShLangFragment, glslang::EShClientVulkan, 100);
    sh.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
    sh.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
    sh.setAutoMapLocations(true);
    sh.setAutoMapBindings(true);
    EShMessages msgs = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules | EShMsgReadHlsl |
                                     EShMsgHlslOffsets | EShMsgHlslDX9Compatible);
    if (!sh.parse(GetDefaultResources(), 100, false, msgs)) {
        err = sh.getInfoLog();
        return false;
    }
    glslang::TProgram prog;
    prog.addShader(&sh);
    if (!prog.link(msgs) || !prog.mapIO()) {
        err = prog.getInfoLog();
        return false;
    }
    glslang::SpvOptions opt;
    opt.disableOptimizer = true;
    opt.validate = false;
    spv::SpvBuildLogger logger;
    glslang::GlslangToSpv(*prog.getIntermediate(EShLangFragment), spv, &logger, &opt);
    if (spv.empty()) {
        err = "SPIR-V generation failed: " + logger.getAllMessages();
        return false;
    }
    return true;
}

static bool SpirvToGlsl(std::vector<uint32_t> &&spv, TranslatedShader &out)
{
    try {
        spirv_cross::CompilerGLSL c(std::move(spv));
        spirv_cross::ShaderResources res = c.get_shader_resources();
        auto active = c.get_active_interface_variables();

        // separate texture + sampler objects (if any) become combined samplers named after the sampler
        c.build_combined_image_samplers();
        for (auto &cis : c.get_combined_image_samplers()) {
            std::string nm = c.get_name(cis.sampler_id);
            if (nm.empty()) nm = c.get_name(cis.image_id);
            c.set_name(cis.combined_id, nm);
        }

        // the global constant buffer -> one flat vec4 array
        for (auto &ub : res.uniform_buffers) {
            const spirv_cross::SPIRType &type = c.get_type(ub.base_type_id);
            size_t nm = type.member_types.size();
            size_t total = 0;
            for (size_t i = 0; i < nm; i++) {
                const spirv_cross::SPIRType &mt = c.get_type(type.member_types[i]);
                if (mt.basetype != spirv_cross::SPIRType::Float || mt.vecsize != 4 || mt.columns != 1) {
                    out.error = "unsupported shader constant '" + c.get_member_name(ub.base_type_id, (uint32_t)i) + "'";
                    return false;
                }
                uint32_t off = c.type_struct_member_offset(type, (uint32_t)i);
                int count = 1;
                if (!mt.array.empty()) {
                    count = 1;
                    for (auto a : mt.array) count *= (int)a;
                }
                ShaderUniform u;
                u.name = c.get_member_name(ub.base_type_id, (uint32_t)i);
                u.vec4Index = (int)(off / 16);
                u.vec4Count = count;
                out.uniforms.push_back(u);
                total = std::max(total, (size_t)(u.vec4Index + u.vec4Count));
            }
            out.numVec4 = (int)total;
            c.set_name(ub.id, "md3_G");
            c.set_name(ub.base_type_id, "md3_G");   // (a flattened block is named after its type)
            c.unset_decoration(ub.id, spv::DecorationBinding);
            c.unset_decoration(ub.id, spv::DecorationDescriptorSet);
            c.flatten_buffer_block(ub.id);
        }

        auto addSampler = [&](spirv_cross::VariableID id, spirv_cross::TypeID tid) {
            c.unset_decoration(id, spv::DecorationBinding);
            c.unset_decoration(id, spv::DecorationDescriptorSet);
            const spirv_cross::SPIRType &t = c.get_type(tid);
            ShaderSampler s;
            s.name = c.get_name(id);
            s.dim = (t.image.dim == spv::Dim3D) ? 3 : 2;
            out.samplers.push_back(s);
        };
        // (re-query: combined samplers were added)
        spirv_cross::ShaderResources res2 = c.get_shader_resources(active);
        for (auto &si : res2.sampled_images)
            addSampler(si.id, si.type_id);
        for (auto &cis : c.get_combined_image_samplers()) {
            const spirv_cross::SPIRType &it = c.get_type(c.get_type_from_variable(cis.image_id).self);
            c.unset_decoration(cis.combined_id, spv::DecorationBinding);
            c.unset_decoration(cis.combined_id, spv::DecorationDescriptorSet);
            ShaderSampler s;
            s.name = c.get_name(cis.combined_id);
            s.dim = (it.image.dim == spv::Dim3D) ? 3 : 2;
            out.samplers.push_back(s);
        }

        // stage inputs: renamed by location so that our vertex shader links by name
        static const char *inNames[] = {"md3_vDiffuse", "md3_vUV", "md3_vRadAng"};
        for (auto &in : res.stage_inputs) {
            uint32_t loc = c.get_decoration(in.id, spv::DecorationLocation);
            if (loc < 3) c.set_name(in.id, inNames[loc]);
            c.unset_decoration(in.id, spv::DecorationLocation);
        }
        for (auto &o : res.stage_outputs) {
            c.set_name(o.id, "md3_FragColor");
            c.unset_decoration(o.id, spv::DecorationLocation);
        }

        spirv_cross::CompilerGLSL::Options opts;
        opts.version = 330;
        opts.es = false;
        opts.enable_420pack_extension = false;
        opts.vulkan_semantics = false;
        c.set_common_options(opts);
        out.glsl = c.compile();
        out.ok = true;
        return true;
    } catch (const std::exception &e) {
        out.error = std::string("SPIRV-Cross: ") + e.what();
        return false;
    }
}

static bool TranslateInProcess(const std::string &hlsl, TranslatedShader &out)
{
    std::vector<uint32_t> spv;
    std::string err;
    if (!HlslToSpirv(hlsl, spv, err)) {
        out.error = err;
        return false;
    }
    return SpirvToGlsl(std::move(spv), out);
}

static bool g_isolate = true;
void SetTranslatorIsolation(bool on) { g_isolate = on; }

// glslang can crash (or loop) on unusual input.  The player must survive that, so translations
// run in a helper process: forked once (pure computation, no GL), it answers requests over a
// socket.  A crash or a timeout only fails that shader; the helper is restarted when needed.
static std::mutex g_helperMutex;
static pid_t g_helperPid = -1;
static int g_helperFd = -1;

static bool SendAll(int fd, const void *data, size_t len)
{
    const char *p = (const char *)data;
    while (len > 0) {
        ssize_t w = send(fd, p, len, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return false;
        p += w;
        len -= (size_t)w;
    }
    return true;
}

static bool RecvAll(int fd, void *data, size_t len, int timeoutMs)
{
    char *p = (char *)data;
    auto t0 = std::chrono::steady_clock::now();
    while (len > 0) {
        if (timeoutMs >= 0) {
            int left = timeoutMs - (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            if (left <= 0) return false;
            struct pollfd pfd = {fd, POLLIN, 0};
            int r = poll(&pfd, 1, left);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) return false;
        }
        ssize_t n = recv(fd, p, len, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        len -= (size_t)n;
    }
    return true;
}

static void HelperMain(int fd)
{
    while (true) {
        uint32_t len = 0;
        if (!RecvAll(fd, &len, 4, -1)) _exit(0);
        std::string req(len, '\0');
        if (len && !RecvAll(fd, &req[0], len, -1)) _exit(0);
        TranslatedShader t;
        std::string msg = TranslateInProcess(req, t) ? "O" + Serialize(t) : "E" + t.error;
        uint32_t n = (uint32_t)msg.size();
        if (!SendAll(fd, &n, 4) || !SendAll(fd, msg.data(), msg.size())) _exit(0);
    }
}

static void StopHelper()
{
    if (g_helperPid > 0) {
        kill(g_helperPid, SIGKILL);
        while (waitpid(g_helperPid, nullptr, 0) < 0 && errno == EINTR) {}
    }
    if (g_helperFd >= 0) close(g_helperFd);
    g_helperPid = -1;
    g_helperFd = -1;
}

static bool StartHelper()
{
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0)
        return false;
    pid_t pid = fork();
    if (pid < 0) {
        close(sv[0]);
        close(sv[1]);
        return false;
    }
    if (pid == 0) {
        close(sv[0]);
        HelperMain(sv[1]);
        _exit(0);
    }
    close(sv[1]);
    g_helperPid = pid;
    g_helperFd = sv[0];
    return true;
}

static bool TranslateIsolated(const std::string &hlsl, TranslatedShader &out)
{
    std::lock_guard<std::mutex> lk(g_helperMutex);
    if (g_helperPid < 0 && !StartHelper())
        return TranslateInProcess(hlsl, out);
    uint32_t len = (uint32_t)hlsl.size();
    uint32_t n = 0;
    bool sent = SendAll(g_helperFd, &len, 4) && SendAll(g_helperFd, hlsl.data(), hlsl.size());
    if (!sent) {
        // the helper went away since the last request: restart once
        StopHelper();
        if (!StartHelper()) return TranslateInProcess(hlsl, out);
        sent = SendAll(g_helperFd, &len, 4) && SendAll(g_helperFd, hlsl.data(), hlsl.size());
    }
    std::string data;
    bool ok = sent && RecvAll(g_helperFd, &n, 4, 10000) && n < (64u << 20);
    if (ok) {
        data.resize(n);
        ok = n == 0 || RecvAll(g_helperFd, &data[0], n, 10000);
    }
    if (!ok) {
        int status = 0;
        bool dead = g_helperPid > 0 && waitpid(g_helperPid, &status, WNOHANG) == g_helperPid;
        if (dead) g_helperPid = -1;
        out.error = (dead && WIFSIGNALED(status)) ? "shader translator crashed (signal " + std::to_string(WTERMSIG(status)) + ")"
                                                  : "shader translator timed out or failed";
        StopHelper();
        return false;
    }
    if (data.empty()) {
        out.error = "shader translator failed";
        return false;
    }
    if (data[0] == 'E') {
        out.error = data.substr(1);
        return false;
    }
    if (!Deserialize(data.substr(1), out)) {
        out.error = "shader translator returned garbage";
        return false;
    }
    return true;
}

bool TranslateShader(const std::string &hlsl, TranslatedShader &out)
{
    out = TranslatedShader();
    std::string cpath;
    {
        std::lock_guard<std::mutex> lk(g_cacheMutex);
        cpath = CachePath(hlsl);
    }
    if (!cpath.empty() && LoadCached(cpath, out))
        return true;
    bool ok = g_isolate ? TranslateIsolated(hlsl, out) : TranslateInProcess(hlsl, out);
    if (!ok)
        return false;
    if (!cpath.empty())
        StoreCached(cpath, out);
    return true;
}

} // namespace md3
