/*
  Wavedeck MilkDrop 3 engine - preset state.

  Ported to Linux / C++17 from vis_milk2/state.h of the MilkDrop 3 sources.
  Original code: Copyright 2005-2013 Nullsoft, Inc.; MilkDrop 3 changes Copyright 2018 Maxim Volskiy
  and individual contributors. BSD 3-clause licence (see LICENSE in this directory).
  Changes for Wavedeck: presets are parsed from memory instead of Win32 INI calls; ns-eel2 VMs are
  re-created instead of NSEEL_VM_resetvars(); wide strings became UTF-8 std::string.
*/
#pragma once

#include <string>
#include <vector>
#include "ns-eel.h"

// Iteration budgets for one code execution: every loop()/while() iteration uses one, and when the
// budget is spent the running loops stop (see NSEEL_loop_budget in third_party/WDL/eel2/ns-eel.h).
// Each single loop keeps MilkDrop's own 1,048,576-iteration cap; the budget stops runaway *nested*
// loops (some presets nest while()s that would otherwise run for hours).
#define MD3_BUDGET_FRAME  (16LL << 20)   // per-frame / init code (once per frame)
#define MD3_BUDGET_OBJECT (2LL << 20)    // custom wave / shape code (up to 4 x 1024 instances)
#define MD3_BUDGET_POINT  (1LL << 16)    // per-vertex / per-point code (~2000 runs per frame)
static inline void md3_eel_exec(NSEEL_CODEHANDLE h, long long budget)
{
    NSEEL_loop_budget = budget;
    NSEEL_code_execute(h);
}

#define LINEFEED_CONTROL_CHAR 1
// MilkDrop 3.40: 16 custom waves and 16 custom shapes, q1..q64, t1..t16 (MilkDrop 2: 4, 4, 32, 8)
#define MAX_CUSTOM_WAVES  16
#define MAX_CUSTOM_SHAPES 16
#define NUM_Q_VAR 64
#define NUM_T_VAR 16
#define NUM_BUFFERS 4      // .milk3 buffers A..D
// read-only values shared by every equation context (beat / bands / voice / DAW / mouse / webcam),
// see kExtraVarNames in state.cpp
#define NUM_EXTRA_VARS 43
#define MAX_BIGSTRING_LEN 32768

// flags for CState::RecompileExpressions():
#define RECOMPILE_PRESET_CODE  1
#define RECOMPILE_WAVE_CODE    2
#define RECOMPILE_SHAPE_CODE   4

#define STATE_GENERAL 1  // and postproc (old presets) or blur, etc. (new presets)
#define STATE_MOTION  2  // and equations
#define STATE_WAVE    4  // waves, shapes, motion vectors
#define STATE_WARP    8
#define STATE_COMP   16
#define STATE_ALL   (32-1)

namespace md3 {

class Engine;
class PresetText;

extern const char *const kExtraVarNames[NUM_EXTRA_VARS];
// registers kExtraVarNames in a VM; out[] receives the variable pointers
void RegisterExtraVars(NSEEL_VMCTX vm, double **out);

// one sprite stored in a preset ([SPRITEn_BEGIN] ... [SPRITEn_END], MilkDrop 3)
struct SpriteDef {
    std::string name;          // image path, relative to the preset's folder tree (e.g. sprites\logo.png)
    unsigned colorkey = 0;     // 0xRRGGBB, for blend mode 4
    int layer = 4;             // 0..4 = layers 1..5 of the manual (0 deepest, 4 on top)
    int blend = 0;             // 0..10: blend, decal, additive, srccolor, colorkey, multiplicative,
                               //        subtractive, invert, cut-off, darken, vivid
    float alpha = 1;
    int burn = 1;
    float x = 0, y = 0;        // offset from the centre
    float sx = 0, sy = 0;      // size change (scale = 1 + s/2)
    float rot = 0;             // 0 = still, 1 = turns right, 2 = turns left
    float speed = 0;           // turning speed
    float repx = 1, repy = 1;
    std::string init, code;    // eel code, one statement line per '\n'
};

class CBlendableFloat
{
public:
    CBlendableFloat() : val(0), m_bBlending(false), m_fBlendStartTime(0), m_fBlendDuration(0), m_fBlendFrom(0) {}
    float operator = (float f) { val = f; m_bBlending = false; return val; }
    float operator *= (float f) { val *= f; m_bBlending = false; return val; }
    float operator /= (float f) { val /= f; m_bBlending = false; return val; }
    float operator -= (float f) { val -= f; m_bBlending = false; return val; }
    float operator += (float f) { val += f; m_bBlending = false; return val; }
    float eval(float fTime);	// if fTime < 0, it will return unblended 'val'.
    void  StartBlendFrom(CBlendableFloat *f_from, float fAnimTime, float fDuration);
protected:
    float val;
    bool  m_bBlending;
    float m_fBlendStartTime;
    float m_fBlendDuration;
    float m_fBlendFrom;
};

class CShape
{
public:
    void Import(PresetText &f, int i, bool code = true);

    int   enabled, sides, additive, thickOutline, textured, instances;
    float x, y, rad, ang;
    float r, g, b, a;
    float r2, g2, b2, a2;
    float border_r, border_g, border_b, border_a;
    float tex_ang, tex_zoom;
    int   target;                // MilkDrop 3 "draw into": 0 normal, 1..4 buffer A..D, 5 comp, 6 top

    char  m_szInit[MAX_BIGSTRING_LEN];
    char  m_szPerFrame[MAX_BIGSTRING_LEN];
    NSEEL_CODEHANDLE m_pf_codehandle = nullptr;

    NSEEL_VMCTX m_pf_eel = nullptr;
    double *var_pf_time, *var_pf_fps, *var_pf_frame, *var_pf_progress;
    double *var_pf_q[NUM_Q_VAR];
    double *var_pf_t[NUM_T_VAR];
    double *var_pf_bass, *var_pf_mid, *var_pf_treb, *var_pf_bass_att, *var_pf_mid_att, *var_pf_treb_att;
    double *var_pf_r, *var_pf_g, *var_pf_b, *var_pf_a;
    double *var_pf_r2, *var_pf_g2, *var_pf_b2, *var_pf_a2;
    double *var_pf_border_r, *var_pf_border_g, *var_pf_border_b, *var_pf_border_a;
    double *var_pf_x, *var_pf_y, *var_pf_rad, *var_pf_ang;
    double *var_pf_sides, *var_pf_textured, *var_pf_additive, *var_pf_thick, *var_pf_instances, *var_pf_instance;
    double *var_pf_tex_zoom, *var_pf_tex_ang;
    double *var_pf_z, *var_pf_ang_x, *var_pf_ang_y;      // MilkDrop 3: 3D
    double *var_pf_extra[NUM_EXTRA_VARS];

    double t_values_after_init_code[NUM_T_VAR];
};

class CWave
{
public:
    void Import(PresetText &f, int i, bool code = true);

    int   enabled, samples, sep;
    float scaling, smoothing;
    float x, y, r, g, b, a;
    int   bSpectrum, bUseDots, bDrawThick, bAdditive;
    float thickness;             // MilkDrop 3: smooth line thickness in pixels (0 = classic line)
    int   target;                // MilkDrop 3 "draw into" (see CShape::target)

    char  m_szInit[MAX_BIGSTRING_LEN];
    char  m_szPerFrame[MAX_BIGSTRING_LEN];
    char  m_szPerPoint[MAX_BIGSTRING_LEN];
    NSEEL_CODEHANDLE m_pf_codehandle = nullptr;
    NSEEL_CODEHANDLE m_pp_codehandle = nullptr;

    NSEEL_VMCTX m_pf_eel = nullptr;
    double *var_pf_time, *var_pf_fps, *var_pf_frame, *var_pf_progress;
    double *var_pf_q[NUM_Q_VAR];
    double *var_pf_t[NUM_T_VAR];
    double *var_pf_bass, *var_pf_mid, *var_pf_treb, *var_pf_bass_att, *var_pf_mid_att, *var_pf_treb_att;
    double *var_pf_r, *var_pf_g, *var_pf_b, *var_pf_a;
    double *var_pf_samples, *var_pf_thickness;
    double *var_pf_extra[NUM_EXTRA_VARS];

    NSEEL_VMCTX m_pp_eel = nullptr;
    double *var_pp_time, *var_pp_fps, *var_pp_frame, *var_pp_progress;
    double *var_pp_q[NUM_Q_VAR];
    double *var_pp_t[NUM_T_VAR];
    double *var_pp_bass, *var_pp_mid, *var_pp_treb, *var_pp_bass_att, *var_pp_mid_att, *var_pp_treb_att;
    double *var_pp_sample, *var_pp_value1, *var_pp_value2;
    double *var_pp_x, *var_pp_y, *var_pp_r, *var_pp_g, *var_pp_b, *var_pp_a;
    double *var_pp_z, *var_pp_thickness;
    double *var_pp_extra[NUM_EXTRA_VARS];

    double t_values_after_init_code[NUM_T_VAR];
};

class CState
{
public:
    explicit CState(Engine *engine);
    ~CState();
    CState(const CState &) = delete;
    CState &operator=(const CState &) = delete;

    void Default(unsigned ApplyFlags = STATE_ALL);
    void StartBlendFrom(CState *s_from, float fAnimTime, float fTimespan);
    // text: the whole .milk file; name: shown to the user (file name without extension)
    // flags: the parts (STATE_*) read from text; the other parts are copied from donor (mash-ups,
    // shader locks). A donor may be this state itself.
    bool Import(const std::string &text, const std::string &name, float fTime,
                unsigned flags = STATE_ALL, CState *donor = nullptr);
    void ApplyText(const std::string &text, unsigned flags, bool live = false);
    // phase 5 (editor, m menu): change only the values named in text (key=value lines, the .milk
    // keys) on the running preset; code and shaders are not touched
    void ApplyValues(const std::string &text) { ApplyText(text, STATE_ALL, true); }
    // the preset as .milk text (vis_milk2 CState::Export); precise = full float precision and both
    // shader texts always (used to copy parts of a state)
    std::string ExportText(bool precise = false) const;
    std::vector<SpriteDef> m_sprites;
    void RecompileExpressions(int flags = 0xFFFFFFFF, int bReInit = 1);
    void FreeVarsAndCode(bool bFree = true);
    void RegisterBuiltInVariables(int flags);
    static void StripLinefeedCharsAndComments(const char *src, char *dest);
    void RandomizePresetVars();

    Engine *m_engine;
    std::string m_szDesc;   // preset name (file name without path/extension); empty = no preset

    int   m_nMinPSVersion, m_nMaxPSVersion;
    int   m_nWarpPSVersion;  // 0 = milkdrop 1 era (no PS), 2 = ps_2_0, 3 = ps_3_0
    int   m_nCompPSVersion;
    float m_fRating;
    CBlendableFloat m_fGammaAdj, m_fVideoEchoZoom, m_fVideoEchoAlpha;
    float m_fVideoEchoAlphaOld;
    int   m_nVideoEchoOrientation, m_nVideoEchoOrientationOld;
    CBlendableFloat m_fDecay;
    int   m_nWaveMode, m_nOldWaveMode;
    bool  m_bAdditiveWaves;
    CBlendableFloat m_fWaveAlpha, m_fWaveScale, m_fWaveSmoothing;
    bool  m_bWaveDots, m_bWaveThick;
    CBlendableFloat m_fWaveParam;
    bool  m_bModWaveAlphaByVolume;
    CBlendableFloat m_fModWaveAlphaStart, m_fModWaveAlphaEnd;
    float m_fWarpAnimSpeed;
    CBlendableFloat m_fWarpScale, m_fZoomExponent, m_fShader;
    bool  m_bMaximizeWaveColor, m_bTexWrap, m_bDarkenCenter, m_bRedBlueStereo;
    bool  m_bBrighten, m_bDarken, m_bSolarize, m_bInvert;

    CBlendableFloat m_fZoom, m_fRot, m_fRotCX, m_fRotCY, m_fXPush, m_fYPush, m_fWarpAmount;
    CBlendableFloat m_fStretchX, m_fStretchY;
    CBlendableFloat m_fWaveR, m_fWaveG, m_fWaveB, m_fWaveX, m_fWaveY;
    CBlendableFloat m_fOuterBorderSize, m_fOuterBorderR, m_fOuterBorderG, m_fOuterBorderB, m_fOuterBorderA;
    CBlendableFloat m_fInnerBorderSize, m_fInnerBorderR, m_fInnerBorderG, m_fInnerBorderB, m_fInnerBorderA;
    CBlendableFloat m_fMvX, m_fMvY, m_fMvDX, m_fMvDY, m_fMvL, m_fMvR, m_fMvG, m_fMvB, m_fMvA;
    CBlendableFloat m_fBlur1Min, m_fBlur2Min, m_fBlur3Min, m_fBlur1Max, m_fBlur2Max, m_fBlur3Max;
    CBlendableFloat m_fBlur1EdgeDarken;

    CShape m_shape[MAX_CUSTOM_SHAPES];
    CWave  m_wave[MAX_CUSTOM_WAVES];

    float m_rand_preset[4];
    float m_xlate[20][3], m_rot_base[20][3], m_rot_speed[20][3];   // for the rot_* shader matrices

    NSEEL_CODEHANDLE m_pf_codehandle = nullptr;
    NSEEL_CODEHANDLE m_pp_codehandle = nullptr;
    char m_szPerFrameInit[MAX_BIGSTRING_LEN];
    char m_szPerFrameExpr[MAX_BIGSTRING_LEN];
    char m_szPerPixelExpr[MAX_BIGSTRING_LEN];
    char m_szWarpShadersText[MAX_BIGSTRING_LEN];
    char m_szCompShadersText[MAX_BIGSTRING_LEN];

    // MilkDrop 3 (.milk3): Common code and buffers A..D (texts use LINEFEED_CONTROL_CHAR line breaks)
    std::string m_szCommon;
    std::string m_szBuf[NUM_BUFFERS];
    int   m_bufFormat[NUM_BUFFERS];     // 16 (half float) or 32 (float)
    bool  m_bufMipmap[NUM_BUFFERS];
    float m_bufScale[NUM_BUFFERS];      // 0.125 .. 4, size relative to the screen
    bool  HasBuffers() const { for (auto &b : m_szBuf) if (!b.empty()) return true; return false; }
    bool  IsMilk3() const { return HasBuffers() || !m_szCommon.empty(); }
    // MilkDrop 3: the simple waveform's smooth thickness and target; sampler_fft smoothing
    float m_fWaveThickness;
    int   m_nWaveTarget;
    float m_fFFTAttack, m_fFFTDecay, m_fFFTPeak, m_fFFTPeakHold;
    bool  m_bUsesMouse = false;         // equations or shaders read the mouse
    // MilkDrop 3 "GlobalSpeed" (MilkPanel's per-preset animation speed): 1 = normal; the preset's
    // time runs at this speed (m_dAnimTime, advanced by the engine every frame)
    float m_fGlobalSpeed = 1.0f;
    double m_dAnimTime = 0;

    bool  m_bBlending;
    float m_fBlendStartTime, m_fBlendDuration, m_fBlendProgress;

    NSEEL_VMCTX m_pf_eel = nullptr;
    double *var_pf_zoom, *var_pf_zoomexp, *var_pf_rot, *var_pf_warp, *var_pf_cx, *var_pf_cy, *var_pf_dx, *var_pf_dy,
           *var_pf_sx, *var_pf_sy;
    double *var_pf_time, *var_pf_fps;
    double *var_pf_bass, *var_pf_mid, *var_pf_treb, *var_pf_bass_att, *var_pf_mid_att, *var_pf_treb_att;
    double *var_pf_wave_a, *var_pf_wave_r, *var_pf_wave_g, *var_pf_wave_b, *var_pf_wave_x, *var_pf_wave_y,
           *var_pf_wave_mystery, *var_pf_wave_mode;
    double *var_pf_decay, *var_pf_frame;
    double *var_pf_q[NUM_Q_VAR];
    double *var_pf_progress;
    double *var_pf_ob_size, *var_pf_ob_r, *var_pf_ob_g, *var_pf_ob_b, *var_pf_ob_a;
    double *var_pf_ib_size, *var_pf_ib_r, *var_pf_ib_g, *var_pf_ib_b, *var_pf_ib_a;
    double *var_pf_mv_x, *var_pf_mv_y, *var_pf_mv_dx, *var_pf_mv_dy, *var_pf_mv_l, *var_pf_mv_r, *var_pf_mv_g,
           *var_pf_mv_b, *var_pf_mv_a;
    double *var_pf_monitor;
    double *var_pf_echo_zoom, *var_pf_echo_alpha, *var_pf_echo_orient;
    double *var_pf_wave_usedots, *var_pf_wave_thick, *var_pf_wave_additive, *var_pf_wave_brighten;
    double *var_pf_darken_center, *var_pf_gamma, *var_pf_wrap;
    double *var_pf_invert, *var_pf_brighten, *var_pf_darken, *var_pf_solarize;
    double *var_pf_meshx, *var_pf_meshy, *var_pf_pixelsx, *var_pf_pixelsy, *var_pf_aspectx, *var_pf_aspecty;
    double *var_pf_blur1min, *var_pf_blur2min, *var_pf_blur3min, *var_pf_blur1max, *var_pf_blur2max, *var_pf_blur3max;
    double *var_pf_blur1_edge_darken;
    double *var_pf_wave_thickness;
    double *var_pf_cam3d, *var_pf_cam_x, *var_pf_cam_y, *var_pf_cam_z, *var_pf_cam_yaw, *var_pf_cam_pitch,
           *var_pf_cam_roll, *var_pf_cam_dist, *var_pf_cam_zoom;
    double *var_pf_extra[NUM_EXTRA_VARS];

    NSEEL_VMCTX m_pv_eel = nullptr;
    double *var_pv_zoom, *var_pv_zoomexp, *var_pv_rot, *var_pv_warp, *var_pv_cx, *var_pv_cy, *var_pv_dx, *var_pv_dy,
           *var_pv_sx, *var_pv_sy;
    double *var_pv_time, *var_pv_fps;
    double *var_pv_bass, *var_pv_mid, *var_pv_treb, *var_pv_bass_att, *var_pv_mid_att, *var_pv_treb_att;
    double *var_pv_x, *var_pv_y, *var_pv_rad, *var_pv_ang;
    double *var_pv_frame;
    double *var_pv_q[NUM_Q_VAR];
    double *var_pv_progress;
    double *var_pv_meshx, *var_pv_meshy, *var_pv_pixelsx, *var_pv_pixelsy, *var_pv_aspectx, *var_pv_aspecty;
    double *var_pv_extra[NUM_EXTRA_VARS];

    double q_values_after_init_code[NUM_Q_VAR];
    double monitor_after_init_code;

    float m_fPresetStartTime;
    int   m_nStartFrame = 0;             // engine frame when the preset started (Shadertoy iFrame)

private:
    NSEEL_VMCTX NewVM(NSEEL_VMCTX old);
};

} // namespace md3
