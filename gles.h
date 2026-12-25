// gles.h: OpenGL ES 3 for the page's WebGL canvases (gles.c; the WebGL API itself is js/webgl.js)
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "quickjs.h"
bool gles_init(void);
void gles_exit(void);   // at exit, before deko3d goes
const char *gles_error(void);
void gles_test(char *out, int n);
void gles_install(JSContext *c, JSValue nx);   // nx.gles
// from host.c: the bytes of an ArrayBuffer / typed array; an image's RGBA pixels (Bitmap: premultiplied; canvas, ImageData: straight)
uint8_t *gl_bytes(JSContext *c, JSValueConst v, size_t *len);
void gl_say(const char *f, ...);   // a line in the log
extern const char *gles_query_;
const uint8_t *gl_image(JSContext *c, JSValueConst o, int *w, int *h, bool *premul);
