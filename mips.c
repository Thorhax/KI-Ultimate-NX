// mips.c: runs the arcade's own MIPS code (little endian R4600, integer part), the same as js/engine/r4600.js. Anything else
// (FPU, COP0, I/O registers) stops it before that instruction, for the game's JavaScript machine to carry on from.
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "mips.h"
typedef int64_t s64; typedef uint64_t u64_; typedef int32_t s32; typedef uint32_t u32_;
static inline uint8_t *at(Mips *m, u32_ a) { u32_ p = a >= 0x80000000u && a < 0xC0000000u ? a & 0x1FFFFFFF : a < 0x1000 ? 0x08090000 + a : a; return p - 0x08000000u < 0xA00000u ? m->ram2 + (p - 0x08000000u) : p < 0x80000u ? m->ram + p : NULL; }
static inline u32_ g32(const uint8_t *p) { u32_ v; memcpy(&v, p, 4); return v; } static inline void p32(uint8_t *p, u32_ v) { memcpy(p, &v, 4); }
static inline u64_ g64(const uint8_t *p) { u64_ v; memcpy(&v, p, 8); return v; } static inline void p64(uint8_t *p, u64_ v) { memcpy(p, &v, 8); }
#define W(x) ((s64)(s32)(x))
#define MEM(al) uint8_t *q = at(m, (u32_)(r[rs] + im)); if (!q) goto stop; q = (uint8_t *)((uintptr_t)q & ~(uintptr_t)((al) - 1));
u32_ mips_run(Mips *m, u32_ entry, u32_ end, const u32_ *skip, int skips, s64 limit, s64 *count) {
    s64 r[32], hi = m->hi, lo = m->lo, n = 0; for (int i = 0; i < 32; i++) r[i] = m->r[i]; r[0] = 0; u32_ pc = entry, npc = entry + 4, cur = pc, last = pc; bool slot = false, jump = false, look = true;   // look: only a jump (or the start) can reach a skipped routine or the end
    for (;;) {
        if (look) { if (pc == end) break; for (int i = 0; i < skips; i++) if (pc == skip[i]) { pc = (u32_)r[31]; npc = pc + 4; goto next; } if (n >= limit) break; look = false; }
        { uint8_t *c = at(m, pc); if (!c) { cur = pc; goto stop; } u32_ w = g32(c); int op = w >> 26, rs = w >> 21 & 31, rt = w >> 16 & 31, rd = w >> 11 & 31, sa = w >> 6 & 31; s64 im = (int16_t)w; u32_ to; cur = pc; pc = npc; npc += 4; n++; jump = false;
        #define BR(c_) do { jump = true; if (c_) npc = cur + 4 + ((u32_)(s32)im << 2); } while (0)
        #define BRL(c_) do { if (c_) { jump = true; npc = cur + 4 + ((u32_)(s32)im << 2); } else { pc = npc; npc += 4; } } while (0)
        #define D(v_) do { s64 v__ = (v_); if (rd) r[rd] = v__; } while (0)
        #define T(v_) do { s64 v__ = (v_); if (rt) r[rt] = v__; } while (0)
        switch (op) {
        case 0: switch (w & 63) {
            case 0: D(W((u32_)r[rt] << sa)); break; case 2: D(W((u32_)r[rt] >> sa)); break; case 3: D(W((s32)r[rt] >> sa)); break; case 4: D(W((u32_)r[rt] << (r[rs] & 31))); break; case 6: D(W((u32_)r[rt] >> (r[rs] & 31))); break; case 7: D(W((s32)r[rt] >> (r[rs] & 31))); break;
            case 8: jump = true; npc = (u32_)r[rs]; break; case 9: to = (u32_)r[rs]; if (rd == rs) goto stop; D(W(cur + 8)); jump = true; npc = to; break;
            case 10: if (!r[rt]) D(r[rs]); break; case 11: if (r[rt]) D(r[rs]); break; case 15: break; case 16: D(hi); break; case 17: hi = r[rs]; break; case 18: D(lo); break; case 19: lo = r[rs]; break;
            case 20: D((u64_)r[rt] << (r[rs] & 63)); break; case 22: D((u64_)r[rt] >> (r[rs] & 63)); break; case 23: D(r[rt] >> (r[rs] & 63)); break;
            case 24: { s64 p = (s64)(s32)r[rs] * (s32)r[rt]; lo = W(p); hi = p >> 32; break; } case 25: { u64_ p = (u64_)(u32_)r[rs] * (u32_)r[rt]; lo = W(p); hi = W(p >> 32); break; }
            case 26: { s32 a = r[rs], b = r[rt]; if (b) { lo = b == -1 ? W(-(u32_)a) : a / b; hi = b == -1 ? 0 : a % b; } break; } case 27: { u32_ a = r[rs], b = r[rt]; if (b) { lo = W(a / b); hi = W(a % b); } break; }
            case 32: case 33: D(W((u32_)r[rs] + (u32_)r[rt])); break; case 34: case 35: D(W((u32_)r[rs] - (u32_)r[rt])); break; case 36: D(r[rs] & r[rt]); break; case 37: D(r[rs] | r[rt]); break; case 38: D(r[rs] ^ r[rt]); break; case 39: D(~(r[rs] | r[rt])); break;
            case 42: D(r[rs] < r[rt]); break; case 43: D((u64_)r[rs] < (u64_)r[rt]); break; case 44: case 45: D((u64_)r[rs] + (u64_)r[rt]); break; case 46: case 47: D((u64_)r[rs] - (u64_)r[rt]); break; case 48: case 49: case 50: case 51: case 52: case 54: break;
            case 56: D((u64_)r[rt] << sa); break; case 58: D((u64_)r[rt] >> sa); break; case 59: D(r[rt] >> sa); break; case 60: D((u64_)r[rt] << (sa + 32)); break; case 62: D((u64_)r[rt] >> (sa + 32)); break; case 63: D(r[rt] >> (sa + 32)); break; default: goto stop; } break;
        case 1: switch (rt) { case 0: BR(r[rs] < 0); break; case 1: BR(r[rs] >= 0); break; case 2: BRL(r[rs] < 0); break; case 3: BRL(r[rs] >= 0); break; case 16: case 17: { bool neg = r[rs] < 0; r[31] = W(cur + 8); BR(rt == 16 ? neg : !neg); break; } default: goto stop; } break;
        case 3: r[31] = W(cur + 8); case 2: jump = true; npc = ((cur + 4) & 0xF0000000u) | (w & 0x3FFFFFF) << 2; break;
        case 4: BR(r[rs] == r[rt]); break; case 5: BR(r[rs] != r[rt]); break; case 6: BR(r[rs] <= 0); break; case 7: BR(r[rs] > 0); break; case 20: BRL(r[rs] == r[rt]); break; case 21: BRL(r[rs] != r[rt]); break; case 22: BRL(r[rs] <= 0); break; case 23: BRL(r[rs] > 0); break;
        case 8: case 9: T(W((u32_)r[rs] + (u32_)im)); break; case 10: T(r[rs] < im); break; case 11: T((u64_)r[rs] < (u64_)im); break; case 12: T(r[rs] & (w & 0xFFFF)); break; case 13: T(r[rs] | (w & 0xFFFF)); break; case 14: T(r[rs] ^ (w & 0xFFFF)); break; case 15: T(W(w << 16)); break;
        case 24: case 25: T((u64_)r[rs] + (u64_)im); break;
        case 32: { MEM(1) T((int8_t)*q); break; } case 36: { MEM(1) T(*q); break; } case 33: { MEM(2) int16_t v; memcpy(&v, q, 2); T(v); break; } case 37: { MEM(2) uint16_t v; memcpy(&v, q, 2); T(v); break; }
        case 35: { MEM(4) T(W(g32(q))); break; } case 39: { MEM(4) T((s64)g32(q)); break; } case 55: { MEM(4) T((s64)g64(q)); break; }
        case 40: { MEM(1) *q = (uint8_t)r[rt]; break; } case 41: { MEM(2) uint16_t v = (uint16_t)r[rt]; memcpy(q, &v, 2); break; } case 43: { MEM(4) p32(q, (u32_)r[rt]); break; } case 63: { MEM(4) p64(q, (u64_)r[rt]); break; }
        case 34: { int s = (u32_)(r[rs] + im) & 3; MEM(4) u32_ x = g32(q), k = (3 - s) * 8; T(W(k ? x << k | ((u32_)r[rt] & ((1u << k) - 1)) : x)); break; }                              // lwl
        case 38: { int s = (u32_)(r[rs] + im) & 3; MEM(4) u32_ x = g32(q), k = s * 8; T(W(k ? x >> k | ((u32_)r[rt] & ~(0xFFFFFFFFu >> k)) : x)); break; }                                // lwr
        case 42: { int s = (u32_)(r[rs] + im) & 3; MEM(4) u32_ k = (3 - s) * 8, v = (u32_)r[rt]; p32(q, k ? v >> k | (g32(q) & ~(0xFFFFFFFFu >> k)) : v); break; }                        // swl
        case 46: { int s = (u32_)(r[rs] + im) & 3; MEM(4) u32_ k = s * 8, v = (u32_)r[rt]; p32(q, k ? v << k | (g32(q) & ((1u << k) - 1)) : v); break; }                                  // swr
        case 26: { int s = (u32_)(r[rs] + im) & 7; MEM(8) u64_ x = g64(q); int k = (7 - s) * 8; T(k ? x << k | ((u64_)r[rt] & ((1ull << k) - 1)) : x); break; }                           // ldl
        case 27: { int s = (u32_)(r[rs] + im) & 7; MEM(8) u64_ x = g64(q); int k = s * 8; T(k ? x >> k | ((u64_)r[rt] & ~(~0ull >> k)) : x); break; }                                     // ldr
        case 44: { int s = (u32_)(r[rs] + im) & 7; MEM(8) int k = (7 - s) * 8; u64_ v = (u64_)r[rt]; p64(q, k ? v >> k | (g64(q) & ~(~0ull >> k)) : v); break; }                          // sdl
        case 45: { int s = (u32_)(r[rs] + im) & 7; MEM(8) int k = s * 8; u64_ v = (u64_)r[rt]; p64(q, k ? v << k | (g64(q) & ((1ull << k) - 1)) : v); break; }                            // sdr
        case 47: break; default: goto stop; } }
        last = cur; look = slot; slot = jump; next:; }
    goto done;
stop: pc = slot ? last : cur; n--;   // in a branch's delay slot: back to the branch
done: for (int i = 0; i < 32; i++) m->r[i] = r[i]; m->hi = hi; m->lo = lo; *count += n; return pc; }
