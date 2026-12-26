// gfx_null.c: the PC build's renderer. Counts draws; frames listed in KI_SHOT_AT ("300,600") are drawn in software and written to
// KI_SHOT_DIR/<frame>.ppm: plain, palette, tint and flash, without the shader's filters and costume effects.
#include "gfx.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define N 16384
static struct { int w, h; bool linear; uint8_t *p; } T[N]; static int next = 1, live, draws, verts, uploads, FW, FH, frame; static long bytes; static uint8_t *fb; static bool shot; double gfx_waited; static int freed[N], freed_n;
static bool asked, shot_js; static int shots_js; void gfx_shot(void) { asked = true; }   // nx.shot: the next frame, as js<n>.ppm
static bool wanted(int f) { const char *s = getenv("KI_SHOT_AT"); for (; s && *s; ) { if (atoi(s) == f) return true; s = strchr(s, ','); if (s) s++; } return false; }
// KI_TEXTRACE=<file>: each texture's storage as it is made ("a id w h": first upload or a new size) and let go ("f id"), and "p"
// at each frame: replayed by a script against the Switch renderer's block allocator (gfx_deko.c take / give) to compare ways to place them
static FILE *trace_;
bool gfx_tall_tiles;
void gfx_init(int w, int h) { FW = w; FH = h; fb = calloc(w * h, 4); shot = wanted(0); if (getenv("KI_TEXTRACE")) trace_ = fopen(getenv("KI_TEXTRACE"), "w"); } void gfx_exit(void) {}
int gfx_tex_new(void) { live++; if (freed_n) return freed[--freed_n]; if (next == N) { fprintf(stderr, "too many textures\n"); exit(1); } return next++; }
static bool keep(void) { static int k = -1; if (k < 0) k = getenv("KI_SHOT_AT") != NULL; return k; }
void gfx_tex_image(int t, int w, int h, const uint8_t *p) { uploads++; bytes += 4L * w * h; if (trace_ && (T[t].w != w || T[t].h != h)) fprintf(trace_, "a %d %d %d\n", t, w, h); T[t].w = w; T[t].h = h; if (!keep()) return; T[t].p = realloc(T[t].p, 4L * w * h); if (p) memcpy(T[t].p, p, 4L * w * h); else memset(T[t].p, 0, 4L * w * h); }
void gfx_tex_sub(int t, int w, int h, const uint8_t *p) { uploads++; bytes += 4L * w * h; if (keep() && T[t].p) for (int y = 0; y < h && y < T[t].h; y++) memcpy(T[t].p + 4L * y * T[t].w, p + 4L * y * w, 4L * (w < T[t].w ? w : T[t].w)); }
void gfx_tex_rect(int t, int x, int y, int w, int h, const uint8_t *p) { if (x < 0 || y < 0 || w < 1 || h < 1 || x + w > T[t].w || y + h > T[t].h) return; uploads++; bytes += 4L * w * h; if (keep() && T[t].p) for (int r = 0; r < h; r++) memcpy(T[t].p + 4L * ((y + r) * T[t].w + x), p + 4L * r * w, 4L * w); }
void gfx_tex_filter(int t, bool l) { T[t].linear = l; } void gfx_tex_free(int t) { live--; free(T[t].p); T[t].p = NULL; freed[freed_n++] = t; if (trace_ && T[t].w) fprintf(trace_, "f %d\n", t); T[t].w = T[t].h = 0; }
void gfx_tex_copy_screen(int t) { if (shot && T[t].p && T[t].w == FW && T[t].h == FH) for (int y = 0; y < FH; y++) memcpy(T[t].p + 4L * y * FW, fb + 4L * (FH - 1 - y) * FW, 4L * FW); }
// 4:3 sides (nx.backdrop), in software for screenshots: the rectangle averaged down to 1/32 (as the Switch's five halvings), then
// stretched bilinearly to the texture's size; rows top first
void gfx_backdrop(int t, int x, int y, int w, int h) { if (!shot || !T[t].p || w < 64 || h < 36 || x < 0 || y < 0 || x + w > FW || y + h > FH) return;
    int sw = (w + 31) / 32, sh = (h + 31) / 32; float *g = calloc((size_t)sw * sh * 4, sizeof *g); if (!g) return;
    for (int j = 0; j < sh; j++) for (int i = 0; i < sw; i++) { float acc[4] = {0}; int n = 0; for (int yy = y + j * 32; yy < y + (j + 1) * 32 && yy < y + h; yy++) for (int xx = x + i * 32; xx < x + (i + 1) * 32 && xx < x + w; xx++) { const uint8_t *p = fb + 4L * (yy * FW + xx); for (int k = 0; k < 4; k++) acc[k] += p[k]; n++; }
        for (int k = 0; k < 4; k++) g[(j * sw + i) * 4 + k] = n ? acc[k] / n : 0; }
    for (int j = 0; j < T[t].h; j++) for (int i = 0; i < T[t].w; i++) { float fx = (i + .5f) * sw / T[t].w - .5f, fy = (j + .5f) * sh / T[t].h - .5f; int ix = floorf(fx), iy = floorf(fy); fx -= ix; fy -= iy;
        for (int k = 0; k < 4; k++) { float v = 0; for (int e = 0; e < 4; e++) { int X = ix + (e & 1), Y = iy + (e >> 1); X = X < 0 ? 0 : X >= sw ? sw - 1 : X; Y = Y < 0 ? 0 : Y >= sh ? sh - 1 : Y; v += g[(Y * sw + X) * 4 + k] * (e & 1 ? fx : 1 - fx) * (e >> 1 ? fy : 1 - fy); }
            T[t].p[4L * (j * T[t].w + i) + k] = (uint8_t)(v + .5f); } }
    free(g); }
void gfx_clear(void) { if (shot) for (int i = 0; i < FW * FH; i++) { memset(fb + i * 4, 0, 3); fb[i * 4 + 3] = 255; } }
static void texel(const GfxUniforms *u, int t, int r, int x, int y, float *o) { x = x < 0 ? 0 : x >= T[t].w ? T[t].w - 1 : x; y = y < 0 ? 0 : y >= T[t].h ? T[t].h - 1 : y; const uint8_t *p = T[t].p + 4L * (y * T[t].w + x);
    if (u->ramp < 0 || !r || !T[r].p) { for (int i = 0; i < 4; i++) o[i] = p[i] / 255.f; return; } int k = (int)(p[0] / u->indexDiv + .5f) + 31 - u->rampFade; float a = p[u->indexAlpha == 1 ? 1 : 3] / 255.f; const uint8_t *q = T[r].p + 4L * (u->ramp * T[r].w + (k < 0 ? 0 : k >= T[r].w ? T[r].w - 1 : k)); for (int i = 0; i < 3; i++) o[i] = q[i] / 255.f * a; o[3] = a; }
static float factor(int f, float s, float sa, float d) { switch (f) { case 0: return 0; case 1: return 1; case 0x300: return s; case 0x301: return 1 - s; case 0x302: return sa; case 0x303: return 1 - sa; case 0x306: return d; } return 1; }
void gfx_draw(const GfxUniforms *u, const GfxState *s, int a, int b, const float *v, int n) { draws++; verts += n; if (!shot || !T[a].p || u->heat[1] > 0 || u->orMask) return;
    for (int i = 0; i + 2 < n; i += 3) { const float *q[3] = {v + i * GFX_FLOATS, v + (i + 1) * GFX_FLOATS, v + (i + 2) * GFX_FLOATS}; float X[3], Y[3]; for (int k = 0; k < 3; k++) { X[k] = q[k][0] / u->view[0] * FW; Y[k] = q[k][1] / u->view[1] * FH; } float ar = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]); if (fabsf(ar) < 1e-6f) continue;
        int x0 = floorf(fminf(X[0], fminf(X[1], X[2]))), x1 = ceilf(fmaxf(X[0], fmaxf(X[1], X[2]))), y0 = floorf(fminf(Y[0], fminf(Y[1], Y[2]))), y1 = ceilf(fmaxf(Y[0], fmaxf(Y[1], Y[2]))), cx0 = 0, cy0 = 0, cx1 = FW, cy1 = FH; if (s->scissor) { cx0 = s->sx; cy0 = s->sy; cx1 = cx0 + s->sw; cy1 = cy0 + s->sh; } if (x0 < cx0) x0 = cx0; if (y0 < cy0) y0 = cy0; if (x1 > cx1) x1 = cx1; if (y1 > cy1) y1 = cy1; if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > FW) x1 = FW; if (y1 > FH) y1 = FH;
        for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) { float px = x + .5f, py = y + .5f, w[3]; w[1] = ((px - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (py - Y[0])) / ar; w[2] = ((X[1] - X[0]) * (py - Y[0]) - (px - X[0]) * (Y[1] - Y[0])) / ar; w[0] = 1 - w[1] - w[2]; if (w[0] < 0 || w[1] < 0 || w[2] < 0 || (w[0] == 0 && ar > 0)) continue;
            float f[GFX_FLOATS]; for (int k = 2; k < GFX_FLOATS; k++) f[k] = q[0][k] * w[0] + q[1][k] * w[1] + q[2][k] * w[2]; for (int k = 0; k < 2; k++) f[2 + k] = fminf(fmaxf(f[2 + k], u->sampleBounds[k]), u->sampleBounds[2 + k]); float c[4] = {0}; const int ta = f[10] < -1.5f && u->ramp < 0 && T[b].p ? b : a;   // flash.b -2 / -3 (gl.js quadMix_): the texture on unit 1
            if (T[ta].linear) { float tx = f[2] * T[ta].w - .5f, ty = f[3] * T[ta].h - .5f; int ix = floorf(tx), iy = floorf(ty); tx -= ix; ty -= iy; for (int e = 0; e < 4; e++) { float z[4], g = (e & 1 ? tx : 1 - tx) * (e >> 1 ? ty : 1 - ty); texel(u, ta, b, ix + (e & 1), iy + (e >> 1), z); for (int k = 0; k < 4; k++) c[k] += z[k] * g; } } else texel(u, ta, b, f[2] * T[ta].w, f[3] * T[ta].h, c);
            if (u->pulsePixel >= 0) { int r = c[0] * 31 + .5f, g = c[1] * 31 + .5f, b5 = c[2] * 31 + .5f, src = r | g << 5 | b5 << 10, sum = src + u->pulsePixel, carry = (src ^ u->pulsePixel ^ sum) & 33824, px5 = sum | (carry - (carry >> 5)); for (int k = 0; k < 3; k++) { c[k] = (px5 >> (5 * k) & 31) / 31.f; f[4 + k] = 1; } c[3] = f[7] = 1; f[11] = 0; }   // opaque, as the shader does it
            uint8_t *d = fb + (y * FW + x) * 4; float sa = (f[10] < -.5f && f[10] > -1.5f) || f[10] < -2.5f ? 0 : c[3] * f[7];   /* -1 / -3: added (alpha 0) */ for (int k = 0; k < 3; k++) { float base = c[k] * f[4 + k], r = (base + (fmaxf(f[8 + k], 0) * c[3] - base) * f[11]) * f[7], o = d[k] / 255.f, z = r * factor(s->src, r, sa, o), y2 = o * factor(s->dst, r, sa, o), e = s->subtract ? y2 - z : z + y2; d[k] = e <= 0 ? 0 : e >= 1 ? 255 : e * 255 + .5f; } } } }
void gfx_present(void) {
    if (trace_) { static int tn; fputs("p\n", trace_); if (++tn % 300 == 0) fflush(trace_); }
    if (shot) { char p[512]; if (shot_js) snprintf(p, sizeof p, "%s/js%d.ppm", getenv("KI_SHOT_DIR") ? getenv("KI_SHOT_DIR") : ".", ++shots_js); else snprintf(p, sizeof p, "%s/%d.ppm", getenv("KI_SHOT_DIR") ? getenv("KI_SHOT_DIR") : ".", frame); FILE *f = fopen(p, "wb"); if (f) { fprintf(f, "P6\n%d %d\n255\n", FW, FH); for (int i = 0; i < FW * FH; i++) fwrite(fb + i * 4, 1, 3, f); fclose(f); } } shot_js = asked; shot = wanted(++frame) || asked; asked = false;
    static struct timespec n; if (!n.tv_sec) clock_gettime(CLOCK_MONOTONIC, &n); n.tv_nsec += 16666667; if (n.tv_nsec >= 1000000000) { n.tv_nsec -= 1000000000; n.tv_sec++; } struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); if (t.tv_sec > n.tv_sec + 1) n = t; clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &n, NULL); }
double gfx_block_mb(void) { return 0; }
void gfx_stats(char *b, int n) { snprintf(b, n, "draws %d verts %d uploads %d (%.1f MB) textures %d", draws, verts, uploads, bytes / 1048576., live); draws = verts = uploads = 0; bytes = 0; }
void gfx_capture_arm(void) {} const uint8_t *gfx_capture_wait(void) { return shot ? fb : NULL; }   // the PC: only frames drawn in software (KI_SHOT_AT)
