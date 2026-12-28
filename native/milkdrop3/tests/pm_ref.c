// Reference renderer: draws one preset with libprojectM (the MilkDrop 2 viewer's engine) using
// the same synthetic music as md3_render_test, and saves the frames listed after the preset.
// usage: pm_ref preset.milk out_prefix W H frame1 [frame2 ...]
#include <EGL/egl.h>
#include <EGL/eglext.h>
#define GL_GLEXT_PROTOTYPES 1
#include <GL/glcorearb.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <projectM-4/projectM.h>

static void fail(const char *s) { fprintf(stderr, "FAIL: %s\n", s); exit(2); }

int main(int argc, char **argv)
{
    if (argc < 6) fail("usage");
    int W = atoi(argv[3]), H = atoi(argv[4]);
    int last = 0;
    for (int i = 5; i < argc; i++) if (atoi(argv[i]) > last) last = atoi(argv[i]);
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (void *)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay dpy = gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    if (!eglInitialize(dpy, NULL, NULL)) fail("eglInitialize");
    eglBindAPI(EGL_OPENGL_API);
    EGLint cattr[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE};
    EGLConfig cfg; EGLint n = 0;
    eglChooseConfig(dpy, cattr, &cfg, 1, &n);
    EGLint xattr[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                      EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    EGLContext ctx = eglCreateContext(dpy, n ? cfg : NULL, EGL_NO_CONTEXT, xattr);
    if (!ctx || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) fail("context");
    PFNGLGENFRAMEBUFFERSPROC genfb = (void *)eglGetProcAddress("glGenFramebuffers");
    PFNGLBINDFRAMEBUFFERPROC bindfb = (void *)eglGetProcAddress("glBindFramebuffer");
    PFNGLFRAMEBUFFERTEXTURE2DPROC fbtex = (void *)eglGetProcAddress("glFramebufferTexture2D");
    PFNGLGENTEXTURESPROC gentex = (void *)eglGetProcAddress("glGenTextures");
    PFNGLBINDTEXTUREPROC bindtex = (void *)eglGetProcAddress("glBindTexture");
    PFNGLTEXIMAGE2DPROC teximg = (void *)eglGetProcAddress("glTexImage2D");
    PFNGLREADPIXELSPROC readpx = (void *)eglGetProcAddress("glReadPixels");
    GLuint fb, tex;
    gentex(1, &tex); bindtex(GL_TEXTURE_2D, tex);
    teximg(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    genfb(1, &fb); bindfb(GL_FRAMEBUFFER, fb);
    fbtex(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    projectm_handle pm = projectm_create();
    if (!pm) fail("projectm_create");
    projectm_set_window_size(pm, W, H);
    projectm_set_preset_duration(pm, 1e9);
    projectm_set_fps(pm, 60);
    projectm_load_preset_file(pm, argv[1], false);
    const int SR = 44100;
    double ph = 0;
    long clk = 0;
    srand(1);
    float pcm[2 * 735];
    unsigned char *px = malloc((size_t)W * H * 3);
    for (int f = 0; f <= last; f++) {
        for (int i = 0; i < 735; i++, clk++) {
            double t = clk / (double)SR;
            double beat = fmod(t, 0.5);
            double kick = sin(2 * M_PI * (60 + 90 * exp(-beat * 30)) * beat) * exp(-beat * 8) * 0.8;
            double hat = ((rand() % 2001) / 1000.0 - 1.0) * exp(-fmod(t + 0.25, 0.5) * 40) * 0.25;
            ph += 2 * M_PI * (220 + 110 * sin(t * 0.3)) / SR;
            double chord = 0.15 * (sin(ph) + sin(ph * 1.25) + sin(ph * 1.5));
            pcm[i * 2] = (float)(kick + hat + chord);
            pcm[i * 2 + 1] = (float)(kick + hat * 0.7 + chord * 0.9);
        }
        projectm_pcm_add_float(pm, pcm, 735, PROJECTM_STEREO);
        bindfb(GL_FRAMEBUFFER, fb);
        projectm_opengl_render_frame(pm);
        for (int a = 5; a < argc; a++) {
            if (atoi(argv[a]) != f) continue;
            readpx(0, 0, W, H, GL_RGB, GL_UNSIGNED_BYTE, px);
            char name[512];
            snprintf(name, sizeof(name), "%s_%05d.ppm", argv[2], f);
            FILE *o = fopen(name, "wb");
            fprintf(o, "P6\n%d %d\n255\n", W, H);
            for (int y = H - 1; y >= 0; y--) fwrite(px + (size_t)y * W * 3, 1, W * 3, o);
            fclose(o);
        }
    }
    projectm_destroy(pm);
    printf("pm_ref OK\n");
    return 0;
}
