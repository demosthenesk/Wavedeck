// Wavedeck MilkDrop 3 engine - OpenGL function loader.
#include "gl.h"
#include <dlfcn.h>
#include <cstring>
#include <cstdio>
#include <cstdlib>

namespace md3gl {
#define MD3_DEF(type, name) type p_##name = nullptr;
MD3_GL_FUNCS(MD3_DEF)
#undef MD3_DEF

PFN_MaxShaderCompilerThreads p_glMaxShaderCompilerThreads = nullptr;

bool hasParallelCompile()
{
    // the entry point can exist without the extension being exposed by the current context
    static int known = -1;
    if (known >= 0) return known == 1;
    known = 0;
    if (!p_glMaxShaderCompilerThreads) return false;
    GLint n = 0;
    p_glGetIntegerv(GL_NUM_EXTENSIONS, &n);
    for (GLint i = 0; i < n; i++) {
        const char *e = (const char *)p_glGetStringi(GL_EXTENSIONS, (GLuint)i);
        if (e && (!strcmp(e, "GL_KHR_parallel_shader_compile") || !strcmp(e, "GL_ARB_parallel_shader_compile"))) { known = 1; break; }
    }
    return known == 1;
}

bool load(const char **missing)
{
    static bool done = false;
    if (done)
        return true;
    void *gl = dlopen("libOpenGL.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (!gl)
        gl = dlopen("libGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    void *egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    typedef void *(*GetProc)(const char *);
    GetProc egl_get = egl ? (GetProc)dlsym(egl, "eglGetProcAddress") : nullptr;
    auto resolve = [&](const char *name) -> void * {
        void *p = gl ? dlsym(gl, name) : nullptr;
        if (!p && egl_get)
            p = egl_get(name);
        return p;
    };
#define MD3_LOAD(type, name) \
    p_##name = (type)resolve(#name); \
    if (!p_##name) { if (missing) *missing = #name; return false; }
    MD3_GL_FUNCS(MD3_LOAD)
#undef MD3_LOAD
    p_glMaxShaderCompilerThreads = (PFN_MaxShaderCompilerThreads)resolve("glMaxShaderCompilerThreadsKHR");
    if (!p_glMaxShaderCompilerThreads)
        p_glMaxShaderCompilerThreads = (PFN_MaxShaderCompilerThreads)resolve("glMaxShaderCompilerThreadsARB");
    // debugging aid (WAVEDECK_MD3_GLCHECK=1): the driver's own error messages
    if (getenv("WAVEDECK_MD3_GLCHECK")) {
        typedef void (*DbgCb)(GLenum, GLenum, GLuint, GLenum, GLsizei, const GLchar *, const void *);
        typedef void (*SetCb)(DbgCb, const void *);
        SetCb set = (SetCb)resolve("glDebugMessageCallback");
        if (set) {
            p_glEnable(GL_DEBUG_OUTPUT);
            p_glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
            set([](GLenum, GLenum type, GLuint, GLenum, GLsizei, const GLchar *msg, const void *) {
                if (type == GL_DEBUG_TYPE_ERROR) fprintf(stderr, "md3 GL debug: %s\n", msg);
            }, nullptr);
        }
    }
    done = true;
    return true;
}
}
