// paint.h: boxes, gradients, shadows and text of the page (js/page.js), drawn on the CPU into premultiplied RGBA pictures that become textures.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef struct { float x, y, w, h, r[4], blur; } Shape;   // r: corner radii from top left clockwise; blur: CSS blur radius
// min(max(x, y), 0) + hypot(max(x, 0), max(y, 0)) without the square root where one side is <= 0 (hypot(0, y) is |y| exactly)
static inline float round_dist(float x, float y) { if (x <= 0) return y <= 0 ? fmaxf(x, y) + 0.f : 0.f + y; if (y <= 0) return 0.f + x; return 0.f + sqrtf(x * x + y * y); }   // distances of a picture (under 1e4): no overflow for hypotf to guard against
// a blurred edge: H(x) = (1 - erf(x)) / 2, from a table (the pictures are 8 bit: its error, under 1e-6, never shows), 1 below -4, 0 above 4.
// .5 (erf(u) + erf(v)) = 1 - H(u) - H(v). It was a third of a blurred shape's time as erff.
#define HN 4096
static float H_tab[HN + 2]; static void __attribute__((constructor)) H_init(void) { for (int i = 0; i <= HN + 1; i++) H_tab[i] = .5f * (1 - erff(-4 + i * (8.f / HN))); }
static inline float Hf(float x) { if (x <= -4) return 1; if (x >= 4) return 0; float f = (x + 4) * (HN / 8.f); int i = (int)f; f -= i; return H_tab[i] + (H_tab[i + 1] - H_tab[i]) * f; }
static inline float mn(float a, float b) { return a < b ? a : b; }
static float shape_cover(const Shape *s, float px, float py) {   // 0..1 at a pixel's middle
    if (s->w <= 0 || s->h <= 0) return 0; float cx = s->x + s->w / 2, cy = s->y + s->h / 2, dx = px - cx, dy = py - cy, r = dx < 0 ? (dy < 0 ? s->r[0] : s->r[3]) : (dy < 0 ? s->r[1] : s->r[2]);
    if (s->blur > .5f) { float sg = s->blur / 2, k = .70711f / sg; if (r < 1) { float a = 1 - Hf((px - s->x) * k) - Hf((s->x + s->w - px) * k), b = 1 - Hf((py - s->y) * k) - Hf((s->y + s->h - py) * k); return a * b; }   // square corners: exact
        float R = mn(mn(s->w, s->h) / 2, r + sg), X = fabsf(dx) - s->w / 2 + R, Y = fabsf(dy) - s->h / 2 + R, D = round_dist(X, Y) - R; return Hf(D * k); }
    float qx = fabsf(dx) - s->w / 2 + r, qy = fabsf(dy) - s->h / 2 + r, d = round_dist(qx, qy) - r, c = .5f - d; return c < 0 ? 0 : c > 1 ? 1 : c; }
// shape_cover where the answer is certain: a sharp shape (no blur) covers 1 a pixel or more inside its straight edges and
// clear of its largest corner, 0 a pixel or more outside its box (the formula gives exactly those there); else the formula
static inline float cover(const Shape *s, float X, float Y) {
    if (s->blur > .5f || s->w <= 0 || s->h <= 0) return shape_cover(s, X, Y);
    float hw = s->w / 2, hh = s->h / 2, ax = fabsf(X - (s->x + hw)), ay = fabsf(Y - (s->y + hh)); if (ax >= hw + 1 || ay >= hh + 1) return 0;
    float rm = fmaxf(fmaxf(s->r[0], s->r[1]), fmaxf(s->r[2], s->r[3])); if ((ax <= hw - rm - 1 && ay <= hh - 1) || (ay <= hh - rm - 1 && ax <= hw - 1)) return 1;
    return shape_cover(s, X, Y); }
// the pixels x (middle x + .5) of row Y where cover() is 1 for certain, as [*a, *b] (*a > *b: none); 0.01 inside that zone
static inline void full_span(const Shape *s, float Y, int W, int *a, int *b) {
    *a = 1; *b = 0; if (s->blur > .5f || s->w <= 0 || s->h <= 0) return;
    float hw = s->w / 2, hh = s->h / 2, ay = fabsf(Y - (s->y + hh)), rm = fmaxf(fmaxf(s->r[0], s->r[1]), fmaxf(s->r[2], s->r[3])), L;
    if (ay <= hh - rm - 1) L = hw - 1; else if (ay <= hh - 1) L = hw - rm - 1; else return;
    L -= .01f; if (L < 0) return; float cx = s->x + hw; int lo = (int)ceilf(cx - L - .5f), hi = (int)floorf(cx + L - .5f); *a = lo < 0 ? 0 : lo; *b = hi > W - 1 ? W - 1 : hi; }
// full_span, and with it [*oa, *ob]: the pixels where cover() may be more than 0 (0 for certain outside it). Each corner
// counts with its own radius, so a circle's middle is sure too (full_span, by the largest corner, finds none in one); a
// pixel of margin round both edges (a half is enough), so float rounding never decides. Blurred: blur_span's sure span, every other pixel
// Blurred: where the shape covers more than 1 - 2e-7 (3.5 sigma inside its edge, D * k <= -3.5 in shape_cover) counts as sure;
// the rest of the row may be covered (the painter's box, its blur margin, bounds it)
static inline void blur_span(const Shape *s, float Y, int W, int *a, int *b) {
    *a = 1; *b = 0; if (s->w <= 0 || s->h <= 0) return; float sg = s->blur / 2, e = 3.5f / (.70711f / sg) + 1, hw = s->w / 2, hh = s->h / 2, cx = s->x + hw, dy = Y - (s->y + hh), ay = fabsf(dy); if (ay > hh - e) return;
    float L[2]; for (int side = 0; side < 2; side++) { float r = side ? (dy < 0 ? s->r[1] : s->r[2]) : (dy < 0 ? s->r[0] : s->r[3]); if (r < 1) { L[side] = hw - e; continue; }   // square corners: the box e in
        float R = mn(mn(s->w, s->h) / 2, r + sg), q = ay - hh + R, c = R - e;   // D <= -e: round_dist(X, q) <= R - e, X = |dx| - hw + R
        if (c < 0) L[side] = hw - e; else if (q <= 0) L[side] = hw - R + c; else L[side] = q > c ? -1 : hw - R + sqrtf(c * c - q * q); }
    if (L[0] < 0 || L[1] < 0) return; int lo = (int)ceilf(cx - L[0] - .5f), hi = (int)floorf(cx + L[1] - .5f); *a = lo < 0 ? 0 : lo; *b = hi > W - 1 ? W - 1 : hi; }
static inline void row_spans(const Shape *s, float Y, int W, int *a, int *b, int *oa, int *ob) {
    *a = 1; *b = 0; *oa = 0; *ob = W - 1; if (s->blur > .5f) { blur_span(s, Y, W, a, b); return; } if (s->w <= 0 || s->h <= 0) { *oa = 1; *ob = 0; return; }
    float hw = s->w / 2, hh = s->h / 2, cx = s->x + hw, dy = Y - (s->y + hh), ay = fabsf(dy), rl = dy < 0 ? s->r[0] : s->r[3], rr = dy < 0 ? s->r[1] : s->r[2];
    if (rl < 0 || rr < 0) { full_span(s, Y, W, a, b); return; } if (ay >= hh + 1) { *oa = 1; *ob = 0; return; }
    float ql = ay - hh + rl, qr = ay - hh + rr, ol = ql <= 0 ? hw + 1 : hw - rl + sqrtf(fmaxf(0, (rl + 1) * (rl + 1) - ql * ql)), or_ = qr <= 0 ? hw + 1 : hw - rr + sqrtf(fmaxf(0, (rr + 1) * (rr + 1) - qr * qr));
    int A = (int)floorf(cx - fmaxf(ol, 0) - .51f), B = (int)ceilf(cx + fmaxf(or_, 0) - .49f); *oa = A < 0 ? 0 : A; *ob = B > W - 1 ? W - 1 : B;
    if (ay > hh - 1) return;   // as cover(): sure only a pixel or more inside the straight edges
    float sl = (ql <= 0 ? hw - 1 : hw - rl + sqrtf(fmaxf(0, (rl - 1) * (rl - 1) - ql * ql))) - .01f, sr = (qr <= 0 ? hw - 1 : hw - rr + sqrtf(fmaxf(0, (rr - 1) * (rr - 1) - qr * qr))) - .01f;
    int lo = (int)ceilf(cx - sl - .5f), hi = (int)floorf(cx + sr - .5f); *a = lo < 0 ? 0 : lo; *b = hi > W - 1 ? W - 1 : hi; }
static inline void over(uint8_t *d, const float *c, float k) {   // c: straight 0..255 rgb, 0..1 alpha
    float a = c[3] * k; if (a <= 0) return; float i = 1 - a; d[0] = c[0] * a + d[0] * i + .5f; d[1] = c[1] * a + d[1] * i + .5f; d[2] = c[2] * a + d[2] * i + .5f; d[3] = 255 * a + d[3] * i + .5f; }
static void stops_at(const float *s, int n, float t, float *o) {   // s: n x {at, r, g, b, a}; mixed premultiplied, as browsers do
    if (t <= s[0]) { memcpy(o, s + 1, 16); return; } for (int i = 1; i < n; i++) if (t <= s[i * 5]) { const float *a = s + i * 5 - 5, *b = s + i * 5; float w = b[0] - a[0], k = w > 1e-6f ? (t - a[0]) / w : 1, al = a[4] + (b[4] - a[4]) * k; for (int j = 1; j < 4; j++) o[j - 1] = al > 0 ? (a[j] * a[4] * (1 - k) + b[j] * b[4] * k) / al : 0; o[3] = al; return; } memcpy(o, s + (n - 1) * 5 + 1, 16); }
// stops_at, quicker: pre (per stop) = premultiplied r g b and 1 / (its position - the one before) (0: no width), worked
// out once a shape; one reciprocal a pixel instead of three divisions (within a float's last bit of stops_at)
static void stops_pre(const float *s, int n, float *pre) { for (int i = 0; i < n; i++) { const float *a = s + i * 5; float w = i ? a[0] - a[-5] : 0; pre[i * 4] = a[1] * a[4]; pre[i * 4 + 1] = a[2] * a[4]; pre[i * 4 + 2] = a[3] * a[4]; pre[i * 4 + 3] = w > 1e-6f ? 1 / w : 0; } }
static inline void stops_fast(const float *s, const float *pre, int n, float t, float *o) {
    if (t <= s[0]) { memcpy(o, s + 1, 16); return; } for (int i = 1; i < n; i++) if (t <= s[i * 5]) { const float *a = s + i * 5 - 5, *b = s + i * 5, *pa = pre + i * 4 - 4, *pb = pre + i * 4; float k = pb[3] > 0 ? (t - a[0]) * pb[3] : 1, k1 = 1 - k, al = a[4] + (b[4] - a[4]) * k;
        if (!(al > 0)) o[0] = o[1] = o[2] = 0; else if (a[4] == 0) memcpy(o, b + 1, 12); else if (b[4] == 0) memcpy(o, a + 1, 12);
        else { float r = 1 / al; o[0] = (pa[0] * k1 + pb[0] * k) * r; o[1] = (pa[1] * k1 + pb[1] * k) * r; o[2] = (pa[2] * k1 + pb[2] * k) * r; } o[3] = al; return; } memcpy(o, s + (n - 1) * 5 + 1, 16); }
// paint: kind (0 one colour, 1 linear, 2 radial), repeating, x0, y0, x1, y1 (linear: the line; radial: middle and radii), n, stops...
static void paint_shape(uint8_t *d, int W, int H, const Shape *s, const Shape *hole, const Shape *keep, const float *p) {
    float m = s->blur * 1.5f + 1; int x0 = fmaxf(0, floorf(s->x - m)), y0 = fmaxf(0, floorf(s->y - m)), x1 = fminf(W, ceilf(s->x + s->w + m)), y1 = fminf(H, ceilf(s->y + s->h + m)), kind = p[0], n = p[6]; const float *st = p + 7; float lx = p[4] - p[2], ly = p[5] - p[3], ll = lx * lx + ly * ly, c[4]; memcpy(c, st + 1, 16); float pre_[4 * 32], *pre = kind && n <= 32 ? pre_ : NULL; if (pre) stops_pre(st, n, pre);
    float *ux2 = kind == 2 && x1 > x0 ? malloc((size_t)(x1 - x0) * sizeof *ux2) : NULL; if (ux2) for (int x = x0; x < x1; x++) { float u = (x + .5f - p[2]) / fmaxf(p[4], .01f); ux2[x - x0] = u * u; }
    // per row: the shape's sure span (k 1 without the formula), the hole's (nothing to paint), a 0 deg linear gradient's colour (t is the same along the row)
    float a = st[0], z = st[(n - 1) * 5], rfx = fmaxf(p[4], .01f), rfy = fmaxf(p[5], .01f); for (int y = y0; y < y1; y++) { float Y = y + .5f; int sa, sb, pa, pb, ha = 1, hb = 0, u0, u1; row_spans(s, Y, W, &sa, &sb, &pa, &pb); if (hole) row_spans(hole, Y, W, &ha, &hb, &u0, &u1); int xs = pa > x0 ? pa : x0, xe = pb + 1 < x1 ? pb + 1 : x1; bool rowc = kind == 1 && lx == 0, done = false; float ry_ = kind == 2 ? (Y - p[3]) / rfy : 0;
      if (!kind && !hole && !keep && c[3] == 1 && sa <= sb) { int fa = sa > x0 ? sa : x0, fb = sb < x1 - 1 ? sb : x1 - 1; if (fa <= fb) {   // one opaque colour over its sure span: what over() gives at k 1, a 1
          uint8_t v[4] = {(uint8_t)(c[0] + .5f), (uint8_t)(c[1] + .5f), (uint8_t)(c[2] + .5f), (uint8_t)(255 + .5f)}; uint32_t u; memcpy(&u, v, 4); uint8_t *q = d + ((size_t)y * W + fa) * 4; for (int x = fa; x <= fb; x++, q += 4) memcpy(q, &u, 4);
          for (int x = xs; x < xe; x++) { if (x >= fa && x <= fb) { x = fb; continue; } float X = x + .5f, k = cover(s, X, Y); if (k <= 0) continue; over(d + ((size_t)y * W + x) * 4, c, k); } continue; } }
      float lk = -1; uint32_t lin = 0, lout = 0;   // the last pixel over() made: its cover, what was under it, the answer (c the same)
      for (int x = xs; x < xe; x++) { if (x >= ha && x <= hb) { x = hb; continue; } float X = x + .5f, k = x >= sa && x <= sb ? 1 : cover(s, X, Y); if (k <= 0) continue; if (hole) k *= 1 - cover(hole, X, Y); if (keep) k *= cover(keep, X, Y); if (k <= .002f) continue;
        if (kind && !(rowc && done)) { done = true; lk = -1; float t; if (kind == 1) t = ll > 0 ? ((X - p[2]) * lx + (Y - p[3]) * ly) / ll : 0; else { float u2; if (ux2) u2 = ux2[x - x0]; else { float u = (X - p[2]) / rfx; u2 = u * u; } t = sqrtf(u2 + ry_ * ry_); } if (p[1] && z > a) t = a + fmodf(fmodf(t - a, z - a) + z - a, z - a); if (pre) stops_fast(st, pre, n, t, c); else stops_at(st, n, t, c); }
        uint8_t *q = d + ((size_t)y * W + x) * 4; uint32_t in; memcpy(&in, q, 4); if (k == lk && in == lin) { memcpy(q, &lout, 4); continue; } over(q, c, k); lk = k; lin = in; memcpy(&lout, q, 4); } } free(ux2); }
static void paint_polygon(uint8_t *d, int W, int H, const float *p, int n) {   // keeps what is inside; 4 x 4 samples a pixel
    for (int y = 0; y < H; y++) { uint8_t *cov = calloc(W, 1); for (int s = 0; s < 4; s++) { float Y = y + (s + .5f) / 4, xs[32]; int k = 0; for (int i = 0; i < n && k < 32; i++) { const float *a = p + i * 2, *b = p + (i + 1) % n * 2; if ((a[1] <= Y) != (b[1] <= Y)) xs[k++] = a[0] + (Y - a[1]) / (b[1] - a[1]) * (b[0] - a[0]); }
            for (int i = 1; i < k; i++) for (int j = i; j && xs[j] < xs[j - 1]; j--) { float t = xs[j]; xs[j] = xs[j - 1]; xs[j - 1] = t; } for (int i = 0; i + 1 < k; i += 2) for (int q = fmaxf(0, ceilf(xs[i] * 4 - .5f)); q < W * 4 && q + .5f < xs[i + 1] * 4; q++) cov[q >> 2]++; }
        for (int x = 0; x < W; x++) if (cov[x] < 16) for (int j = 0; j < 4; j++) d[((size_t)y * W + x) * 4 + j] = d[((size_t)y * W + x) * 4 + j] * cov[x] / 16; free(cov); } }
// one side of a border whose sides differ: keeps the part between the two mitre lines. i: 0 top, 1 right, 2 bottom, 3 left; b: the four widths
static void paint_side(uint8_t *d, int W, int H, const Shape *out, const Shape *in, const float *c, int i, const float *b) {
    // only the outer box (a sharp shape covers nothing a pixel outside it), and never the inner shape's sure span
    bool sharp = out->blur <= .5f; int y0 = sharp ? fmaxf(0, floorf(out->y - 1)) : 0, y1 = sharp ? fminf(H, ceilf(out->y + out->h + 1)) : H, x0 = sharp ? fmaxf(0, floorf(out->x - 1)) : 0, x1 = sharp ? fminf(W, ceilf(out->x + out->w + 1)) : W;
    for (int y = y0; y < y1; y++) { float Y = y + .5f; int ia, ib; full_span(in, Y, W, &ia, &ib); for (int x = x0; x < x1; x++) { if (x >= ia && x <= ib) { x = ib; continue; } float X = x + .5f, k = cover(out, X, Y); if (k <= 0) continue; k *= 1 - cover(in, X, Y); if (k <= 0) continue; float t = (Y - out->y) / fmaxf(b[0], .01f), r = (out->x + out->w - X) / fmaxf(b[1], .01f), u = (out->y + out->h - Y) / fmaxf(b[2], .01f), l = (X - out->x) / fmaxf(b[3], .01f), q[4] = {b[0] > 0 ? t : 1e9f, b[1] > 0 ? r : 1e9f, b[2] > 0 ? u : 1e9f, b[3] > 0 ? l : 1e9f}; int m = 0; for (int j = 1; j < 4; j++) if (q[j] < q[m]) m = j; if (m == i) over(d + ((size_t)y * W + x) * 4, c, k); } } }
static void blur_alpha(uint8_t *a, int w, int h, float sigma) {   // three box blurs
    int r = (int)(sigma * .94f + .5f); if (r < 1) r = 1; uint8_t *t = malloc((size_t)w * h); for (int pass = 0; pass < 3; pass++) { for (int y = 0; y < h; y++) { int s = 0; uint8_t *q = a + (size_t)y * w; for (int x = -r; x < w; x++) { if (x + r < w) s += q[x + r]; if (x - r - 1 >= 0) s -= q[x - r - 1]; if (x >= 0) t[(size_t)y * w + x] = s / (2 * r + 1); } }
        for (int x = 0; x < w; x++) { int s = 0; for (int y = -r; y < h; y++) { if (y + r < h) s += t[(size_t)(y + r) * w + x]; if (y - r - 1 >= 0) s -= t[(size_t)(y - r - 1) * w + x]; if (y >= 0) a[(size_t)y * w + x] = s / (2 * r + 1); } } } free(t); }
// ---- canvas paths: polylines in pixels -> coverage (4 rows of exact spans a pixel) ----
typedef struct { float x, y0, y1, dx; int dir; } Edge;
static int edge_cmp(const void *a, const void *b) { float x = ((const Edge *)a)->y0, y = ((const Edge *)b)->y0; return x < y ? -1 : x > y; }
typedef struct { float x; int dir; } Cross; static int cross_cmp(const void *a, const void *b) { float x = ((const Cross *)a)->x, y = ((const Cross *)b)->x; return x < y ? -1 : x > y; }
typedef struct { Edge *e; int n, cap; float x0, y0, x1, y1; } Outline;
static void outline_line(Outline *o, float ax, float ay, float bx, float by) { if (ax < o->x0) o->x0 = ax; if (ax > o->x1) o->x1 = ax; if (ay < o->y0) o->y0 = ay; if (ay > o->y1) o->y1 = ay; if (bx < o->x0) o->x0 = bx; if (bx > o->x1) o->x1 = bx; if (by < o->y0) o->y0 = by; if (by > o->y1) o->y1 = by; if (ay == by) return; if (o->n == o->cap) o->e = realloc(o->e, (o->cap = o->cap ? o->cap * 2 : 256) * sizeof(Edge)); Edge *e = &o->e[o->n++]; float dx = (bx - ax) / (by - ay); if (ay < by) *e = (Edge){ax, ay, by, dx, 1}; else *e = (Edge){bx, by, ay, dx, -1}; }
static void outline_poly(Outline *o, const float *p, int n) {   // closed, always turning the same way, so that overlapping pieces of a stroke add up
    float a = 0; for (int i = 0; i < n; i++) { const float *q = p + i * 2, *r = p + (i + 1) % n * 2; a += q[0] * r[1] - r[0] * q[1]; } for (int i = 0; i < n; i++) { const float *q = p + i * 2, *r = p + (i + 1) % n * 2; if (a >= 0) outline_line(o, q[0], q[1], r[0], r[1]); else outline_line(o, r[0], r[1], q[0], q[1]); } }
// strokes with round joins and round caps are the union of capsules (each segment widened by r, ends rounded): coverage is
// the distance of each pixel's centre from the nearest segment, over only the pixels near the line (the title traces its
// logo this way, 51 strokes a frame); the polygon fill below handles every other stroke
typedef struct { float *s; int n, cap; } Segs;
static void segs_add(Segs *g, float ax, float ay, float bx, float by) { float dx = bx - ax, dy = by - ay, L = sqrtf(dx * dx + dy * dy); int k = L > 12 ? (int)ceilf(L / 12) : 1;   // long ones in pieces: tight boxes
    for (int i = 0; i < k; i++) { if (g->n == g->cap) g->s = realloc(g->s, (g->cap = g->cap ? g->cap * 2 : 256) * 4 * sizeof *g->s); float *q = g->s + g->n++ * 4; q[0] = ax + dx * i / k; q[1] = ay + dy * i / k; q[2] = ax + dx * (i + 1) / k; q[3] = ay + dy * (i + 1) / k; } }
static void segs_line(Segs *g, const float *p, int n, bool closed) { if (n == 1) { segs_add(g, p[0], p[1], p[0], p[1]); return; } int m = closed ? n : n - 1; for (int i = 0; i < m; i++) { const float *a = p + i * 2, *b = p + (i + 1) % n * 2; segs_add(g, a[0], a[1], b[0], b[1]); } }
static void capsule_stamp(uint8_t *out, int ow, int bx0, int by0, int bx1, int by1, const float *q, float R) {   // one segment's capsule into coverage over [bx0, bx1) x [by0, by1): the larger value stays
    float ax = q[0], ay = q[1], dx = q[2] - ax, dy = q[3] - ay, l2 = dx * dx + dy * dy, inv = l2 > 1e-12f ? 1 / l2 : 0;
    int xa = (int)floorf(fminf(q[0], q[2]) - R), xb = (int)ceilf(fmaxf(q[0], q[2]) + R), ya = (int)floorf(fminf(q[1], q[3]) - R), yb = (int)ceilf(fmaxf(q[1], q[3]) + R); if (xa < bx0) xa = bx0; if (ya < by0) ya = by0; if (xb > bx1) xb = bx1; if (yb > by1) yb = by1;
    for (int y = ya; y < yb; y++) { float py = y + .5f - ay; uint8_t *o = out + (size_t)(y - by0) * ow - bx0; for (int x = xa; x < xb; x++) { float px = x + .5f - ax, t = (px * dx + py * dy) * inv; t = t < 0 ? 0 : t > 1 ? 1 : t; float ex = px - dx * t, ey = py - dy * t, d2 = ex * ex + ey * ey; if (d2 >= R * R) continue;
            float c = R - sqrtf(d2); int v = c >= 1 ? 255 : (int)(c * 255 + .5f); if (v > o[x]) o[x] = v; } } }
static uint8_t *capsules_fill(const Segs *g, float r, int W, int H, int *X, int *Y, int *w, int *h) {
    if (!g->n) return NULL; float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; for (int i = 0; i < g->n; i++) { const float *q = g->s + i * 4; x0 = fminf(x0, fminf(q[0], q[2])); x1 = fmaxf(x1, fmaxf(q[0], q[2])); y0 = fminf(y0, fminf(q[1], q[3])); y1 = fmaxf(y1, fmaxf(q[1], q[3])); }
    int bx0 = (int)floorf(fmaxf(x0 - r - 1, 0)), by0 = (int)floorf(fmaxf(y0 - r - 1, 0)), bx1 = (int)ceilf(fminf(x1 + r + 1, W)), by1 = (int)ceilf(fminf(y1 + r + 1, H)); if (bx1 <= bx0 || by1 <= by0) return NULL;
    int ow = bx1 - bx0, oh = by1 - by0; uint8_t *out = calloc((size_t)ow, oh); *X = bx0; *Y = by0; *w = ow; *h = oh; float R = r + .5f;
    for (int i = 0; i < g->n; i++) capsule_stamp(out, ow, bx0, by0, bx1, by1, g->s + i * 4, R);
    return out; }
static uint8_t *outline_fill(Outline *o, int W, int H, bool evenodd, int *X, int *Y, int *w, int *h) {   // coverage of the part on the canvas, NULL if none
    int x0 = floorf(fmaxf(o->x0, 0)), y0 = floorf(fmaxf(o->y0, 0)), x1 = ceilf(fminf(o->x1, W)), y1 = ceilf(fminf(o->y1, H)); if (!o->n || x1 <= x0 || y1 <= y0) return NULL; *X = x0; *Y = y0; *w = x1 - x0; *h = y1 - y0; uint8_t *out = calloc(*w, *h); float *acc = malloc((*w + 2) * sizeof *acc); qsort(o->e, o->n, sizeof(Edge), edge_cmp); int *act = malloc(o->n * sizeof(int)), na = 0, nx = 0; Cross *cr = malloc(o->n * sizeof *cr);
    for (int y = y0; y < y1; y++) { memset(acc, 0, (*w + 2) * sizeof *acc); bool any = false; for (int s = 0; s < 4; s++) { float Yq = y + (s + .5f) / 4; while (nx < o->n && o->e[nx].y0 <= Yq) act[na++] = nx++; int k = 0, m = 0; for (int i = 0; i < na; i++) { Edge *e = &o->e[act[i]]; if (e->y1 <= Yq) continue; act[m++] = act[i]; cr[k++] = (Cross){e->x + (Yq - e->y0) * e->dx, e->dir}; } na = m; if (k < 2) continue; if (k < 24) { for (int i = 1; i < k; i++) { Cross c = cr[i]; int j = i; while (j && cr[j - 1].x > c.x) { cr[j] = cr[j - 1]; j--; } cr[j] = c; } } else qsort(cr, k, sizeof *cr, cross_cmp);
            int wind = 0; for (int i = 0; i + 1 < k; i++) { wind += evenodd ? 1 : cr[i].dir; if (evenodd ? !(wind & 1) : !wind) continue; float a = fmaxf(cr[i].x, x0) - x0, b = fminf(cr[i + 1].x, x1) - x0; if (b <= a) continue; any = true; int ia = a, ib = b;   // acc holds differences: the span's share of each pixel
                if (ia == ib) { acc[ia] += b - a; acc[ia + 1] -= b - a; } else { float f = ia + 1 - a; acc[ia] += f; acc[ia + 1] += 1 - f; float g = b - ib; acc[ib] += g - 1; acc[ib + 1] -= g; } } }
        if (!any) continue; float t = 0; uint8_t *q = out + (size_t)(y - y0) * *w; int W8 = *w;
        for (int x = 0; x < W8; x++) {   // eight zero differences in a row leave the sum as it is: those columns all get its value (0 is already there)
            if (x + 8 <= W8 && !acc[x]) { uint64_t z[4]; memcpy(z, acc + x, 32); if (!(z[0] | z[1] | z[2] | z[3])) { float v = t * 63.75f + .5f; int val = v > 255 ? 255 : v < 0 ? 0 : (int)v; if (val) memset(q + x, val, 8); x += 7; continue; } }
            t += acc[x]; float v = t * 63.75f + .5f; q[x] = v > 255 ? 255 : v < 0 ? 0 : v; } }
    free(acc); free(act); free(cr); return out; }
static void stroke_cap(Outline *o, float x, float y, float r) { float p[40]; int n = r < 2 ? 8 : r < 8 ? 12 : 20; for (int i = 0; i < n; i++) { p[i * 2] = x + r * cosf(i * 6.2831853f / n); p[i * 2 + 1] = y + r * sinf(i * 6.2831853f / n); } outline_poly(o, p, n); }
// a round join: only the arc on the outer side of the turn (the quads cover the rest), at the full circle's angular step
static void stroke_wedge(Outline *o, const float *b, float x1, float y1, float x2, float y2, float r) {
    float a1 = atan2f(y1 - b[1], x1 - b[0]), d = atan2f(y2 - b[1], x2 - b[0]) - a1; if (d > 3.14159265f) d -= 6.2831853f; else if (d < -3.14159265f) d += 6.2831853f;
    int n = r < 2 ? 8 : r < 8 ? 12 : 20, k = (int)ceilf(fabsf(d) / (6.2831853f / n)); if (k < 1) k = 1; float p[2 * 24]; p[0] = b[0]; p[1] = b[1];
    for (int i = 0; i <= k; i++) { float t = i == 0 ? a1 : a1 + d * i / k; p[2 + i * 2] = i == 0 ? x1 : i == k ? x2 : b[0] + r * cosf(t); p[3 + i * 2] = i == 0 ? y1 : i == k ? y2 : b[1] + r * sinf(t); } outline_poly(o, p, k + 2); }
static void stroke_line(Outline *o, const float *p, int n, bool closed, float w, int join, int cap) {   // join 0 miter, 1 round, 2 bevel; cap 0 butt, 1 round, 2 square
    float r = w / 2; int segs = closed ? n : n - 1; if (n == 1) { if (cap == 1) stroke_cap(o, p[0], p[1], r); return; } for (int i = 0; i < segs; i++) { const float *a = p + i * 2, *b = p + (i + 1) % n * 2; float dx = b[0] - a[0], dy = b[1] - a[1], l = hypotf(dx, dy); if (l < 1e-5f) continue; dx /= l; dy /= l; float ea = !closed && i == 0 && cap == 2 ? r : 0, eb = !closed && i == segs - 1 && cap == 2 ? r : 0; float q[8] = {a[0] - dx * ea - dy * r, a[1] - dy * ea + dx * r, b[0] + dx * eb - dy * r, b[1] + dy * eb + dx * r, b[0] + dx * eb + dy * r, b[1] + dy * eb - dx * r, a[0] - dx * ea + dy * r, a[1] - dy * ea - dx * r}; outline_poly(o, q, 4);
        if ((closed || i < segs - 1) && w > 1.2f) { const float *c = p + (i + 2) % n * 2; float ex = c[0] - b[0], ey = c[1] - b[1], m = hypotf(ex, ey); if (m < 1e-5f) continue; ex /= m; ey /= m; float cr = dx * ey - dy * ex, dt = dx * ex + dy * ey; if (fabsf(cr) < .02f && dt > 0) continue; float sg = cr > 0 ? 1 : -1, x1 = b[0] + dy * r * sg, y1 = b[1] - dx * r * sg, x2 = b[0] + ey * r * sg, y2 = b[1] - ex * r * sg; if (join == 1) { if (dt < -.9f) stroke_cap(o, b[0], b[1], r); else stroke_wedge(o, b, x1, y1, x2, y2, r); continue; } float hx = dy * sg + ey * sg, hy = -dx * sg - ex * sg, hl = hypotf(hx, hy), cs = hl / 2; if (join == 0 && cs > .1f) { float k = r / cs / hl; float z[8] = {b[0], b[1], x1, y1, b[0] + hx * k, b[1] + hy * k, x2, y2}; outline_poly(o, z, 4); } else { float z[6] = {b[0], b[1], x1, y1, x2, y2}; outline_poly(o, z, 3); } } }
    if (!closed && cap == 1) { stroke_cap(o, p[0], p[1], r); stroke_cap(o, p[n * 2 - 2], p[n * 2 - 1], r); } }
