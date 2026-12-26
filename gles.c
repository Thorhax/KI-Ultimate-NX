// gles.c: OpenGL ES 3 for the page's WebGL canvases (three.js scenes, the game's own small WebGL views): Mesa (nouveau)
// on the Switch next to deko3d, the system's EGL without a window on the PC. Each WebGL context is its own GL context
// (contexts share nothing, as in a browser), none has a surface: a canvas draws into framebuffer objects js/webgl.js
// makes, and present() reads them back for the page. nx.gles.* takes plain numbers, strings and typed arrays: js/webgl.js
// is the WebGL API (objects, overloads, WebGL's pixel-store rules) on top of it.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "gles.h"

static EGLDisplay dpy = EGL_NO_DISPLAY; static EGLConfig cfg; static char why[160]; static bool tried, up;
enum { CTX = 32 }; static EGLContext ctxs[CTX]; static int cur = -1;
static GLsync syncs[256];

const char *gles_error(void) { return why; }

bool gles_init(void) {
    if (tried) return up; tried = true;
#ifdef __SWITCH__
    dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
#else
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    if (gpd) dpy = gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    if (dpy == EGL_NO_DISPLAY) dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
#endif
    if (dpy == EGL_NO_DISPLAY) { snprintf(why, sizeof why, "no EGL display"); return false; }
    if (!eglInitialize(dpy, NULL, NULL)) { snprintf(why, sizeof why, "eglInitialize 0x%x", eglGetError()); return false; }
    if (!eglBindAPI(EGL_OPENGL_ES_API)) { snprintf(why, sizeof why, "eglBindAPI 0x%x", eglGetError()); return false; }
    EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, 0, EGL_NONE }; EGLint n = 0;
    if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || n < 1) { snprintf(why, sizeof why, "no ES3 config (0x%x)", eglGetError()); return false; }
    return up = true;
}

static int ctx_make(void) {
    if (!gles_init()) return -1; int i = 0; while (i < CTX && ctxs[i]) i++; if (i == CTX) { snprintf(why, sizeof why, "too many contexts"); return -1; }
    EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE };
    EGLContext x = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xa); if (x == EGL_NO_CONTEXT) { snprintf(why, sizeof why, "eglCreateContext 0x%x", eglGetError()); return -1; }
    ctxs[i] = x; return i;
}
static bool ctx_use(int i) {
    if (i == cur) return true; if (i < 0 || i >= CTX || !ctxs[i]) return false;
    if (!eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctxs[i])) { snprintf(why, sizeof why, "eglMakeCurrent 0x%x", eglGetError()); return false; }
    cur = i; return true;
}
const char *gles_query_ = "";   // the options (host.c sets it)
static void ctx_drop(int i) { if (i < 0 || i >= CTX || !ctxs[i]) return; if (cur == i) { eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); cur = -1; } eglDestroyContext(dpy, ctxs[i]); ctxs[i] = NULL; }

// at exit: every context gone and the display ended, which joins Mesa's own threads (hbmenu runs the next program in this
// same process: a thread left open gets the software closed with an error)
void gles_exit(void) { if (!up) return; for (int i = 0; i < CTX; i++) ctx_drop(i); eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglTerminate(dpy); eglReleaseThread(); up = false; tried = false; dpy = EGL_NO_DISPLAY; }
static GLuint shader(GLenum t, const char *s, char *log, int n) { GLuint h = glCreateShader(t); glShaderSource(h, 1, &s, NULL); glCompileShader(h); GLint ok = 0; glGetShaderiv(h, GL_COMPILE_STATUS, &ok); if (!ok) glGetShaderInfoLog(h, n, NULL, log); return h; }

// ?go=nx.print(nx.glesTest()): a blue 64x64 target, a red triangle over its middle, the pixels read back
void gles_test(char *out, int n) {
    int id = ctx_make(); if (id < 0 || !ctx_use(id)) { snprintf(out, n, "GLES none: %s", why); return; }
    GLuint tex, fb; glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &fb); glBindFramebuffer(GL_FRAMEBUFFER, fb); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER); char log[256] = "";
    GLuint vs = shader(GL_VERTEX_SHADER, "#version 300 es\nin vec2 p; void main(){ gl_Position = vec4(p, 0.0, 1.0); }", log, sizeof log);
    GLuint fs = shader(GL_FRAGMENT_SHADER, "#version 300 es\nprecision mediump float; out vec4 c; void main(){ c = vec4(1.0, 0.0, 0.0, 1.0); }", log, sizeof log);
    GLuint pr = glCreateProgram(); glAttachShader(pr, vs); glAttachShader(pr, fs); glBindAttribLocation(pr, 0, "p"); glLinkProgram(pr); GLint linked = 0; glGetProgramiv(pr, GL_LINK_STATUS, &linked);
    float v[] = { -.5f, -.5f, .5f, -.5f, 0, .5f }; GLuint vb; glGenBuffers(1, &vb); glBindBuffer(GL_ARRAY_BUFFER, vb); glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW);
    glViewport(0, 0, 64, 64); glClearColor(0, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT); glUseProgram(pr); glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0); glDrawArrays(GL_TRIANGLES, 0, 3);
    unsigned char px[64 * 64 * 4]; glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, px); GLenum e = glGetError();
    const unsigned char *m = px + (32 * 64 + 32) * 4, *k = px;
    snprintf(out, n, "GLES %s | %s | fbo 0x%x linked %d err 0x%x | middle %d,%d,%d,%d corner %d,%d,%d,%d%s%s", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION), st, linked, e,
             m[0], m[1], m[2], m[3], k[0], k[1], k[2], k[3], log[0] ? " | log " : "", log);
    ctx_drop(id);
}

// ---- nx.gles ----
#define GB(name) static JSValue gb_##name(JSContext *c, JSValueConst t, int n, JSValueConst *v)
static inline uint32_t U_(JSContext *c, JSValueConst x) { uint32_t r = 0; JS_ToUint32(c, &r, x); return r; }
static inline int32_t I_(JSContext *c, JSValueConst x) { int32_t r = 0; JS_ToInt32(c, &r, x); return r; }
static inline float F_(JSContext *c, JSValueConst x) { double r = 0; JS_ToFloat64(c, &r, x); return (float)r; }
static inline double D_(JSContext *c, JSValueConst x) { double r = 0; JS_ToFloat64(c, &r, x); return r; }
#define u(i) U_(c, v[i])
#define i_(i) I_(c, v[i])
#define f(i) F_(c, v[i])
#define b(i) ((GLboolean)JS_ToBool(c, v[i]))
#define V return JS_UNDEFINED
static const void *P(JSContext *c, JSValueConst x, size_t *len) { *len = 0; if (!JS_IsObject(x)) return NULL; return gl_bytes(c, x, len); }
#define S1(name, call) GB(name) { const char *s = JS_ToCString(c, v[1]); if (s) { call; JS_FreeCString(c, s); } V; }

GB(ok) { return JS_NewBool(c, gles_init()); }
GB(error) { return JS_NewString(c, why); }
GB(make) { return JS_NewInt32(c, ctx_make()); }
GB(use) { return JS_NewBool(c, ctx_use(i_(0))); }
GB(drop) { ctx_drop(i_(0)); V; }

GB(activeTexture) { glActiveTexture(u(0)); V; }
GB(attachShader) { glAttachShader(u(0), u(1)); V; }
GB(bindAttribLocation) { const char *s = JS_ToCString(c, v[2]); if (s) { glBindAttribLocation(u(0), u(1), s); JS_FreeCString(c, s); } V; }
GB(bindBuffer) { glBindBuffer(u(0), u(1)); V; }
GB(bindBufferBase) { glBindBufferBase(u(0), u(1), u(2)); V; }
GB(bindBufferRange) { glBindBufferRange(u(0), u(1), u(2), (GLintptr)D_(c, v[3]), (GLsizeiptr)D_(c, v[4])); V; }
GB(bindFramebuffer) { glBindFramebuffer(u(0), u(1)); V; }
GB(bindRenderbuffer) { glBindRenderbuffer(u(0), u(1)); V; }
GB(bindTexture) { glBindTexture(u(0), u(1)); V; }
GB(bindVertexArray) { glBindVertexArray(u(0)); V; }
GB(blendColor) { glBlendColor(f(0), f(1), f(2), f(3)); V; }
GB(blendEquation) { glBlendEquation(u(0)); V; }
GB(blendEquationSeparate) { glBlendEquationSeparate(u(0), u(1)); V; }
GB(blendFunc) { glBlendFunc(u(0), u(1)); V; }
GB(blendFuncSeparate) { glBlendFuncSeparate(u(0), u(1), u(2), u(3)); V; }
GB(blitFramebuffer) { glBlitFramebuffer(i_(0), i_(1), i_(2), i_(3), i_(4), i_(5), i_(6), i_(7), u(8), u(9)); V; }
GB(bufferData) { size_t l; if (JS_IsNumber(v[1])) glBufferData(u(0), (GLsizeiptr)D_(c, v[1]), NULL, u(2)); else { const void *p = P(c, v[1], &l); glBufferData(u(0), l, p, u(2)); } V; }
GB(bufferSubData) { size_t l; const void *p = P(c, v[2], &l); if (p) glBufferSubData(u(0), (GLintptr)D_(c, v[1]), l, p); V; }
GB(getBufferSubData) { size_t l; void *d = (void *)P(c, v[2], &l); if (!d || !l) V; void *m = glMapBufferRange(u(0), (GLintptr)D_(c, v[1]), l, GL_MAP_READ_BIT); if (m) { memcpy(d, m, l); glUnmapBuffer(u(0)); } V; }
GB(checkFramebufferStatus) { return JS_NewUint32(c, glCheckFramebufferStatus(u(0))); }
GB(clear) { glClear(u(0)); V; }
GB(clearBufferfv) { size_t l; const void *p = P(c, v[2], &l); if (p) glClearBufferfv(u(0), i_(1), p); V; }
GB(clearBufferiv) { size_t l; const void *p = P(c, v[2], &l); if (p) glClearBufferiv(u(0), i_(1), p); V; }
GB(clearBufferuiv) { size_t l; const void *p = P(c, v[2], &l); if (p) glClearBufferuiv(u(0), i_(1), p); V; }
GB(clearBufferfi) { glClearBufferfi(u(0), i_(1), f(2), i_(3)); V; }
GB(clearColor) { glClearColor(f(0), f(1), f(2), f(3)); V; }
GB(clearDepth) { glClearDepthf(f(0)); V; }
GB(clearStencil) { glClearStencil(i_(0)); V; }
GB(colorMask) { glColorMask(b(0), b(1), b(2), b(3)); V; }
GB(compileShader) { glCompileShader(u(0)); V; }
GB(compressedTexImage2D) { size_t l; const void *p = P(c, v[6], &l); glCompressedTexImage2D(u(0), i_(1), u(2), i_(3), i_(4), i_(5), l, p); V; }
GB(compressedTexSubImage2D) { size_t l; const void *p = P(c, v[7], &l); glCompressedTexSubImage2D(u(0), i_(1), i_(2), i_(3), i_(4), i_(5), u(6), l, p); V; }
GB(compressedTexImage3D) { size_t l; const void *p = P(c, v[7], &l); glCompressedTexImage3D(u(0), i_(1), u(2), i_(3), i_(4), i_(5), i_(6), l, p); V; }
GB(compressedTexSubImage3D) { size_t l; const void *p = P(c, v[9], &l); glCompressedTexSubImage3D(u(0), i_(1), i_(2), i_(3), i_(4), i_(5), i_(6), i_(7), u(8), l, p); V; }
GB(copyTexImage2D) { glCopyTexImage2D(u(0), i_(1), u(2), i_(3), i_(4), i_(5), i_(6), i_(7)); V; }
GB(copyTexSubImage2D) { glCopyTexSubImage2D(u(0), i_(1), i_(2), i_(3), i_(4), i_(5), i_(6), i_(7)); V; }
GB(copyTexSubImage3D) { glCopyTexSubImage3D(u(0), i_(1), i_(2), i_(3), i_(4), i_(5), i_(6), i_(7), i_(8)); V; }
#define GEN(name, fn) GB(name) { GLuint x = 0; fn(1, &x); return JS_NewUint32(c, x); }
#define DEL(name, fn) GB(name) { GLuint x = u(0); if (x) fn(1, &x); V; }
GEN(createBuffer, glGenBuffers) GEN(createFramebuffer, glGenFramebuffers) GEN(createRenderbuffer, glGenRenderbuffers) GEN(createTexture, glGenTextures)
GEN(createVertexArray, glGenVertexArrays) GEN(createQuery, glGenQueries) GEN(createSampler, glGenSamplers) GEN(createTransformFeedback, glGenTransformFeedbacks)
DEL(deleteBuffer, glDeleteBuffers) DEL(deleteFramebuffer, glDeleteFramebuffers) DEL(deleteRenderbuffer, glDeleteRenderbuffers) DEL(deleteTexture, glDeleteTextures)
DEL(deleteVertexArray, glDeleteVertexArrays) DEL(deleteQuery, glDeleteQueries) DEL(deleteSampler, glDeleteSamplers) DEL(deleteTransformFeedback, glDeleteTransformFeedbacks)
GB(createProgram) { return JS_NewUint32(c, glCreateProgram()); }
GB(createShader) { return JS_NewUint32(c, glCreateShader(u(0))); }
GB(deleteProgram) { if (u(0)) glDeleteProgram(u(0)); V; }
GB(deleteShader) { if (u(0)) glDeleteShader(u(0)); V; }
GB(cullFace) { glCullFace(u(0)); V; }
GB(depthFunc) { glDepthFunc(u(0)); V; }
GB(depthMask) { glDepthMask(b(0)); V; }
GB(depthRange) { glDepthRangef(f(0), f(1)); V; }
GB(detachShader) { glDetachShader(u(0), u(1)); V; }
GB(disable) { glDisable(u(0)); V; }
GB(enable) { glEnable(u(0)); V; }
GB(isEnabled) { return JS_NewBool(c, glIsEnabled(u(0))); }
GB(disableVertexAttribArray) { glDisableVertexAttribArray(u(0)); V; }
GB(enableVertexAttribArray) { glEnableVertexAttribArray(u(0)); V; }
// Mesa holds a context's commands until a flush (the canvas's picture is taken at the page's paint, its read at the next
// frame's start): three.js issuing the Arcade Ladders closet's ~150 draws took ~32 ms of script on the Switch with the GPU
// idle, then the read waited 8-17 ms for it. A flush every K draws (&glflush=K, default 16; 0: none) starts the GPU on
// the first ones while the script issues the rest
static int flush_k = -1, flush_n;
static void drawn(void) { if (flush_k < 0) { const char *q = strstr(gles_query_, "glflush="); flush_k = q ? atoi(q + 8) : 16; } if (flush_k > 0 && ++flush_n >= flush_k) { flush_n = 0; glFlush(); } }
GB(drawArrays) { glDrawArrays(u(0), i_(1), i_(2)); drawn(); V; }
GB(drawArraysInstanced) { glDrawArraysInstanced(u(0), i_(1), i_(2), i_(3)); drawn(); V; }
GB(drawElements) { glDrawElements(u(0), i_(1), u(2), (const void *)(intptr_t)D_(c, v[3])); drawn(); V; }
GB(drawElementsInstanced) { glDrawElementsInstanced(u(0), i_(1), u(2), (const void *)(intptr_t)D_(c, v[3]), i_(4)); drawn(); V; }
GB(drawRangeElements) { glDrawRangeElements(u(0), u(1), u(2), i_(3), u(4), (const void *)(intptr_t)D_(c, v[5])); drawn(); V; }
GB(drawBuffers) { size_t l; const GLenum *p = P(c, v[0], &l); glDrawBuffers(l / 4, p); V; }
GB(finish) { glFinish(); V; }
GB(flush) { glFlush(); V; }
GB(framebufferRenderbuffer) { glFramebufferRenderbuffer(u(0), u(1), u(2), u(3)); V; }
GB(framebufferTexture2D) { glFramebufferTexture2D(u(0), u(1), u(2), u(3), i_(4)); V; }
GB(framebufferTextureLayer) { glFramebufferTextureLayer(u(0), u(1), u(2), i_(3), i_(4)); V; }
GB(frontFace) { glFrontFace(u(0)); V; }
GB(generateMipmap) { glGenerateMipmap(u(0)); V; }
static JSValue active(JSContext *c, GLuint p, GLuint i, bool uni) { char name[256]; GLsizei l = 0; GLint sz = 0; GLenum ty = 0; name[0] = 0;
    if (uni) glGetActiveUniform(p, i, sizeof name, &l, &sz, &ty, name); else glGetActiveAttrib(p, i, sizeof name, &l, &sz, &ty, name); if (!ty) return JS_NULL;
    JSValue a = JS_NewArray(c); JS_SetPropertyUint32(c, a, 0, JS_NewStringLen(c, name, l)); JS_SetPropertyUint32(c, a, 1, JS_NewInt32(c, sz)); JS_SetPropertyUint32(c, a, 2, JS_NewUint32(c, ty)); return a; }
GB(getActiveAttrib) { return active(c, u(0), u(1), false); }
GB(getActiveUniform) { return active(c, u(0), u(1), true); }
GB(getAttribLocation) { const char *s = JS_ToCString(c, v[1]); int r = s ? glGetAttribLocation(u(0), s) : -1; if (s) JS_FreeCString(c, s); return JS_NewInt32(c, r); }
GB(getUniformLocation) { const char *s = JS_ToCString(c, v[1]); int r = s ? glGetUniformLocation(u(0), s) : -1; if (s) JS_FreeCString(c, s); return JS_NewInt32(c, r); }
GB(getUniformBlockIndex) { const char *s = JS_ToCString(c, v[1]); GLuint r = s ? glGetUniformBlockIndex(u(0), s) : GL_INVALID_INDEX; if (s) JS_FreeCString(c, s); return JS_NewUint32(c, r); }
GB(getActiveUniformBlockParameter) { GLint r = 0; glGetActiveUniformBlockiv(u(0), u(1), u(2), &r); return JS_NewInt32(c, r); }
GB(getActiveUniformBlockName) { char s[256]; GLsizei l = 0; s[0] = 0; glGetActiveUniformBlockName(u(0), u(1), sizeof s, &l, s); return JS_NewStringLen(c, s, l); }
GB(getError) { return JS_NewUint32(c, glGetError()); }
static JSValue log_of(JSContext *c, GLuint x, bool prog) { GLint l = 0; if (prog) glGetProgramiv(x, GL_INFO_LOG_LENGTH, &l); else glGetShaderiv(x, GL_INFO_LOG_LENGTH, &l); if (l <= 0) return JS_NewString(c, "");
    char *s = malloc(l + 1); s[0] = 0; GLsizei got = 0; if (prog) glGetProgramInfoLog(x, l + 1, &got, s); else glGetShaderInfoLog(x, l + 1, &got, s); JSValue r = JS_NewStringLen(c, s, got); free(s); return r; }
GB(getProgramInfoLog) { return log_of(c, u(0), true); }
GB(getShaderInfoLog) { return log_of(c, u(0), false); }
GB(getShaderSource) { GLint l = 0; glGetShaderiv(u(0), GL_SHADER_SOURCE_LENGTH, &l); if (l <= 0) return JS_NewString(c, ""); char *s = malloc(l + 1); GLsizei got = 0; glGetShaderSource(u(0), l + 1, &got, s); JSValue r = JS_NewStringLen(c, s, got); free(s); return r; }
GB(getProgramParameter) { GLint r = 0; glGetProgramiv(u(0), u(1), &r); return JS_NewInt32(c, r); }
GB(getShaderParameter) { GLint r = 0; glGetShaderiv(u(0), u(1), &r); return JS_NewInt32(c, r); }
GB(getShaderPrecisionFormat) { GLint rg[2] = {0, 0}, pr = 0; glGetShaderPrecisionFormat(u(0), u(1), rg, &pr); JSValue a = JS_NewArray(c); JS_SetPropertyUint32(c, a, 0, JS_NewInt32(c, rg[0])); JS_SetPropertyUint32(c, a, 1, JS_NewInt32(c, rg[1])); JS_SetPropertyUint32(c, a, 2, JS_NewInt32(c, pr)); return a; }
GB(getParameterI) { GLint r[4] = {0}; glGetIntegerv(u(0), r); return JS_NewInt32(c, r[0]); }
GB(getParameterIv) { GLint r[16] = {0}; int k = i_(1); if (k < 1 || k > 16) k = 1; glGetIntegerv(u(0), r); JSValue a = JS_NewArray(c); for (int j = 0; j < k; j++) JS_SetPropertyUint32(c, a, j, JS_NewInt32(c, r[j])); return a; }
GB(getParameterF) { GLfloat r[4] = {0}; glGetFloatv(u(0), r); return JS_NewFloat64(c, r[0]); }
GB(getParameterFv) { GLfloat r[16] = {0}; int k = i_(1); if (k < 1 || k > 16) k = 1; glGetFloatv(u(0), r); JSValue a = JS_NewArray(c); for (int j = 0; j < k; j++) JS_SetPropertyUint32(c, a, j, JS_NewFloat64(c, r[j])); return a; }
GB(getString) { const char *s = (const char *)glGetString(u(0)); return JS_NewString(c, s ? s : ""); }
GB(getStringi) { const char *s = (const char *)glGetStringi(u(0), u(1)); return s ? JS_NewString(c, s) : JS_NULL; }
GB(getInternalformatParameter) { GLint r[16] = {0}, k = 0; glGetInternalformativ(u(0), u(1), GL_NUM_SAMPLE_COUNTS, 1, &k); if (u(2) == GL_SAMPLES) { if (k > 16) k = 16; glGetInternalformativ(u(0), u(1), GL_SAMPLES, k, r); } else { glGetInternalformativ(u(0), u(1), u(2), 1, r); k = 1; }
    JSValue a = JS_NewArray(c); for (int j = 0; j < k; j++) JS_SetPropertyUint32(c, a, j, JS_NewInt32(c, r[j])); return a; }
GB(getTexParameter) { GLint r = 0; glGetTexParameteriv(u(0), u(1), &r); return JS_NewInt32(c, r); }
GB(getFramebufferAttachmentParameter) { GLint r = 0; glGetFramebufferAttachmentParameteriv(u(0), u(1), u(2), &r); return JS_NewInt32(c, r); }
GB(getRenderbufferParameter) { GLint r = 0; glGetRenderbufferParameteriv(u(0), u(1), &r); return JS_NewInt32(c, r); }
GB(hint) { glHint(u(0), u(1)); V; }
GB(invalidateFramebuffer) { size_t l; const GLenum *p = P(c, v[1], &l); if (p) glInvalidateFramebuffer(u(0), l / 4, p); V; }
GB(lineWidth) { glLineWidth(f(0)); V; }
GB(linkProgram) { glLinkProgram(u(0)); V; }
GB(pixelStorei) { glPixelStorei(u(0), i_(1)); V; }
GB(polygonOffset) { glPolygonOffset(f(0), f(1)); V; }
GB(readBuffer) { glReadBuffer(u(0)); V; }
GB(readPixels) { size_t l; if (JS_IsNumber(v[6])) glReadPixels(i_(0), i_(1), i_(2), i_(3), u(4), u(5), (void *)(intptr_t)D_(c, v[6])); else { void *p = (void *)P(c, v[6], &l); if (p) glReadPixels(i_(0), i_(1), i_(2), i_(3), u(4), u(5), p); } V; }
GB(renderbufferStorage) { glRenderbufferStorage(u(0), u(1), i_(2), i_(3)); V; }
GB(renderbufferStorageMultisample) { glRenderbufferStorageMultisample(u(0), i_(1), u(2), i_(3), i_(4)); V; }
GB(sampleCoverage) { glSampleCoverage(f(0), b(1)); V; }
GB(scissor) { glScissor(i_(0), i_(1), i_(2), i_(3)); V; }
GB(shaderSource) { const char *s = JS_ToCString(c, v[1]); if (s) { glShaderSource(u(0), 1, &s, NULL); JS_FreeCString(c, s); } V; }
GB(stencilFunc) { glStencilFunc(u(0), i_(1), u(2)); V; }
GB(stencilFuncSeparate) { glStencilFuncSeparate(u(0), u(1), i_(2), u(3)); V; }
GB(stencilMask) { glStencilMask(u(0)); V; }
GB(stencilMaskSeparate) { glStencilMaskSeparate(u(0), u(1)); V; }
GB(stencilOp) { glStencilOp(u(0), u(1), u(2)); V; }
GB(stencilOpSeparate) { glStencilOpSeparate(u(0), u(1), u(2), u(3)); V; }
GB(texParameterf) { glTexParameterf(u(0), u(1), f(2)); V; }
GB(texParameteri) { glTexParameteri(u(0), u(1), i_(2)); V; }
GB(texStorage2D) { glTexStorage2D(u(0), i_(1), u(2), i_(3), i_(4)); V; }
GB(texStorage3D) { glTexStorage3D(u(0), i_(1), u(2), i_(3), i_(4), i_(5)); V; }
GB(samplerParameteri) { glSamplerParameteri(u(0), u(1), i_(2)); V; }
GB(samplerParameterf) { glSamplerParameterf(u(0), u(1), f(2)); V; }
GB(bindSampler) { glBindSampler(u(0), u(1)); V; }

// bytes per pixel of a format/type pair (the uploads below), 0 if not one of these
static int bpp(GLenum fmt, GLenum ty) { int ch = fmt == GL_RGBA || fmt == GL_RGBA_INTEGER ? 4 : fmt == GL_RGB || fmt == GL_RGB_INTEGER ? 3 : fmt == GL_RG || fmt == GL_RG_INTEGER || fmt == GL_LUMINANCE_ALPHA ? 2 : 1;
    int sz = ty == GL_UNSIGNED_BYTE || ty == GL_BYTE ? 1 : ty == GL_UNSIGNED_SHORT || ty == GL_SHORT || ty == GL_HALF_FLOAT || ty == 0x8D61 ? 2 : ty == GL_FLOAT || ty == GL_UNSIGNED_INT || ty == GL_INT ? 4 : 0;
    if (ty == GL_UNSIGNED_SHORT_5_6_5 || ty == GL_UNSIGNED_SHORT_4_4_4_4 || ty == GL_UNSIGNED_SHORT_5_5_5_1) return 2; if (ty == GL_UNSIGNED_INT_2_10_10_10_REV || ty == GL_UNSIGNED_INT_10F_11F_11F_REV || ty == GL_UNSIGNED_INT_5_9_9_9_REV || ty == GL_UNSIGNED_INT_24_8) return 4; return ch * sz; }
static uint8_t *tmp; static size_t tmp_n;
static uint8_t *room(size_t n) { if (tmp_n < n) { free(tmp); tmp = malloc(tmp_n = n); } return tmp; }
// rows upside down (UNPACK_FLIP_Y_WEBGL), with the unpack alignment of the bound state
static const void *flipped(const void *p, int w, int h, int depth, GLenum fmt, GLenum ty) {
    GLint al = 4; glGetIntegerv(GL_UNPACK_ALIGNMENT, &al); size_t row = (size_t)w * bpp(fmt, ty); if (!row) return p; size_t st = (row + al - 1) / al * al; uint8_t *d = room(st * h * depth);
    for (int z = 0; z < depth; z++) for (int y = 0; y < h; y++) memcpy(d + (z * h + y) * st, (const uint8_t *)p + (z * h + (h - 1 - y)) * st, row); return d; }
// texImage2D/texSubImage2D from typed data: (target, level, ifmt|x, w|y, ..., fmt, type, data | null | pbo offset, flipY)
GB(texImage2D) { size_t l; GLenum fmt = u(6), ty = u(7); const void *p = JS_IsNumber(v[8]) ? (const void *)(intptr_t)D_(c, v[8]) : P(c, v[8], &l); if (p && !JS_IsNumber(v[8]) && JS_ToBool(c, v[9])) p = flipped(p, i_(3), i_(4), 1, fmt, ty);
    glTexImage2D(u(0), i_(1), i_(2), i_(3), i_(4), i_(5), fmt, ty, p); V; }
GB(texSubImage2D) { size_t l; GLenum fmt = u(6), ty = u(7); const void *p = JS_IsNumber(v[8]) ? (const void *)(intptr_t)D_(c, v[8]) : P(c, v[8], &l); if (!p && !JS_IsNumber(v[8])) V; if (!JS_IsNumber(v[8]) && JS_ToBool(c, v[9])) p = flipped(p, i_(4), i_(5), 1, fmt, ty);
    glTexSubImage2D(u(0), i_(1), i_(2), i_(3), i_(4), i_(5), fmt, ty, p); V; }
GB(texImage3D) { size_t l; GLenum fmt = u(7), ty = u(8); const void *p = JS_IsNumber(v[9]) ? (const void *)(intptr_t)D_(c, v[9]) : P(c, v[9], &l); if (p && !JS_IsNumber(v[9]) && JS_ToBool(c, v[10])) p = flipped(p, i_(3), i_(4), i_(5), fmt, ty);
    glTexImage3D(u(0), i_(1), i_(2), i_(3), i_(4), i_(5), i_(6), fmt, ty, p); V; }
GB(texSubImage3D) { size_t l; GLenum fmt = u(8), ty = u(9); const void *p = JS_IsNumber(v[10]) ? (const void *)(intptr_t)D_(c, v[10]) : P(c, v[10], &l); if (!p && !JS_IsNumber(v[10])) V; if (!JS_IsNumber(v[10]) && JS_ToBool(c, v[11])) p = flipped(p, i_(5), i_(6), i_(7), fmt, ty);
    glTexSubImage3D(u(0), i_(1), i_(2), i_(3), i_(4), i_(5), i_(6), i_(7), fmt, ty, p); V; }
// an image (Bitmap, canvas, ImageData, img) as RGBA bytes in the asked format, flipped and (un)premultiplied as WebGL's
// pixel store says. The result: room(), w, h
static const uint8_t *image_px(JSContext *c, JSValueConst o, GLenum fmt, GLenum ty, bool flip, bool premul, int *W, int *H) {
    int w = 0, h = 0; bool pm = false; const uint8_t *s = gl_image(c, o, &w, &h, &pm); *W = w; *H = h; if (!s || w <= 0 || h <= 0) return NULL;
    if (ty != GL_UNSIGNED_BYTE) return NULL; int ch = fmt == GL_RGBA ? 4 : fmt == GL_RGB ? 3 : fmt == GL_LUMINANCE_ALPHA || fmt == GL_RG ? 2 : fmt == GL_ALPHA || fmt == GL_LUMINANCE || fmt == GL_RED ? 1 : 0; if (!ch) return NULL;
    size_t row = (size_t)w * ch; uint8_t *d = room(row * h + 4);
    for (int y = 0; y < h; y++) { const uint8_t *sp = s + (size_t)(flip ? h - 1 - y : y) * w * 4; uint8_t *dp = d + row * y;
        for (int x = 0; x < w; x++, sp += 4) { unsigned r = sp[0], g = sp[1], bl = sp[2], a = sp[3];
            if (premul && !pm) { r = (r * a + 127) / 255; g = (g * a + 127) / 255; bl = (bl * a + 127) / 255; } else if (!premul && pm && a && a < 255) { r = r * 255 / a; g = g * 255 / a; bl = bl * 255 / a; if (r > 255) r = 255; if (g > 255) g = 255; if (bl > 255) bl = 255; }
            if (ch == 4) { dp[0] = r; dp[1] = g; dp[2] = bl; dp[3] = a; dp += 4; } else if (ch == 3) { dp[0] = r; dp[1] = g; dp[2] = bl; dp += 3; }
            else if (ch == 2) { dp[0] = fmt == GL_RG ? r : r; dp[1] = fmt == GL_RG ? g : a; dp += 2; } else { *dp++ = fmt == GL_ALPHA ? a : r; } } }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1); return d; }
static void restore_align(void) { glPixelStorei(GL_UNPACK_ALIGNMENT, 4); }   // js/webgl.js sets it back to its own value after
// (target, level, ifmt, fmt, type, image, flipY, premultiply) -> [w, h] or null
GB(texImage2DImage) { int w, h; const uint8_t *p = image_px(c, v[5], u(3), u(4), JS_ToBool(c, v[6]), JS_ToBool(c, v[7]), &w, &h); if (!p) return JS_NULL;
    glTexImage2D(u(0), i_(1), i_(2), w, h, 0, u(3), u(4), p); restore_align(); JSValue a = JS_NewArray(c); JS_SetPropertyUint32(c, a, 0, JS_NewInt32(c, w)); JS_SetPropertyUint32(c, a, 1, JS_NewInt32(c, h)); return a; }
// (target, level, x, y, fmt, type, image, flipY, premultiply)
GB(texSubImage2DImage) { int w, h; const uint8_t *p = image_px(c, v[6], u(4), u(5), JS_ToBool(c, v[7]), JS_ToBool(c, v[8]), &w, &h); if (!p) return JS_FALSE;
    glTexSubImage2D(u(0), i_(1), i_(2), i_(3), w, h, u(4), u(5), p); restore_align(); return JS_TRUE; }
// (target, level, x, y, z, fmt, type, image, flipY, premultiply): one layer
GB(texSubImage3DImage) { int w, h; const uint8_t *p = image_px(c, v[7], u(5), u(6), JS_ToBool(c, v[8]), JS_ToBool(c, v[9]), &w, &h); if (!p) return JS_FALSE;
    glTexSubImage3D(u(0), i_(1), i_(2), i_(3), i_(4), w, h, 1, u(5), u(6), p); restore_align(); return JS_TRUE; }
// image size without uploading (texStorage2D needs it first)
GB(imageSize) { int w = 0, h = 0; bool pm; if (!gl_image(c, v[0], &w, &h, &pm)) return JS_NULL; JSValue a = JS_NewArray(c); JS_SetPropertyUint32(c, a, 0, JS_NewInt32(c, w)); JS_SetPropertyUint32(c, a, 1, JS_NewInt32(c, h)); return a; }

#define UF(name, fn, ...) GB(name) { fn(i_(0), __VA_ARGS__); V; }
UF(uniform1f, glUniform1f, f(1)) UF(uniform2f, glUniform2f, f(1), f(2)) UF(uniform3f, glUniform3f, f(1), f(2), f(3)) UF(uniform4f, glUniform4f, f(1), f(2), f(3), f(4))
UF(uniform1i, glUniform1i, i_(1)) UF(uniform2i, glUniform2i, i_(1), i_(2)) UF(uniform3i, glUniform3i, i_(1), i_(2), i_(3)) UF(uniform4i, glUniform4i, i_(1), i_(2), i_(3), i_(4))
UF(uniform1ui, glUniform1ui, u(1)) UF(uniform2ui, glUniform2ui, u(1), u(2)) UF(uniform3ui, glUniform3ui, u(1), u(2), u(3)) UF(uniform4ui, glUniform4ui, u(1), u(2), u(3), u(4))
#define UV(name, fn, k, T) GB(name) { size_t l; const T *p = P(c, v[1], &l); if (p && l >= 4 * k) fn(i_(0), l / (4 * k), p); V; }
UV(uniform1fv, glUniform1fv, 1, GLfloat) UV(uniform2fv, glUniform2fv, 2, GLfloat) UV(uniform3fv, glUniform3fv, 3, GLfloat) UV(uniform4fv, glUniform4fv, 4, GLfloat)
UV(uniform1iv, glUniform1iv, 1, GLint) UV(uniform2iv, glUniform2iv, 2, GLint) UV(uniform3iv, glUniform3iv, 3, GLint) UV(uniform4iv, glUniform4iv, 4, GLint)
UV(uniform1uiv, glUniform1uiv, 1, GLuint) UV(uniform2uiv, glUniform2uiv, 2, GLuint) UV(uniform3uiv, glUniform3uiv, 3, GLuint) UV(uniform4uiv, glUniform4uiv, 4, GLuint)
#define UM(name, fn, k) GB(name) { size_t l; const GLfloat *p = P(c, v[2], &l); if (p && l >= 4 * k) fn(i_(0), l / (4 * k), b(1), p); V; }
UM(uniformMatrix2fv, glUniformMatrix2fv, 4) UM(uniformMatrix3fv, glUniformMatrix3fv, 9) UM(uniformMatrix4fv, glUniformMatrix4fv, 16)
UM(uniformMatrix2x3fv, glUniformMatrix2x3fv, 6) UM(uniformMatrix3x2fv, glUniformMatrix3x2fv, 6) UM(uniformMatrix2x4fv, glUniformMatrix2x4fv, 8)
UM(uniformMatrix4x2fv, glUniformMatrix4x2fv, 8) UM(uniformMatrix3x4fv, glUniformMatrix3x4fv, 12) UM(uniformMatrix4x3fv, glUniformMatrix4x3fv, 12)
GB(uniformBlockBinding) { glUniformBlockBinding(u(0), u(1), u(2)); V; }
GB(useProgram) { glUseProgram(u(0)); V; }
GB(validateProgram) { glValidateProgram(u(0)); V; }
GB(vertexAttrib4f) { glVertexAttrib4f(u(0), f(1), f(2), f(3), f(4)); V; }
GB(vertexAttribDivisor) { glVertexAttribDivisor(u(0), u(1)); V; }
GB(vertexAttribIPointer) { glVertexAttribIPointer(u(0), i_(1), u(2), i_(3), (const void *)(intptr_t)D_(c, v[4])); V; }
GB(vertexAttribPointer) { glVertexAttribPointer(u(0), i_(1), u(2), b(3), i_(4), (const void *)(intptr_t)D_(c, v[5])); V; }
GB(viewport) { glViewport(i_(0), i_(1), i_(2), i_(3)); V; }
GB(fenceSync) { int i = 0; while (i < 256 && syncs[i]) i++; if (i == 256) return JS_NewInt32(c, -1); syncs[i] = glFenceSync(u(0), u(1)); return JS_NewInt32(c, syncs[i] ? i : -1); }
GB(deleteSync) { int i = i_(0); if (i >= 0 && i < 256 && syncs[i]) { glDeleteSync(syncs[i]); syncs[i] = NULL; } V; }
GB(clientWaitSync) { int i = i_(0); if (i < 0 || i >= 256 || !syncs[i]) return JS_NewUint32(c, GL_WAIT_FAILED); return JS_NewUint32(c, glClientWaitSync(syncs[i], u(1), (GLuint64)D_(c, v[2]))); }
GB(getSyncParameter) { int i = i_(0); GLint r = 0; if (i >= 0 && i < 256 && syncs[i]) glGetSynciv(syncs[i], u(1), 1, NULL, &r); return JS_NewInt32(c, r); }

// present(msaa fb | 0, colour fb, w, h, dst Uint8Array of w*h*4, mode[, x, y, rw, rh]): the canvas's picture, rows top first, RGBA as the
// page wants it, premultiplied (mode 0: an opaque canvas, alpha 255; 1: drawn premultiplied; 2: drawn straight). The multisampled buffer is resolved into the colour one
// first. The bindings and scissor test of the context are put back. With x, y, rw, rh (rows counted from the top): only that
// part, resolved, read and packed into dst (rw*rh*4), for a texture updated in place (Santa Jago's sweets, overrides.js)
GB(present) { GLuint ms = u(0), fb = u(1); int w = i_(2), h = i_(3); size_t l; uint8_t *d = (uint8_t *)P(c, v[4], &l); int mode = i_(5);
    int rx = 0, ry = 0, rw = w, rh = h; if (n >= 10) { rx = i_(6); ry = i_(7); rw = i_(8); rh = i_(9); if (rx < 0 || ry < 0 || rw < 1 || rh < 1 || rx + rw > w || ry + rh > h) V; }
    if (!d || l < (size_t)rw * rh * 4) V; const int gy = h - ry - rh;   // GL counts rows from the bottom
    GLint rf = 0, df = 0, pb = 0, al = 4; glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rf); glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &df); glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pb); glGetIntegerv(GL_PACK_ALIGNMENT, &al);
    GLboolean sc = glIsEnabled(GL_SCISSOR_TEST); if (sc) glDisable(GL_SCISSOR_TEST);
    if (ms) { glBindFramebuffer(GL_READ_FRAMEBUFFER, ms); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb); glBlitFramebuffer(rx, gy, rx + rw, gy + rh, rx, gy, rx + rw, gy + rh, GL_COLOR_BUFFER_BIT, GL_NEAREST); }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb); if (pb) glBindBuffer(GL_PIXEL_PACK_BUFFER, 0); glPixelStorei(GL_PACK_ALIGNMENT, 4);
    static int rbt = -1; if (rbt < 0) rbt = getenv("KI_RBTIME") || strstr(gles_query_, "rbtime") ? 1 : 0; struct timespec t0, t1, t2, t3; if (rbt) { clock_gettime(CLOCK_MONOTONIC, &t0); glFinish(); clock_gettime(CLOCK_MONOTONIC, &t1); }
    uint8_t *r = room((size_t)rw * rh * 4); glReadPixels(rx, gy, rw, rh, GL_RGBA, GL_UNSIGNED_BYTE, r);
    if (rbt) clock_gettime(CLOCK_MONOTONIC, &t2);
    for (int y = 0; y < rh; y++) { const uint8_t *s = r + (size_t)(rh - 1 - y) * rw * 4; uint8_t *o = d + (size_t)y * rw * 4; if (mode == 1) memcpy(o, s, (size_t)rw * 4); else if (mode == 0) for (int x = 0; x < rw; x++, s += 4, o += 4) { o[0] = s[0]; o[1] = s[1]; o[2] = s[2]; o[3] = 255; }
        else for (int x = 0; x < rw; x++, s += 4, o += 4) { unsigned a = s[3]; o[0] = (s[0] * a + 127) / 255; o[1] = (s[1] * a + 127) / 255; o[2] = (s[2] * a + 127) / 255; o[3] = a; } }
    if (rbt) { clock_gettime(CLOCK_MONOTONIC, &t3); static int k; static double a1, a2, a3; a1 += (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6; a2 += (t2.tv_sec - t1.tv_sec) * 1e3 + (t2.tv_nsec - t1.tv_nsec) / 1e6; a3 += (t3.tv_sec - t2.tv_sec) * 1e3 + (t3.tv_nsec - t2.tv_nsec) / 1e6;
        if (++k == 20) { gl_say("rbtime %dx%d: gpu wait %.1f ms, glReadPixels %.1f ms, flip %.1f ms (mean of 20)", rw, rh, a1 / k, a2 / k, a3 / k); k = 0; a1 = a2 = a3 = 0; } }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, rf); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, df); if (pb) glBindBuffer(GL_PIXEL_PACK_BUFFER, pb); glPixelStorei(GL_PACK_ALIGNMENT, al); if (sc) glEnable(GL_SCISSOR_TEST); V; }
// straight(src premultiplied sw x sh, dst straight dw x dh): the canvas's own pixels (2D drawImage, textures of other
// contexts), scaled nearest when the framebuffer is smaller than the canvas
GB(straight) { size_t l1, l2; const uint8_t *s = P(c, v[0], &l1); uint8_t *d = (uint8_t *)P(c, v[3], &l2); int sw = i_(1), sh = i_(2), dw = i_(4), dh = i_(5); if (!s || !d || l1 < (size_t)sw * sh * 4 || l2 < (size_t)dw * dh * 4) V;
    for (int y = 0; y < dh; y++) { const uint8_t *row = s + (size_t)(y * sh / dh) * sw * 4; uint8_t *o = d + (size_t)y * dw * 4;
        for (int x = 0; x < dw; x++, o += 4) { const uint8_t *p = row + (size_t)(x * sw / dw) * 4; unsigned a = p[3]; if (a == 255 || !a) { memcpy(o, p, 4); continue; } unsigned r = p[0] * 255 / a, g = p[1] * 255 / a, b2 = p[2] * 255 / a; o[0] = r > 255 ? 255 : r; o[1] = g > 255 ? 255 : g; o[2] = b2 > 255 ? 255 : b2; o[3] = a; } } V; }

// same(cache, value): three.js's uniform cache test (arraysEqual) in C: 1 when cache (a plain array) holds value (a plain
// array or a typed array) number for number; else value is copied into it from the first difference (0), or, when that cannot
// be done here (lengths differ, a hole, something not a number), -1 and three.js's copyArray does it. ~a quarter of three.js's
// time in the Arcade Ladders closet on the Switch went to these two loops in script
static bool num(JSValueConst x, double *d) { int t = JS_VALUE_GET_TAG(x); if (t == JS_TAG_INT) { *d = JS_VALUE_GET_INT(x); return true; } if (t == JS_TAG_FLOAT64) { *d = JS_VALUE_GET_FLOAT64(x); return true; } return false; }
GB(same) { JSValueConst a = v[0], b = v[1]; int64_t la, lb; if (JS_GetLength(c, a, &la) < 0 || JS_GetLength(c, b, &lb) < 0) { JS_FreeValue(c, JS_GetException(c)); return JS_NewInt32(c, -1); } if (la != lb) return JS_NewInt32(c, -1);
    int ty = JS_GetTypedArrayType(b); const uint8_t *tp = NULL; if (ty >= 0) { size_t off, bl, per; JSValue ab = JS_GetTypedArrayBuffer(c, b, &off, &bl, &per); size_t sz; uint8_t *p = JS_IsException(ab) ? NULL : JS_GetArrayBuffer(c, &sz, ab); JS_FreeValue(c, ab); if (!p) return JS_NewInt32(c, -1); tp = p + off; }
    for (int64_t i = 0; i < la; i++) { JSValue x = JS_GetPropertyInt64(c, a, i); double dx, dy; bool okx = num(x, &dx); JS_FreeValue(c, x); if (!okx) return JS_NewInt32(c, -1);
        if (tp) { switch (ty) { case JS_TYPED_ARRAY_FLOAT32: dy = ((const float *)tp)[i]; break; case JS_TYPED_ARRAY_FLOAT64: dy = ((const double *)tp)[i]; break; case JS_TYPED_ARRAY_INT32: dy = ((const int32_t *)tp)[i]; break; case JS_TYPED_ARRAY_UINT32: dy = ((const uint32_t *)tp)[i]; break; default: return JS_NewInt32(c, -1); } }
        else { JSValue y = JS_GetPropertyInt64(c, b, i); bool oky = num(y, &dy); JS_FreeValue(c, y); if (!oky) return JS_NewInt32(c, -1); }
        if (dx == dy) continue;
        for (int64_t k = i; k < la; k++) { JSValue y; if (tp) { double z; switch (ty) { case JS_TYPED_ARRAY_FLOAT32: z = ((const float *)tp)[k]; break; case JS_TYPED_ARRAY_FLOAT64: z = ((const double *)tp)[k]; break; case JS_TYPED_ARRAY_INT32: z = ((const int32_t *)tp)[k]; break; default: z = ((const uint32_t *)tp)[k]; } y = JS_NewFloat64(c, z); }
            else y = JS_GetPropertyInt64(c, b, k); if (JS_SetPropertyInt64(c, a, k, y) < 0) { JS_FreeValue(c, JS_GetException(c)); return JS_NewInt32(c, -1); } }
        return JS_NewInt32(c, 0); }
    return JS_NewInt32(c, 1); }

#define E(n, k) JS_CFUNC_DEF(#n, k, gb_##n)
// upload(values, kinds, locations, atoms, caches, sizes): three.js's WebGLUniforms.upload for a material's plain-number uniforms
// (float / vec2-4 / mat3-4 / int-bool, mat3-4 arrays), as its setters do it: each value against the uniform's cache (a script
// array, kept up to date here too), GL told only of what differs. Samplers, structs and the rest stay in script (webgl.js).
// The Arcade Ladders closet: ~1000 such uniforms a frame, ~a third of three.js's time on the Switch
// atoms(names): their property keys, kept for good (the uniforms' names, a few hundred at most)
static JSAtom at_value, at_needs, at_x, at_y, at_z, at_w, at_r, at_g, at_b, at_elements;
static void *tptr(JSContext *c, JSValueConst o, size_t *bytes) { size_t off, bl, per; *bytes = 0; JSValue ab = JS_GetTypedArrayBuffer(c, o, &off, &bl, &per); if (JS_IsException(ab)) { JS_FreeValue(c, JS_GetException(c)); return NULL; }
    size_t sz; uint8_t *p = JS_GetArrayBuffer(c, &sz, ab); JS_FreeValue(c, ab); if (!p || off + bl > sz) return NULL; *bytes = bl; return p + off; }
GB(atoms) { int64_t len; size_t ob; int32_t *o = (int32_t *)tptr(c, v[1], &ob); if (JS_GetLength(c, v[0], &len) < 0 || !o || ob < (size_t)len * 4) return JS_ThrowTypeError(c, "atoms: bad arguments");
    for (int64_t i = 0; i < len; i++) { JSValue x = JS_GetPropertyInt64(c, v[0], i); o[i] = (int32_t)JS_ValueToAtom(c, x); JS_FreeValue(c, x); } V; }
static int nums(JSContext *c, JSValueConst a, int n, double *d) {   // n numbers of a script array (or typed array); 0: not all numbers
    for (int i = 0; i < n; i++) { JSValue x = JS_GetPropertyUint32(c, a, i); bool ok = num(x, d + i); JS_FreeValue(c, x); if (!ok) return 0; } return 1; }
static bool cached(JSContext *c, JSValueConst cache, int n, const double *d) {   // cache[0..n) holds d number for number (as === would say)
    for (int i = 0; i < n; i++) { JSValue x = JS_GetPropertyUint32(c, cache, i); double y; bool ok = num(x, &y); JS_FreeValue(c, x); if (!ok || y != d[i]) return false; } return true; }
static void keep(JSContext *c, JSValueConst cache, int n, const double *d) { for (int i = 0; i < n; i++) JS_SetPropertyUint32(c, cache, i, JS_NewFloat64(c, d[i])); }
static int vec(JSContext *c, JSValueConst x, int n, double *d) {   // a VectorN (x y z w), a Color (r g b) or an array of n numbers
    JSValue a = JS_GetProperty(c, x, at_x); if (!JS_IsUndefined(a)) { JSValue y = JS_GetProperty(c, x, at_y), z = n > 2 ? JS_GetProperty(c, x, at_z) : JS_UNDEFINED, w = n > 3 ? JS_GetProperty(c, x, at_w) : JS_UNDEFINED;
        int ok = num(a, d) && num(y, d + 1) && (n < 3 || num(z, d + 2)) && (n < 4 || num(w, d + 3)); JS_FreeValue(c, a); JS_FreeValue(c, y); JS_FreeValue(c, z); JS_FreeValue(c, w); return ok ? 1 : 0; }
    if (n == 3) { JSValue r = JS_GetProperty(c, x, at_r); if (!JS_IsUndefined(r)) { JSValue g = JS_GetProperty(c, x, at_g), b = JS_GetProperty(c, x, at_b); int ok = num(r, d) && num(g, d + 1) && num(b, d + 2); JS_FreeValue(c, r); JS_FreeValue(c, g); JS_FreeValue(c, b); return ok ? 2 : 0; } }
    int64_t len; if (!JS_IsObject(x) || JS_GetLength(c, x, &len) < 0 || len != n) { JS_FreeValue(c, JS_GetException(c)); return 0; } return nums(c, x, n, d) ? 3 : 0; }
GB(upload) {
    if (!at_value) { at_value = JS_NewAtom(c, "value"); at_needs = JS_NewAtom(c, "needsUpdate"); at_x = JS_NewAtom(c, "x"); at_y = JS_NewAtom(c, "y"); at_z = JS_NewAtom(c, "z"); at_w = JS_NewAtom(c, "w"); at_r = JS_NewAtom(c, "r"); at_g = JS_NewAtom(c, "g"); at_b = JS_NewAtom(c, "b"); at_elements = JS_NewAtom(c, "elements"); }
    size_t nk, nl, na, ns; const int8_t *k = (const int8_t *)tptr(c, v[1], &nk); const int32_t *l = (const int32_t *)tptr(c, v[2], &nl), *at = (const int32_t *)tptr(c, v[3], &na), *sz = (const int32_t *)tptr(c, v[5], &ns);
    if (!k || !l || !at || !sz || nl < nk * 4 || na < nk * 4 || ns < nk * 4) return JS_ThrowTypeError(c, "upload: bad tables");
    static float f[16 * 64]; double d[16];
    for (size_t i = 0; i < nk; i++) { int kind = k[i]; if (!kind) continue;
        JSValue un = JS_GetProperty(c, v[0], (JSAtom)at[i]); if (!JS_IsObject(un)) { JS_FreeValue(c, un); continue; }
        JSValue nu = JS_GetProperty(c, un, at_needs); bool skip = JS_IsBool(nu) && !JS_ToBool(c, nu); JS_FreeValue(c, nu); if (skip) { JS_FreeValue(c, un); continue; }
        JSValue x = JS_GetProperty(c, un, at_value); JS_FreeValue(c, un); JSValue cache = JS_GetPropertyUint32(c, v[4], (uint32_t)i); GLint loc = l[i];
        switch (kind) {
        case 1: if ((num(x, d) || !JS_ToFloat64(c, d, x)) && !cached(c, cache, 1, d)) { glUniform1f(loc, (float)d[0]); keep(c, cache, 1, d); } break;
        case 2: case 3: case 4: { int n2 = kind; if (vec(c, x, n2, d) && !cached(c, cache, n2, d)) { for (int j = 0; j < n2; j++) f[j] = (float)d[j];
            if (n2 == 2) glUniform2fv(loc, 1, f); else if (n2 == 3) glUniform3fv(loc, 1, f); else glUniform4fv(loc, 1, f); keep(c, cache, n2, d); } break; }
        case 5: case 6: { int n2 = kind == 5 ? 9 : 16; JSValue e = JS_GetProperty(c, x, at_elements); JSValueConst src = JS_IsUndefined(e) ? x : e;
            if (nums(c, src, n2, d) && !cached(c, cache, n2, d)) { for (int j = 0; j < n2; j++) f[j] = (float)d[j]; if (n2 == 9) glUniformMatrix3fv(loc, 1, GL_FALSE, f); else glUniformMatrix4fv(loc, 1, GL_FALSE, f); keep(c, cache, n2, d); }
            JS_FreeValue(c, e); break; }
        case 7: { JSValue c0 = JS_GetPropertyUint32(c, cache, 0); bool same = JS_IsStrictEqual(c, c0, x); JS_FreeValue(c, c0);
            if (!same) { int32_t iv = JS_ToBool(c, x); if (!JS_IsBool(x)) JS_ToInt32(c, &iv, x); glUniform1i(loc, iv); JS_SetPropertyUint32(c, cache, 0, JS_DupValue(c, x)); } break; }
        case 8: case 9: { int bs = kind == 8 ? 16 : 9, cnt = sz[i]; if (cnt < 1 || cnt * bs > 16 * 64) break; JSValue first = JS_GetPropertyUint32(c, x, 0); bool flat = JS_IsNumber(first); JS_FreeValue(c, first);
            bool ok = true; if (flat) { for (int j = 0; j < cnt * bs && ok; j++) { JSValue y = JS_GetPropertyUint32(c, x, j); double q; ok = num(y, &q); f[j] = (float)q; JS_FreeValue(c, y); } }
            else for (int m = 0; m < cnt && ok; m++) { JSValue mm = JS_GetPropertyUint32(c, x, m), e = JS_GetProperty(c, mm, at_elements); ok = nums(c, e, bs, d); for (int j = 0; j < bs; j++) f[m * bs + j] = (float)d[j]; JS_FreeValue(c, e); JS_FreeValue(c, mm); }
            if (ok) { if (bs == 16) glUniformMatrix4fv(loc, cnt, GL_FALSE, f); else glUniformMatrix3fv(loc, cnt, GL_FALSE, f); } break; }
        }
        JS_FreeValue(c, x); JS_FreeValue(c, cache); }
    V; }
// mats(u1, m1, u2, m2, u3, m3): three.js's per-draw matrices (modelViewMatrix, normalMatrix, modelMatrix: setValueM4 / M3 on
// a Matrix4 / Matrix3) in one call, the same cache test; a missing uniform (undefined) is passed over
static JSAtom at_addr, at_cache, at_n;
GB(mats) { if (!at_addr) { at_addr = JS_NewAtom(c, "addr"); at_cache = JS_NewAtom(c, "cache"); at_n = JS_NewAtom(c, "n"); at_elements = at_elements ? at_elements : JS_NewAtom(c, "elements"); }
    double d[16]; float f[16];
    for (int i = 0; i + 1 < n; i += 2) { if (!JS_IsObject(v[i])) continue; JSValue a = JS_GetProperty(c, v[i], at_addr), ln = JS_GetProperty(c, a, at_n); int32_t loc = -1; JS_ToInt32(c, &loc, ln); JS_FreeValue(c, ln); JS_FreeValue(c, a); if (loc < 0) continue;
        JSValue e = JS_GetProperty(c, v[i + 1], at_elements); int64_t len = 0; if (JS_IsObject(e)) JS_GetLength(c, e, &len);
        if ((len == 16 || len == 9) && nums(c, e, (int)len, d)) { JSValue cache = JS_GetProperty(c, v[i], at_cache);
            if (!cached(c, cache, (int)len, d)) { for (int j = 0; j < len; j++) f[j] = (float)d[j]; if (len == 16) glUniformMatrix4fv(loc, 1, GL_FALSE, f); else glUniformMatrix3fv(loc, 1, GL_FALSE, f); keep(c, cache, (int)len, d); }
            JS_FreeValue(c, cache); }
        JS_FreeValue(c, e); }
    V; }
static const JSCFunctionListEntry fns[] = {
    E(ok, 0), E(error, 0), E(make, 0), E(use, 1), E(drop, 1), E(present, 6), E(straight, 6), E(same, 2), E(upload, 6), E(atoms, 2), E(mats, 6), E(imageSize, 1),
    E(activeTexture, 1), E(attachShader, 2), E(bindAttribLocation, 3), E(bindBuffer, 2), E(bindBufferBase, 3), E(bindBufferRange, 5), E(bindFramebuffer, 2), E(bindRenderbuffer, 2),
    E(bindTexture, 2), E(bindVertexArray, 1), E(blendColor, 4), E(blendEquation, 1), E(blendEquationSeparate, 2), E(blendFunc, 2), E(blendFuncSeparate, 4), E(blitFramebuffer, 10),
    E(bufferData, 3), E(bufferSubData, 3), E(getBufferSubData, 3), E(checkFramebufferStatus, 1), E(clear, 1), E(clearBufferfv, 3), E(clearBufferiv, 3), E(clearBufferuiv, 3), E(clearBufferfi, 4),
    E(clearColor, 4), E(clearDepth, 1), E(clearStencil, 1), E(colorMask, 4), E(compileShader, 1), E(compressedTexImage2D, 7), E(compressedTexSubImage2D, 8), E(compressedTexImage3D, 8),
    E(compressedTexSubImage3D, 10), E(copyTexImage2D, 8), E(copyTexSubImage2D, 8), E(copyTexSubImage3D, 9), E(createBuffer, 0), E(createFramebuffer, 0), E(createRenderbuffer, 0), E(createTexture, 0),
    E(createVertexArray, 0), E(createQuery, 0), E(createSampler, 0), E(createTransformFeedback, 0), E(deleteBuffer, 1), E(deleteFramebuffer, 1), E(deleteRenderbuffer, 1), E(deleteTexture, 1),
    E(deleteVertexArray, 1), E(deleteQuery, 1), E(deleteSampler, 1), E(deleteTransformFeedback, 1), E(createProgram, 0), E(createShader, 1), E(deleteProgram, 1), E(deleteShader, 1),
    E(cullFace, 1), E(depthFunc, 1), E(depthMask, 1), E(depthRange, 2), E(detachShader, 2), E(disable, 1), E(enable, 1), E(isEnabled, 1), E(disableVertexAttribArray, 1), E(enableVertexAttribArray, 1),
    E(drawArrays, 3), E(drawArraysInstanced, 4), E(drawElements, 4), E(drawElementsInstanced, 5), E(drawRangeElements, 6), E(drawBuffers, 1), E(finish, 0), E(flush, 0),
    E(framebufferRenderbuffer, 4), E(framebufferTexture2D, 5), E(framebufferTextureLayer, 5), E(frontFace, 1), E(generateMipmap, 1), E(getActiveAttrib, 2), E(getActiveUniform, 2),
    E(getAttribLocation, 2), E(getUniformLocation, 2), E(getUniformBlockIndex, 2), E(getActiveUniformBlockParameter, 3), E(getActiveUniformBlockName, 2), E(getError, 0), E(getProgramInfoLog, 1), E(getShaderInfoLog, 1),
    E(getShaderSource, 1), E(getProgramParameter, 2), E(getShaderParameter, 2), E(getShaderPrecisionFormat, 2), E(getParameterI, 1), E(getParameterIv, 2), E(getParameterF, 1), E(getParameterFv, 2),
    E(getString, 1), E(getStringi, 2), E(getInternalformatParameter, 3), E(getTexParameter, 2), E(getFramebufferAttachmentParameter, 3), E(getRenderbufferParameter, 2), E(hint, 2),
    E(invalidateFramebuffer, 2), E(lineWidth, 1), E(linkProgram, 1), E(pixelStorei, 2), E(polygonOffset, 2), E(readBuffer, 1), E(readPixels, 7), E(renderbufferStorage, 4),
    E(renderbufferStorageMultisample, 5), E(sampleCoverage, 2), E(scissor, 4), E(shaderSource, 2), E(stencilFunc, 3), E(stencilFuncSeparate, 4), E(stencilMask, 1), E(stencilMaskSeparate, 2),
    E(stencilOp, 3), E(stencilOpSeparate, 4), E(texParameterf, 3), E(texParameteri, 3), E(texStorage2D, 5), E(texStorage3D, 6), E(samplerParameteri, 3), E(samplerParameterf, 3), E(bindSampler, 2),
    E(texImage2D, 10), E(texSubImage2D, 10), E(texImage3D, 11), E(texSubImage3D, 12), E(texImage2DImage, 8), E(texSubImage2DImage, 9), E(texSubImage3DImage, 10),
    E(uniform1f, 2), E(uniform2f, 3), E(uniform3f, 4), E(uniform4f, 5), E(uniform1i, 2), E(uniform2i, 3), E(uniform3i, 4), E(uniform4i, 5), E(uniform1ui, 2), E(uniform2ui, 3), E(uniform3ui, 4), E(uniform4ui, 5),
    E(uniform1fv, 2), E(uniform2fv, 2), E(uniform3fv, 2), E(uniform4fv, 2), E(uniform1iv, 2), E(uniform2iv, 2), E(uniform3iv, 2), E(uniform4iv, 2), E(uniform1uiv, 2), E(uniform2uiv, 2), E(uniform3uiv, 2), E(uniform4uiv, 2),
    E(uniformMatrix2fv, 3), E(uniformMatrix3fv, 3), E(uniformMatrix4fv, 3), E(uniformMatrix2x3fv, 3), E(uniformMatrix3x2fv, 3), E(uniformMatrix2x4fv, 3), E(uniformMatrix4x2fv, 3), E(uniformMatrix3x4fv, 3), E(uniformMatrix4x3fv, 3),
    E(uniformBlockBinding, 3), E(useProgram, 1), E(validateProgram, 1), E(vertexAttrib4f, 5), E(vertexAttribDivisor, 2), E(vertexAttribIPointer, 5), E(vertexAttribPointer, 6), E(viewport, 4),
    E(fenceSync, 2), E(deleteSync, 1), E(clientWaitSync, 3), E(getSyncParameter, 2),
};
void gles_install(JSContext *c, JSValue nx) { JSValue o = JS_NewObject(c); JS_SetPropertyFunctionList(c, o, fns, sizeof fns / sizeof *fns); JS_SetPropertyStr(c, nx, "gles", o); }
