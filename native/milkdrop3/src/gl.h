// Wavedeck MilkDrop 3 engine - minimal OpenGL 3.3 core function loader (no GLEW/glad dependency).
// Functions are resolved at run time from libOpenGL.so.0 / libGL.so.1, falling back to
// eglGetProcAddress, so the library works in the EGL context that Wavedeck creates.
#pragma once

#include <GL/glcorearb.h>

#define MD3_GL_FUNCS(X) \
    X(PFNGLGENBUFFERSPROC, glGenBuffers) \
    X(PFNGLBINDBUFFERPROC, glBindBuffer) \
    X(PFNGLBUFFERDATAPROC, glBufferData) \
    X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers) \
    X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays) \
    X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray) \
    X(PFNGLDELETEVERTEXARRAYSPROC, glDeleteVertexArrays) \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer) \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray) \
    X(PFNGLDISABLEVERTEXATTRIBARRAYPROC, glDisableVertexAttribArray) \
    X(PFNGLVERTEXATTRIB4FPROC, glVertexAttrib4f) \
    X(PFNGLVERTEXATTRIB2FPROC, glVertexAttrib2f) \
    X(PFNGLCREATESHADERPROC, glCreateShader) \
    X(PFNGLSHADERSOURCEPROC, glShaderSource) \
    X(PFNGLCOMPILESHADERPROC, glCompileShader) \
    X(PFNGLGETSHADERIVPROC, glGetShaderiv) \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) \
    X(PFNGLDELETESHADERPROC, glDeleteShader) \
    X(PFNGLCREATEPROGRAMPROC, glCreateProgram) \
    X(PFNGLATTACHSHADERPROC, glAttachShader) \
    X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation) \
    X(PFNGLLINKPROGRAMPROC, glLinkProgram) \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) \
    X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog) \
    X(PFNGLDELETEPROGRAMPROC, glDeleteProgram) \
    X(PFNGLUSEPROGRAMPROC, glUseProgram) \
    X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation) \
    X(PFNGLUNIFORM1IPROC, glUniform1i) \
    X(PFNGLUNIFORM1FPROC, glUniform1f) \
    X(PFNGLGENTEXTURESPROC, glGenTextures) \
    X(PFNGLBINDTEXTUREPROC, glBindTexture) \
    X(PFNGLTEXIMAGE2DPROC, glTexImage2D) \
    X(PFNGLTEXPARAMETERIPROC, glTexParameteri) \
    X(PFNGLDELETETEXTURESPROC, glDeleteTextures) \
    X(PFNGLACTIVETEXTUREPROC, glActiveTexture) \
    X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers) \
    X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer) \
    X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D) \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus) \
    X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers) \
    X(PFNGLGENSAMPLERSPROC, glGenSamplers) \
    X(PFNGLBINDSAMPLERPROC, glBindSampler) \
    X(PFNGLSAMPLERPARAMETERIPROC, glSamplerParameteri) \
    X(PFNGLDELETESAMPLERSPROC, glDeleteSamplers) \
    X(PFNGLVIEWPORTPROC, glViewport) \
    X(PFNGLCLEARCOLORPROC, glClearColor) \
    X(PFNGLCLEARPROC, glClear) \
    X(PFNGLENABLEPROC, glEnable) \
    X(PFNGLDISABLEPROC, glDisable) \
    X(PFNGLBLENDFUNCPROC, glBlendFunc) \
    X(PFNGLBLENDEQUATIONPROC, glBlendEquation) \
    X(PFNGLCOLORMASKPROC, glColorMask) \
    X(PFNGLDRAWARRAYSPROC, glDrawArrays) \
    X(PFNGLDRAWELEMENTSPROC, glDrawElements) \
    X(PFNGLGETINTEGERVPROC, glGetIntegerv) \
    X(PFNGLGETERRORPROC, glGetError) \
    X(PFNGLGETSTRINGPROC, glGetString) \
    X(PFNGLTEXIMAGE3DPROC, glTexImage3D) \
    X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap) \
    X(PFNGLPIXELSTOREIPROC, glPixelStorei) \
    X(PFNGLUNIFORM4FVPROC, glUniform4fv) \
    X(PFNGLUNIFORM4FPROC, glUniform4f) \
    X(PFNGLSAMPLERPARAMETERFPROC, glSamplerParameterf) \
    X(PFNGLREADPIXELSPROC, glReadPixels) \
    X(PFNGLFINISHPROC, glFinish) \
    X(PFNGLUNIFORM2FPROC, glUniform2f) \
    X(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer) \
    X(PFNGLBLENDFUNCSEPARATEPROC, glBlendFuncSeparate) \
    X(PFNGLGETSTRINGIPROC, glGetStringi) \
    X(PFNGLUNIFORM1FVPROC, glUniform1fv) \
    X(PFNGLUNIFORM3FPROC, glUniform3f) \
    X(PFNGLTEXSUBIMAGE2DPROC, glTexSubImage2D) \
    X(PFNGLDETACHSHADERPROC, glDetachShader)

namespace md3gl {
#define MD3_DECL(type, name) extern type p_##name;
MD3_GL_FUNCS(MD3_DECL)
#undef MD3_DECL
bool load(const char **missing);
// optional: GL_KHR/ARB_parallel_shader_compile (nullptr if the driver lacks it)
typedef void (*PFN_MaxShaderCompilerThreads)(GLuint count);
extern PFN_MaxShaderCompilerThreads p_glMaxShaderCompilerThreads;
bool hasParallelCompile();
}
#ifndef GL_COMPLETION_STATUS_KHR
#define GL_COMPLETION_STATUS_KHR 0x91B1
#endif

// call sites use the plain GL names:
#define glGenBuffers md3gl::p_glGenBuffers
#define glBindBuffer md3gl::p_glBindBuffer
#define glBufferData md3gl::p_glBufferData
#define glDeleteBuffers md3gl::p_glDeleteBuffers
#define glGenVertexArrays md3gl::p_glGenVertexArrays
#define glBindVertexArray md3gl::p_glBindVertexArray
#define glDeleteVertexArrays md3gl::p_glDeleteVertexArrays
#define glVertexAttribPointer md3gl::p_glVertexAttribPointer
#define glEnableVertexAttribArray md3gl::p_glEnableVertexAttribArray
#define glDisableVertexAttribArray md3gl::p_glDisableVertexAttribArray
#define glVertexAttrib4f md3gl::p_glVertexAttrib4f
#define glVertexAttrib2f md3gl::p_glVertexAttrib2f
#define glCreateShader md3gl::p_glCreateShader
#define glShaderSource md3gl::p_glShaderSource
#define glCompileShader md3gl::p_glCompileShader
#define glGetShaderiv md3gl::p_glGetShaderiv
#define glGetShaderInfoLog md3gl::p_glGetShaderInfoLog
#define glDeleteShader md3gl::p_glDeleteShader
#define glCreateProgram md3gl::p_glCreateProgram
#define glAttachShader md3gl::p_glAttachShader
#define glBindAttribLocation md3gl::p_glBindAttribLocation
#define glLinkProgram md3gl::p_glLinkProgram
#define glGetProgramiv md3gl::p_glGetProgramiv
#define glGetProgramInfoLog md3gl::p_glGetProgramInfoLog
#define glDeleteProgram md3gl::p_glDeleteProgram
#define glUseProgram md3gl::p_glUseProgram
#define glGetUniformLocation md3gl::p_glGetUniformLocation
#define glUniform1i md3gl::p_glUniform1i
#define glUniform1f md3gl::p_glUniform1f
#define glGenTextures md3gl::p_glGenTextures
#define glBindTexture md3gl::p_glBindTexture
#define glTexImage2D md3gl::p_glTexImage2D
#define glTexParameteri md3gl::p_glTexParameteri
#define glDeleteTextures md3gl::p_glDeleteTextures
#define glActiveTexture md3gl::p_glActiveTexture
#define glGenFramebuffers md3gl::p_glGenFramebuffers
#define glBindFramebuffer md3gl::p_glBindFramebuffer
#define glFramebufferTexture2D md3gl::p_glFramebufferTexture2D
#define glCheckFramebufferStatus md3gl::p_glCheckFramebufferStatus
#define glDeleteFramebuffers md3gl::p_glDeleteFramebuffers
#define glGenSamplers md3gl::p_glGenSamplers
#define glBindSampler md3gl::p_glBindSampler
#define glSamplerParameteri md3gl::p_glSamplerParameteri
#define glDeleteSamplers md3gl::p_glDeleteSamplers
#define glViewport md3gl::p_glViewport
#define glClearColor md3gl::p_glClearColor
#define glClear md3gl::p_glClear
#define glEnable md3gl::p_glEnable
#define glDisable md3gl::p_glDisable
#define glBlendFunc md3gl::p_glBlendFunc
#define glBlendEquation md3gl::p_glBlendEquation
#define glColorMask md3gl::p_glColorMask
#define glDrawArrays md3gl::p_glDrawArrays
#define glDrawElements md3gl::p_glDrawElements
#define glGetIntegerv md3gl::p_glGetIntegerv
#define glGetError md3gl::p_glGetError
#define glGetString md3gl::p_glGetString
#define glTexImage3D md3gl::p_glTexImage3D
#define glGenerateMipmap md3gl::p_glGenerateMipmap
#define glPixelStorei md3gl::p_glPixelStorei
#define glUniform4fv md3gl::p_glUniform4fv
#define glUniform4f md3gl::p_glUniform4f
#define glSamplerParameterf md3gl::p_glSamplerParameterf
#define glReadPixels md3gl::p_glReadPixels
#define glFinish md3gl::p_glFinish
#define glUniform2f md3gl::p_glUniform2f
#define glBlitFramebuffer md3gl::p_glBlitFramebuffer
#define glBlendFuncSeparate md3gl::p_glBlendFuncSeparate
#define glGetStringi md3gl::p_glGetStringi
#define glUniform1fv md3gl::p_glUniform1fv
#define glUniform3f md3gl::p_glUniform3f
#define glTexSubImage2D md3gl::p_glTexSubImage2D
#define glDetachShader md3gl::p_glDetachShader
