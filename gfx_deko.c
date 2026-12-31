// gfx_deko.c: gfx.h on deko3d, 1280x720. Textures share large memory blocks: one allocation each is what ran the kernel
// out of memory records in the browser version (a fight has thousands).
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <switch.h>
#include <deko3d.h>
#include "gfx.h"
enum { FB = 3, FRAMES = 2, MAX_TEX = 16384, BLOCK = 16 << 20, STAGING = 24 << 20, VERTS = 6 << 20, CMD = 1 << 20, UBO = 1024 };
typedef struct { DkImage img; DkImageView view; int w, h, block; uint32_t off, size; bool used, linear, ready; } Tex;
typedef struct Span { struct Span *next; uint32_t off, size; } Span;
typedef struct { DkMemBlock mem; Span *free; } Block;
static DkDevice dev; static DkQueue queue; static DkSwapchain chain; static DkMemBlock fb_mem, code_mem, desc_mem, ubo_mem, samp_mem;
static DkImage fb[FB]; static DkShader vs, fs;
static struct { DkCmdBuf cmd; DkMemBlock cmd_mem, staging, verts; DkFence fence; uint32_t st, vt; bool pending; int dead[MAX_TEX], dead_n; } fr[FRAMES];
static int cur, slot = -1, W, H, hw; static Tex tex[MAX_TEX]; static int free_ids[MAX_TEX], free_n, next_id = 1;
bool gfx_tall_tiles;
static Block blocks[128]; static int block_n; static bool dirty_desc, bound; static GfxUniforms last_u; static GfxState last_s; static int last_t[2]; static bool have_u, have_s;
static struct { int draws, verts, uploads, live, stalls; long bytes; } st; static long tex_taken, tex_pixels;   // live textures' memory / their w*h*4
static void deko_log(void *u, const char *ctx, DkResult r, const char *m) { if (r != DkResult_Success || m) { printf("deko3d %s: %d %s\n", ctx ? ctx : "", r, m ? m : ""); FILE *f = fopen("sdmc:/switch/ki-ultimate/native/deko.txt", "a"); if (f) { fprintf(f, "%s: %d %s\n", ctx ? ctx : "", r, m ? m : ""); fclose(f); } } }
static DkMemBlock mem(uint32_t size, uint32_t flags) { DkMemBlockMaker m; dkMemBlockMakerDefaults(&m, dev, (size + 0xFFF) & ~0xFFFu); m.flags = flags; return dkMemBlockCreate(&m); }
#define CPU_MEM (DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
#define C (fr[cur].cmd)

// ---- texture memory ----
static bool take(uint32_t size, uint32_t align, int *b, uint32_t *off) {
    for (int i = 0; i < block_n; i++) for (Span **p = &blocks[i].free; *p; p = &(*p)->next) { Span *s = *p; uint32_t a = (s->off + align - 1) & ~(align - 1), pad = a - s->off; if (s->size < size + pad) continue;
        uint32_t end = s->off + s->size; *b = i; *off = a; if (pad) { s->size = pad; if (end > a + size) { Span *n = malloc(sizeof *n); n->off = a + size; n->size = end - n->off; n->next = s->next; s->next = n; } }
        else if (s->size == size) { *p = s->next; free(s); } else { s->off += size; s->size -= size; } return true; }
    if (block_n == 128) return false; uint32_t n = size > BLOCK ? size : BLOCK; DkMemBlock m = mem(n, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image); if (!m) return false;
    blocks[block_n].mem = m; Span *s = malloc(sizeof *s); s->off = 0; s->size = (n + 0xFFF) & ~0xFFFu; s->next = NULL; blocks[block_n++].free = s; return take(size, align, b, off);
}
static void give(int b, uint32_t off, uint32_t size) { Span **p = &blocks[b].free, *prev = NULL; while (*p && (*p)->off < off) { prev = *p; p = &(*p)->next; }
    Span *n = *p; if (prev && prev->off + prev->size == off) { prev->size += size; if (n && prev->off + prev->size == n->off) { prev->size += n->size; prev->next = n->next; free(n); } return; }
    if (n && off + size == n->off) { n->off = off; n->size += size; return; } Span *s = malloc(sizeof *s); s->off = off; s->size = size; s->next = n; *p = s; }
static void reap(int f) { for (int i = 0; i < fr[f].dead_n; i++) { Tex *t = &tex[fr[f].dead[i]]; if (t->size) { give(t->block, t->off, t->size); tex_taken -= t->size; tex_pixels -= 4L * t->w * t->h; } memset(t, 0, sizeof *t); free_ids[free_n++] = fr[f].dead[i]; } fr[f].dead_n = 0; }

// ---- frames ----
static void start(void) {   // waits until the GPU is done with this frame's memory
    if (fr[cur].pending) { dkFenceWait(&fr[cur].fence, -1); fr[cur].pending = false; } reap(cur); fr[cur].st = fr[cur].vt = 0; dkCmdBufClear(C); dkCmdBufAddMemory(C, fr[cur].cmd_mem, 0, CMD); bound = have_u = have_s = false; }
#ifdef GPU_TRACE
#include <math.h>
static DkMemBlock rep_mem, back; static int frame_no; static uint64_t rep_last; static char what[6000]; static int what_n, dead_at;
static void note(const char *f, ...) { va_list a; va_start(a, f); if (what_n < (int)sizeof what - 200) what_n += vsnprintf(what + what_n, 200, f, a); va_end(a); }
static void seen_by_gpu(DkResult r) { uint64_t t = ((volatile uint64_t *)dkMemBlockGetCpuAddr(rep_mem))[1]; if (frame_no < 6 || (t == rep_last && dead_at < 4)) { printf("gpu frame %d: fence %d time %llu%s error %d\n%s\n", frame_no, r, (unsigned long long)t, t == rep_last ? " DID NOT RUN" : "", dkQueueIsInErrorState(queue), what); if (t == rep_last) dead_at++; } rep_last = t; what_n = 0; what[0] = 0; frame_no++; }
#else
#define note(...) ((void)0)
#endif
static void submit(void) {
#ifdef GPU_TRACE
    dkCmdBufReportCounter(C, DkCounter_Timestamp, dkMemBlockGetGpuAddr(rep_mem));
#endif
    dkCmdBufSignalFence(C, &fr[cur].fence, false); dkQueueSubmitCommands(queue, dkCmdBufFinishList(C)); dkQueueFlush(queue); fr[cur].pending = true;
#ifdef GPU_TRACE
    seen_by_gpu(dkFenceWait(&fr[cur].fence, 1000000000));
#endif
}
static void more(void) { submit(); dkQueueWaitIdle(queue); start(); st.stalls++; }   // out of room mid-frame (loading): finish what there is, go on
double gfx_waited;   // ms spent waiting for the display or the GPU, taken off the script time in host.c
static double ms(void) { return armTicksToNs(armGetSystemTick()) / 1e6; }
static const DkImage *fb_list[FB];
// the swapchain takes the window, which is the Thorhax intro's while it plays (host.c): made by gfx_window, and at the
// latest by the first thing that needs the screen, which waits for the intro first (gfx_before_window)
void (*gfx_before_window)(void); bool gfx_defer_window; static bool clear_first;
void gfx_window(void) { if (chain) return; if (gfx_before_window) gfx_before_window(); clear_first = true;
    nwindowSetDimensions(nwindowGetDefault(), W, H); DkSwapchainMaker sm; dkSwapchainMakerDefaults(&sm, dev, nwindowGetDefault(), fb_list, FB); chain = dkSwapchainCreate(&sm); }
static void need_target(void) { if (slot < 0) { if (!chain) gfx_window(); double t = ms(); slot = dkQueueAcquireImage(queue, chain); gfx_waited += ms() - t; } }
static void bind(void) {
    if (bound) return; need_target(); bound = true; have_u = have_s = false; last_t[0] = last_t[1] = -1;
    DkImageView v; dkImageViewDefaults(&v, &fb[slot]); const DkImageView *pv = &v; dkCmdBufBindRenderTargets(C, &pv, 1, NULL);
    DkViewport vp = {0, 0, W, H, 0, 1}; dkCmdBufSetViewports(C, 0, &vp, 1);
    const DkShader *sh[2] = {&vs, &fs}; dkCmdBufBindShaders(C, DkStageFlag_GraphicsMask, sh, 2);
    DkRasterizerState rs; dkRasterizerStateDefaults(&rs); rs.cullMode = DkFace_None; dkCmdBufBindRasterizerState(C, &rs);
    DkDepthStencilState ds; dkDepthStencilStateDefaults(&ds); ds.depthTestEnable = ds.depthWriteEnable = 0; dkCmdBufBindDepthStencilState(C, &ds);
    DkColorState cs; dkColorStateDefaults(&cs); dkColorStateSetBlendEnable(&cs, 0, true); dkCmdBufBindColorState(C, &cs); DkColorWriteState cw; dkColorWriteStateDefaults(&cw); dkCmdBufBindColorWriteState(C, &cw);
    DkGpuAddr d = dkMemBlockGetGpuAddr(desc_mem); dkCmdBufBindImageDescriptorSet(C, d, MAX_TEX); dkCmdBufBindSamplerDescriptorSet(C, dkMemBlockGetGpuAddr(samp_mem), 2);
    DkGpuAddr u = dkMemBlockGetGpuAddr(ubo_mem); dkCmdBufBindUniformBuffer(C, DkStage_Vertex, 0, u, UBO); dkCmdBufBindUniformBuffer(C, DkStage_Fragment, 0, u, UBO);
    if (clear_first) { clear_first = false; DkScissor s = {0, 0, W, H}; dkCmdBufSetScissors(C, 0, &s, 1); dkCmdBufClearColorFloat(C, 0, DkColorMask_RGBA, 0, 0, 0, 1); }   // the first picture after the intro: as gfx_init's gfx_clear
    static const DkVtxAttribState at[4] = {{0, 0, 0, DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0}, {0, 0, 8, DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0}, {0, 0, 16, DkVtxAttribSize_4x32, DkVtxAttribType_Float, 0}, {0, 0, 32, DkVtxAttribSize_4x32, DkVtxAttribType_Float, 0}};
    static const DkVtxBufferState vb = {GFX_FLOATS * 4, 0}; dkCmdBufBindVtxAttribState(C, at, 4); dkCmdBufBindVtxBufferState(C, &vb, 1);
}
static void shader(DkShader *s, const char *name, uint32_t *at) { char p[64]; snprintf(p, sizeof p, "romfs:/%s", name); FILE *f = fopen(p, "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f); fread((char *)dkMemBlockGetCpuAddr(code_mem) + *at, 1, n, f); fclose(f);
    DkShaderMaker m; dkShaderMakerDefaults(&m, code_mem, *at); dkShaderInitialize(s, &m); *at += (n + 0xFF) & ~0xFF; }
void gfx_init(int w, int h) {
    W = w; H = h; romfsInit(); DkDeviceMaker dm; dkDeviceMakerDefaults(&dm); dm.cbDebug = deko_log; dev = dkDeviceCreate(&dm);
#ifdef GPU_TRACE
    rep_mem = mem(4096, CPU_MEM);
#endif
    DkImageLayoutMaker lm; dkImageLayoutMakerDefaults(&lm, dev); lm.flags = DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_Usage2DEngine | DkImageFlags_HwCompression; lm.format = DkImageFormat_RGBA8_Unorm; lm.dimensions[0] = W; lm.dimensions[1] = H;
    DkImageLayout l; dkImageLayoutInitialize(&l, &lm); uint32_t al = dkImageLayoutGetAlignment(&l), sz = (dkImageLayoutGetSize(&l) + al - 1) & ~(al - 1); fb_mem = mem(sz * FB, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    for (int i = 0; i < FB; i++) { dkImageInitialize(&fb[i], &l, fb_mem, i * sz); fb_list[i] = &fb[i]; }
    DkQueueMaker qm; dkQueueMakerDefaults(&qm, dev); qm.flags = DkQueueFlags_Graphics; queue = dkQueueCreate(&qm);
    code_mem = mem(1 << 20, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code); uint32_t at = 0; shader(&vs, "sprite_vert.dksh", &at); shader(&fs, "sprite_frag.dksh", &at);
    desc_mem = mem(MAX_TEX * sizeof(DkImageDescriptor), CPU_MEM); samp_mem = mem(4096, CPU_MEM); ubo_mem = mem(4096, DkMemBlockFlags_GpuCached | DkMemBlockFlags_CpuUncached);
    for (int i = 0; i < 2; i++) { DkSampler s; dkSamplerDefaults(&s); s.minFilter = s.magFilter = i ? DkFilter_Linear : DkFilter_Nearest; s.wrapMode[0] = s.wrapMode[1] = DkWrapMode_ClampToEdge; dkSamplerDescriptorInitialize((DkSamplerDescriptor *)dkMemBlockGetCpuAddr(samp_mem) + i, &s); }
    for (int i = 0; i < FRAMES; i++) { DkCmdBufMaker cm; dkCmdBufMakerDefaults(&cm, dev); fr[i].cmd = dkCmdBufCreate(&cm); fr[i].cmd_mem = mem(CMD, CPU_MEM); fr[i].staging = mem(STAGING, CPU_MEM); fr[i].verts = mem(VERTS, CPU_MEM); }
    dkCmdBufAddMemory(C, fr[0].cmd_mem, 0, CMD); if (!gfx_defer_window) gfx_clear();   // deferred: the first bind clears instead
}
void gfx_capture_free(void);
void gfx_exit(void) { dkQueueWaitIdle(queue); gfx_capture_free();
#ifdef GPU_TRACE
    dkMemBlockDestroy(rep_mem); if (back) dkMemBlockDestroy(back);   // uncached memory not given back slows down the next program
#endif
    if (chain) dkSwapchainDestroy(chain); dkQueueDestroy(queue); for (int i = 0; i < FRAMES; i++) { dkCmdBufDestroy(fr[i].cmd); dkMemBlockDestroy(fr[i].cmd_mem); dkMemBlockDestroy(fr[i].staging); dkMemBlockDestroy(fr[i].verts); }
    for (int i = 0; i < block_n; i++) dkMemBlockDestroy(blocks[i].mem); dkMemBlockDestroy(fb_mem); dkMemBlockDestroy(code_mem); dkMemBlockDestroy(desc_mem); dkMemBlockDestroy(samp_mem); dkMemBlockDestroy(ubo_mem); dkDeviceDestroy(dev); romfsExit(); }

// ---- textures ----
int gfx_tex_new(void) { int id = free_n ? free_ids[--free_n] : next_id < MAX_TEX ? next_id++ : 0; if (!id) { deko_log(NULL, "textures", 1, "no more ids"); return 0; } memset(&tex[id], 0, sizeof *tex); tex[id].used = tex[id].linear = true; st.live++; return id; }
void gfx_tex_free(int id) { if (id <= 0 || id >= MAX_TEX || !tex[id].used) return; tex[id].used = false; fr[cur].dead[fr[cur].dead_n++] = id; st.live--; }
void gfx_tex_filter(int id, bool l) { tex[id].linear = l; last_t[0] = last_t[1] = -1; }
static void put(int id, const uint8_t *p) {
    Tex *t = &tex[id]; uint32_t n = 4u * t->w * t->h; if (n > STAGING) { uint32_t row = 4u * t->w, most = STAGING / row; if (!most) { deko_log(NULL, "textures", 3, "too wide"); return; } printf("large texture: %dx%d, %u MB\n", t->w, t->h, n >> 20);   // in strips, one staging buffer each
        for (uint32_t y = 0; y < (uint32_t)t->h; y += most) { uint32_t rows = t->h - y < most ? t->h - y : most; more(); memcpy(dkMemBlockGetCpuAddr(fr[cur].staging), p + (size_t)y * row, (size_t)rows * row); DkCopyBuf b = {dkMemBlockGetGpuAddr(fr[cur].staging), 0, 0}; DkImageRect r = {0, y, 0, t->w, rows, 1}; dkCmdBufCopyBufferToImage(C, &b, &t->view, &r, 0); fr[cur].st = STAGING; }
        dirty_desc = true; st.uploads++; st.bytes += n; return; }
    if (fr[cur].st + n > STAGING) more();
    memcpy((char *)dkMemBlockGetCpuAddr(fr[cur].staging) + fr[cur].st, p, n); DkCopyBuf b = {dkMemBlockGetGpuAddr(fr[cur].staging) + fr[cur].st, 0, 0}; DkImageRect r = {0, 0, 0, t->w, t->h, 1};
    dkCmdBufCopyBufferToImage(C, &b, &t->view, &r, 0); fr[cur].st += (n + 0xFF) & ~0xFFu;
#ifdef GPU_TRACE
    { static int checked; if (!back) back = mem(STAGING, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached); if (t->w >= 1000 && checked++ < 80) { DkCopyBuf o = {dkMemBlockGetGpuAddr(back), 0, 0}; dkCmdBufBarrier(C, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache); dkCmdBufCopyImageToBuffer(C, &t->view, &r, &o, 0); dkCmdBufBarrier(C, DkBarrier_Full, DkInvalidateFlags_L2Cache); more(); const uint8_t *q = dkMemBlockGetCpuAddr(back); uint32_t bad = 0, opaque = 0; uint64_t al = 0; for (uint32_t i = 0; i < n; i++) bad += q[i] != p[i]; for (uint32_t i = 3; i < n; i += 4) { al += p[i]; opaque += p[i] == 255; } uint32_t m = ((uint32_t)t->h / 2 * t->w + t->w / 2) * 4; printf("check tex %d %dx%d: %u of %u bytes differ, mean alpha %llu, opaque %u%%, middle %d,%d,%d,%d\n", id, t->w, t->h, bad, n, (unsigned long long)(al / (n / 4)), opaque / (n / 400 + 1), p[m], p[m + 1], p[m + 2], p[m + 3]); } }
#endif
    dirty_desc = true; st.uploads++; st.bytes += n; if (++hw % 1500 == 0) more(); }
void gfx_tex_image(int id, int w, int h, const uint8_t *p) {
    Tex *t = &tex[id]; if (!id || w < 1 || h < 1) return; if (t->size && (t->w != w || t->h != h)) { more(); give(t->block, t->off, t->size); tex_taken -= t->size; tex_pixels -= 4L * t->w * t->h; t->size = 0; }
    if (!t->size) { DkImageLayoutMaker m; dkImageLayoutMakerDefaults(&m, dev); m.flags = DkImageFlags_Usage2DEngine; m.format = DkImageFormat_RGBA8_Unorm; m.dimensions[0] = w; m.dimensions[1] = h;
        // the tile height (in 8-row GOBs) that pads the height least, the tallest of equals: deko3d takes the smallest power of two
        // over the height, up to 16, so a 643-row picture took 768 rows (textures 1.45x their pixels in a ladder; ~1.1x so)
        if (!gfx_tall_tiles) { int g = (h + 7) / 8, best = 4, least = 1 << 30; for (int k = 4; k >= 0; k--) { int b = 1 << k, pad = (g + b - 1) / b * b; if (pad < least) { least = pad; best = k; } }
            m.flags |= DkImageFlags_CustomTileSize; m.tileSize = (DkTileSize)best; }
        DkImageLayout l; dkImageLayoutInitialize(&l, &m);
        uint32_t al = dkImageLayoutGetAlignment(&l), sz = (dkImageLayoutGetSize(&l) + 0x1FF) & ~0x1FFu; if (al < 0x200) al = 0x200; if (!take(sz, al, &t->block, &t->off)) { deko_log(NULL, "textures", 2, "out of memory"); return; }
        t->size = sz; t->w = w; t->h = h; tex_taken += sz; tex_pixels += 4L * w * h; dkImageInitialize(&t->img, &l, blocks[t->block].mem, t->off); dkImageViewDefaults(&t->view, &t->img); dkImageDescriptorInitialize((DkImageDescriptor *)dkMemBlockGetCpuAddr(desc_mem) + id, &t->view, false, false); dirty_desc = true; }
    note("tex %d %dx%d block %d+%x size %x\n", id, w, h, t->block, t->off, t->size); if (p) put(id, p); }
void gfx_tex_sub(int id, int w, int h, const uint8_t *p) { Tex *t = &tex[id]; if (!t->size || t->w != w || t->h != h) { gfx_tex_image(id, w, h, p); return; } dkCmdBufBarrier(C, DkBarrier_Full, 0); put(id, p); }
void gfx_tex_rect(int id, int x, int y, int w, int h, const uint8_t *p) { Tex *t = &tex[id]; uint32_t n = 4u * w * h; if (!t->size || x < 0 || y < 0 || w < 1 || h < 1 || x + w > t->w || y + h > t->h || n > STAGING) return;
    dkCmdBufBarrier(C, DkBarrier_Full, 0); if (fr[cur].st + n > STAGING) more();
    memcpy((char *)dkMemBlockGetCpuAddr(fr[cur].staging) + fr[cur].st, p, n); DkCopyBuf b = {dkMemBlockGetGpuAddr(fr[cur].staging) + fr[cur].st, 0, 0}; DkImageRect r = {(uint32_t)x, (uint32_t)y, 0, (uint32_t)w, (uint32_t)h, 1};
    dkCmdBufCopyBufferToImage(C, &b, &t->view, &r, 0); fr[cur].st += (n + 0xFF) & ~0xFFu; dirty_desc = true; st.uploads++; st.bytes += n; if (++hw % 1500 == 0) more(); }
void gfx_tex_copy_screen(int id) { Tex *t = &tex[id]; if (!t->size) return; bind(); dkCmdBufBarrier(C, DkBarrier_Full, 0); DkImageView v; dkImageViewDefaults(&v, &fb[slot]); DkImageRect a = {0, 0, 0, W, H, 1}, b = {0, 0, 0, t->w, t->h, 1};
    dkCmdBufBlitImage(C, &v, &a, &t->view, &b, DkBlitFlag_FlipY, 0); dirty_desc = true; }

// ---- drawing ----
void gfx_clear(void) { bind(); DkScissor s = {0, 0, W, H}; dkCmdBufSetScissors(C, 0, &s, 1); dkCmdBufClearColorFloat(C, 0, DkColorMask_RGBA, 0, 0, 0, 1); have_s = false; }
static DkBlendFactor factor(int f) { switch (f) { case 0: return DkBlendFactor_Zero; case 1: return DkBlendFactor_One; case 0x300: return DkBlendFactor_SrcColor; case 0x301: return DkBlendFactor_InvSrcColor; case 0x302: return DkBlendFactor_SrcAlpha; case 0x303: return DkBlendFactor_InvSrcAlpha; case 0x306: return DkBlendFactor_DstColor; } return DkBlendFactor_One; }
void gfx_draw(const GfxUniforms *u, const GfxState *s, int a, int b, const float *v, int n) {
#ifdef GPU_TRACE
    { static int drawn; bool odd = false; for (int i = 0; i < n * GFX_FLOATS; i++) if (!isfinite(v[i]) || fabsf(v[i]) > 1e6f) odd = true; if (odd || s->sx < 0 || s->sy < 0 || s->sw < 0 || s->sh < 0 || s->sx + s->sw > W || s->sy + s->sh > H || !tex[a].size || frame_no < 3) if (odd || drawn++ < 60) note("draw tex %d,%d n %d%s at %g,%g..%g,%g blend %x,%x scissor %d %d,%d %dx%d view %g\n", a, b, n, odd ? " ODD" : "", v[0], v[1], v[(n - 1) * GFX_FLOATS], v[(n - 1) * GFX_FLOATS + 1], s->src, s->dst, s->scissor, s->sx, s->sy, s->sw, s->sh, u->view[0]); }
#endif
    uint32_t len = n * GFX_FLOATS * 4; if (len > VERTS || !tex[a].size) return; if (fr[cur].vt + len > VERTS) more(); bind();
    if (dirty_desc) { dkCmdBufBarrier(C, DkBarrier_Primitives, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors); dirty_desc = false; }
    if (!have_u || memcmp(u, &last_u, sizeof *u)) { dkCmdBufPushConstants(C, dkMemBlockGetGpuAddr(ubo_mem), UBO, 0, u->recolorN || !have_u ? sizeof *u : offsetof(GfxUniforms, recolor), u); last_u = *u; have_u = true; }
    if (!tex[b].size) b = a; if (last_t[0] != a || last_t[1] != b) { DkResHandle h[2] = {dkMakeTextureHandle(a, tex[a].linear), dkMakeTextureHandle(b, tex[b].linear)}; dkCmdBufBindTextures(C, DkStage_Fragment, 0, h, 2); last_t[0] = a; last_t[1] = b; }
    if (!have_s || memcmp(s, &last_s, sizeof *s)) { DkBlendState bs; dkBlendStateDefaults(&bs); dkBlendStateSetFactors(&bs, factor(s->src), factor(s->dst), factor(s->src), factor(s->dst)); dkBlendStateSetOps(&bs, s->subtract ? DkBlendOp_RevSub : DkBlendOp_Add, DkBlendOp_Add); dkCmdBufBindBlendState(C, 0, &bs);
        int x0 = s->scissor ? s->sx : 0, y0 = s->scissor ? s->sy : 0, x1 = s->scissor ? s->sx + s->sw : W, y1 = s->scissor ? s->sy + s->sh : H; if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > W) x1 = W; if (y1 > H) y1 = H; if (x1 < x0) x1 = x0; if (y1 < y0) y1 = y0;
        DkScissor sc = {x0, y0, x1 - x0, y1 - y0}; dkCmdBufSetScissors(C, 0, &sc, 1); last_s = *s; have_s = true; }
    memcpy((char *)dkMemBlockGetCpuAddr(fr[cur].verts) + fr[cur].vt, v, len); dkCmdBufBindVtxBuffer(C, 0, dkMemBlockGetGpuAddr(fr[cur].verts) + fr[cur].vt, len); dkCmdBufDraw(C, DkPrimitive_Triangles, n, 1, 0, 0); fr[cur].vt += len; st.draws++; st.verts += n;
}
// ---- recording (&capture): the finished picture is copied into CPU memory before it goes up ----
// 4:3 sides (nx.backdrop): the screen rectangle into texture id, blurred: five halving blits with linear filtering (each averages
// 2 x 2, a box filter), then stretched back up to the texture's size; rows top first (no flip, unlike gfx_tex_copy_screen)
void gfx_backdrop(int id, int x, int y, int w, int h) {
    Tex *t = &tex[id]; if (!id || !t->size || w < 64 || h < 36 || x < 0 || y < 0 || x + w > W || y + h > H) return; bind();
    static int lv[5]; DkImageView src; dkImageViewDefaults(&src, &fb[slot]); const DkImageView *from = &src; DkImageRect a = {(uint32_t)x, (uint32_t)y, 0, (uint32_t)w, (uint32_t)h, 1};
    dkCmdBufBarrier(C, DkBarrier_Full, 0);
    for (int i = 0; i < 5; i++) { int lw = ((int)a.width + 1) / 2, lh = ((int)a.height + 1) / 2; if (!lv[i]) lv[i] = gfx_tex_new(); if (!lv[i]) return; Tex *L = &tex[lv[i]];
        if (!L->size || L->w != lw || L->h != lh) gfx_tex_image(lv[i], lw, lh, NULL); if (!L->size) return;
        DkImageRect b = {0, 0, 0, (uint32_t)lw, (uint32_t)lh, 1}; dkCmdBufBlitImage(C, from, &a, &L->view, &b, DkBlitFlag_FilterLinear, 0); dkCmdBufBarrier(C, DkBarrier_Full, 0); a = b; from = &L->view; }
    DkImageRect b = {0, 0, 0, (uint32_t)t->w, (uint32_t)t->h, 1}; dkCmdBufBlitImage(C, from, &a, &t->view, &b, DkBlitFlag_FilterLinear, 0);
    dkCmdBufBarrier(C, DkBarrier_Full, DkInvalidateFlags_Image); dirty_desc = true; }
static DkMemBlock cap_mem, cap_buf; static DkImage cap_img; static bool cap_armed; static int cap_fr = -1;
void gfx_capture_arm(void) { cap_armed = true; } void gfx_shot(void) {}
static void capture_cmds(void) {
    if (!cap_mem) { DkImageLayoutMaker m; dkImageLayoutMakerDefaults(&m, dev); m.flags = DkImageFlags_Usage2DEngine; m.format = DkImageFormat_RGBA8_Unorm; m.dimensions[0] = W; m.dimensions[1] = H; DkImageLayout l; dkImageLayoutInitialize(&l, &m);
        uint32_t al = dkImageLayoutGetAlignment(&l), sz = (dkImageLayoutGetSize(&l) + al - 1) & ~(al - 1); cap_mem = mem(sz + al, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image); dkImageInitialize(&cap_img, &l, cap_mem, 0);
        cap_buf = mem(4u * W * H, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached); }
    DkImageView src, dst; dkImageViewDefaults(&src, &fb[slot]); dkImageViewDefaults(&dst, &cap_img); DkImageRect r = {0, 0, 0, W, H, 1};
    dkCmdBufBarrier(C, DkBarrier_Full, 0); dkCmdBufBlitImage(C, &src, &r, &dst, &r, 0, 0);
    dkCmdBufBarrier(C, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache); DkCopyBuf o = {dkMemBlockGetGpuAddr(cap_buf), 0, 0}; dkCmdBufCopyImageToBuffer(C, &dst, &r, &o, 0);
    dkCmdBufBarrier(C, DkBarrier_Full, DkInvalidateFlags_L2Cache); cap_fr = cur; }
const uint8_t *gfx_capture_wait(void) {   // the picture armed before the last gfx_present: RGBA, top row first
    if (cap_fr < 0) return NULL; dkFenceWait(&fr[cap_fr].fence, -1); cap_fr = -1; void *p = dkMemBlockGetCpuAddr(cap_buf); armDCacheFlush(p, 4u * W * H); return p; }
void gfx_capture_free(void) { if (cap_mem) { dkQueueWaitIdle(queue); dkMemBlockDestroy(cap_buf); dkMemBlockDestroy(cap_mem); cap_mem = cap_buf = NULL; } }
void gfx_present(void) { bind(); if (cap_armed) { cap_armed = false; capture_cmds(); } submit(); dkQueuePresentImage(queue, chain, slot); slot = -1; static bool told; if (!told && dkQueueIsInErrorState(queue)) { told = true; deko_log(NULL, "queue", 99, "GPU fault: nothing is drawn from here on"); } cur = (cur + 1) % FRAMES; start(); gfx_clear(); }   // the page does not clear by itself, and a compressed target must be cleared before it is drawn on
double gfx_block_mb(void) { double m = 0; for (int i = 0; i < block_n; i++) m += dkMemBlockGetSize(blocks[i].mem); return m / 1048576.; }
void gfx_stats(char *b, int n) { snprintf(b, n, "draws %d verts %d uploads %d (%.1f MB) textures %d in %d blocks (%.0f MB for %.0f MB of pixels), stalls %d", st.draws, st.verts, st.uploads, st.bytes / 1048576., st.live, block_n, tex_taken / 1048576., tex_pixels / 1048576., st.stalls); int live = st.live; memset(&st, 0, sizeof st); st.live = live; }
