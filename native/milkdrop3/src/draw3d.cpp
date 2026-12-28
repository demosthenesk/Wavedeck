/*
  Wavedeck MilkDrop 3 engine - phase 4: the 3D camera of waves and shapes, and smooth thick lines.

  MilkDrop 3.40 manual (behaviour; the code is ours): "cam3d = 1" turns the camera on; cam_x/y/z
  is the point it looks at (0,0,0 = centre), cam_yaw/pitch/roll turn it (radians), cam_dist is
  the distance to that point (0 = 2) and cam_zoom the magnification (0 = 1). Camera units run
  from -1 to 1 where x and y run from 0 to 1; z = 0 is the screen, z > 0 further away. With the
  default camera a point at z = 0 lands where the 2D drawing puts it.
  wave_thickness / thickness: smooth (anti-aliased) lines of that many pixels, 0 = classic line;
  with dots, the dot size.
*/
#include "engine.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace md3 {

void Engine::SetupCamera(CState *st)
{
    m_cam.on = st && *st->var_pf_cam3d > 0.5;
    if (!m_cam.on) return;
    float yaw = (float)*st->var_pf_cam_yaw, pitch = (float)*st->var_pf_cam_pitch, roll = (float)*st->var_pf_cam_roll;
    float d = (float)*st->var_pf_cam_dist;
    if (d <= 0) d = 2.0f;
    float zoom = (float)*st->var_pf_cam_zoom;
    if (zoom <= 0) zoom = 1.0f;
    // R = Ry(yaw) * Rx(pitch) * Rz(roll); the camera looks along R * (0,0,1)
    float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch), cr = cosf(roll), sr = sinf(roll);
    float Ry[3][3] = {{cy, 0, sy}, {0, 1, 0}, {-sy, 0, cy}};
    float Rx[3][3] = {{1, 0, 0}, {0, cp, -sp}, {0, sp, cp}};
    float Rz[3][3] = {{cr, -sr, 0}, {sr, cr, 0}, {0, 0, 1}};
    float T[3][3];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            T[i][j] = 0;
            for (int k = 0; k < 3; k++) T[i][j] += Ry[i][k] * Rx[k][j];
        }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            m_cam.m[i][j] = 0;
            for (int k = 0; k < 3; k++) m_cam.m[i][j] += T[i][k] * Rz[k][j];
        }
    float tx = (float)*st->var_pf_cam_x, ty = (float)*st->var_pf_cam_y, tz = (float)*st->var_pf_cam_z;
    m_cam.px = tx - m_cam.m[0][2] * d;
    m_cam.py = ty - m_cam.m[1][2] * d;
    m_cam.pz = tz - m_cam.m[2][2] * d;
    m_cam.zoom = zoom;
}

bool Engine::Project(float x, float y, float z, float &ox, float &oy) const
{
    float px = x - m_cam.px, py = y - m_cam.py, pz = z - m_cam.pz;
    // camera space = R^T p
    float qx = m_cam.m[0][0] * px + m_cam.m[1][0] * py + m_cam.m[2][0] * pz;
    float qy = m_cam.m[0][1] * px + m_cam.m[1][1] * py + m_cam.m[2][1] * pz;
    float qz = m_cam.m[0][2] * px + m_cam.m[1][2] * py + m_cam.m[2][2] * pz;
    if (qz < 0.02f) {
        ox = oy = 0;
        return false;
    }
    float f = 2.0f * m_cam.zoom;
    ox = f * qx / qz;
    oy = f * qy / qz;
    return true;
}

// v: positions in the fixed-function clip space, colours; thick: pixels per point
void Engine::DrawSmoothLines(const WFVERTEX *v, const float *thick, int n, bool dots, bool closed)
{
    if (n <= 0) return;
    int W = 0, H = 0;
    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    W = std::max(1, (int)vp[2]);
    H = std::max(1, (int)vp[3]);
    auto toPx = [&](const WFVERTEX &a, float &x, float &y) { x = (a.x * 0.5f + 0.5f) * W; y = (a.y * 0.5f + 0.5f) * H; };
    auto toClip = [&](float x, float y, SPRITEVERTEX &o) { o.x = x / W * 2.0f - 1.0f; o.y = y / H * 2.0f - 1.0f; o.z = 0; };
    std::vector<SPRITEVERTEX> out;
    if (dots) {
        out.reserve(n * 6);
        for (int i = 0; i < n; i++) {
            float x, y;
            toPx(v[i], x, y);
            float rad = std::max(0.5f, thick[i] * 0.5f);
            float ext = rad + 1.0f, k = ext / rad;
            DWORD col = v[i].Diffuse;
            if (thick[i] < 1.0f) {
                // thinner than a pixel: fade instead
                DWORD a = (DWORD)((col >> 24) * std::max(0.0f, thick[i]));
                col = (col & 0x00FFFFFF) | (a << 24);
            }
            SPRITEVERTEX q[4];
            const float sx[4] = {-1, 1, -1, 1}, sy[4] = {-1, -1, 1, 1};
            for (int c = 0; c < 4; c++) {
                toClip(x + sx[c] * ext, y + sy[c] * ext, q[c]);
                q[c].Diffuse = col;
                q[c].tu = sx[c] * k;
                q[c].tv = sy[c] * k;
            }
            out.push_back(q[0]); out.push_back(q[1]); out.push_back(q[2]);
            out.push_back(q[1]); out.push_back(q[3]); out.push_back(q[2]);
        }
        R.SetSpriteMode(4, 0, 0, 0);
        R.SetTexture(0);
        R.Draw(PT_TRIANGLELIST, (int)out.size() / 3, out.data());
        R.SetSpriteMode(0, 0, 0, 0);
        return;
    }
    if (n < 2) return;
    std::vector<float> px(n), py(n);
    for (int i = 0; i < n; i++) toPx(v[i], px[i], py[i]);
    int m = closed ? n + 1 : n;
    out.reserve(m * 2);
    float lnx = 0, lny = 1;
    for (int ii = 0; ii < m; ii++) {
        int i = ii % n;
        int ip = closed ? (i - 1 + n) % n : std::max(0, i - 1);
        int in = closed ? (i + 1) % n : std::min(n - 1, i + 1);
        // normals of the two segments around point i
        float ax = px[i] - px[ip], ay = py[i] - py[ip];
        float bx = px[in] - px[i], by = py[in] - py[i];
        float la = sqrtf(ax * ax + ay * ay), lb = sqrtf(bx * bx + by * by);
        float nax = 0, nay = 0, nbx = 0, nby = 0;
        bool ha = la > 1e-4f, hb = lb > 1e-4f;
        if (ha) { nax = -ay / la; nay = ax / la; }
        if (hb) { nbx = -by / lb; nby = bx / lb; }
        float nx, ny, scale = 1.0f;
        if (ha && hb) {
            nx = nax + nbx; ny = nay + nby;
            float l = sqrtf(nx * nx + ny * ny);
            if (l < 1e-3f) { nx = nax; ny = nay; }
            else {
                nx /= l; ny /= l;
                float d = nx * nax + ny * nay;
                scale = 1.0f / std::max(0.5f, d);   // miter, limited to 2x
            }
        } else if (ha) { nx = nax; ny = nay; }
        else if (hb) { nx = nbx; ny = nby; }
        else { nx = lnx; ny = lny; }
        lnx = nx; lny = ny;
        float hw = std::max(0.5f, thick[i] * 0.5f);
        float ext = (hw + 1.0f) * scale, k = (hw + 1.0f) / hw;
        DWORD col = v[i].Diffuse;
        if (thick[i] < 1.0f) {
            DWORD a = (DWORD)((col >> 24) * std::max(0.0f, thick[i]));
            col = (col & 0x00FFFFFF) | (a << 24);
        }
        SPRITEVERTEX a, b;
        toClip(px[i] + nx * ext, py[i] + ny * ext, a);
        toClip(px[i] - nx * ext, py[i] - ny * ext, b);
        a.Diffuse = b.Diffuse = col;
        a.tu = k; b.tu = -k;
        a.tv = b.tv = 0;
        out.push_back(a);
        out.push_back(b);
    }
    R.SetSpriteMode(5, 0, 0, 0);
    R.SetTexture(0);
    R.Draw(PT_TRIANGLESTRIP, (int)out.size() - 2, out.data());
    R.SetSpriteMode(0, 0, 0, 0);
}

} // namespace md3
