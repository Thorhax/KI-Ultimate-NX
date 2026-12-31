// gfx.h: what gl.js needs from a GPU. gfx_deko.c draws it on the Switch; gfx_null.c only counts, for script tests on the PC.
#pragma once
#include <stdint.h>
#include <stdbool.h>
typedef struct {            // the shader's uniforms, std140 (shaders/sprite.frag)
    float sampleBounds[4], orRect[4], heat[4], heatBounds[2], view[2], texel[2], sigma, indexDiv;
    float metalTime; int ramp, rampFade, indexAlpha;
    int filter, pulsePixel, orMask, art;
    int appearance[2], recolorN, pad;
    float recolor[16][4];
} GfxUniforms;
enum { GFX_FLOATS = 12 };   // x y u v, tint rgba, flash rgba
typedef struct { int src, dst; bool subtract; bool scissor; int sx, sy, sw, sh; } GfxState;   // src/dst are GL blend factors
extern bool gfx_tall_tiles;   // deko3d's own tile heights (up to 16 GOBs, 128 rows), not the tightest fit (&tiles16)
void gfx_init(int w, int h);
void gfx_exit(void);
// the screen after the Thorhax intro (Switch): with gfx_defer_window set before gfx_init, the swapchain is made by gfx_window(),
// or by the first thing that needs the screen; gfx_before_window, when set, is called first (it waits for the intro to end)
extern bool gfx_defer_window; extern void (*gfx_before_window)(void); void gfx_window(void);
int  gfx_tex_new(void);
void gfx_tex_image(int t, int w, int h, const uint8_t *rgba);          // NULL: storage only
void gfx_tex_sub(int t, int w, int h, const uint8_t *rgba);
void gfx_tex_rect(int t, int x, int y, int w, int h, const uint8_t *rgba);   // a part (rows top first, packed w*h*4) of a texture made before
void gfx_tex_filter(int t, bool linear);
void gfx_tex_free(int t);
void gfx_tex_copy_screen(int t);                                       // bottom row first, as glCopyTexSubImage2D
void gfx_backdrop(int t, int x, int y, int w, int h);                  // the screen rectangle (pixels, top row first) into t, blurred (4:3 sides)
void gfx_clear(void);
void gfx_draw(const GfxUniforms *u, const GfxState *s, int tex0, int tex1, const float *v, int vertices);
void gfx_present(void);
void gfx_shot(void);                                                     // PC: the next frame drawn in software to KI_SHOT_DIR/js<n>.ppm (nx.shot)
void gfx_capture_arm(void);                                              // recording: copy the next presented picture out
const uint8_t *gfx_capture_wait(void);                                   // ... and wait for it (RGBA, top row first; NULL: none)
void gfx_stats(char *b, int n);
double gfx_block_mb(void);                                             // texture memory blocks made so far                                        // and starts counting again
