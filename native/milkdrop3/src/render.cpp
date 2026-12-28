// Wavedeck MilkDrop 3 engine - Direct3D 9 fixed-function emulation on OpenGL 3.3 core.
#include "render.h"
#include <cstddef>
#include <string>

namespace md3 {

static const char *VS = R"GLSL(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aCol;
layout(location = 2) in vec2 aTex;
uniform float uPointSize;
uniform float uYSign;
out vec4 vCol;
out vec2 vTex;
void main() {
    // MilkDrop's 2D projection is D3DXMatrixOrthoLH(2, -2, 0, 1): y = -1 is the top of the target.
    // The engine's render targets are stored top row first, like Direct3D surfaces (so texture
    // coordinates need no flipping); only the final image for the caller is drawn GL-style.
    gl_Position = vec4(aPos.x, aPos.y * uYSign, 0.0, 1.0);
    vCol = aCol;
    vTex = aTex;
    gl_PointSize = uPointSize;
}
)GLSL";

static const char *FS = R"GLSL(#version 330 core
in vec4 vCol;
in vec2 vTex;
uniform sampler2D uTex;
uniform int uUseTex;
uniform float uOutBias;
uniform int uSpriteMode;
uniform vec3 uKey;
out vec4 fragColor;
void main() {
    vec4 c = vCol;
    if (uSpriteMode >= 4) {
        // smooth dots (4) and lines (5): distance from the centre in vTex, edge at 1
        float d = (uSpriteMode == 4) ? length(vTex) : abs(vTex.x);
        c.a *= clamp((1.0 - d) / max(fwidth(d), 1e-4) + 0.5, 0.0, 1.0);
    } else if (uSpriteMode != 0 && uUseTex != 0) {
        vec4 t = texture(uTex, vTex);
        if (uSpriteMode == 2 && all(lessThan(abs(t.rgb - uKey), vec3(2.5 / 255.0)))) discard;
        c *= t;
        if (uSpriteMode == 3 && c.a < 0.5) discard;
    } else if (uUseTex != 0)
        c.rgb *= texture(uTex, vTex).rgb;
    // uOutBias = -0.5/255 turns GL's round-to-nearest into the truncation of D3D9-era
    // fixed-function hardware, so that decaying images fade all the way to black
    c.rgb = max(c.rgb + uOutBias, vec3(0.0));
    fragColor = c;
}
)GLSL";

static GLuint Compile(GLenum type, const char *src, std::string &log)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[2048];
        glGetShaderInfoLog(s, sizeof(buf), nullptr, buf);
        log = buf;
        glDeleteShader(s);
        return 0;
    }
    return s;
}

bool Renderer::Init(const char **err)
{
    static std::string log;
    GLuint vs = Compile(GL_VERTEX_SHADER, VS, log);
    GLuint fs = vs ? Compile(GL_FRAGMENT_SHADER, FS, log) : 0;
    if (!vs || !fs) {
        if (err) *err = log.c_str();
        return false;
    }
    m_prog = glCreateProgram();
    glAttachShader(m_prog, vs);
    glAttachShader(m_prog, fs);
    glLinkProgram(m_prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(m_prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[2048];
        glGetProgramInfoLog(m_prog, sizeof(buf), nullptr, buf);
        log = buf;
        if (err) *err = log.c_str();
        return false;
    }
    m_uUseTex = glGetUniformLocation(m_prog, "uUseTex");
    m_uPointSize = glGetUniformLocation(m_prog, "uPointSize");
    m_uTex = glGetUniformLocation(m_prog, "uTex");
    m_uOutBias = glGetUniformLocation(m_prog, "uOutBias");
    m_uYSign = glGetUniformLocation(m_prog, "uYSign");
    m_uSpriteMode = glGetUniformLocation(m_prog, "uSpriteMode");
    m_uKey = glGetUniformLocation(m_prog, "uKey");

    glGenVertexArrays(F_COUNT, m_vao);
    glGenBuffers(F_COUNT, m_vbo);
    glGenBuffers(1, &m_ibo);
    const GLsizei stride[F_COUNT] = {sizeof(WFVERTEX), sizeof(SPRITEVERTEX), sizeof(MYVERTEX)};
    for (int f = 0; f < F_COUNT; f++) {
        glBindVertexArray(m_vao[f]);
        glBindBuffer(GL_ARRAY_BUFFER, m_vbo[f]);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride[f], (void *)0);
        glEnableVertexAttribArray(1);
        // D3DCOLOR = 0xAARRGGBB, i.e. bytes B,G,R,A in memory
        glVertexAttribPointer(1, GL_BGRA, GL_UNSIGNED_BYTE, GL_TRUE, stride[f], (void *)12);
        if (f == F_WF) {
            glDisableVertexAttribArray(2);
        } else {
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride[f], (void *)16);
        }
        if (f == F_MY)
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ibo);
    }
    glBindVertexArray(0);

    glGenSamplers(1, &m_samplerWrap);
    glGenSamplers(1, &m_samplerClamp);
    for (GLuint s : {m_samplerWrap, m_samplerClamp}) {
        GLint mode = (s == m_samplerWrap) ? GL_REPEAT : GL_CLAMP_TO_EDGE;
        glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glSamplerParameteri(s, GL_TEXTURE_WRAP_S, mode);
        glSamplerParameteri(s, GL_TEXTURE_WRAP_T, mode);
    }
    return true;
}

void Renderer::Shutdown()
{
    if (m_prog) glDeleteProgram(m_prog);
    if (m_vao[0]) glDeleteVertexArrays(F_COUNT, m_vao);
    if (m_vbo[0]) glDeleteBuffers(F_COUNT, m_vbo);
    if (m_ibo) glDeleteBuffers(1, &m_ibo);
    if (m_samplerWrap) glDeleteSamplers(1, &m_samplerWrap);
    if (m_samplerClamp) glDeleteSamplers(1, &m_samplerClamp);
    m_prog = 0;
    m_vao[0] = m_vbo[0] = m_ibo = m_samplerWrap = m_samplerClamp = 0;
}

void Renderer::BeginFrame()
{
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_FRAMEBUFFER_SRGB);
    glDisable(GL_MULTISAMPLE);
    glEnable(GL_PROGRAM_POINT_SIZE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBlendEquation(GL_FUNC_ADD);
    glUseProgram(m_prog);
    glUniform1i(m_uTex, 0);
    glUniform1f(m_uOutBias, 0.0f);
    glUniform1f(m_uYSign, m_final ? -1.0f : 1.0f);
    glActiveTexture(GL_TEXTURE0);
    m_blendOn = false;
    glDisable(GL_BLEND);
    m_tex = 0;
    m_wrap = true;
    m_pointSize = 1.0f;
}

static GLenum GLBlend(Blend b)
{
    switch (b) {
    case BL_ZERO: return GL_ZERO;
    case BL_ONE: return GL_ONE;
    case BL_SRCALPHA: return GL_SRC_ALPHA;
    case BL_INVSRCALPHA: return GL_ONE_MINUS_SRC_ALPHA;
    case BL_DESTCOLOR: return GL_DST_COLOR;
    case BL_INVDESTCOLOR: return GL_ONE_MINUS_DST_COLOR;
    case BL_SRCCOLOR: return GL_SRC_COLOR;
    case BL_INVSRCCOLOR: return GL_ONE_MINUS_SRC_COLOR;
    }
    return GL_ONE;
}

void Renderer::SetFinalTarget(bool final)
{
    m_final = final;
    glUseProgram(m_prog);
    glUniform1f(m_uYSign, final ? -1.0f : 1.0f);
}

void Renderer::SetSpriteMode(int mode, float r, float g, float b)
{
    glUseProgram(m_prog);
    glUniform1i(m_uSpriteMode, mode);
    glUniform3f(m_uKey, r, g, b);
}

void Renderer::Use()
{
    glUseProgram(m_prog);
    glActiveTexture(GL_TEXTURE0);
}

void Renderer::SetAlphaBlend(bool on)
{
    m_blendOn = on;
    if (on) glEnable(GL_BLEND); else glDisable(GL_BLEND);
}

void Renderer::SetBlendFunc(Blend src, Blend dst)
{
    m_src = src;
    m_dst = dst;
    glBlendFunc(GLBlend(src), GLBlend(dst));
}

int Renderer::VertCount(PrimType t, int n)
{
    switch (t) {
    case PT_TRIANGLELIST: return n * 3;
    case PT_TRIANGLESTRIP: return n + 2;
    case PT_TRIANGLEFAN: return n + 2;
    case PT_LINELIST: return n * 2;
    case PT_LINESTRIP: return n + 1;
    case PT_POINTLIST: return n;
    }
    return 0;
}

GLenum Renderer::GLPrim(PrimType t)
{
    switch (t) {
    case PT_TRIANGLELIST: return GL_TRIANGLES;
    case PT_TRIANGLESTRIP: return GL_TRIANGLE_STRIP;
    case PT_TRIANGLEFAN: return GL_TRIANGLE_FAN;
    case PT_LINELIST: return GL_LINES;
    case PT_LINESTRIP: return GL_LINE_STRIP;
    case PT_POINTLIST: return GL_POINTS;
    }
    return GL_POINTS;
}

void Renderer::Prepare(Fmt f, bool textured)
{
    glUseProgram(m_prog);   // (shader passes use their own programs)
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(m_vao[f]);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo[f]);
    bool useTex = textured && m_tex != 0;
    glUniform1i(m_uUseTex, useTex ? 1 : 0);
    glUniform1f(m_uPointSize, m_pointSize);
    if (useTex) {
        glBindTexture(GL_TEXTURE_2D, m_tex);
        glBindSampler(0, m_wrap ? m_samplerWrap : m_samplerClamp);
    }
}

void Renderer::Draw(PrimType t, int primCount, const WFVERTEX *v)
{
    int n = VertCount(t, primCount);
    if (primCount <= 0 || n <= 0) return;
    Prepare(F_WF, false);
    glBufferData(GL_ARRAY_BUFFER, n * sizeof(WFVERTEX), v, GL_STREAM_DRAW);
    glDrawArrays(GLPrim(t), 0, n);
}

void Renderer::Draw(PrimType t, int primCount, const SPRITEVERTEX *v)
{
    int n = VertCount(t, primCount);
    if (primCount <= 0 || n <= 0) return;
    Prepare(F_SPRITE, true);
    glBufferData(GL_ARRAY_BUFFER, n * sizeof(SPRITEVERTEX), v, GL_STREAM_DRAW);
    glDrawArrays(GLPrim(t), 0, n);
}

void Renderer::DrawIndexed(const MYVERTEX *v, int nVerts, const int *idx, int nIdx)
{
    if (nVerts <= 0 || nIdx <= 0) return;
    Prepare(F_MY, true);
    glBufferData(GL_ARRAY_BUFFER, nVerts * sizeof(MYVERTEX), v, GL_STREAM_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, nIdx * sizeof(int), idx, GL_STREAM_DRAW);
    glUniform1f(m_uOutBias, m_truncate ? -0.5f / 255.0f : 0.0f);
    glDrawElements(GL_TRIANGLES, nIdx, GL_UNSIGNED_INT, nullptr);
    glUniform1f(m_uOutBias, 0.0f);
}

} // namespace md3
