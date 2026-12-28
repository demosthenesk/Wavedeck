// Wavedeck MilkDrop 3 engine - a tiny Direct3D 9 fixed-function emulation on OpenGL 3.3 core.
//
// The ported MilkDrop code keeps its D3D-style vertex structs, DWORD ARGB colours and
// DrawPrimitiveUP calls; this layer maps them to one GLSL program that reproduces the texture
// stage setup MilkDrop uses everywhere (colour = diffuse * texture, alpha = diffuse alpha).
// Render targets are stored top row first, like Direct3D surfaces, so D3D texture coordinates
// are used unchanged; SetFinalTarget(true) flips Y for the image handed to the caller.
#pragma once

#include <cstdint>
#include "gl.h"

namespace md3 {

typedef uint32_t DWORD;

struct MYVERTEX {
    float x, y, z;
    DWORD Diffuse;
    float tu, tv;
    float tu_orig, tv_orig;
    float rad, ang;
};
struct WFVERTEX {
    float x, y, z;
    DWORD Diffuse;
};
struct SPRITEVERTEX {
    float x, y, z;
    DWORD Diffuse;
    float tu, tv;
};

enum PrimType { PT_TRIANGLELIST, PT_TRIANGLESTRIP, PT_TRIANGLEFAN, PT_LINELIST, PT_LINESTRIP, PT_POINTLIST };
enum Blend { BL_ZERO, BL_ONE, BL_SRCALPHA, BL_INVSRCALPHA, BL_DESTCOLOR, BL_INVDESTCOLOR, BL_SRCCOLOR, BL_INVSRCCOLOR };

static inline DWORD D3DCOLOR_RGBA(int r, int g, int b, int a)
{
    return ((DWORD)((a & 0xff) << 24) | (DWORD)((r & 0xff) << 16) | (DWORD)((g & 0xff) << 8) | (DWORD)(b & 0xff));
}
#define D3DCOLOR_RGBA_01(r, g, b, a) D3DCOLOR_RGBA(((int)((r) * 255)), ((int)((g) * 255)), ((int)((b) * 255)), ((int)((a) * 255)))

class Renderer
{
public:
    bool Init(const char **err);
    void Shutdown();

    void BeginFrame();                      // sets the fixed state MilkDrop expects
    void SetTexture(GLuint tex) { m_tex = tex; }
    void SetWrap(bool wrap) { m_wrap = wrap; }
    void SetAlphaBlend(bool on);
    void SetBlendFunc(Blend src, Blend dst);
    void SetPointSize(float s) { m_pointSize = s; }
    void SetTruncate(bool t) { m_truncate = t; }   // warp pass: emulate D3D9 8-bit truncation
    void SetFinalTarget(bool final);        // true while drawing into the caller's framebuffer
    bool FinalTarget() const { return m_final; }
    void Use();                             // re-binds the fixed-function program (after shader passes)
    // sprites: 0 off, 1 picture colour + alpha, 2 also colour key (r,g,b), 3 also alpha cut-off
    void SetSpriteMode(int mode, float r, float g, float b);

    void Draw(PrimType t, int primCount, const WFVERTEX *v);
    void Draw(PrimType t, int primCount, const SPRITEVERTEX *v);
    void DrawIndexed(const MYVERTEX *v, int nVerts, const int *idx, int nIdx);

private:
    enum Fmt { F_WF, F_SPRITE, F_MY, F_COUNT };
    void Prepare(Fmt f, bool textured);
    static int VertCount(PrimType t, int primCount);
    static GLenum GLPrim(PrimType t);

    GLuint m_prog = 0;
    GLint m_uUseTex = -1, m_uPointSize = -1, m_uTex = -1, m_uOutBias = -1, m_uYSign = -1;
    GLint m_uSpriteMode = -1, m_uKey = -1;
    bool m_final = false;
    GLuint m_vao[F_COUNT] = {0, 0, 0};
    GLuint m_vbo[F_COUNT] = {0, 0, 0};
    GLuint m_ibo = 0;
    GLuint m_samplerWrap = 0, m_samplerClamp = 0;
    GLuint m_tex = 0;
    bool m_wrap = true;
    float m_pointSize = 1.0f;
    bool m_truncate = true;
    bool m_blendOn = false;
    Blend m_src = BL_SRCALPHA, m_dst = BL_INVSRCALPHA;
};

} // namespace md3
