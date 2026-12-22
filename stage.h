// stage.h: the drawing loops of the stages the game renders in software (js/render/native-stage3d-port*.js), for js/stages.js.
// Same arithmetic as the scripts, step by step: numbers are double there, so what can pass 32 bits is double or int64 here
// and is cut to 32 bits where the script does (|0, >>). Floats follow Math.fround: build with -ffp-contract=off.
// ?stagecheck compares every picture with the scripts'.
#include <math.h>
typedef __int128 i128;
static int SW = 320;   // the picture's width: 320, or 428 in widescreen (KINativeStage3D.width); each entry point in host.c sets it
#define SH 240
static inline int32_t i32(double x) { return isfinite(x) ? (int32_t)(uint32_t)(int64_t)x : 0; }   // |x| < 2^63
static inline int32_t shl(int32_t x, int n) { return (int32_t)((uint32_t)x << n); }
static inline int32_t imul(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }
static inline int32_t iadd(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
static inline double fsh(double x, int n) { return floor(ldexp(trunc(x), -n)); }   // BigInt(x) >> n
typedef struct { uint16_t *p; int64_t n; } Pix;
static inline unsigned pget(Pix q, int64_t i) { return i >= 0 && i < q.n ? q.p[i] : 0; }
static inline void pput(Pix q, int64_t i, unsigned v) { if (i >= 0 && i < q.n) q.p[i] = (uint16_t)v; }
static inline unsigned mix5(unsigned a, unsigned b, int q) {   // q quarters of b in a
    return q <= 0 ? a : q == 1 ? a - (a >> 2 & 0x1ce7) + (b >> 2 & 0x1ce7) : q == 2 ? (a >> 1 & 0x3def) + (b >> 1 & 0x3def) : b - (b >> 2 & 0x1ce7) + (a >> 2 & 0x1ce7); }
static inline unsigned add5(unsigned a, unsigned b) { int s = a + b, c = (a ^ b ^ s) & 0x8420; return s | (c - (c >> 5)); }
static inline uint64_t add5x4(uint64_t a, uint64_t b) { uint64_t s = a + b, c = (a ^ b ^ s) & 0x8420842084208420ull; return (s - c) | (c - (c >> 5)); }
static inline uint64_t get4(Pix q, int64_t i) { uint64_t v = 0; for (int j = 0; j < 4; j++) v |= (uint64_t)pget(q, i + j) << j * 16; return v; }
static inline void put4(Pix q, int64_t i, uint64_t v) { for (int j = 0; j < 4; j++) pput(q, i + j, v >> j * 16 & 65535); }
static inline int64_t ceildiv(int64_t a, int64_t b) { return a > 0 ? (a + b - 1) / b : a / b; }

// ---- sprites: pack = u32 offset of each row, then rows: u16 runs, each run u8 skip, u8 flags, u16 n, n colours (packSprite_ in js/stages.js) ----
typedef struct { int x, y, w, h; const uint8_t *pack, *values, *coverage; } Sprite;
static void sprite_draw(const Sprite *f, const uint16_t *pal, int pn, double bx, double by, int64_t s, bool flip, Pix px, bool additive, int right) {   // bx, by: position * 4096; s: scale, 4096 = 1
    if (s <= 0) return; int w = f->w, h = f->h, dir = flip ? -1 : 1; double fx = bx + 2048 + (double)(flip ? f->x : -f->x) * s, fy = by + 2048 + (double)f->y * s;
    int left = i32(fx) >> 12, bottom = i32(fy) >> 12; int64_t fracX = (i32(fx) & 4095) ^ (flip ? 4095 : 0), fracY = i32(fy) & 4095, sw = (w * s) >> 12;
    bool clipped = flip ? left >= right || left - sw < 0 : left < 0 || left + sw > right; if (flip ? left < 0 || left - sw >= right : left >= right || left + sw <= 0) return;
    int64_t dw = (fracX + w * s) / 4096, dh = (h * s) >> 12;
    #define COLOUR(i) ((i) < pn ? pal[i] : 0)
    static int16_t col_x[2048], col_s[2048]; int cols = 0; if (additive) for (int64_t col = -1; col <= dw && cols < 2048; col++) { int64_t sx = ceildiv(4096 - fracX + col * 4096, s), x = left + col * dir; if (sx >= 0 && sx < w + 2 && !(clipped && (x < 0 || x >= right))) { col_x[cols] = x; col_s[cols++] = sx; } }
    bool straight = s == 4096 && !flip && !clipped && pn >= 128;   // each colour one pixel
    for (int64_t row = bottom < SH ? 0 : bottom - SH + 1; row < dh; row++) { int64_t y = bottom - row; if (y < 0) break; int64_t sy = ceildiv(fracY + 1 + row * 4096, s) - 1; if (sy > h - 1) sy = h - 1; if (sy < 0) continue;
        if (additive) { const uint8_t *cv = f->coverage + sy * (w + 2), *vl = f->values + sy * (w + 2); for (int i = 0; i < cols; i++) { int k = col_s[i]; if (!cv[k]) continue; int64_t p = y * SW + col_x[i]; if (p < 0 || p >= px.n) continue; px.p[p] = add5(px.p[p], COLOUR(vl[k])); } continue; }
        int64_t x = left, frac = fracX; const uint8_t *q = f->pack + ((const uint32_t *)f->pack)[sy]; int runs = q[0] | q[1] << 8; q += 2;
        #define PAINT(at_, index, alpha_, guard, raw) do { int64_t at = (at_); int al = (alpha_); if (!al || (clipped && flip && at == 0 && (s == 4096 || (s > 4096 && al == 4)))) break; \
            if (clipped && ((at < 0 && !((guard) && at == -1)) || (at >= right && !((guard) && at == right)))) break; \
            int64_t p_ = y * SW + at; unsigned co_ = (raw) ? (unsigned)(index) & 0xFFFF : COLOUR(index); if (p_ < 0 || p_ >= px.n) break; px.p[p_] = al == 4 ? co_ : mix5(px.p[p_], co_, al); } while (0)
        for (; runs--; ) { int skip = q[0], fl = q[1], n = q[2] | q[3] << 8; const uint8_t *c = q + 4; q = c + n; frac += skip * s; int64_t advance = frac >> 12; x += advance * dir; frac &= 4095;
            if (clipped && s == 4096) { int64_t end = x + n * dir; if (flip ? x < 0 || end >= right : x >= right || end <= 0) { x = end; continue; } }
            if (!n) continue; if (straight) { PAINT(x - 1, c[0], fl >> 1 & 3, true, false); int64_t p = y * SW + x, i = 0; if (p >= 0 && p + n <= px.n) for (uint16_t *o = px.p + p; i < n; i++) o[i] = pal[c[i] & 127]; x += n; PAINT(x, c[n - 1], fl >> 4 & 3, true, false); continue; }
            bool first = true, done = false; int last = c[0];
            for (int i = 0; i < n; i++) { frac += s; while (frac >= 4096) { if (first) { done = !clipped || (x >= 0 && x < right && !(s > 4096 && x == 0)); if (done && !(clipped && s >= 4096 && !flip && x == 0)) PAINT(x - dir, c[i], fl >> 1 & 3, true, false); first = false; }
                    PAINT(x, c[i], 4, false, false); last = c[i]; x += dir; frac -= 4096; } }
            if (!first && !(clipped && s > 4096 && !flip && x <= 0)) PAINT(x, last, done || s == 4096 ? fl >> 4 & 3 : fl >> 2 & 3, !clipped, false);
            else if (first && clipped) PAINT(x, advance * 2, fl >> 2 & 3, false, true); } } }
// KI1's packed additive rows (pack of additiveSegments, same layout, flags unused)
static void sprite_glow(const Sprite *f, const uint16_t *pal, int pn, double bx, double by, int64_t s, Pix px) {
    if (s <= 0) return; double fx = bx + 2048 - (double)f->x * s, fy = by + 2048 + (double)f->y * s; int left = i32(fx) >> 12, bottom = i32(fy) >> 12, fracX = i32(fx) & 4095, fracY = i32(fy) & 4095; int dh = i32((double)f->h * s) >> 12;
    for (int row = 0; row < dh; row++) { int y = bottom - row; if (y < 0 || y >= SH) continue; int64_t sy = ceildiv(fracY + 1 + (int64_t)row * 4096, s) - 1; if (sy > f->h - 1) sy = f->h - 1; if (sy < 0) continue; int64_t x = left, frac = fracX; const uint8_t *q = f->pack + ((const uint32_t *)f->pack)[sy]; int runs = q[0] | q[1] << 8; q += 2;
        for (; runs--; ) { int skip = q[0], n = q[2] | q[3] << 8; const uint8_t *c = q + 4; q = c + n; frac += skip * s; x += frac >> 12; frac &= 4095; for (int i = 0; i < n; i++) { frac += s; while (frac >= 4096) { if (x >= 0 && x < SW) { uint16_t *p = px.p + y * SW + x; *p = add5(*p, COLOUR(c[i])); } x++; frac -= 4096; } } } } }
// the arcade's unaligned 8 byte moves over a shadow's row (halfShadowSpan)
#define HALF 0x7bde7bde7bde7bdeull
static uint64_t ldl(Pix p, uint64_t v, int64_t a) { int s = (7 - (a & 7)) * 8; return get4(p, (a & ~7ll) >> 1) << s | (v & ((1ull << s) - 1)); }
static uint64_t ldr(Pix p, uint64_t v, int64_t a) { int s = (a & 7) * 8; return get4(p, (a & ~7ll) >> 1) >> s | (v & ~(~0ull >> s)); }
static void sdl(Pix p, uint64_t v, int64_t a) { int s = (7 - (a & 7)) * 8; int64_t i = (a & ~7ll) >> 1; put4(p, i, v >> s | (get4(p, i) & ~(~0ull >> s))); }
static void sdr(Pix p, uint64_t v, int64_t a) { int s = (a & 7) * 8; int64_t i = (a & ~7ll) >> 1; put4(p, i, v << s | (get4(p, i) & ((1ull << s) - 1))); }
static void half_span(Pix px, int64_t start, int64_t count) {
    int64_t a = start * 2, end = a + count * 2; uint64_t v = (uint64_t)(int64_t)(int16_t)pget(px, start - 1); v = ldr(px, v, a) & HALF;
    if (count <= 8) { int cross = (end ^ a) & 56; v >>= 1; if (!cross) { for (int j = 0; j < count; j++) pput(px, start + j, j < 4 ? v >> j * 16 & 65535 : 0); return; }
        sdr(px, v, a); if (!(cross & 8)) { int64_t b = a & ~7ll; uint64_t mid = (get4(px, (b + 8) >> 1) & HALF) >> 1; v = ldl(px, v, end - 1); put4(px, (b + 8) >> 1, mid); v = (v & HALF) >> 1; sdl(px, v, end - 1); }
        else if (end & 6) { v = ldl(px, v, end - 1); v = (v & HALF) >> 1; sdl(px, v, end - 1); } return; }
    v >>= 1; sdr(px, v, a); int64_t last = (end - 10) & ~7ll, at = a & ~7ll; do { at += 8; v = get4(px, at >> 1) & HALF; put4(px, at >> 1, v >> 1); } while (at < last); v = ldl(px, v, end - 1); v = (v & HALF) >> 1; sdl(px, v, end - 1); }
static void sprite_shadow(const Sprite *f, int rows, double bx, double by, int64_t s, Pix px) {
    int64_t half = s >> 1; if (s <= 0 || !half || !((f->h * s) >> 12)) return; double fx = bx + 2048 - (double)f->x * s, fy = by + 2048 + (double)((f->y * s) >> 12) * s; int left = i32(fx) >> 12, top = i32(fy) >> 12, fracX = i32(fx) & 4095, fracY = i32(fy) & 4095;
    int64_t dh = ceildiv(f->h * half, 4096), sw = (f->w * s) >> 12; bool clipped = left < 0 || left + sw > SW; if (left >= SW || left + sw <= 0) return;
    for (int64_t row = 0; row < dh; row++) { int64_t y = top - row; if (y < 0 || y >= SH) continue; int64_t sy = ceildiv(fracY + 1 + row * 4096, half) - 1; if (sy >= rows || sy >= f->h) break; int64_t x = left, frac = fracX; const uint8_t *q = f->pack + ((const uint32_t *)f->pack)[sy]; int runs = q[0] | q[1] << 8; q += 2;
        #define EDGE(at_, guard, free_) do { int64_t at = (at_), i = y * SW + at; if (i >= 0 && i < px.n && ((free_) || ((at >= 0 || ((guard) && at == -1)) && at <= SW))) px.p[i] -= (px.p[i] & 0x739c) >> 2; } while (0)
        for (; runs--; ) { int skip = q[0], k = q[2] | q[3] << 8; q += 4 + k; frac += skip * s; x += frac >> 12; frac &= 4095; frac += k * s; int64_t n = frac >> 12; frac &= 4095; if (!k) continue; if (!n) { EDGE(x, false, true); continue; } if (clipped && x >= SW) break; if (clipped && x < 0 && x + n <= 0) { x += n; continue; }
            if (x + n > 0) EDGE((clipped && x < 0 ? 0 : x) - 1, true, !clipped); int64_t b = clipped && x < 0 ? 0 : x, e = clipped && x + n > SW ? SW : x + n; half_span(px, y * SW + b, e - b); EDGE(e, false, !clipped); x = e; } } }

// ---- KI2's 3D stages (native-stage3d-port.js) ----
typedef struct { bool on; double ax, ay, az, bx, by, bz; } EdgeView;   // z stays a whole number
typedef struct { int kind; double x1, x2, y1, y2, oy1, oy2, slope; int constant; } Line;   // kind 0 none, 1 constant, 2 sloped
enum { FACE2 = 32, MAX_V = 4096, MAX_E = 8192, MAX_F = 2048 };
static struct { const int32_t *verts, *edges, *faces, *bsp, *tex; const int64_t *planes; const uint16_t *texels; int nv, ne, nf, nb, w; int32_t *cols; Pix px; double pos[3], sin, cos; int order[4096], n, at; bool half;
    EdgeView views[MAX_E]; uint8_t refs[MAX_E], seen[MAX_E]; } K2;
static int code(double v, double max) { return (v < 0 ? 1 : 0) | (v > max ? 2 : 0); }
static Line screen_line(const EdgeView *e) {
    Line l = {0}; if (!e->on) return l; double x1 = e->ax, x2 = e->bx, y1 = e->ay, y2 = e->by; if (y1 == y2) return l; double slope = trunc((x2 - x1) * 65536 / fabs(y2 - y1)); int ya = code(y1, SH - 1), yb = code(y2, SH - 1); if (ya & yb) return l;
    if ((ya | yb) & 1) { double dx = fsh(y1 * slope, 16); if (y1 < 0) { y1 = 0; x1 -= dx; } else { y2 = 0; x2 = e->ax + dx; } }
    if ((ya | yb) & 2) { double dx = fsh((SH - 1 - y1) * slope, 16); if (ya & 2) { y1 = SH - 1; x1 -= dx; } else { y2 = SH - 1; x2 = x1 + dx; } }
    l.oy1 = y1; l.oy2 = y2; l.y1 = y1; l.y2 = y2; int xa = code(x1, SW - 1), xb = code(x2, SW - 1); if (xa & xb) { l.kind = 1; l.constant = x1 > 0 ? SW : 0; return l; }
    if (xa | xb) { double g = trunc((y2 - y1) * 65536 / fabs(x2 - x1));
        if ((xa | xb) & 1) { double dy = fsh(x1 * g, 16); if (x1 < 0) { x1 = 0; y1 -= dy; } else { x2 = 0; y2 = y1 + dy; } }
        if ((xa | xb) & 2) { double dy = fsh((SW - 1 - x1) * g, 16); if (xa & 2) { x1 = SW - 1; y1 -= dy; } else { x2 = SW - 1; y2 = y1 + dy; } }
        if (y1 != y2) slope = trunc((x2 - x1) * 65536 / fabs(y2 - y1)); }
    if (y1 == y2) { if (l.oy1 == l.oy2) return l; l.kind = 1; l.constant = (x1 < x2 ? x1 : x2) == 0 ? 0 : SW - 1; return l; }
    l.kind = 2; l.x1 = x1; l.x2 = x2; l.y1 = y1; l.y2 = y2; l.slope = slope; return l; }
typedef struct { int32_t v[SH]; int min, max; } Side;
static struct { Side l, r; int minY, maxY, minX, maxX; } SP;
#define SWAP(a, b) do { double t_ = a; a = b; b = t_; } while (0)
static inline void side_put(Side *s, double y, int32_t v) { if (y >= 0 && y < SH) s->v[(int)y] = v; }
static bool scan_face(const int32_t *f) {
    memset(&SP, 0, sizeof SP); SP.l.min = SP.r.min = SH - 1; int active = 0, visible = 0; double minX = SW - 1, maxX = 0;
    for (int j = 0; j < f[6]; j++) { Line e = screen_line(&K2.views[f[7 + j]]); if (!e.kind) continue; active++; bool dir = f[17 + j];
        if (e.kind == 1) { Side *s = (e.y1 < e.y2) != !!dir ? &SP.l : &SP.r; int lo = fmin(e.oy1, e.oy2), hi = fmax(e.oy1, e.oy2); if (lo < s->min) s->min = lo; if (hi > s->max) s->max = hi; minX = fmin(minX, e.constant); maxX = fmax(maxX, e.constant); for (int y = lo; y <= hi; y++) side_put(s, y, e.constant); continue; }
        visible++; double x1 = e.x1, x2 = e.x2, y1 = e.y1, y2 = e.y2, o1 = e.oy1, o2 = e.oy2, slope = e.slope; Side *s = dir ? &SP.r : &SP.l; if (y1 > y2) { s = dir ? &SP.l : &SP.r; SWAP(x1, x2); SWAP(y1, y2); SWAP(o1, o2); slope = -slope; }
        double lo = fmin(y1, o1), hi = fmax(y2, o2); if (lo < s->min) s->min = lo; if (hi > s->max) s->max = hi; minX = fmin(minX, fmin(x1, x2)); maxX = fmax(maxX, fmax(x1, x2));
        for (double y = lo; y < y1; y++) side_put(s, y, i32(x1)); double fixed = x1 * 65536; for (double y = y1; y <= y2; y++, fixed = i32(fixed + slope)) side_put(s, y, i32(fixed) >> 16); if (hi != y2) for (double y = y2 + 1; y <= hi + 1; y++) side_put(s, y, i32(x2)); }
    if (!active || (!visible && (SP.l.min != SP.r.min || SP.l.max != SP.r.max))) return false;
    int minY = SP.l.min < SP.r.min ? SP.l.min : SP.r.min, maxY = SP.l.max > SP.r.max ? SP.l.max : SP.r.max; if (minY >= maxY) return false;
    for (int k = 0; k < 2; k++) { Side *s = k ? &SP.r : &SP.l; int fill = k ? SW - 1 : 0; if (s->min > minY || s->max < maxY) { if (k) maxX = SW - 1; else minX = 0; } for (int y = minY; y < s->min; y++) side_put(s, y, fill); for (int y = s->max + 1; y <= maxY; y++) side_put(s, y, fill); }
    SP.minY = minY; SP.maxY = maxY; SP.minX = minX; SP.maxX = maxX; return true; }
static void floor2(const int32_t *f, const int64_t *plane) {
    const int32_t *tex = K2.tex + f[27] * 24; int levels = tex[0]; double height = plane[1] ? (double)(-plane[3] / plane[1]) : 0, distance = (height - K2.pos[1]) * (SH * 65536.); if (!distance || SP.minY < SH / 2 + 1) return;
    double inverse = trunc(0x1p48 / -distance), step = trunc((trunc(0x1p48 / trunc(distance / -(SH / 2))) - inverse) / (SH / 2 - 1)); int32_t last = 256;
    for (int y = SH / 2 + 1; y < SH && y <= SP.maxY; y++) { double depth = trunc(0x1p48 / inverse); inverse += step; double du = trunc(depth / SH); int mip = 0, d15 = i32(depth) >> 15; int lim = i32(((double)last - d15) * 3) >> 1; for (double k = 8; k < lim && mip < 9; k *= 2) mip++; last = d15; if (y < SP.minY) continue;
        double ru = fsh(fsh(depth * K2.sin, 16) - fsh(du * -(SW / 2) * K2.cos, 16), 2) * 4, rv = fsh(fsh(depth * K2.cos, 16) + fsh(du * -(SW / 2) * K2.sin, 16), 2) * 4, rdu = -fsh(du * K2.cos, 16), rdv = fsh(du * K2.sin, 16);
        int m = mip < levels - 1 ? mip : levels - 1; if (m < 0) continue; const uint16_t *t = K2.texels + tex[2 + m * 2]; int w = tex[3 + m * 2], mask = w - 1; double left = SP.l.v[y];
        int64_t u = ru + left * rdu - (K2.pos[0] + f[4]) * 65536, v = rv + left * rdv + (K2.pos[2] + f[5]) * 65536, dux = rdu, dvx = rdv, z; if (f[2] & 1) { z = u; u = -v; v = z; z = dux; dux = -dvx; dvx = z; } if (f[2] & 2) { u = -u; v = -v; dux = -dux; dvx = -dvx; }
        for (int x = SP.l.v[y]; x <= SP.r.v[y]; x++, u += dux, v += dvx) pput(K2.px, y * SW + x, t[(v >> (m + 16) & mask) * w + (u >> (m + 16) & mask)]); } }
static int64_t along(const int32_t *f, const int64_t *plane, const int32_t *first, int x, int64_t inv) {
    i128 z = ((i128)1 << 48) / inv, vx = (i128)(x - SW / 2) * z / SH, value, s = (int64_t)K2.sin, c = (int64_t)K2.cos;
    if (!plane[2]) { if (!plane[0]) return 0; value = (((vx * s >> 16) + (z * c >> 16) + (i128)((int64_t)K2.pos[2] - first[2]) * 65536) * 32) / plane[0]; } else value = (((vx * c >> 16) - (z * s >> 16) + (i128)((int64_t)K2.pos[0] - first[0]) * 65536) * 32) / -(i128)plane[2];
    return (int64_t)(uint64_t)((unsigned __int128)((i128)f[3] * value + (i128)f[4] * 65536) * (unsigned __int128)(i128)inv); }
static void wall2(const int32_t *f, const int64_t *plane) {
    const EdgeView *e = NULL; double extent = -1; for (int j = 0; j < f[6]; j++) { const EdgeView *q = &K2.views[f[7 + j]]; if (!q->on) continue; double dx = fabs(q->ax - q->bx); if (dx >= extent) { extent = dx; e = q; } } if (!e) return;
    i128 unit = (i128)1 << 48, invA = unit / (int64_t)e->az, invB = unit / (int64_t)e->bz, st = extent == 0 ? 0 : (invB - invA) / (int64_t)(e->bx - e->ax); int minX = SP.minX, maxX = SP.maxX; const int32_t *first = K2.verts + K2.edges[f[7] * 2 + (f[17] ? 1 : 0)] * 3;
    int64_t invL = invA + (i128)(minX - (int64_t)e->ax) * st, invR = invA + (i128)(maxX - (int64_t)e->ax) * st; if (!invL || !invR) return; int64_t uL = along(f, plane, first, minX, invL), uR = along(f, plane, first, maxX, invR), us = maxX == minX ? 0 : (int64_t)((uint64_t)uR - (uint64_t)uL) / (maxX - minX), num = uL; int64_t tall = (f[2] ? -1 : 1) * 0x14000000000ll;
    for (int x = minX; x <= maxX; x++, num = (int64_t)((uint64_t)num + (uint64_t)us)) { int64_t inv = invL + (int64_t)((x - minX) * st); if (!inv) return; if (x < -1 || x > SW) continue; int32_t *c = K2.cols + (x + 1) * 3; c[0] = (int32_t)(inv == -1 ? -(uint64_t)num : num / inv); c[1] = 0; c[2] = (int32_t)(tall / inv); }
    const int32_t *tex = K2.tex + f[27] * 24; if (!tex[0]) return; const uint16_t *t = K2.texels + tex[2]; int w = tex[3];
    for (int y = SP.minY; y <= SP.maxY; y++) for (int x = SP.l.v[y]; x <= SP.r.v[y]; x++) { if (x < -1 || x > SW) continue; int32_t *c = K2.cols + (x + 1) * 3; pput(K2.px, y * SW + x, t[(c[1] >> 16 & (w - 1)) * w + (c[0] >> 16 & (w - 1))]); c[1] = iadd(c[1], c[2]); } }
static void smooth2(const EdgeView *view, bool dir) {
    Line e = screen_line(view); if (e.kind != 2 || !e.slope) return; double x1 = e.x1, x2 = e.x2, y1 = e.y1, y2 = e.y2, slope = e.slope; bool right = !dir ? y1 >= y2 : y1 < y2; if (y1 > y2) { SWAP(x1, x2); SWAP(y1, y2); slope = -slope; } double fixed = x1 * 65536; Pix px = K2.px;
    #define MIX(index, other, quarter) do { int64_t i_ = (index), o_ = (other); int q_ = (quarter); if (q_ < 3) { unsigned a_ = pget(px, i_), b_ = pget(px, o_); pput(px, i_, mix5(a_, b_, 3 - q_)); } } while (0)
    if (fabs(slope) < 0x20000) { for (double y = y1; y <= y2; y++, fixed = i32(fixed + slope)) { int fx = i32(fixed); int64_t i = (int64_t)y * SW + (fx >> 16); int q = (uint32_t)fx >> 14 & 3;
            if (right) { if (!q) pput(px, i, pget(px, i + 1)); else MIX(i, i + 1, q - 1); } else if (q) MIX(i, i - 1, 3 - q); } return; }
    int mag = i32(fabs(slope)) >> 16; if (!mag) return; int st = 65535 / mag, dx = right ? -1 : 1, dy = right ? (slope > 0 ? -SW : SW) : (slope > 0 ? SW : -SW); bool skipFirst = right ? slope >= 0 : slope <= 0, skipLast = right ? slope < 0 : slope > 0; double last = y2 - skipLast;
    for (double y = y1; y <= last; y++, fixed = i32(fixed + slope)) { if (y == y1 && skipFirst) continue; int fr = 0, fx = i32(fixed) >> 16; for (int j = 0; j <= mag; j++, fr += st) { int64_t i = (int64_t)y * SW + fx + j * dx; MIX(i, i + dy, fr >> 14 & 3); } } }
static bool faces_us(const int64_t *p) { return (i128)p[0] * (int64_t)K2.pos[0] + (i128)p[1] * (int64_t)K2.pos[1] + (i128)p[2] * (int64_t)K2.pos[2] + p[3] < 0; }
static void order2(int i, int depth) {
    if (i < 0 || i >= K2.nb || depth > K2.nb) return; const int32_t *n = K2.bsp + i * 4; bool back = faces_us(K2.planes + n[0] * 4); int a = back ? n[2] : n[1], c = back ? n[1] : n[2], m = n[3];   // children: front, back, middle
    if (a != -1) order2(a, depth + 1);
    if (m == -1) { if (K2.n < 4096) K2.order[K2.n++] = n[0]; } else order2(m, depth + 1);
    if (c != -1) order2(c, depth + 1); }
static void stage2_begin(void) {   // the camera is set: turns the vertices, cuts and projects the edges, sorts the faces
    static double vt[MAX_V][3]; for (int i = 0; i < K2.nv; i++) { const int32_t *v = K2.verts + i * 3; double dx = v[0] - K2.pos[0], dz = v[2] - K2.pos[2]; vt[i][0] = dz * K2.sin + dx * K2.cos; vt[i][1] = (v[1] - K2.pos[1]) * 65536; vt[i][2] = dz * K2.cos - dx * K2.sin; }
    for (int i = 0; i < K2.ne; i++) { double a[3], b[3]; memcpy(a, vt[K2.edges[i * 2]], 24); memcpy(b, vt[K2.edges[i * 2 + 1]], 24); EdgeView *e = &K2.views[i]; e->on = false; if (a[2] < 65536 && b[2] < 65536) continue;
        if (a[2] < 65536 || b[2] < 65536) { double *v = a[2] >= 65536 ? a : b, *h = a[2] < 65536 ? a : b; int64_t dz = v[2] - h[2], am = v[2] - 65536; double cx = v[0] + (double)(int64_t)(((i128)(int64_t)(h[0] - v[0]) * 65536 / dz * am) >> 16), cy = v[1] + (double)(int64_t)(((i128)(int64_t)(h[1] - v[1]) * 65536 / dz * am) >> 16); h[0] = cx; h[1] = cy; h[2] = 65536; }
        e->on = true; e->ax = trunc(a[0] * SH / a[2]) + SW / 2; e->ay = SH / 2 - trunc(a[1] * SH / a[2]); e->az = a[2]; e->bx = trunc(b[0] * SH / b[2]) + SW / 2; e->by = SH / 2 - trunc(b[1] * SH / b[2]); e->bz = b[2]; }
    K2.n = K2.at = 0; K2.half = false; order2(0, 0); memset(K2.refs, 0, K2.ne); memset(K2.seen, 0, K2.ne); for (int i = 0; i < K2.nf; i++) for (int j = 0; j < K2.faces[i * FACE2 + 6]; j++) K2.refs[K2.faces[i * FACE2 + 7 + j]]++; }
// paints faces until one that has sprites on it (returned: the script draws them, then calls again), -2 where the fighters stand, -1 at the end
static int stage2_run(void) {
    for (; K2.at < K2.n; K2.at++) { int i = K2.order[K2.at]; const int32_t *f = K2.faces + i * FACE2; const int64_t *p = K2.planes + i * 4;
        if (!K2.half) { if (f[0] == 1 && f[28] >= 65534) { if (f[28] == 65535) { K2.at++; return -2; } continue; }
            for (int j = 0; j < f[6]; j++) K2.seen[f[7 + j]]++;
            if (faces_us(p) && scan_face(f)) { if (f[0] == 1) floor2(f, p); else if (f[0] == 2) wall2(f, p); else for (int y = SP.minY; y <= SP.maxY; y++) for (int x = SP.l.v[y]; x <= SP.r.v[y]; x++) pput(K2.px, y * SW + x, f[1]); }
            if (f[29]) { K2.half = true; return i; } }
        K2.half = false; for (int j = 0; j < f[6]; j++) { int e = f[7 + j]; if (K2.seen[e] == K2.refs[e]) smooth2(&K2.views[e], f[17 + j]); } }
    return -1; }
static void sky2_tiles(Pix out, Pix s, int64_t base) {   // the sky of 80 small pictures, doubled, its lower half mirrored (built 320 wide; wider pictures take every column at x * 320 / width)
    enum { IW = 320 }; static uint16_t im[IW * (SH + 1)]; for (int y = 0; y < 60; y++) for (int x = 0; x < 160; x++) { unsigned a = pget(s, base + y * 160 + x), b = pget(s, base + y * 160 + x + 1); im[y * 640 + x * 2] = a; im[y * 640 + x * 2 + 1] = (a >> 1 & 0x3def) + (b >> 1 & 0x3def); }
    for (int y = 1; y < 119; y += 2) for (int x = 0; x < IW; x++) im[y * IW + x] = (im[(y - 1) * IW + x] >> 1 & 0x3def) + (im[(y + 1) * IW + x] >> 1 & 0x3def);
    memcpy(im + 119 * IW, im + 118 * IW, IW * 2); for (int y = 120; y < 240; y++) memcpy(im + y * IW, im + (239 - y) * IW, IW * 2);
    if (SW == IW) { if (out.n >= IW * SH) memcpy(out.p, im, IW * SH * 2); return; }
    for (int y = 0; y < SH; y++) for (int x = 0; x < SW; x++) pput(out, (int64_t)y * SW + x, im[y * IW + x * IW / SW]); }
static void sky2_rows(Pix out, Pix s, int mode, int width, int height, int offset, double scroll) {
    int stride = width + 4;
    if (SW != 320) {   // wider: every column from the middle out, the panorama wrapping (the script's other path)
        int64_t off = offset; for (int y = 0; y < height && y < SH; y++) { if (mode == 1 && y >= 130) off = i32(scroll * ((((y - 130) >> 1) + 1) * 256)) >> 12; int sy = mode == 0 && y >= 200 ? y - 40 : y; int64_t src = 4 + (int64_t)sy * stride;
            for (int x = 0; x < SW; x++) { int64_t t = (int64_t)(x - SW / 2 + 160) + off, sx = (t % width + width) % width; pput(out, (int64_t)y * SW + x, pget(s, src + sx)); } }
        return; }
    for (int y = 0; y < height && y < SH; y++) { if (mode == 1) { offset = (y < 130 ? i32(scroll) >> 4 : i32(scroll * ((((y - 130) >> 1) + 1) * 256)) >> 12) % width; if (offset < 0) offset += width; }
        bool wrapped = offset > width - 316; int tail = wrapped ? 4 * ((width - offset) / 4 + 1) : SW, over = tail - (width - offset), sy = mode == 0 && y >= 200 ? y - 40 : y; int64_t src = 4 + (int64_t)sy * stride; for (int x = 0; x < SW; x++) pput(out, y * SW + x, pget(s, x < tail ? src + offset + x : src + over + x - tail)); } }

// ---- KI1's 3D stages (native-stage3d-port-ki1.js) ----
typedef struct { int32_t x, y; } Pt; typedef struct { int y, l, r; int32_t lf, rf; } Span;
static Span spans[SH + 8]; static int span_n;
static int32_t slope1(Pt p, Pt q) { int d = q.y - p.y; return d ? (int32_t)((int64_t)shl(q.x - p.x, 16) / d) : 0; }
static void scan1(int y0, int y1, int32_t l, int32_t r, int32_t dl, int32_t dr) { if (y1 > SH - 1) y1 = SH - 1; for (int y = y0; y <= y1; y++, l = iadd(l, dl), r = iadd(r, dr)) if (y >= 0) { int a = l >> 16, b = r >> 16; if (a <= SW - 1 && b >= 0 && span_n < SH + 8) spans[span_n++] = (Span){y, a < 0 ? 0 : a, b > SW - 1 ? SW - 1 : b, l, r}; } }
static void triangle1(const Pt *p) {
    Pt a = p[0], b = p[1], c = p[2], t; span_n = 0; if (b.y <= a.y) { t = a; a = b; b = t; } if (c.y <= b.y) { t = b; b = c; c = t; } if (b.y <= a.y) { t = a; a = b; b = t; }
    #define MIN3(x, y, z) ((x) < (y) ? (x) < (z) ? (x) : (z) : (y) < (z) ? (y) : (z))
    #define MAX3(x, y, z) ((x) > (y) ? (x) > (z) ? (x) : (z) : (y) > (z) ? (y) : (z))
    if (a.y == c.y) { if (a.y >= 0 && a.y < SH) { int lo = MIN3(a.x, b.x, c.x), hi = MAX3(a.x, b.x, c.x); spans[span_n++] = (Span){a.y, lo < 0 ? 0 : lo, hi > SW - 1 ? SW - 1 : hi, 0, 0}; } return; }
    #define TOP(v) iadd(shl((v).x, 16), 32768)
    if (a.y == b.y) { if (b.x < a.x) { t = a; a = b; b = t; } scan1(a.y, c.y, TOP(a), TOP(b), slope1(a, c), slope1(b, c)); return; }
    if (b.y == c.y) { if (c.x < b.x) { t = b; b = c; c = t; } scan1(a.y, c.y, TOP(a), TOP(a), slope1(a, b), slope1(a, c)); return; }
    int32_t lng = slope1(a, c), sht = slope1(a, b), top = TOP(a); bool ll = lng < sht; scan1(a.y, b.y, top, top, ll ? lng : sht, ll ? sht : lng);
    int32_t low = slope1(b, c), ss = iadd(TOP(b), low), ls = iadd(top, imul(lng, b.y - a.y + 1)); scan1(b.y + 1, c.y, ll ? ls : ss, ll ? ss : ls, ll ? lng : low, ll ? low : lng); }
static inline int32_t div0(int32_t v, int32_t d) { return d ? (int32_t)((int64_t)v / d) : 0; }
// n values across a triangle; texture (n = 2) or ramp (n = 1)
static void shade1(const Pt *p, const int32_t *vals, int n, const uint16_t *src, int src_n, int stride, int offset, uint16_t *px) {
    int o[3] = {0, 1, 2}, t; if (p[o[1]].y <= p[o[0]].y) { t = o[0]; o[0] = o[1]; o[1] = t; } if (p[o[2]].y <= p[o[1]].y) { t = o[1]; o[1] = o[2]; o[2] = t; } if (p[o[1]].y <= p[o[0]].y) { t = o[0]; o[0] = o[1]; o[1] = t; }
    if (p[o[0]].y == p[o[1]].y && p[o[1]].x < p[o[0]].x) { t = o[0]; o[0] = o[1]; o[1] = t; } if (p[o[1]].y == p[o[2]].y && p[o[1]].x < p[o[2]].x) { t = o[1]; o[1] = o[2]; o[2] = t; }
    Pt a = p[o[0]], b = p[o[1]], c = p[o[2]]; const int32_t *va = vals + o[0] * n, *vb = vals + o[1] * n, *vc = vals + o[2] * n; if (a.y == c.y) return;
    int32_t ls = div0(shl(c.x - a.x, 16), c.y - a.y), ss = a.y == b.y ? 0 : div0(shl(b.x - a.x, 16), b.y - a.y), ver[2], cr[2]; bool left = a.y == b.y || ls < ss; for (int j = 0; j < n; j++) ver[j] = div0(shl(vc[j] - va[j], 20), c.y - a.y);
    if (a.y == b.y) for (int j = 0; j < n; j++) cr[j] = div0(shl(vb[j] - va[j], 20), b.x - a.x); else if (b.y == c.y) for (int j = 0; j < n; j++) cr[j] = div0(shl(vb[j] - vc[j], 20), b.x - c.x);
    else { int w = abs((imul(ls, b.y - a.y) >> 16) - (imul(ss, b.y - a.y) >> 16)); for (int j = 0; j < n; j++) cr[j] = div0((int32_t)((uint32_t)shl(vb[j], 20) - ((uint32_t)shl(va[j], 20) + (uint32_t)imul(ver[j], b.y - a.y))), w); }
    triangle1(p); int dir = left ? 1 : -1;
    for (int i = 0; i < span_n; i++) { Span s = spans[i]; int32_t f = left ? s.lf : s.rf, v[2]; int x = left ? s.l : s.r, end = left ? s.r : s.l, anchor = f >> 16, gap = abs(x - anchor);
        for (int j = 0; j < n; j++) { v[j] = iadd(iadd(shl(va[j], 20), imul(ver[j], s.y - a.y)), imul(gap, cr[j])); if (n == 2) v[j] = (int32_t)(uint32_t)((int64_t)v[j] - dir * ((int64_t)(f & 65535) * cr[j] >> 16)); }
        uint16_t *q = px + s.y * SW; if (n == 1) for (; left ? x <= end : x >= end; x += dir, v[0] = iadd(v[0], cr[0])) { int k = (v[0] >> 20) + offset + 2048; q[x] = k >= 0 && k < src_n ? src[k] : 0; }
        else for (; left ? x <= end : x >= end; x += dir, v[0] = iadd(v[0], cr[0]), v[1] = iadd(v[1], cr[1])) { int k = (v[1] >> 20 & 63) * stride + (v[0] >> 20 & 63); q[x] = k < src_n ? src[k] : 0; } } }
static void smooth1(Pt a, Pt b, uint16_t *px) {
    if (a.y == b.y) return; bool fwd = a.y < b.y; if (!fwd) { Pt t = a; a = b; b = t; } if ((a.x < 1 && b.x < 1) || (a.x > SW - 2 && b.x > SW - 2) || (a.y < 1 && b.y < 1) || (a.y > 238 && b.y > 238)) return;
    int32_t slope = slope1(a, b); int64_t amount = llabs((long long)slope); int32_t fixed = TOP(a); int end = b.y < 238 ? b.y : 238;
    if (amount < 131072) { for (int y = a.y; y <= end; y++, fixed = iadd(fixed, slope)) { int x = fixed >> 16; if (y > 0 && x > 0 && x < SW - 1) { uint16_t *p = px + y * SW + x; int q = (uint32_t)fixed >> 14 & 3; *p = fwd ? q ? mix5(p[0], p[1], 4 - q) : p[1] : mix5(p[0], p[-1], q); } } return; }
    bool pos = slope > 0, skip = fwd ? pos : !pos; int stop = end - (skip ? 0 : 1), wr = (fwd ? (pos ? -1 : 1) : (pos ? 1 : -1)) * SW, sp = amount >> 16, st = 65535 / sp, dir = fwd ? -1 : 1;
    for (int y = a.y + skip; y <= stop; y++) { fixed = iadd(TOP(a), imul(slope, y - a.y)); if (y <= 0) continue; int x = fixed >> 16, to = x + (fwd ? -sp : sp); if (x >= SW - 1 || to <= 0) continue; int left = x > 1 ? x : 1, e = to < SW - 2 ? to : SW - 2, d = y * SW + x + wr, q = 0;
        for (int at = left; dir > 0 ? at <= e : at >= e; at += dir, d += dir, q += st) if (d >= 0 && d < SW * SH) px[d] = mix5(px[d], pget((Pix){px, SW * SH}, y * SW + at), (uint32_t)q >> 14 & 3); } }
typedef struct { float pos[3], co, si, cp, sp, focal, zoom, cx, cy, near, limit; } Cam1;
static int32_t round1(float v) { return i32(rint(v)); }   // half to even, as the script's round
// points -> x, y (kept from before when behind the camera), raw depth
static void project1(const Cam1 *c, const float *p, int n, int32_t *o) {
    for (int i = 0; i < n; i++, p += 3, o += 3) { float dx = p[0] - c->pos[0], dy = p[1] - c->pos[1], dz = p[2] - c->pos[2], fw = dx * c->si + dz * c->co, depth = fw * c->cp - dy * c->sp; o[2] = 0; if (!(depth >= c->near)) continue;
        float inv = c->focal / depth * 65536.f, x = (dx * c->co - dz * c->si) * inv * c->zoom + c->cx, y = c->cy - (fw * c->sp + dy * c->cp) * inv * c->zoom; if (fabsf(x) < c->limit && fabsf(y) < c->limit && inv >= 0 && inv < c->limit) { o[0] = round1(x); o[1] = round1(y); o[2] = round1(inv); } } }
// nodes: kind, a, b, c (kind 0: children a b, plane in fp; kind 2: a first of kids, b count; leaf 0: a first of groups, b count; leaves 1 and 2: the script's)
enum { FACE1 = 24 };
static struct { const int32_t *nodes, *kids, *groups, *gfaces, *faces, *refs, *roots, *v, *texat; const float *np, *gp, *bounds; const uint16_t *texels, *ramps; int32_t *order; int nn, ne, nr, nv, actor, offset, w; uint16_t *px; float pos[3];
    int32_t list[16384]; int n, at; uint8_t seen[16384], shown[16384]; } K1;
static int depth1(int node) { const int32_t *q = K1.nodes + node * 4; if (q[0] == 12) return K1.actor; return (q[0] == 10 || q[0] == 11) && q[3] >= 0 && q[3] < K1.nv ? K1.v[q[3] * 3 + 2] : 0; }
static void visit1(int i) {
    const int32_t *q = K1.nodes + i * 4; if (q[0] == 0) { const float *p = K1.np + i * 3; float side = p[0] * K1.pos[0] + p[1] * K1.pos[2]; bool f = side + p[2] < 0; visit1(f ? q[2] : q[1]); visit1(f ? q[1] : q[2]); return; }
    if (q[0] == 2) { int32_t *o = K1.order + q[1]; const int32_t *k = K1.kids + q[1]; for (int a = 1; a < q[2]; a++) { int32_t x = o[a]; int d = depth1(k[x]), b = a; while (b > 0 && depth1(k[o[b - 1]]) > d) { o[b] = o[b - 1]; b--; } o[b] = x; } for (int a = 0; a < q[2]; a++) visit1(k[o[a]]); return; }
    if (q[0] != 10) { if (K1.n < 16384) K1.list[K1.n++] = -1 - i; return; }
    for (int a = 0; a < q[2]; a++) { const int32_t *g = K1.groups + (q[1] + a) * 3; const float *p = K1.gp + (q[1] + a) * 4; float d = p[0] * K1.pos[0] + p[1] * K1.pos[1] + p[2] * K1.pos[2] + p[3]; bool vis = d < 0; for (int b = 0; b < g[1]; b++) if (K1.n < 16384) K1.list[K1.n++] = K1.gfaces[g[0] + b] * 4 + (vis || g[2]) + 2 * (!vis && g[2]); } }
static void stage1_begin(void) { K1.n = K1.at = 0; memset(K1.seen, 0, K1.ne); memset(K1.shown, 0, K1.ne); int s = 0; while (s < K1.nr && K1.pos[1] >= K1.bounds[s + 1]) s++; for (int i = 0; i < s; i++) visit1(K1.roots[i]); for (int i = K1.nr - 1; i >= s; i--) visit1(K1.roots[i]); }
// paints faces until a node the script draws (returned), -1 at the end
static int stage1_run(void) {
    while (K1.at < K1.n) { int k = K1.list[K1.at++]; if (k < 0) return -1 - k; const int32_t *f = K1.faces + (k >> 2) * FACE1; bool back = k & 2, paint = (k & 1) && !f[2]; Pt p[4]; int32_t sum = 0; for (int i = 0; i < 4; i++) { const int32_t *v = K1.v + f[3 + i] * 3; p[i] = (Pt){v[0] >> 16, v[1] >> 16}; if (!v[2]) paint = false; sum = iadd(sum, v[2]); }
        if (paint) { static const int tri[2][2][3] = {{{0, 1, 2}, {0, 2, 3}}, {{0, 1, 2}, {0, 3, 2}}}; for (int t = 0; t < 2; t++) { const int *id = tri[f[0] != 0][t]; Pt q[3] = {p[id[0]], p[id[1]], p[id[2]]};
                if (f[0] == 0) { triangle1(q); for (int i = 0; i < span_n; i++) for (int x = spans[i].l; x <= spans[i].r; x++) K1.px[spans[i].y * SW + x] = f[1]; }
                else if (f[0] == 1) { int d = sum >> 17, at = K1.texat[f[1] * 4 + (d >= 18 ? 0 : d >= 12 ? 1 : d >= 6 ? 2 : 3)]; int32_t uv[6]; for (int i = 0; i < 3; i++) { uv[i * 2] = f[11 + id[i] * 2]; uv[i * 2 + 1] = f[12 + id[i] * 2]; } if (at >= 0) shade1(q, uv, 2, K1.texels + at, 4096, 1 << ((f[19] - 1) & 31), 0, K1.px); }
                else { int32_t sh[3] = {f[11 + id[0]], f[11 + id[1]], f[11 + id[2]]}; shade1(q, sh, 1, K1.ramps + abs(f[1]) * 4160, 4160, 0, f[1] >= 20 ? K1.offset : 0, K1.px); } } }
        for (int i = 0; i < 4; i++) { int e = f[7 + i]; if (e < 0) continue; K1.seen[e]++; if (paint && !back) K1.shown[e]++; if (K1.seen[e] == K1.refs[e] && K1.shown[e]) { Pt a = p[i], b = p[(i + 1) % 4]; if (paint && !back) smooth1(b, a, K1.px); else smooth1(a, b, K1.px); } } }
    return -1; }
static void sky1_layer(Pix out, Pix s, int64_t offset, int y, int height, int width, int x) {
    if (SW != 320) { int ex = (SW - 320) >> 1; for (int dy = y > 0 ? y : 0; dy < SH && dy < y + height; dy++) { int64_t at = offset + (int64_t)(dy - y) * (width + 4); for (int dx = 0; dx < SW; dx++) { int t = x + dx - ex, sx = (t % width + width) % width; pput(out, (int64_t)dy * SW + dx, pget(s, at + sx)); } } return; }   // wider: EX columns further left, round the wrap
    bool wrapped = x > width - 316; int tail = 4 * ((width - x) / 4 + 1), over = tail - (width - x); for (int dy = y > 0 ? y : 0; dy < SH && dy < y + height; dy++) { int64_t at = offset + (int64_t)(dy - y) * (width + 4); for (int dx = 0; dx < SW; dx++) pput(out, dy * SW + dx, pget(s, at + (wrapped && dx >= tail ? over + dx - tail : x + dx))); } }

// ---- KI2's bridge (native-stage3d-port-ki2-bridge.js): its background, see the notes there ----
#define BG 0x88618000u
static unsigned avg5(unsigned a, unsigned b) { return (a >> 1 & 0x3def) + (b >> 1 & 0x3def); }
static void panorama2(Pix bg, const uint8_t *segments, int k, int32_t counter, uint16_t *out) {
    static uint16_t mem[242 * 320 + 32]; Pix fb = {mem, 242 * 320 + 32}; memset(mem, 0, sizeof mem); const uint8_t *b8 = (const uint8_t *)bg.p; int64_t bn = bg.n * 2;
    #define U16(a) pget(bg, ((int64_t)(a) - BG) >> 1)
    #define U8(a) ({ int64_t o_ = (int64_t)(a) - BG; o_ >= 0 && o_ < bn ? b8[o_] : 0; })
    #define WORD(a) ((int64_t)(uint32_t)(U16(a) | U16((a) + 2) << 16))
    if (k > 0x310) k = 0x310; int seg = 0; while (seg < 6 && !((k >> 3) < segments[seg + 1])) seg++; int64_t A = WORD(0x88618400ll + seg * 4), B = WORD(0x88618404ll + seg * 4), codes = WORD(0x88618000ll + (k >> 3) * 4), cols = WORD(0x88618200ll + (k >> 3) * 4), water = WORD(0x88618420ll) + 8, saved = codes, savedCols = cols; bool twice = true; int shift[16]; for (int i = 0; i < 16; i++) { int v = i * (k & 7) - 2; shift[i] = v < 0 ? 0 : v >> 2; }
    for (int line = 0, row = 1; row < 241; line++, row++) { int x = 0, fix[64], fn = 0, odd = line & 1 ? 2 : 1; int64_t dst = row * SW, t0 = A + 2, t1 = B + 2; A += (int16_t)U16(A); B += (int16_t)U16(B);
        while (x != 320) { if (codes - BG >= bn) break; int op = (int8_t)U8(codes), n = 4; codes++;
            if (op & 0x40) { n = (int8_t)U8(codes); codes++;
                if (n < 0) { if (op < 0) { int d = (op & 15) << 7 | (n & 0x7f); if (op & 0x10) d = -d; if (op & 0x20) t1 += 2 * d; else t0 += 2 * d; continue; }
                    int count = (n & 0x7f) | (op & 3) << 7, bytes = count * 2, scroll = (shl(counter, 4) / (line + 110)) % 320; int64_t src = water + 2 * x + 2 * scroll, start = dst, end = dst + ((bytes & ~7) + 8) / 2, p = start; x += count;
                    for (int64_t d = dst; d != end; d += 4, src += 8) for (int j = 0; j < 4; j++) pput(fb, d + j, U16(src + j * 2)); if (op >> 2 & odd) { pput(fb, p - 1, pget(fb, p)); p--; } if ((op >> 4 & odd) && fn < 64) fix[fn++] = start + count; pput(fb, p - 1, avg5(pget(fb, p - 1), pget(fb, p))); dst += count; t0 += bytes; t1 += bytes; continue; } }
            if (n) { x += n; int bytes = 2 * n; int64_t end = dst + ((bytes & ~7) + 8) / 2, src = op >= 0 ? t0 + 2 * (op & 0x3f) : t1 + 2 * ((op & 0x3f) - 0x40); for (int64_t d = dst; d != end; d += 4, src += 8) for (int j = 0; j < 4; j++) pput(fb, d + j, U16(src + j * 2)); } dst += n; t0 += 2 * n; t1 += 2 * n; }
        for (int i = 0; i < fn; i++) { pput(fb, fix[i], pget(fb, fix[i] - 1)); pput(fb, fix[i] - 1, avg5(pget(fb, fix[i] - 1), pget(fb, fix[i]))); }
        int left = 312; int64_t from = row * SW, to = from - SW; while (left > 0) { if (cols - BG >= bn) break; int fac = U8(cols), count = U8(cols + 1); cols += 2; left -= count; int chunks = ((2 * count & ~7) + 8) / 8, s = fac < 16 ? shift[fac] : 0, off = (s & ~1) / 2;
            for (int c = 0; c < chunks; c++) { int64_t src = from + off + c * 4, d = to + c * 4; if (!(s & 1)) { for (int j = 0; j < 4; j++) pput(fb, d + j, pget(fb, src + j)); continue; } uint64_t p = (get4(fb, src) + 0x0421042104210421ull) & HALF, q = get4(fb, src + 1) & HALF; put4(fb, d, (p + q) >> 1); } from += count; to += count; }
        if (twice) { codes = saved; cols = savedCols; twice = false; } else { saved = codes; savedCols = cols; twice = true; } water += 0x280; for (int j = 312; j < 320; j++) mem[(row - 1) * SW + j] = 0; }
    memcpy(out, mem, SW * SH * 2); memset(out + 238 * SW, 0, 2 * SW * 2); }
// ---- KI1's bridge (native-stage3d-port-ki1-bridge.js background) ----
static void canyon1(Pix px, Pix im, const int32_t *d, int stride, int pan) {
    if (d[17]) for (int g = 0; g < 4; g++) for (int c = 0; c < 3; c++) for (int y = d[9]; y < d[9] + d[10]; y++) pput(px, y * SW + 319 - g * 3 - c, pget(px, y * SW + 311 - g)); int sg = d[8] > 0 ? 1 : d[8] < 0 ? -1 : 0, n = abs(d[8]);
    static bool found[1024]; memset(found, 0, sizeof found); for (int y = 0; y < n; y++) for (int x = 0; x < SW; x++) { unsigned s = pget(im, (int64_t)(d[6] + y * sg) * stride + pan + x); int64_t at = (int64_t)(d[7] + y * sg) * SW + x; if (found[x]) pput(px, at, s); else if (s) { pput(px, at, ((s & 0x7bde) + (pget(px, at) & 0x7bde)) >> 1); found[x] = true; } }
    for (int y = 0; y < d[5]; y++) for (int x = 0; x < SW; x++) pput(px, (int64_t)(d[4] + y) * SW + x, pget(im, (int64_t)(d[3] + y) * stride + pan + x)); }
// both bridges' ropes: 42 nodes of 12 floats (x, y, speed x, y, weight, x and y before, rest length, stiffness, -, load, -)
static void springs(float *m, int passes, float dt, float damping, bool flat) {
    for (; passes--; ) { for (int i = 0; i < 42; i++) { m[i * 12 + 5] = m[i * 12]; m[i * 12 + 6] = m[i * 12 + 1]; }
        for (int i = 1; i <= 40; i++) { float *n = m + i * 12, fx = 0, fy = 0; for (int k = 0; k < 2; k++) { const float *o = k ? n - 12 : n + 12; float ax = o[5] - n[5], ay = o[6] - n[6], d = sqrtf(ax * ax + ay * ay); if (!(d < n[7])) { float f = (d - n[7]) / n[7] * n[8]; fx += ax / d * f; fy += ay / d * f; } }
            float vx = n[2] + fx / n[4] * dt, vy = n[3] + ((fy - n[10]) / n[4] - n[4]) * dt; n[10] = 0; vx -= vx * damping; vy -= vy * damping; n[2] = vx; n[3] = vy; n[0] += vx * dt; n[1] = flat ? 3 : n[1] + vy * dt; } } }

// ---- KI1's bridges in widescreen (native-stage3d-port-ki1-bridge.js backgroundWide): the sky strip reflected past its 320
// columns, the wall / floor picture panned with its edge column repeated, the smeared rows; d: the descriptor with the shake ----
static void copy_within(Pix p, int64_t to, int64_t from, int64_t end) {   // Uint16Array.prototype.copyWithin
    int64_t n = p.n; to = to < 0 ? (n + to > 0 ? n + to : 0) : (to < n ? to : n); from = from < 0 ? (n + from > 0 ? n + from : 0) : (from < n ? from : n); end = end < 0 ? (n + end > 0 ? n + end : 0) : (end < n ? end : n);
    int64_t k = end - from; if (k > n - to) k = n - to; if (k > 0) memmove(p.p + to, p.p + from, k * 2); }
static void canyon_wide(Pix px, Pix im, Pix sky, const int32_t *d, int64_t pan, int64_t off, int W, int EX) {
    bool odd = d[2] & 1; int64_t stride = d[2] / 2, rows = sky.n / 320;
    #define IMG(row_, x_) (odd ? 0u : pget(im, (int64_t)(row_) * stride + ({ int64_t q_ = pan + (x_); q_ > stride - 1 ? q_ = stride - 1 : 0; q_ < 0 ? 0 : q_; })))
    for (int64_t r = 0; r < rows; r++) { int64_t y = d[9] + r; if (y < 0 || y >= 240) continue; for (int c = 0; c < W; c++) { int64_t m = ((c - EX + off) % 640 + 640) % 640; pput(px, y * W + c, pget(sky, r * 320 + (m < 320 ? m : 639 - m))); } }
    if (d[15]) { for (int y = 8 - d[9] > 0 ? 8 - d[9] : 0; y < 12; y++) { int64_t from = d[9] + y / 3, to = d[9] - 8 + y; if (from >= 0 && from < 240 && to >= 0 && to < 240) copy_within(px, to * W, from * W, from * W + W); }
        int64_t last = d[9] + d[10] - 1; for (int y = 0; y < 10; y++) { int64_t to = d[9] + d[10] + y; if (last >= 0 && last < 240 && to < 240) copy_within(px, to * W, last * W, last * W + W); } }
    int n = abs(d[8]), sg = d[8] > 0 ? 1 : d[8] < 0 ? -1 : 0;
    for (int c = 0; c < W; c++) { int x = c - EX; bool found = false; for (int y = 0; y < n; y++) { unsigned source = IMG(d[6] + (int64_t)y * sg, x); int64_t ty = d[7] + (int64_t)y * sg; if (ty < 0 || ty >= 240) continue; int64_t at = ty * W + c;
            if (!found) { if (!source) continue; pput(px, at, ((source & 0x7bde) + (pget(px, at) & 0x7bde)) >> 1); found = true; } else pput(px, at, source); } }
    for (int64_t y = 0; y < d[5]; y++) { int64_t ty = d[4] + y; if (ty < 0 || ty >= 240) continue; for (int c = 0; c < W; c++) pput(px, ty * W + c, IMG(d[3] + y, c - EX)); }
    #undef IMG
}
