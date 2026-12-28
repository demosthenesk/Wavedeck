/*
  Wavedeck MilkDrop 3 engine - pixel-shader translation.

  MilkDrop 2/3 presets carry Direct3D 9 HLSL (ps_2_0 .. ps_3_0) warp and composite shaders.
  This module wraps the preset text exactly like vis_milk2 does (LoadShaderFromMemory():
  the shared include, the warp/comp #defines, "shader_body" -> "void PS(...)", the
  "float3 ret = 0;" first line and the "_return_value = ..." last line), then translates the
  result to GLSL 3.30 with glslang's HLSL front end (-> SPIR-V) and SPIRV-Cross (-> GLSL).
  Translated shaders are cached on disk.

  GenWarpPShaderText() / GenCompPShaderText() are ported from vis_milk2/plugin.cpp and the
  default shader bodies from vis_milk2's data/ *.fx files (MilkDrop 3 sources, BSD 3-clause,
  Copyright 2005-2013 Nullsoft, Inc. and 2018 Maxim Volskiy and contributors).
*/
#pragma once

#include <string>
#include <vector>

namespace md3 {

enum ShaderKind { SK_WARP = 0, SK_COMP = 1, SK_BUF = 2 };   // SK_BUF: MilkDrop 3 buffers A..D

// MilkDrop 3 (.milk3) build options
struct ShaderBuildOpts {
    std::string common;   // the preset's Common code (LINEFEED_CONTROL_CHAR or \n line breaks)
};


struct ShaderUniform {
    std::string name;   // member name in the HLSL global constant buffer
    int vec4Index;      // first vec4 slot in the flattened GLSL array
    int vec4Count;
};

struct ShaderSampler {
    std::string name;   // GLSL uniform name (== the HLSL sampler name)
    int dim;            // 2 or 3
};

struct TranslatedShader {
    bool ok = false;
    bool fromCache = false;
    std::string glsl;               // GLSL 3.30 fragment shader
    std::string error;
    int numVec4 = 0;                // size of "uniform vec4 md3_G[]"
    std::vector<ShaderUniform> uniforms;
    std::vector<ShaderSampler> samplers;  // samplers the shader actually uses
};

// MilkDrop's default shader text generators.  Output uses LINEFEED_CONTROL_CHAR line breaks,
// like CState's shader strings.  'out' must hold at least 64 KiB.
void GenWarpPShaderText(char *out, float decay, bool bWrap);
void GenCompPShaderText(char *out, float brightness, float ve_alpha, float ve_zoom, int ve_orient,
                        float hue_shader, bool bBrighten, bool bDarken, bool bSolarize, bool bInvert);

// Builds the complete HLSL source for a preset shader (include + defines + wrapped body).
// Returns false (with 'err') if the text has no shader_body.
// MilkDrop 3: the Common code goes to buffers, the warp and a Shadertoy-style comp; Shadertoy-style
// passes (mainImage) are translated; errors use #line source strings 1 = Common, 2 = the shader.
bool BuildShaderHLSL(const char *presetShaderText, ShaderKind kind, std::string &hlsl, std::string &err,
                     const ShaderBuildOpts *opts = nullptr);
// glslang log -> "bufA(12): message" (label = warp / comp / bufA ...)
std::string FormatShaderError(const std::string &log, const std::string &label);
bool IsShadertoyText(const char *text);

// HLSL -> GLSL 3.30.  Uses / fills the on-disk cache when a cache directory is set.
bool TranslateShader(const std::string &hlsl, TranslatedShader &out);

// Translations run in a forked child process by default, so that a crash or hang in glslang only
// fails that shader.  Multi-threaded batch tools can switch this off.
void SetTranslatorIsolation(bool on);

// Cache directory ("" disables the cache).  Old entries are pruned to stay within the limits.
void SetShaderCacheDir(const std::string &dir);
std::string DefaultShaderCacheDir();

} // namespace md3
