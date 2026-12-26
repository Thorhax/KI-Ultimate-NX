// arc.c: runs the arcade program's translated blocks in C for the game's KIBoard / KIMachine (js/engine/board.js, cpu.js),
// in place of the same blocks in JavaScript. Hooks (a block the game's scripts replaced), places without a block, a branch
// in a delay slot and errors go back to the script (js/arc.js), with the registers written back first.
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "quickjs.h"
#include "arc.h"
static double now_ms_(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

// each program's blocks, its count, and the AI's blocks (index * 4 + (1 C, 2 script), after a 0) with their count
static const ArcBlock *blocks_[3]; static const int *count_[3], *ai_[3], *ai_count_[3];
static ArcFn *tables[3]; static int table_len[3];
#ifdef __SWITCH__
// The Switch: from native/arc_kiN.bin (arcmod.js), made from the player's own files, so the NRO holds nothing of the ROMs.
// The image goes into memory the code may run from (libnx's JIT buffer: a writable view, then the executable one), its
// addresses moved to where it is and its imports filled in. Without the file (or with one for another ARC_ABI) the
// script runs the program, as it does where the blocks are not the game's (arc.js).
#include <switch.h>
void gl_say(const char *f, ...);
static void *imports_[] = { (void *)arc_cb, (void *)arc_fail, (void *)memcpy, (void *)memset, (void *)memmove, (void *)fmod };   // arcmod.js IMPORTS
static Jit jit_[3]; static int tried_[3];
static int load_(int game) {
    if (tried_[game]) return blocks_[game] != NULL; tried_[game] = 1;
    char path[40]; snprintf(path, sizeof path, "native/arc_ki%d.bin", game); double t0 = now_ms_();
    FILE *f = fopen(path, "rb"); if (!f) { gl_say("arc: no %s (made by the installer from your own files): the script runs the KI%d program", path, game); return 0; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET); uint8_t *b = n > 64 ? malloc(n) : NULL; size_t got = b ? fread(b, 1, n, f) : 0; fclose(f);
    uint32_t h[12]; if (got != (size_t)n || !b) { free(b); gl_say("arc: %s could not be read", path); return 0; } memcpy(h, b + 4, sizeof h);
    // h: version, abi, game, image size, stored, moves, imports, blocks, count, ai, ai count
    uint64_t need = 64 + (uint64_t)h[4] + (uint64_t)h[5] * 4 + (uint64_t)h[6] * 8;
    if (memcmp(b, "KIAM", 4) || h[0] != 1 || h[2] != (uint32_t)game || h[4] > h[3] || need != (uint64_t)n || h[7] + 8 > h[4] || h[8] + 4 > h[4] || h[9] + 4 > h[4] || h[10] + 4 > h[4]) {
        free(b); gl_say("arc: %s is not a KI%d module this port can load", path, game); return 0; }
    if (h[1] != ARC_ABI) { free(b); gl_say("arc: %s was made for another version of the port (ABI %u, this one %d): run the installer again", path, h[1], ARC_ABI); return 0; }
    Result rc = jitCreate(&jit_[game], h[3]); if (R_FAILED(rc)) { free(b); gl_say("arc: no executable memory for %s (jitCreate 0x%x): the script runs the KI%d program", path, rc, game); return 0; }
    uint8_t *rw = jitGetRwAddr(&jit_[game]); uintptr_t rx = (uintptr_t)jitGetRxAddr(&jit_[game]);
    memcpy(rw, b + 64, h[4]); memset(rw + h[4], 0, h[3] - h[4]);
    const uint8_t *mv = b + 64 + h[4], *im = mv + (size_t)h[5] * 4; int bad = 0;
    for (uint32_t i = 0; i < h[5]; i++) { uint32_t o; memcpy(&o, mv + i * 4, 4); if (o + 8 > h[4]) { bad = 1; break; } uint64_t v; memcpy(&v, rw + o, 8); v += rx; memcpy(rw + o, &v, 8); }
    for (uint32_t i = 0; i < h[6] && !bad; i++) { uint32_t o, id; memcpy(&o, im + i * 8, 4); memcpy(&id, im + i * 8 + 4, 4);
        if (o + 8 > h[4] || id >= sizeof imports_ / sizeof *imports_) { bad = 1; break; } uint64_t v = (uint64_t)(uintptr_t)imports_[id]; memcpy(rw + o, &v, 8); }
    free(b);
    if (bad) { jitClose(&jit_[game]); gl_say("arc: %s is damaged", path); return 0; }
    rc = jitTransitionToExecutable(&jit_[game]); if (R_FAILED(rc)) { jitClose(&jit_[game]); gl_say("arc: %s could not be made executable (0x%x)", path, rc); return 0; }
    blocks_[game] = (const ArcBlock *)(rx + h[7]); count_[game] = (const int *)(rx + h[8]); ai_[game] = (const int *)(rx + h[9]); ai_count_[game] = (const int *)(rx + h[10]);
    gl_say("arc: KI%d module loaded, %d blocks, %.1f MB, in %.0f ms", game, *count_[game], h[3] / 1048576.0, now_ms_() - t0); return 1;
}
// at exit (host.c main): hbmenu loads every program into the same process, and the heap pages a JIT buffer took stay
// unreadable until it is closed, so the next program crashed where its heap reached them (deko3d's first texture)
void arc_exit(void) { for (int g = 1; g <= 2; g++) if (blocks_[g]) { blocks_[g] = NULL; free(tables[g]); tables[g] = NULL; jitClose(&jit_[g]); } }
#else
// the PC test build: the blocks linked in (pc.sh)
extern const ArcBlock arc_ki1_blocks[], arc_ki2_blocks[]; extern const int arc_ki1_count, arc_ki2_count;
extern const int arc_ki1_ai[], arc_ki2_ai[], arc_ki1_ai_count, arc_ki2_ai_count;
static int load_(int game) { blocks_[game] = game == 1 ? arc_ki1_blocks : arc_ki2_blocks; count_[game] = game == 1 ? &arc_ki1_count : &arc_ki2_count;
    ai_[game] = game == 1 ? arc_ki1_ai : arc_ki2_ai; ai_count_[game] = game == 1 ? &arc_ki1_ai_count : &arc_ki2_ai_count; return 1; }
void arc_exit(void) {}
#endif
int arc_abi(void) { return ARC_ABI; }   // nx.arcAbi: update.js holds back an update made for other arcade modules
enum { CODE1 = 0x33880, CODE2 = 0x2FC00 };
static ArcFn *table(int game) {   // NULL: no blocks for this program
    if (!tables[game]) { if (!load_(game)) return NULL; const ArcBlock *l = blocks_[game]; int n = *count_[game], len = (game == 1 ? CODE1 : CODE2) >> 2;
        tables[game] = calloc(len, sizeof(ArcFn)); table_len[game] = len; for (int i = 0; i < n; i++) if (l[i].index >= 0 && l[i].index < len) tables[game][l[i].index] = l[i].fn; }
    return tables[game];
}
// state of one run: the script's arrays and the machine to call back
typedef struct { JSContext *c; JSValueConst m; JSValue cb; int32_t *rl, *rh; double *st; } Host;
enum { S_CYC, S_HIL, S_HIH, S_LOL, S_LOH, S_FCSR, S_N, S_REASON, S_CP0MODE, S_IOMODE, S_MAXMS, S_NPC };
static void out_(Arc *X) { Host *h = X->host; for (int i = 0; i < 32; i++) { h->rl[i] = (int32_t)X->r[i]; h->rh[i] = (int32_t)(X->r[i] >> 32); }
    double *s = h->st; s[S_CYC] = (double)X->cyc; s[S_HIL] = (int32_t)X->hi; s[S_HIH] = (int32_t)(X->hi >> 32); s[S_LOL] = (int32_t)X->lo; s[S_LOH] = (int32_t)(X->lo >> 32); s[S_FCSR] = (int32_t)X->fcsr; }
static void in_(Arc *X) { Host *h = X->host; for (int i = 0; i < 32; i++) X->r[i] = (int64_t)((uint64_t)(uint32_t)h->rh[i] << 32 | (uint32_t)h->rl[i]);
    double *s = h->st; X->cyc = (int64_t)s[S_CYC]; X->hi = (int64_t)((uint64_t)(uint32_t)(int32_t)s[S_HIH] << 32 | (uint32_t)(int32_t)s[S_HIL]); X->lo = (int64_t)((uint64_t)(uint32_t)(int32_t)s[S_LOH] << 32 | (uint32_t)(int32_t)s[S_LOL]); X->fcsr = (uint32_t)(int32_t)s[S_FCSR]; }
int32_t arc_cb(Arc *X, int kind, double a, double b, double c) {
    Host *h = X->host; out_(X);
    if (JS_IsUndefined(h->cb)) h->cb = JS_GetPropertyStr(h->c, h->m, "arcCb_");
    JSValue v[4] = {JS_NewInt32(h->c, kind), JS_NewFloat64(h->c, a), JS_NewFloat64(h->c, b), JS_NewFloat64(h->c, c)};
    JSValue r = JS_Call(h->c, h->cb, h->m, 4, v); int32_t x = 0;
    if (JS_IsException(r)) { X->exit = 3; X->check = 1; } else { double d; JS_ToFloat64(h->c, &d, r); x = (int32_t)(int64_t)d; JS_FreeValue(h->c, r); }   // ToInt32 of what the script returned
    in_(X); X->check = 1; return x;
}
uint32_t arc_fail(Arc *X, int kind, uint32_t pc) { X->exit = 4 + kind; X->check = 1; return pc; }
static uint8_t *bytes(JSContext *c, JSValueConst v) {
    size_t len; if (JS_GetTypedArrayType(v) < 0) { if (!JS_IsArrayBuffer(v)) return NULL; uint8_t *b = JS_GetArrayBuffer(c, &len, v); if (!b) JS_FreeValue(c, JS_GetException(c)); return b; }
    size_t off, bpe; JSValue a = JS_GetTypedArrayBuffer(c, v, &off, &len, &bpe); if (JS_IsException(a)) { JS_FreeValue(c, JS_GetException(c)); return NULL; } uint8_t *b = JS_GetArrayBuffer(c, &len, a); JS_FreeValue(c, a); return b ? b + off : NULL;
}

// The script's interpreter (KIMachine.interp: r4600.js an instruction at a time, one cycle each) for where there is no
// block, or a branch sits in a delay slot, until a block start is reached. Integer instructions only: at anything else
// (cp0, FPU, unaligned loads and stores, traps) it stops for the script's own, with *pc / *npc where it got to.
static int interp(Arc *X, uint32_t *pc_, uint32_t *npc_, ArcFn *T, uint32_t len, const uint8_t *hooks) {
    uint32_t pc = *pc_, npc = *npc_; int64_t *r = X->r;
    for (int k = 0; k < 100000; k++) {
        uint8_t *q = arc_mem(X, arc_phys(pc) & ~3u); if (!q) break; uint32_t w; memcpy(&w, q, 4);
        int op = w >> 26, rs = w >> 21 & 31, rt = w >> 16 & 31, rd = w >> 11 & 31, sa = w >> 6 & 31; int64_t im = (int16_t)w; uint32_t cur = pc, a;
        #define D(v_) do { int64_t v__ = (v_); if (rd) r[rd] = v__; } while (0)
        #define TT(v_) do { int64_t v__ = (v_); if (rt) r[rt] = v__; } while (0)
        #define W32(x) ((int64_t)(int32_t)(x))
        #define BR(c_) do { if (c_) npc2 = cur + 4 + ((uint32_t)im << 2); } while (0)
        #define BRL(c_) do { if (c_) npc2 = cur + 4 + ((uint32_t)im << 2); else { pc2 = npc2; npc2 += 4; } } while (0)
        uint32_t pc2 = npc, npc2 = npc + 4;
        switch (op) {
        case 0: switch (w & 63) {
            case 0: D(W32((uint32_t)r[rt] << sa)); break; case 2: D(W32((uint32_t)r[rt] >> sa)); break; case 3: D(W32((int32_t)r[rt] >> sa)); break;
            case 4: D(W32((uint32_t)r[rt] << (r[rs] & 31))); break; case 6: D(W32((uint32_t)r[rt] >> (r[rs] & 31))); break; case 7: D(W32((int32_t)r[rt] >> (r[rs] & 31))); break;
            case 8: npc2 = (uint32_t)r[rs]; break; case 9: { uint32_t t = (uint32_t)r[rs]; D(W32(cur + 8)); npc2 = t; break; }
            case 10: if (!r[rt]) D(r[rs]); break; case 11: if (r[rt]) D(r[rs]); break; case 15: break;
            case 16: D(X->hi); break; case 17: X->hi = r[rs]; break; case 18: D(X->lo); break; case 19: X->lo = r[rs]; break;
            case 20: D((int64_t)((uint64_t)r[rt] << (r[rs] & 63))); break; case 22: D((int64_t)((uint64_t)r[rt] >> (r[rs] & 63))); break; case 23: D(r[rt] >> (r[rs] & 63)); break;
            case 24: arc_mult(X, r[rs], r[rt]); break; case 25: arc_multu(X, r[rs], r[rt]); break; case 26: arc_div(X, r[rs], r[rt]); break; case 27: arc_divu(X, r[rs], r[rt]); break;
            case 28: case 29: case 30: case 31: arc_dmd(X, w & 63, r[rs], r[rt]); break;
            case 32: case 33: D(W32((uint32_t)r[rs] + (uint32_t)r[rt])); break; case 34: case 35: D(W32((uint32_t)r[rs] - (uint32_t)r[rt])); break;
            case 36: D(r[rs] & r[rt]); break; case 37: D(r[rs] | r[rt]); break; case 38: D(r[rs] ^ r[rt]); break; case 39: D(~(r[rs] | r[rt])); break;
            case 42: D(r[rs] < r[rt]); break; case 43: D((uint64_t)r[rs] < (uint64_t)r[rt]); break;
            case 44: case 45: D((int64_t)((uint64_t)r[rs] + (uint64_t)r[rt])); break; case 46: case 47: D((int64_t)((uint64_t)r[rs] - (uint64_t)r[rt])); break;
            case 48: case 49: case 50: case 51: case 52: case 54: break;
            case 56: D((int64_t)((uint64_t)r[rt] << sa)); break; case 58: D((int64_t)((uint64_t)r[rt] >> sa)); break; case 59: D(r[rt] >> sa); break;
            case 60: D((int64_t)((uint64_t)r[rt] << (sa + 32))); break; case 62: D((int64_t)((uint64_t)r[rt] >> (sa + 32))); break; case 63: D(r[rt] >> (sa + 32)); break;
            default: goto out; } break;
        case 1: switch (rt) { case 0: BR(r[rs] < 0); break; case 1: BR(r[rs] >= 0); break; case 2: BRL(r[rs] < 0); break; case 3: BRL(r[rs] >= 0); break;
            case 16: r[31] = W32(cur + 8); BR(r[rs] < 0); break; case 17: r[31] = W32(cur + 8); BR(r[rs] >= 0); break; default: break; } break;
        case 2: npc2 = ((cur + 4) & 0xF0000000u) | (w & 0x3FFFFFF) << 2; break;
        case 3: r[31] = W32(cur + 8); npc2 = ((cur + 4) & 0xF0000000u) | (w & 0x3FFFFFF) << 2; break;
        case 4: BR(r[rs] == r[rt]); break; case 5: BR(r[rs] != r[rt]); break; case 6: BR(r[rs] <= 0); break; case 7: BR(r[rs] > 0); break;
        case 20: BRL(r[rs] == r[rt]); break; case 21: BRL(r[rs] != r[rt]); break; case 22: BRL(r[rs] <= 0); break; case 23: BRL(r[rs] > 0); break;
        case 8: case 9: TT(W32((uint32_t)r[rs] + (uint32_t)im)); break; case 10: TT(r[rs] < im); break; case 11: TT((uint64_t)r[rs] < (uint64_t)im); break;
        case 12: TT(r[rs] & (w & 0xFFFF)); break; case 13: TT(r[rs] | (w & 0xFFFF)); break; case 14: TT(r[rs] ^ (w & 0xFFFF)); break; case 15: TT(W32(w << 16)); break;
        case 24: case 25: TT((int64_t)((uint64_t)r[rs] + (uint64_t)im)); break;
        case 32: a = (uint32_t)r[rs] + (uint32_t)im; { int64_t v = (int8_t)arc_rd8(X, a); TT(v); } break;
        case 33: a = (uint32_t)r[rs] + (uint32_t)im; { int64_t v = (int16_t)arc_rd16(X, a); TT(v); } break;
        case 35: a = (uint32_t)r[rs] + (uint32_t)im; { int64_t v = (int32_t)arc_rd32(X, a); TT(v); } break;
        case 36: a = (uint32_t)r[rs] + (uint32_t)im; { int64_t v = (uint8_t)arc_rd8(X, a); TT(v); } break;
        case 37: a = (uint32_t)r[rs] + (uint32_t)im; { int64_t v = (uint16_t)arc_rd16(X, a); TT(v); } break;
        case 39: a = (uint32_t)r[rs] + (uint32_t)im; { int64_t v = (uint32_t)arc_rd32(X, a); TT(v); } break;
        case 40: arc_wr8(X, (uint32_t)r[rs] + (uint32_t)im, (uint8_t)r[rt]); break; case 41: arc_wr16(X, (uint32_t)r[rs] + (uint32_t)im, (uint16_t)r[rt]); break;
        case 43: arc_wr32(X, (uint32_t)r[rs] + (uint32_t)im, (uint32_t)r[rt]); break; case 47: break;
        default: goto out;
        }
        #undef D
        #undef TT
        #undef W32
        #undef BR
        #undef BRL
        pc = pc2; npc = npc2; X->cyc++;
        if (X->exit) { k = 100000; break; }
        { uint32_t i = pc - 0x88000000u; if (npc == pc + 4 && (pc == 0x8FFFFFF0u || (i < len * 4 && (T[i >> 2] || hooks[i >> 2])))) { *pc_ = pc; *npc_ = npc; return 0; } }
    }
    if (X->exit) { *pc_ = pc; *npc_ = npc; return 0; }
out: *pc_ = pc; *npc_ = npc; return 1;
}
// arc(machine, board | null, game, arrays [ram, ram2, rl, rh, fb, cp0, hooks, st, ide, idebuf], pc, stop | null) -> pc
// st[S_REASON]: 0 frame over / stop reached, 1 the script runs the step at pc, 2 the script interprets from pc (npc in st[S_NPC]), 3 too many
// blocks, 4 too long, 5 a callback threw, 6.. syscall / break / bad instruction at pc. st[S_N]: blocks left.
JSValue js_arc(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    int32_t game; JS_ToInt32(c, &game, v[2]); if (game != 1 && game != 2) return JS_ThrowRangeError(c, "arc: game"); ArcFn *T = table(game); int len = table_len[game];
    if (!T) return JS_ThrowInternalError(c, "arc: no blocks for KI%d", game);
    JSValueConst A = v[3]; JSValue e[10]; uint8_t *p[10]; for (int i = 0; i < 10; i++) { e[i] = JS_GetPropertyUint32(c, A, i); p[i] = bytes(c, e[i]); JS_FreeValue(c, e[i]); }   // (the machine keeps them)
    uint32_t pc, stop = 0; int until = !JS_IsNull(v[5]); { double d; JS_ToFloat64(c, &d, v[4]); pc = (uint32_t)(int64_t)d; if (until) { JS_ToFloat64(c, &d, v[5]); stop = (uint32_t)(int64_t)d; } }
    Host h = {c, v[0], JS_UNDEFINED, (int32_t *)p[2], (int32_t *)p[3], (double *)p[7]}; uint8_t *hooks = p[6];
    Arc X; memset(&X, 0, sizeof X); X.host = &h; X.ram = p[0]; X.ram2 = p[1]; X.fi = (int32_t *)p[4]; X.cp0 = (int32_t *)p[5]; X.ide = (int32_t *)p[8]; X.idebuf = p[9];
    X.cp0mode = (int)h.st[S_CP0MODE]; X.iomode = (int)h.st[S_IOMODE] && X.ide && X.idebuf; in_(&X);
    uint32_t npc = 0; double left = h.st[S_N], maxms = h.st[S_MAXMS], t0 = now_ms_(); int reason = 0; JSValue board = v[1]; uint32_t count = 0;
    for (;;) {
        if (until && pc == stop) { reason = 0; break; }
        uint32_t i = (pc - 0x88000000u) >> 2; ArcFn f = (pc - 0x88000000u) < (uint32_t)len * 4 ? T[i] : NULL;
        if ((pc - 0x88000000u) < (uint32_t)len * 4 && hooks[i]) { reason = 1; break; }   // a replaced (or added) block: the script runs it
        if (!f) {
            npc = pc + 4; if (interp(&X, &pc, &npc, T, len, hooks)) { reason = 2; break; } left--;   // no block here (counted as one, as the script's loop does)
            if (X.exit) { reason = X.exit == 3 ? 5 : X.exit + 2; break; } goto checked; }
        pc = f(&X); left--;
        if (X.exit == 2) { X.exit = 0; npc = pc + 4; if (interp(&X, &pc, &npc, T, len, hooks)) { reason = 2; break; } }   // a branch in a delay slot
        checked:
        if (X.check) { X.check = 0;
            if (X.exit) { reason = X.exit == 3 ? 5 : X.exit + 2; break; }
            if (!until) { int done = 0; if (!JS_IsNull(board)) { JSValue d = JS_GetPropertyStr(c, board, "frameDone"); done = JS_ToBool(c, d); JS_FreeValue(c, d); }
                if (!done) { JSValue s = JS_GetPropertyStr(c, v[0], "stop"); done = JS_ToBool(c, s); JS_FreeValue(c, s); } if (done) { reason = 0; break; } } }
        if (left <= 0) { reason = 3; break; }
        if (!(++count & 0xFFFF) && maxms > 0 && now_ms_() - t0 > maxms) { reason = 4; break; }
    }
    out_(&X); h.st[S_N] = left; h.st[S_REASON] = reason; h.st[S_NPC] = (int32_t)npc; JS_FreeValue(c, h.cb);
    return JS_NewInt32(c, (int32_t)pc);
}
// arcBlocks(game[, ai]) -> ArrayBuffer: 1 where the C has a block (compared with the script's at start). With ai: the CPU
// opponent's program, 1 where its block is the C block, 2 where it has its own (the script runs it), 0 not in it
JSValue js_arc_blocks(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    int32_t game; JS_ToInt32(c, &game, v[0]); if (game != 1 && game != 2) return JS_UNDEFINED; ArcFn *T = table(game); int len = table_len[game];
    if (!T) return JS_NULL;   // no blocks: arc.js leaves the program (and its AI) to the script
    if (n > 1 && JS_ToBool(c, v[1])) { const int *l = ai_[game]; int k = *ai_count_[game]; uint8_t *b = calloc(len, 1);
        for (int i = 1; i <= k; i++) { int x = l[i], j = x >> 2; if (j >= 0 && j < len) b[j] = (x & 3) == 1 && T[j] ? 1 : 2; } JSValue r = JS_NewArrayBufferCopy(c, b, len); free(b); return r; }
    uint8_t *b = malloc(len); for (int i = 0; i < len; i++) b[i] = T[i] != NULL;
    if (n > 2 && JS_IsObject(v[2])) { int64_t tl = -1; JS_GetLength(c, v[2], &tl); bool ok = tl == len;   // arcBlocks(game, false, T): null unless the
        for (int i = 0; ok && i < len; i++) { JSValue e = JS_GetPropertyUint32(c, v[2], i); ok = JS_ToBool(c, e) == b[i]; JS_FreeValue(c, e); }   // script's blocks are these
        if (!ok) { free(b); return JS_NULL; } }   // (arc.js matches: the same loop in the script took 35-65 ms on the Switch)
    JSValue r = JS_NewArrayBufferCopy(c, b, len); free(b); return r;
}
