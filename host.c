// host.c: KI Ultimate without a browser. Runs the game's own scripts in QuickJS; js/env.js stands in for the page and
// this file for what is under it: files, image decoding (on other cores), gamepads, and WebGL (as far as gl.js uses it).
//   PC:     ki-port <root> [options as key=value]      (gfx_null.c: nothing is drawn)
//   Switch: ki-port.nro, root sdmc:/switch/ki-ultimate
#include <stdio.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <math.h>
#include <time.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include "quickjs.h"
#include "gfx.h"
#include "audio.h"
#include "mips.h"
#include "net.h"
#include "crypto.h"
#include "gles.h"
void arc_exit(void); int arc_abi(void); JSValue js_arc(JSContext *c, JSValueConst t, int n, JSValueConst *v); JSValue js_big_allocs(JSContext *c, JSValueConst t, int n, JSValueConst *v); JSValue js_arc_blocks(JSContext *c, JSValueConst t, int n, JSValueConst *v);
#include "paint.h"
#include "stage.h"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "third/stb_truetype.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_THREAD_LOCALS
#include "third/stb_image.h"
#include <zlib.h>   // gunzip / inflate: some 3x faster than stb's decoder
#ifdef __SWITCH__
#include <switch.h>
#include "thorhax_intro/thorhax_intro.h"
#else
#include <pthread.h>
#endif

static char root[256] = "sdmc:/switch/ki-ultimate";
static char query[512] = "?";   // normal play; test options come from native/query.txt (Switch) or the command line (PC)
static int max_frames;
static bool quit;
// the port's own release number, one more for each release (Options › Updates; installer/make_release.py reads it from the NRO)
// NX_RELEASE=<n> sh build.sh (with host.c touched) makes a test build of another number
#ifndef NX_RELEASE
#define NX_RELEASE 2
#endif
#define NX_STR_(x) #x
#define NX_STR(x) NX_STR_(x)
__attribute__((used)) static const char nx_release_tag[] = "KIU-NX-RELEASE=" NX_STR(NX_RELEASE) ";";
static char self_nro[512] = "sdmc:/switch/ki-ultimate/ki-port.nro";   // this program's NRO: argv[0] on the Switch
static bool relaunch_;   // nx.relaunch(): quit, then hbloader starts this NRO again (location.reload; update.js after an update)
static bool intro_on, intro_wait_up;   // the Thorhax intro plays (thorhax_intro/); afterwards, no buttons until all are up

// ---- log ----
// native/log.txt is written by a thread of its own: a line written and flushed in place waited for the SD card, which serves
// one reader at a time, behind whatever the workers were reading (the disclaimer after Start: an ~80 ms frame on the Switch for
// one line). say() only copies the line into logq_; log_thread writes what is there every 200 ms, and the rest at exit (a full
// logq_ is written there and then, by the thread that filled it). Lines a crash cuts off are the last 200 ms at most.
// ?synclog: written in place, as before
static FILE *logf_; static char logq_[1 << 18]; static size_t logq_n; static volatile bool log_on;
#ifdef __SWITCH__
static Mutex log_m, log_w; static Thread log_th;
#define LOG_LOCK mutexLock(&log_m)
#define LOG_UNLOCK mutexUnlock(&log_m)
#define LOGW_LOCK mutexLock(&log_w)
#define LOGW_UNLOCK mutexUnlock(&log_w)
#else
static pthread_mutex_t log_m = PTHREAD_MUTEX_INITIALIZER, log_w = PTHREAD_MUTEX_INITIALIZER; static pthread_t log_th;
#define LOG_LOCK pthread_mutex_lock(&log_m)
#define LOG_UNLOCK pthread_mutex_unlock(&log_m)
#define LOGW_LOCK pthread_mutex_lock(&log_w)
#define LOGW_UNLOCK pthread_mutex_unlock(&log_w)
#endif
// log_w: one writer at a time, from taking the lines to their write, so they reach the file in order
static void log_drain(void) { static char out[sizeof logq_]; size_t n; LOGW_LOCK; LOG_LOCK; n = logq_n; if (n) memcpy(out, logq_, n); logq_n = 0; LOG_UNLOCK;
    if (n && logf_) { fwrite(out, 1, n, logf_); fflush(logf_); } LOGW_UNLOCK; }
#ifdef __SWITCH__
static void log_thread(void *a) { while (log_on) { svcSleepThread(200000000ull); log_drain(); } }
#else
static void *log_thread(void *a) { while (log_on) { usleep(200000); log_drain(); } return NULL; }
#endif
static void say(const char *f, ...) {
    char b[4096]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a);
    printf("%s\n", b); fflush(stdout);
    if (!logf_) return; if (!log_on) { fprintf(logf_, "%s\n", b); fflush(logf_); return; }
    size_t l = strlen(b); for (int tries = 0; tries < 2; tries++) { bool put = false; LOG_LOCK; if (logq_n + l + 1 <= sizeof logq_) { memcpy(logq_ + logq_n, b, l); logq_[logq_n + l] = '\n'; logq_n += l + 1; put = true; } LOG_UNLOCK;
        if (put) return; log_drain(); }
    LOGW_LOCK; fprintf(logf_, "%s\n", b); fflush(logf_); LOGW_UNLOCK;   // still no room (other threads filled it again): in place
}
static void log_start(void) { if (!logf_ || strstr(query, "synclog")) return; log_on = true;
#ifdef __SWITCH__
    mutexInit(&log_m); mutexInit(&log_w); if (R_FAILED(threadCreate(&log_th, log_thread, NULL, NULL, 0x8000, 0x3B, -2)) || R_FAILED(threadStart(&log_th))) log_on = false;
#else
    if (pthread_create(&log_th, NULL, log_thread, NULL)) log_on = false;
#endif
}
static void log_stop(void) { if (!log_on) return; log_on = false;
#ifdef __SWITCH__
    threadWaitForExit(&log_th); threadClose(&log_th);
#else
    pthread_join(log_th, NULL);
#endif
    log_drain(); }
static bool cap_on; static double cap_v, cap_r0;   // &capture: the game's clock leaves out the time spent recording (cap_step)
static double real_ms(void) {
#ifdef __SWITCH__
    return armTicksToNs(armGetSystemTick()) / 1e6;
#else
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
#endif
}
static double now_ms(void) { return cap_on ? cap_v + (real_ms() - cap_r0) : real_ms(); }

// ---- files ----
static void full(char *p, size_t n, const char *name) { snprintf(p, n, "%s/%s", root, name); }
// game.pak / arcade.pak (pack.py): tens of thousands of small files in one; opening each on the SD card takes milliseconds
typedef struct { uint64_t hash, off; uint32_t size, zero; } PakFile; static struct { FILE *f; uint32_t n; PakFile *l; uint64_t id; } paks[2];   // id: the pack's size and time (qbc.bin keys)
// the packs' block cache: 6 MB of blocks of PB bytes (&pakblock=<KB>: another size, the same 6 MB; for measuring on the card)
static int PB = 256 << 10, PBN = 24; static struct { int pak; int64_t at; uint32_t used; int len; uint8_t *b; } pb[384]; static uint32_t pb_clock;
#include <sys/statvfs.h>
static const char *pak_names[] = {"game.pak", "arcade.pak"};
static void pak_open1(int i) { char p[300]; full(p, sizeof p, pak_names[i]); FILE *f = fopen(p, "rb"); if (!f) return; setvbuf(f, NULL, _IONBF, 0); uint32_t h[4]; if (fread(h, 1, 16, f) != 16 || memcmp(h, "KIPK", 4)) { fclose(f); return; }
    PakFile *l = malloc(h[1] * sizeof(PakFile)); if (!l || fread(l, sizeof(PakFile), h[1], f) != h[1]) { free(l); fclose(f); return; } { struct stat st; paks[i].id = fstat(fileno(f), &st) ? 0 : (uint64_t)st.st_size * 0x9e3779b97f4a7c15ull ^ (uint64_t)st.st_mtime; } paks[i].l = l; paks[i].f = f; paks[i].n = h[1]; }
// arcade.pak holds arcade/... only (pack.py), and its index is 5 MB (~200k files: ~100 ms on the Switch's SD card, which
// serves one reader at a time): read on a thread once the first picture is up, as nothing before it needs arcade/ files; a
// lookup of an arcade/ name before then reads it there and then (?pakwait: at start, before the scripts)
static int pak1_ready; static bool pak1_async, pak1_said, pak1_tried;
static void qbc_wait(int st);
static void pak1_body(void) { qbc_wait(2); pak_open1(1); __atomic_store_n(&pak1_ready, 1, __ATOMIC_RELEASE); }
#ifdef __SWITCH__
static Thread pak1_th; static void pak1_thread(void *a) { pak1_body(); }
static void pak1_start(void) { if (pak1_tried) return; pak1_tried = true; if (R_FAILED(threadCreate(&pak1_th, pak1_thread, NULL, NULL, 0x10000, 0x2C, 2))) { pak_open1(1); return; } pak1_async = true; if (R_FAILED(threadStart(&pak1_th))) { threadClose(&pak1_th); pak1_async = false; pak_open1(1); } }
#else
static void *pak1_thread(void *a) { pak1_body(); return NULL; }
static void pak1_start(void) { if (pak1_tried) return; pak1_tried = true; pthread_t t; pak1_async = true; if (pthread_create(&t, NULL, pak1_thread, NULL)) { pak1_async = false; pak_open1(1); } else pthread_detach(t); }
#endif
static void pak1_wait(void) { if (!pak1_tried) { pak1_tried = true; pak_open1(1); if (strstr(query, "startlog")) say("start: arcade.pak's index read for a lookup"); } if (pak1_async && !__atomic_load_n(&pak1_ready, __ATOMIC_ACQUIRE)) { double t = now_ms(); while (!__atomic_load_n(&pak1_ready, __ATOMIC_ACQUIRE)) {
#ifdef __SWITCH__
        svcSleepThread(100000);
#else
        usleep(100);
#endif
        } if (strstr(query, "startlog")) say("start: waited %.1f ms for arcade.pak's index", now_ms() - t); }
    if (!pak1_said) { pak1_said = true; if (paks[1].n) say("%s: %u files", pak_names[1], paks[1].n); } }
static void pak_open(void) { { const char *q = strstr(query, "&pakblock="); int kb = q ? atoi(q + 10) : 0; if (kb >= 16 && kb <= 1024 && !(kb & (kb - 1))) { PB = kb << 10; PBN = (6 << 20) / PB; if (PBN > 384) PBN = 384; } } struct statvfs vf; if (!statvfs(root, &vf)) say("free space: %.1f GB", (double)vf.f_bavail * vf.f_frsize / 1e9); pak_open1(0); if (paks[0].n) say("%s: %u files", pak_names[0], paks[0].n); if (strstr(query, "pakwait")) pak1_wait(); }
static PakFile *pak_find1(const char *s, int *pak) { bool arc = !strncasecmp(s, "arcade/", 7); uint64_t x = 0xcbf29ce484222325ull; for (; *s; s++) x = (x ^ (uint8_t)*s) * 0x100000001b3ull;
    for (int i = 0; i < 2; i++) { if (i == 1) { if (!arc) break; pak1_wait(); } uint32_t a = 0, b = paks[i].n; while (a < b) { uint32_t m = (a + b) / 2; if (paks[i].l[m].hash < x) a = m + 1; else b = m; } if (a < paks[i].n && paks[i].l[a].hash == x) { *pak = i; return &paks[i].l[a]; } } return NULL; }
static PakFile *pak_find(const char *s, int *pak) { PakFile *f = pak_find1(s, pak); if (f || !paks[0].n) return f; char l[768]; int i = 0; for (; s[i] && i < 767; i++) l[i] = s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]; l[i] = 0; return pak_find1(l, pak); }
// what the packs cost on the card, in workStats ("packs": reads, MB, ms spent in them). One read at a time: each costs ~2.3 ms
// on the card before its first byte and the card serves one at a time (overlapped from several files, the same loads took as long
// and each read longer); 256 KB blocks read 291 times / 81.8 MB in 1.41 s for a KI2 fight, 32 KB ones 802 / 49.1 MB in 2.27 s
static int pak_io_n; static double pak_io_ms, pak_io_b;
static size_t pak_fread(void *d, size_t len, FILE *f) { double t = real_ms(); size_t r = fread(d, 1, len, f); pak_io_ms += real_ms() - t; pak_io_b += r; pak_io_n++; return r; }
static size_t pak_read0(int pak, int64_t at, uint8_t *d, size_t len) { size_t got = 0; if (len >= PB) { fseeko(paks[pak].f, at, SEEK_SET); return pak_fread(d, len, paks[pak].f); }
    while (got < len) { int64_t o = (at + got) / PB * PB; int k = 0; for (int i = 0; i < PBN; i++) { if (pb[i].b && pb[i].pak == pak && pb[i].at == o) { k = i; goto have; } if (pb[i].used < pb[k].used) k = i; }
        if (!pb[k].b) pb[k].b = malloc(PB); fseeko(paks[pak].f, o, SEEK_SET); pb[k].len = (int)pak_fread(pb[k].b, PB, paks[pak].f); pb[k].pak = pak; pb[k].at = o;
        have: pb[k].used = ++pb_clock; int q = (int)(at + got - o), m = pb[k].len - q; if (m <= 0) break; if ((size_t)m > len - got) m = (int)(len - got); memcpy(d + got, pb[k].b + q, m); got += m; } return got; }
#ifdef __SWITCH__
static Mutex pak_m;
#define PAK_LOCK mutexLock(&pak_m)
#define PAK_UNLOCK mutexUnlock(&pak_m)
#else
static pthread_mutex_t pak_m = PTHREAD_MUTEX_INITIALIZER;
#define PAK_LOCK pthread_mutex_lock(&pak_m)
#define PAK_UNLOCK pthread_mutex_unlock(&pak_m)
#endif
static size_t pak_read(int pak, int64_t at, uint8_t *d, size_t len) { size_t got = 0;   // a big read in 2 MB pieces, so a read on the main thread never waits long behind one
    while (got < len) { size_t m = len - got; if (m > (2u << 20)) m = 2u << 20; PAK_LOCK; size_t r = pak_read0(pak, at + (int64_t)got, d + got, m); PAK_UNLOCK; got += r; if (r < m) break; } return got; }   // one file and block cache per pack: the decode workers read too
static JSValue js_read(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // read(name[, offset, length]) -> ArrayBuffer or null
    char p[768]; const char *s = JS_ToCString(c, v[0]); if (!s) return JS_EXCEPTION; int pak; PakFile *k = pak_find(s, &pak); full(p, sizeof p, s); JS_FreeCString(c, s);
    if (k) { int64_t off = 0, len = k->size; if (n > 1) JS_ToInt64(c, &off, v[1]); if (n > 2) JS_ToInt64(c, &len, v[2]); if (off > k->size) off = k->size; if (len > k->size - off) len = k->size - off; uint8_t *b = malloc(len + 1); size_t got = pak_read(pak, k->off + off, b, len); JSValue r = JS_NewArrayBufferCopy(c, b, got); free(b); return r; }
    struct stat st; if (stat(p, &st) || !S_ISREG(st.st_mode)) return JS_NULL;
    FILE *f = fopen(p, "rb"); if (!f) return JS_NULL;
    int64_t off = 0, len = st.st_size; if (n > 1) JS_ToInt64(c, &off, v[1]); if (n > 2) JS_ToInt64(c, &len, v[2]);
    if (off > st.st_size) off = st.st_size; if (len > st.st_size - off) len = st.st_size - off;
    setvbuf(f, NULL, _IONBF, 0); if (off) fseek(f, off, SEEK_SET);
    uint8_t *b = malloc(len + 1); size_t got = fread(b, 1, len, f); fclose(f);
    JSValue r = JS_NewArrayBufferCopy(c, b, got); free(b); return r;
}
// ---- the network (net.c): env.js WebSocket and fetch to other hosts ----
static void report(JSContext *c, const char *where);
static uint8_t *bytes_of(JSContext *c, JSValueConst v, size_t *len);
static JSValue js_ws_open(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // wsOpen(url, protocols) -> id, or -1 (not a ws:// / wss:// URL)
    const char *u = JS_ToCString(c, v[0]), *p = n > 1 && JS_IsString(v[1]) ? JS_ToCString(c, v[1]) : NULL; int id = u ? net_ws_open(u, p) : -1; if (u) JS_FreeCString(c, u); if (p) JS_FreeCString(c, p); return JS_NewInt32(c, id); }
static JSValue js_ws_send(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // wsSend(id, string | ArrayBuffer)
    int32_t id = 0; JS_ToInt32(c, &id, v[0]); if (JS_IsString(v[1])) { size_t l; const char *s = JS_ToCStringLen(c, &l, v[1]); if (s) { net_ws_send(id, s, l, true); JS_FreeCString(c, s); } return JS_UNDEFINED; }
    size_t l; uint8_t *b = bytes_of(c, v[1], &l); if (b) net_ws_send(id, b, l, false); return JS_UNDEFINED; }
static JSValue js_ws_close(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // wsClose(id, code, reason)
    int32_t id = 0, code = 1000; JS_ToInt32(c, &id, v[0]); if (n > 1 && !JS_IsUndefined(v[1])) JS_ToInt32(c, &code, v[1]); const char *r = n > 2 && JS_IsString(v[2]) ? JS_ToCString(c, v[2]) : NULL; net_ws_close(id, code, r ? r : ""); if (r) JS_FreeCString(c, r); return JS_UNDEFINED; }
static JSValue js_http(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // http(method, url, "Name: value\r\n" headers, body string | bytes | null, timeout ms) -> id, or -1
    const char *m = JS_ToCString(c, v[0]), *u = JS_ToCString(c, v[1]), *h = n > 2 && JS_IsString(v[2]) ? JS_ToCString(c, v[2]) : NULL; size_t bl = 0; const char *bs = NULL; uint8_t *bb = NULL;
    if (n > 3 && JS_IsString(v[3])) bs = JS_ToCStringLen(c, &bl, v[3]); else if (n > 3 && JS_IsObject(v[3])) bb = bytes_of(c, v[3], &bl); int32_t to = 0; if (n > 4) JS_ToInt32(c, &to, v[4]);
    int id = m && u ? net_http(m, u, h, bs ? (const void *)bs : bb, bl, to) : -1; if (bs) JS_FreeCString(c, bs); if (m) JS_FreeCString(c, m); if (u) JS_FreeCString(c, u); if (h) JS_FreeCString(c, h); return JS_NewInt32(c, id); }
static JSValue js_net_cancel(JSContext *c, JSValueConst t, int n, JSValueConst *v) { int32_t id = 0; JS_ToInt32(c, &id, v[0]); net_cancel(id); return JS_UNDEFINED; }
static JSValue js_net_poll(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // netPoll(fn): fn(id, kind, code, text | null, ArrayBuffer | null) for each event (net.h NET_*); a text message comes as text
    int k = 0; for (NetEvent *e = net_take(); e;) { NetEvent *nx_ = e->next; JSValue a[5] = {JS_NewInt32(c, e->id), JS_NewInt32(c, e->kind), JS_NewInt32(c, e->code), e->kind == NET_TEXT ? JS_NewStringLen(c, (const char *)e->data, e->len) : e->text ? JS_NewString(c, e->text) : JS_NULL, e->data && e->kind != NET_TEXT ? JS_NewArrayBufferCopy(c, e->data, e->len) : JS_NULL};
        JSValue r = JS_Call(c, v[0], JS_UNDEFINED, 5, a); if (JS_IsException(r)) report(c, "netPoll"); JS_FreeValue(c, r); for (int i = 0; i < 5; i++) JS_FreeValue(c, a[i]); net_free(e); e = nx_; k++; }
    return JS_NewInt32(c, k); }
static JSValue js_random(JSContext *c, JSValueConst t, int n, JSValueConst *v) { int32_t k = 0; JS_ToInt32(c, &k, v[0]); if (k < 0 || k > 65536) k = 0; uint8_t *b = malloc(k + 1); net_random(b, k); JSValue r = JS_NewArrayBufferCopy(c, b, k); free(b); return r; }   // random(n): n random bytes (crypto)
// fnv16(text, hash): versus.js fingerprint()'s FNV-1a over a text's UTF-16 code units, from hash (the build check hashes
// some 5 MB of the game's scripts: a script loop would hold a frame for seconds)
static JSValue js_fnv16(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    uint32_t h = 2166136261u; if (n > 1) { int32_t x; JS_ToInt32(c, &x, v[1]); h = (uint32_t)x; } size_t len; const char *s = JS_ToCStringLen(c, &len, v[0]); if (!s) return JS_EXCEPTION;
    const uint8_t *p = (const uint8_t *)s, *e = p + len;
    while (p < e) { uint32_t cp; if (*p < 0x80) cp = *p++; else if ((*p & 0xE0) == 0xC0 && p + 1 < e) { cp = (p[0] & 31) << 6 | (p[1] & 63); p += 2; } else if ((*p & 0xF0) == 0xE0 && p + 2 < e) { cp = (p[0] & 15) << 12 | (p[1] & 63) << 6 | (p[2] & 63); p += 3; } else if ((*p & 0xF8) == 0xF0 && p + 3 < e) { cp = (p[0] & 7) << 18 | (p[1] & 63) << 12 | (p[2] & 63) << 6 | (p[3] & 63); p += 4; } else cp = *p++;
        if (cp >= 0x10000) { cp -= 0x10000; h = (h ^ (0xD800 | cp >> 10)) * 16777619u; h = (h ^ (0xDC00 | (cp & 0x3FF))) * 16777619u; } else h = (h ^ cp) * 16777619u; }
    JS_FreeCString(c, s); return JS_NewInt32(c, (int32_t)h); }
// WebCrypto's ECDSA P-256 / SHA-256 for env.js (crypto.c): sha256(bytes), ecGenerate() -> private 32 || public 65,
// ecSign(private, bytes) -> r || s, ecVerify(public, bytes, signature), ecPublic(private) -> public; null when it fails
static JSValue js_sha256(JSContext *c, JSValueConst t, int n, JSValueConst *v) { size_t len; const uint8_t *p = bytes_of(c, v[0], &len); if (!p && len) return JS_EXCEPTION; uint8_t h[32]; kc_sha256(p ? p : (const uint8_t *)"", len, h); return JS_NewArrayBufferCopy(c, h, 32); }
static JSValue js_ec_generate(JSContext *c, JSValueConst t, int n, JSValueConst *v) { uint8_t k[97]; return kc_ec_generate(k, k + 32) ? JS_NewArrayBufferCopy(c, k, 97) : JS_NULL; }
static JSValue js_ec_sign(JSContext *c, JSValueConst t, int n, JSValueConst *v) { size_t kl, len; const uint8_t *k = bytes_of(c, v[0], &kl), *p = bytes_of(c, v[1], &len); uint8_t sig[64];
    if (!k || kl != 32) return JS_ThrowTypeError(c, "ecSign: a 32-byte private key"); return kc_ec_sign(k, p ? p : (const uint8_t *)"", len, sig) ? JS_NewArrayBufferCopy(c, sig, 64) : JS_NULL; }
static JSValue js_ec_verify(JSContext *c, JSValueConst t, int n, JSValueConst *v) { size_t kl, len, sl; const uint8_t *k = bytes_of(c, v[0], &kl), *p = bytes_of(c, v[1], &len), *s = bytes_of(c, v[2], &sl);
    return JS_NewBool(c, k && kl == 65 && s && sl == 64 && kc_ec_verify(k, p ? p : (const uint8_t *)"", len, s)); }
static JSValue js_ec_public(JSContext *c, JSValueConst t, int n, JSValueConst *v) { size_t kl; const uint8_t *k = bytes_of(c, v[0], &kl); uint8_t pub[65]; return k && kl == 32 && kc_ec_public(k, pub) ? JS_NewArrayBufferCopy(c, pub, 65) : JS_NULL; }
// fnvBytes(bytes, hash): the same FNV-1a over an array's bytes (rollback.js digest(): the world's state, twice a frame online)
static JSValue js_fnv_bytes(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    uint32_t h = 2166136261u; if (n > 1) { int32_t x; JS_ToInt32(c, &x, v[1]); h = (uint32_t)x; } size_t len; const uint8_t *p = bytes_of(c, v[0], &len); if (!p && len) return JS_EXCEPTION;
    for (size_t i = 0; i < len; i++) h = (h ^ p[i]) * 16777619u; return JS_NewInt32(c, (int32_t)h); }
// keyboard(header, text, max, guide, sub): the system's software keyboard (online name, an invite, a file in downloads, confirm's
// yes / no); null when cancelled. The sub text shows under the header. The header shows only with max 1..32 (the line layout), the guide (default: the header) only while the box is
// empty: the file prompts start empty, with their explanation as the guide. On the PC: KI_KBD's text (tests), else null
static JSValue js_keyboard(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
#ifdef __SWITCH__
    const char *h = JS_ToCString(c, v[0]), *s0 = n > 1 && JS_IsString(v[1]) ? JS_ToCString(c, v[1]) : NULL, *g = n > 3 && JS_IsString(v[3]) ? JS_ToCString(c, v[3]) : NULL, *sub = n > 4 && JS_IsString(v[4]) ? JS_ToCString(c, v[4]) : NULL; int32_t max = 300; if (n > 2) JS_ToInt32(c, &max, v[2]); if (max < 1 || max > 500) max = 300;
    SwkbdConfig k; static char out[2048]; out[0] = 0; bool ok = false;
    if (R_SUCCEEDED(swkbdCreate(&k, 0))) { swkbdConfigMakePresetDefault(&k); swkbdConfigSetType(&k, SwkbdType_Normal); swkbdConfigSetTextDrawType(&k, SwkbdTextDrawType_Line); swkbdConfigSetHeaderText(&k, h ? h : ""); swkbdConfigSetGuideText(&k, g ? g : h ? h : ""); if (sub) swkbdConfigSetSubText(&k, sub); swkbdConfigSetInitialText(&k, s0 ? s0 : ""); swkbdConfigSetStringLenMax(&k, (u32)max); swkbdConfigSetBlurBackground(&k, true);
        ok = R_SUCCEEDED(swkbdShow(&k, out, sizeof out)); swkbdClose(&k); }
    if (h) JS_FreeCString(c, h); if (s0) JS_FreeCString(c, s0); if (g) JS_FreeCString(c, g); if (sub) JS_FreeCString(c, sub); return ok ? JS_NewString(c, out) : JS_NULL;
#else
    const char *e = getenv("KI_KBD"); return e ? JS_NewString(c, e) : JS_NULL;
#endif
}
static JSValue js_size(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    char p[768]; const char *s = JS_ToCString(c, v[0]); int pak; PakFile *k = pak_find(s, &pak); full(p, sizeof p, s); JS_FreeCString(c, s); if (k) return JS_NewInt64(c, k->size);
    struct stat st; return JS_NewInt64(c, stat(p, &st) || !S_ISREG(st.st_mode) ? -1 : (int64_t)st.st_size);
}
static uint8_t *bytes_of(JSContext *c, JSValueConst v, size_t *len);
// a file for writing; folders on its path that are not there yet are made (downloads/ for exported replays)
static FILE *open_w(char *p) { FILE *f = fopen(p, "wb"); if (f) return f;
    for (char *q = strchr(p + 1, '/'); q; q = strchr(q + 1, '/')) { if (q > p && q[-1] == ':') continue; *q = 0; mkdir(p, 0777); *q = '/'; } return fopen(p, "wb"); }
static JSValue js_write(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    char p[768]; const char *s = JS_ToCString(c, v[0]); full(p, sizeof p, s); JS_FreeCString(c, s);
    size_t len; if (!JS_IsString(v[1])) { uint8_t *b = bytes_of(c, v[1], &len); FILE *f = b ? open_w(p) : NULL; if (f) { fwrite(b, 1, len, f); fclose(f); } return JS_NewBool(c, f != NULL); }
    const char *d = JS_ToCStringLen(c, &len, v[1]); FILE *f = open_w(p); if (f) { fwrite(d, 1, len, f); fclose(f); } JS_FreeCString(c, d);
    return JS_NewBool(c, f != NULL);
}
// list(folder): the files and folders in one of the game's folders, [{name, size, mtime (ms), dir}], or null when it is not there
static JSValue js_list(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    char p[768], q[1024]; const char *s = JS_ToCString(c, v[0]); full(p, sizeof p, s); JS_FreeCString(c, s); DIR *d = opendir(p); if (!d) return JS_NULL;
    JSValue a = JS_NewArray(c); uint32_t i = 0; struct dirent *e;
    while ((e = readdir(d))) { if (e->d_name[0] == '.') continue; struct stat st; snprintf(q, sizeof q, "%s/%s", p, e->d_name); if (stat(q, &st)) continue;
        JSValue o = JS_NewObject(c); JS_SetPropertyStr(c, o, "name", JS_NewString(c, e->d_name)); JS_SetPropertyStr(c, o, "size", JS_NewInt64(c, (int64_t)st.st_size));
        JS_SetPropertyStr(c, o, "mtime", JS_NewFloat64(c, (double)st.st_mtime * 1000)); JS_SetPropertyStr(c, o, "dir", JS_NewBool(c, S_ISDIR(st.st_mode))); JS_SetPropertyUint32(c, a, i++, o); }
    closedir(d); return a; }
// remove(path): deletes one file under the game folder (not a folder); true when it was there and is gone
static JSValue js_remove(JSContext *c, JSValueConst t, int n, JSValueConst *v) { char p[768]; const char *s = JS_ToCString(c, v[0]); if (!s) return JS_EXCEPTION; bool ok = s[0] && !strstr(s, ".."); full(p, sizeof p, s); JS_FreeCString(c, s);
    struct stat st; return JS_NewBool(c, ok && !stat(p, &st) && S_ISREG(st.st_mode) && !unlink(p)); }
static JSValue js_text(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // UTF-8 bytes -> string
    size_t len, off = 0, bpe; uint8_t *b = JS_GetTypedArrayType(v[0]) >= 0 ? NULL : JS_GetArrayBuffer(c, &len, v[0]);
    if (!b) { JS_FreeValue(c, JS_GetException(c)); JSValue a = JS_GetTypedArrayBuffer(c, v[0], &off, &len, &bpe); if (JS_IsException(a)) return a; size_t l; b = JS_GetArrayBuffer(c, &l, a) + off; JS_FreeValue(c, a); }
    return JS_NewStringLen(c, (char *)b, len);
}
static JSValue js_bytes(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    size_t len; const char *s = JS_ToCStringLen(c, &len, v[0]); JSValue r = JS_NewArrayBufferCopy(c, (const uint8_t *)s, len); JS_FreeCString(c, s); return r; }
static long ext_bytes;   // file data and the like the host gave the script as ArrayBuffers, still held (nx.memParts)
static void *plain_free(JSRuntime *r, void *o, void *p, size_t n) { if (p) ext_bytes -= (long)malloc_usable_size(p); if (n) { void *q = realloc(p, n); if (q) ext_bytes += (long)malloc_usable_size(q); return q; } free(p); return NULL; }
static void *ext_(void *d) { if (d) ext_bytes += (long)malloc_usable_size(d); return d; }
// unpacks raw deflate (window -15) or gzip (31) data into exactly `size` bytes (gzip: grows if the trailer's size was short)
static uint8_t *unzip(const uint8_t *src, size_t len, int window, size_t *size) {
    z_stream z = {0}; if (inflateInit2(&z, window) != Z_OK) return NULL; size_t cap = *size ? *size : len * 4 + 64; uint8_t *d = malloc(cap + 1); int r = Z_OK;
    z.next_in = (Bytef *)src; z.avail_in = (uInt)len;
    while (d) { z.next_out = d + z.total_out; z.avail_out = (uInt)(cap - z.total_out); r = inflate(&z, Z_NO_FLUSH); if (r == Z_STREAM_END || (r != Z_OK && r != Z_BUF_ERROR)) break;
        if (z.avail_out) break; if (window < 0) break; uint8_t *e = realloc(d, (cap *= 2) + 1); if (!e) { free(d); d = NULL; } else d = e; }
    size_t got = z.total_out; inflateEnd(&z); if (!d || r != Z_STREAM_END || (window < 0 && got != *size)) { free(d); return NULL; } *size = got; return d; }
static JSValue js_gunzip(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    size_t len; uint8_t *b = JS_GetArrayBuffer(c, &len, v[0]); if (!b) return JS_EXCEPTION;
    if (len < 18 || b[0] != 0x1f || b[1] != 0x8b) return JS_ThrowTypeError(c, "not gzip");
    size_t size = b[len - 4] | b[len - 3] << 8 | b[len - 2] << 16 | (uint32_t)b[len - 1] << 24; uint8_t *d = unzip(b, len, 31, &size);
    if (!d) return JS_ThrowTypeError(c, "bad gzip"); return JS_NewArrayBuffer(c, ext_(d), size, 0, plain_free, NULL, false); }
static JSValue js_inflate(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // inflate(buffer, offset, bytes, bytes unpacked) -> ArrayBuffer
    size_t len; uint8_t *b = JS_GetArrayBuffer(c, &len, v[0]); int64_t off, z, u; if (!b) return JS_EXCEPTION; JS_ToInt64(c, &off, v[1]); JS_ToInt64(c, &z, v[2]); JS_ToInt64(c, &u, v[3]); if (off < 0 || z < 0 || u < 0 || off + z > (int64_t)len) return JS_ThrowRangeError(c, "inflate");
    size_t size = u; uint8_t *d = unzip(b + off, z, -15, &size); if (!d) return JS_ThrowTypeError(c, "bad deflate data"); return JS_NewArrayBuffer(c, ext_(d), u, 0, plain_free, NULL, false); }

// ---- images: Bitmap {width, height, close(), pixels()}, RGBA with alpha multiplied in ----
typedef struct { int w, h; uint8_t *px; int busy; bool closing; } Bitmap;   // busy: picture jobs reading px (close() then waits for them)
static JSClassID bitmap_id;
static long bitmap_bytes;
static void bitmap_drop(Bitmap *b) { if (b->px) { bitmap_bytes -= 4L * b->w * b->h; free(b->px); b->px = NULL; } }
static void bitmap_final(JSRuntime *rt, JSValueConst v) { Bitmap *b = JS_GetOpaque(v, bitmap_id); if (b) { bitmap_drop(b); free(b); } }
static const JSClassDef bitmap_class = {"ImageBitmap", .finalizer = bitmap_final};
static JSValue bitmap_new(JSContext *c, int w, int h, uint8_t *px) {
    Bitmap *b = calloc(1, sizeof *b); b->w = w; b->h = h; b->px = px; bitmap_bytes += 4L * w * h;
    JSValue o = JS_NewObjectClass(c, bitmap_id); JS_SetOpaque(o, b);
    JS_SetPropertyStr(c, o, "width", JS_NewInt32(c, w)); JS_SetPropertyStr(c, o, "height", JS_NewInt32(c, h)); return o;
}
static JSValue js_bitmap_close(JSContext *c, JSValueConst t, int n, JSValueConst *v) { Bitmap *b = JS_GetOpaque(t, bitmap_id); if (b) { if (b->busy) b->closing = true; else bitmap_drop(b); } return JS_UNDEFINED; }
static JSValue js_bitmap_pixels(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    Bitmap *b = JS_GetOpaque(t, bitmap_id); return b && b->px ? JS_NewArrayBufferCopy(c, b->px, 4L * b->w * b->h) : JS_NULL; }
static void premultiply(uint8_t *d, const uint8_t *s, size_t px) {   // opaque runs copied whole (or left, in place)
    for (size_t i = 0; i < px; ) { size_t j = i; while (j < px && s[j * 4 + 3] == 255) j++;
        if (j > i) { if (d != s) memcpy(d + i * 4, s + i * 4, (j - i) * 4); i = j; continue; }
        const uint8_t *q = s + i * 4; uint8_t *o = d + i * 4; unsigned a = q[3]; if (!a) memset(o, 0, 4);
        else { for (int k = 0; k < 3; k++) { unsigned x = q[k] * a + 128; o[k] = (x + (x >> 8)) >> 8; } o[3] = a; } i++; }
}
static bool opaque_(const uint8_t *s, size_t px) { for (size_t i = 0; i < px; i++) if (s[i * 4 + 3] != 255) return false; return true; }
static uint8_t *bytes_of(JSContext *c, JSValueConst v, size_t *len) {   // ArrayBuffer or typed array
    // asked the right way round: the wrong getter raises an error, and its back-trace cost some 20 us on the Switch, per array and call
    uint8_t *b; *len = 0; if (JS_GetTypedArrayType(v) < 0) { if (!JS_IsArrayBuffer(v)) return NULL; b = JS_GetArrayBuffer(c, len, v); if (!b) JS_FreeValue(c, JS_GetException(c)); return b; }
    size_t off, bpe, all; JSValue a = JS_GetTypedArrayBuffer(c, v, &off, len, &bpe); if (JS_IsException(a)) { JS_FreeValue(c, JS_GetException(c)); return NULL; }
    b = JS_GetArrayBuffer(c, &all, a); JS_FreeValue(c, a); return b ? b + off : NULL;
}
static JSValue js_bitmap(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // bitmap(w, h, rgba, premultiply)
    int w, h; JS_ToInt32(c, &w, v[0]); JS_ToInt32(c, &h, v[1]); size_t len; uint8_t *s = bytes_of(c, v[2], &len);
    if (!s || len < 4L * w * h) return JS_ThrowTypeError(c, "bitmap data"); uint8_t *d = malloc(4L * w * h);
    if (JS_ToBool(c, v[3])) premultiply(d, s, (size_t)w * h); else memcpy(d, s, 4L * w * h); return bitmap_new(c, w, h, d);
}
// ---- sounds (audio.c) ----
static JSClassID sound_id; static void sound_free(JSRuntime *rt, JSValue v) { Sound *s = JS_GetOpaque(v, sound_id); if (s) sound_unref(s); }
static JSClassDef sound_class = {"Sound", .finalizer = sound_free};
static JSValue sound_new(JSContext *c, Sound *s) { JSValue o = JS_NewObjectClass(c, sound_id); JS_SetOpaque(o, s); JS_SetPropertyStr(c, o, "length", JS_NewInt32(c, s->len)); JS_SetPropertyStr(c, o, "rate", JS_NewInt32(c, s->rate)); JS_SetPropertyStr(c, o, "channels", JS_NewInt32(c, s->ch)); return o; }
// decode queue
typedef struct Job { struct Job *next; int id, kind, w, h; double ratio; Sound *snd, *from; size_t len; uint8_t *in, *out; JSValue hold; } Job;   // hold: kind 7's source, kept from the main thread
// kind 7 (nx.pictureAsync): js_picture's smooth path and js_tone's colour filters for one picture, on a worker
typedef struct { Bitmap *bm; int sw, sh, nx, ny, tones; bool has_q; Shape q; double X, Y, w, h; float m[]; } PicJob;
static void picture_smooth(uint8_t *d, int W, int H, const uint8_t *s, int sw, int sh, double X, double Y, double w, double h, int nx, int ny, const Shape *q); static void tone_px(uint8_t *d, size_t l, const float *m);
static Job *todo, **todo_end = &todo, *done_; static int workers = 3, working;
#ifdef __SWITCH__
static Mutex lock_; static CondVar cv; static Thread th[3];
#define LOCK mutexLock(&lock_)
#define UNLOCK mutexUnlock(&lock_)
#define WAIT condvarWait(&cv, &lock_)
#define WAKE condvarWakeOne(&cv)
#else
static pthread_mutex_t lock_ = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t cv = PTHREAD_COND_INITIALIZER; static pthread_t th[3];
#define LOCK pthread_mutex_lock(&lock_)
#define UNLOCK pthread_mutex_unlock(&lock_)
#define WAIT pthread_cond_wait(&cv, &lock_)
#define WAKE pthread_cond_signal(&cv)
#endif
// WebP pictures (RIFF....WEBP: the Rift Sanctuary's textures, the announcer's picture, a player's own): libwebp's simple decoder
// (BSD licence), its two functions declared here as the library has had them since 0.x (the PC links the system's copy)
int WebPGetInfo(const uint8_t *data, size_t size, int *w, int *h); uint8_t *WebPDecodeRGBAInto(const uint8_t *data, size_t size, uint8_t *out, size_t out_size, int stride);
static uint8_t *webp(const uint8_t *b, size_t n, int *w, int *h) { if (n < 16 || memcmp(b, "RIFF", 4) || memcmp(b + 8, "WEBP", 4) || !WebPGetInfo(b, n, w, h) || *w <= 0 || *h <= 0) return NULL;
    size_t sz = (size_t)*w * *h * 4; uint8_t *p = malloc(sz); if (p && !WebPDecodeRGBAInto(b, n, p, sz, *w * 4)) { free(p); p = NULL; } return p; }
static void decode(Job *j) { int k;
    if (j->kind == 1) { Sound *s = calloc(1, sizeof *s); s->refs = 1; if (sound_decode(s, j->in, j->len)) { j->snd = s; sound_count(s); } else free(s); free(j->in); j->in = NULL; return; }
    if (j->kind == 3) { FILE *f = fopen((char *)j->in, "rb"); free(j->in); j->in = NULL; j->out = NULL; size_t want = j->len; j->len = 0; if (!f) return; setvbuf(f, NULL, _IONBF, 0);
        if (want == SIZE_MAX) { if (fseeko(f, 0, SEEK_END)) { fclose(f); return; } int64_t e = ftello(f); if (e < 0) { fclose(f); return; } e -= (int64_t)j->ratio; want = e > 0 ? (size_t)e : 0; rewind(f); }   // a whole file: its size found here
        if (j->ratio > 0 && fseeko(f, (int64_t)j->ratio, SEEK_SET)) { fclose(f); return; } uint8_t *d = malloc(want + 1); if (d) { j->len = fread(d, 1, want, f); j->out = d; } fclose(f); return; }
    if (j->kind == 6) { char *path = (char *)j->out; j->out = NULL; size_t n = j->len; j->len = 0; char tmp[800]; snprintf(tmp, sizeof tmp, "%s.new", path); FILE *f = fopen(tmp, "wb"); z_stream z = {0};
        if (f && deflateInit2(&z, 1, Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY) == Z_OK) { uint8_t *o = malloc(1 << 20); int r = Z_OK; z.next_in = j->in; z.avail_in = (uInt)n; bool ok = o != NULL;
            while (ok) { z.next_out = o; z.avail_out = 1 << 20; r = deflate(&z, Z_FINISH); size_t m = (1 << 20) - z.avail_out; if (m && fwrite(o, 1, m, f) != m) ok = false; if (r == Z_STREAM_END || (r != Z_OK && r != Z_BUF_ERROR)) break; }
            deflateEnd(&z); free(o); ok = ok && r == Z_STREAM_END; ok = !fclose(f) && ok; f = NULL; if (ok) { remove(path); ok = !rename(tmp, path); } if (!ok) remove(tmp); j->len = ok; } else if (f) { fclose(f); remove(tmp); }
        free(j->in); j->in = NULL; free(path); return; }
    if (j->kind == 4) { uint8_t *d = malloc(j->len + 1); j->out = d; if (d) j->len = pak_read(j->w, (int64_t)j->ratio, d, j->len); else j->len = 0; return; }
    if (j->kind == 5 && j->ratio > 0) { size_t size = (size_t)j->ratio; j->out = unzip(j->in, j->len, -15, &size); j->len = j->out ? (size_t)j->ratio : 0; free(j->in); j->in = NULL; return; }   // inflateAsync: raw deflate, its size known
    if (j->kind == 5) { const uint8_t *b = j->in; size_t len = j->len, size = b[len - 4] | b[len - 3] << 8 | b[len - 2] << 16 | (uint32_t)b[len - 1] << 24; j->out = unzip(b, len, 31, &size); j->len = j->out ? size : 0; free(j->in); j->in = NULL; return; }
    if (j->kind == 7) { PicJob *p = (PicJob *)j->in; size_t n = (size_t)j->w * j->h * 4; uint8_t *d = calloc(n, 1); if (d) { picture_smooth(d, j->w, j->h, p->bm->px, p->sw, p->sh, p->X, p->Y, p->w, p->h, p->nx, p->ny, p->has_q ? &p->q : NULL); for (int i = 0; i < p->tones; i++) tone_px(d, n, p->m + 12 * i); } j->out = d; j->len = d ? n : 0; return; }   // j->in stays: decoded() lets the source go
    if (j->kind == 2) { j->snd = calloc(1, sizeof *j->snd); j->snd->refs = 1; sound_pitch(j->snd, j->from, j->ratio); sound_count(j->snd); sound_unref(j->from); return; }
    uint8_t *p = webp(j->in, j->len, &j->w, &j->h); if (!p) p = stbi_load_from_memory(j->in, (int)j->len, &j->w, &j->h, &k, 4); free(j->in); j->in = NULL; if (p) premultiply(p, p, (size_t)j->w * j->h); j->out = p; }
static double wk_ms[8], wk_wait[8]; static int wk_n[8]; static double wk_in[8];   // worker time per job kind (nx.workStats)
// sounds (decode, pitch) go in a lane of their own that the workers take first: a fighter's 280 short sounds no longer queue behind
// the stage's big pictures (the Museum's: the fight's audio waited 3 s). ?nofastsnd: one lane
static Job *fast_, **fast_end_ = &fast_;
static void work(void) { for (;;) { LOCK; while (!todo && !fast_) WAIT; Job *j; if (fast_) { j = fast_; fast_ = j->next; if (!fast_) fast_end_ = &fast_; } else { j = todo; todo = j->next; if (!todo) todo_end = &todo; } UNLOCK; if (j->id < 0) return; LOCK; working++; UNLOCK; int kd = j->kind & 7; double in = j->len == SIZE_MAX ? 0 : (double)j->len, t0 = now_ms();   /* SIZE_MAX: a whole file, size not known yet */ decode(j); double dt = now_ms() - t0; LOCK; wk_ms[kd] += dt; wk_n[kd]++; wk_in[kd] += in; working--; j->next = done_; done_ = j; UNLOCK; } }
static JSValue js_work_stats(JSContext *c, JSValueConst t, int n, JSValueConst *v) { char b[400]; int o = 0; LOCK; for (int k = 0; k < 8; k++) if (wk_n[k]) o += snprintf(b + o, sizeof b - o, "%skind %d: %d jobs %.0f ms %.1f MB in", o ? ", " : "", k, wk_n[k], wk_ms[k], wk_in[k] / 1048576), wk_n[k] = 0, wk_ms[k] = wk_in[k] = 0; UNLOCK; PAK_LOCK; if (pak_io_n) o += snprintf(b + o, sizeof b - o, "%spacks: %d reads %.1f MB in %.0f ms", o ? ", " : "", pak_io_n, pak_io_b / 1048576, pak_io_ms); pak_io_n = 0; pak_io_ms = pak_io_b = 0; PAK_UNLOCK; b[o] = 0; return JS_NewString(c, b); }
#ifdef __SWITCH__
static void worker(void *a) { work(); }
#else
static void *worker(void *a) { work(); return NULL; }
#endif
static void push(Job *j) { static int lanes = -1; if (lanes < 0) lanes = !strstr(query, "nofastsnd"); j->next = NULL; LOCK; if (lanes && j->id >= 0 && (j->kind == 1 || j->kind == 2)) { *fast_end_ = j; fast_end_ = &j->next; } else { *todo_end = j; todo_end = &j->next; } UNLOCK; WAKE; }
static JSValue js_read_async(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // readAsync(id, name[, offset, length]): read on a decode worker; decoded() hands back an ArrayBuffer or null. false: not there
    const char *s = JS_ToCString(c, v[1]); if (!s) return JS_EXCEPTION; int pak; PakFile *k = pak_find(s, &pak); char p[768]; full(p, sizeof p, s); JS_FreeCString(c, s); struct stat st; int64_t size;
    // a loose file: no stat here (milliseconds on the Switch's SD card, 13 in one frame of the main menu's music): the worker
    // finds a whole file's size, and its read stops at the end of a piece's; not there: null
    if (!k) { int64_t off = 0, len = -1; if (n > 2 && !JS_IsUndefined(v[2])) JS_ToInt64(c, &off, v[2]); if (n > 3 && !JS_IsUndefined(v[3])) JS_ToInt64(c, &len, v[3]); if (off < 0) off = 0;
        Job *j = calloc(1, sizeof *j); JS_ToInt32(c, &j->id, v[0]); j->len = len < 0 ? SIZE_MAX : (size_t)len; j->ratio = (double)off; j->kind = 3; j->in = (uint8_t *)strdup(p); push(j); return JS_TRUE; }
    (void)st; size = k->size;
    int64_t off = 0, len = size; if (n > 2) JS_ToInt64(c, &off, v[2]); if (n > 3 && !JS_IsUndefined(v[3])) JS_ToInt64(c, &len, v[3]); if (off < 0) off = 0; if (off > size) off = size; if (len < 0 || len > size - off) len = size - off;
    Job *j = calloc(1, sizeof *j); JS_ToInt32(c, &j->id, v[0]); j->len = (size_t)len; if (k) { j->kind = 4; j->w = pak; j->ratio = (double)(k->off + off); } else { j->kind = 3; j->ratio = (double)off; j->in = (uint8_t *)strdup(p); } push(j); return JS_TRUE; }
static JSValue js_save_gz(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // saveGz(id, name, buffer): gzip (level 1) and write on a decode worker, by way of name.new; decoded() hands back true or false
    size_t len; uint8_t *b = bytes_of(c, v[2], &len); const char *s = JS_ToCString(c, v[1]); if (!b || !s) { if (s) JS_FreeCString(c, s); return JS_FALSE; } char p[768]; full(p, sizeof p, s); JS_FreeCString(c, s);
    Job *j = calloc(1, sizeof *j); JS_ToInt32(c, &j->id, v[0]); j->kind = 6; j->in = malloc(len ? len : 1); memcpy(j->in, b, len); j->len = len; j->out = (uint8_t *)strdup(p); push(j); return JS_TRUE; }
static JSValue js_ki1_rows(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // ki1Rows(bytes, row offset, rows, shadow limit, strict): KI1 sprite rows as the ports parse them (boot.js ki1Rows_): [segments, additiveSegments, shadowHeight], or null where the game's loop must run
    size_t L; uint8_t *b = bytes_of(c, v[0], &L); int64_t p = 0; int32_t h = 0; double lim = 0; if (!b) return JS_NULL; JS_ToInt64(c, &p, v[1]); JS_ToInt32(c, &h, v[2]); JS_ToFloat64(c, &lim, v[3]); bool strict = JS_ToBool(c, v[4]); if (h < 0) h = 0;
    int64_t row = p, l = (int64_t)L; int sh = 0;   // checked first, so nothing is made when it falls back
    for (int y = 0; y < h; y++) { if (row < 0 || row >= l) return JS_NULL; if (row + 1 < lim) sh = y + 1; int64_t end = row + b[row]; if (end <= row && strict) return JS_NULL;
        for (int64_t q = row + 1; q < end;) { if (q + 2 >= l) return JS_NULL; int m = b[q + 2]; q += 3; if (q + m > l) return JS_NULL; q += m; } row = end; }
    row = p; for (int y = 0; y < h; y++) { if (row >= l) return JS_NULL; int64_t end = row + b[row]; if (end > l) return JS_NULL; row = end; }
    static JSValue col[2048], runs[512]; JSAtom at[3] = {JS_NewAtom(c, "flags"), JS_NewAtom(c, "skip"), JS_NewAtom(c, "colours")}; JSValue *rows = malloc(sizeof(JSValue) * (h ? h : 1)), out[3];
    row = p; for (int y = 0; y < h; y++) { int64_t end = row + b[row]; int k = 0;
        for (int64_t q = row + 1; q < end;) { int fl = b[q], sk = b[q + 1], m = b[q + 2]; q += 3; for (int i = 0; i < m; i++) col[i] = JS_NewInt32(c, b[q + i] >> 1); JSValue f[3] = {JS_NewInt32(c, fl), JS_NewInt32(c, sk), JS_NewArrayFrom(c, m, col)}; runs[k++] = JS_NewObjectFrom(c, 3, at, f); q += m; }
        rows[y] = JS_NewArrayFrom(c, k, runs); row = end; }
    out[0] = JS_NewArrayFrom(c, h, rows);
    row = p; for (int y = 0; y < h; y++) { int64_t end = row + b[row], q = row + 1; int k = 0;
        while (q < end) { int sk = b[q++], m = 0; while (q < end) { int code = b[q++]; if (!code) break; for (int i = 0; i < (code & 7) + 1; i++) col[m++] = JS_NewInt32(c, code >> 3); } JSValue f[2] = {JS_NewInt32(c, sk), JS_NewArrayFrom(c, m, col)}; runs[k++] = JS_NewObjectFrom(c, 2, at + 1, f); }
        rows[y] = JS_NewArrayFrom(c, k, runs); row = end; }
    out[1] = JS_NewArrayFrom(c, h, rows); out[2] = JS_NewInt32(c, sh); free(rows); for (int i = 0; i < 3; i++) JS_FreeAtom(c, at[i]); return JS_NewArrayFrom(c, 3, out); }
static JSValue js_gunzip_async(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // gunzipAsync(id, buffer): gunzip on a decode worker -> decoded(): ArrayBuffer or null. false: not gzip
    size_t len; uint8_t *b = bytes_of(c, v[1], &len); if (!b || len < 18 || b[0] != 0x1f || b[1] != 0x8b) return JS_FALSE;
    Job *j = calloc(1, sizeof *j); JS_ToInt32(c, &j->id, v[0]); j->kind = 5; j->in = malloc(len); memcpy(j->in, b, len); j->len = len; push(j); return JS_TRUE; }
// inflateAsync(id, buffer, offset, bytes, bytes unpacked): inflate() on a decode worker (the Ship's sky: 104 MB out of 6 parts, ~0.4 s
// of one frame on the PC in place); decoded() hands back the ArrayBuffer, or null if the data is bad. false: not sent (then in place)
static JSValue js_inflate_async(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    size_t len; uint8_t *b = JS_GetArrayBuffer(c, &len, v[1]); int64_t off = 0, z = 0, u = 0; if (!b) { JS_FreeValue(c, JS_GetException(c)); return JS_FALSE; } JS_ToInt64(c, &off, v[2]); JS_ToInt64(c, &z, v[3]); JS_ToInt64(c, &u, v[4]);
    if (off < 0 || z <= 0 || u <= 0 || off + z > (int64_t)len) return JS_FALSE; Job *j = calloc(1, sizeof *j); JS_ToInt32(c, &j->id, v[0]); j->kind = 5; j->ratio = (double)u; j->in = malloc((size_t)z); memcpy(j->in, b + off, (size_t)z); j->len = (size_t)z; push(j); return JS_TRUE; }
static JSValue js_decode(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // decode(id, bytes): finished(…) later
    size_t len; uint8_t *b = bytes_of(c, v[1], &len); if (!b) return JS_ThrowTypeError(c, "image bytes");
    Job *j = calloc(1, sizeof *j); JS_ToInt32(c, &j->id, v[0]); j->in = malloc(len); memcpy(j->in, b, len); j->len = len; push(j); return JS_UNDEFINED; }
static JSValue js_decoded(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // decoded(fn): fn(id, Bitmap | null) for each finished one
    LOCK; Job *l = done_; done_ = NULL; UNLOCK; int k = 0;
    while (l) { Job *j = l; l = j->next; JSValue a[2] = {JS_NewInt32(c, j->id), j->kind == 6 ? JS_NewBool(c, j->len != 0) : j->kind >= 3 ? (j->out ? JS_NewArrayBuffer(c, ext_(j->out), j->len, 0, plain_free, NULL, false) : JS_NULL) : j->snd ? sound_new(c, j->snd) : j->out ? bitmap_new(c, j->w, j->h, j->out) : JS_NULL};
        JSValue r = JS_Call(c, v[0], JS_UNDEFINED, 2, a); JS_FreeValue(c, a[1]); if (JS_IsException(r)) JS_FreeValue(c, JS_GetException(c)); else JS_FreeValue(c, r);
        if (j->kind == 7) { Bitmap *b = ((PicJob *)j->in)->bm; if (!--b->busy && b->closing) bitmap_drop(b); free(j->in); JS_FreeValue(c, j->hold); } free(j); k++; }
    return JS_NewInt32(c, k); }

static JSValue js_sound_decode(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // soundDecode(id, bytes)
    size_t len; uint8_t *b = bytes_of(c, v[1], &len); if (!b) return JS_ThrowTypeError(c, "sound bytes"); Job *j = calloc(1, sizeof *j); j->kind = 1; JS_ToInt32(c, &j->id, v[0]); j->in = malloc(len); memcpy(j->in, b, len); j->len = len; push(j); return JS_UNDEFINED; }
static JSValue js_sound_pitch(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // soundPitch(id, sound, ratio)
    Sound *s = JS_GetOpaque(v[1], sound_id); if (!s) return JS_ThrowTypeError(c, "sound"); Job *j = calloc(1, sizeof *j); j->kind = 2; JS_ToInt32(c, &j->id, v[0]); JS_ToFloat64(c, &j->ratio, v[2]); sound_ref(s); j->from = s; push(j); return JS_UNDEFINED; }
static JSValue js_sound_peek(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // soundPeek(sound, channel, Float32Array): samples spread evenly over the sound
    Sound *s = JS_GetOpaque(v[0], sound_id); int ch; JS_ToInt32(c, &ch, v[1]); size_t len; float *o = (float *)bytes_of(c, v[2], &len); if (!s || !o) return JS_UNDEFINED; len /= 4; if (ch >= s->ch) ch = s->ch - 1; for (size_t i = 0; i < len; i++) o[i] = s->pcm[(size_t)((double)i * s->len / len) * s->ch + ch] / 32768.f; return JS_UNDEFINED; }
static JSValue js_play(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // play(sound, when, offset, loop, from, to, rate, left, right) -> voice
    Sound *s = JS_GetOpaque(v[0], sound_id); double f[9] = {0}; for (int i = 1; i < 9; i++) if (i != 3) JS_ToFloat64(c, &f[i], v[i]); return s ? JS_NewInt32(c, voice_play(s, f[1], f[2], JS_ToBool(c, v[3]), f[4], f[5], f[6], f[7], f[8])) : JS_NewInt32(c, 0); }
static JSValue js_gain(JSContext *c, JSValueConst t, int n, JSValueConst *v) { int id; double l, r; JS_ToInt32(c, &id, v[0]); JS_ToFloat64(c, &l, v[1]); JS_ToFloat64(c, &r, v[2]); voice_gain(id, l, r); return JS_UNDEFINED; }
static JSValue js_stop(JSContext *c, JSValueConst t, int n, JSValueConst *v) { int id; JS_ToInt32(c, &id, v[0]); voice_stop(id); return JS_UNDEFINED; }
static JSValue js_ended(JSContext *c, JSValueConst t, int n, JSValueConst *v) { int id[512], k = audio_ended(id, 512); if (!k) return JS_NULL; JSValue a = JS_NewArray(c); for (int i = 0; i < k; i++) JS_SetPropertyUint32(c, a, i, JS_NewInt32(c, id[i])); return a; }
static JSValue js_atime(JSContext *c, JSValueConst t, int n, JSValueConst *v) { return JS_NewFloat64(c, audio_time()); }
static JSValue js_voices(JSContext *c, JSValueConst t, int n, JSValueConst *v) { return JS_NewInt32(c, audio_voices()); }   // sounding voices, for checks

// ---- text ----
static struct { stbtt_fontinfo f; uint8_t *data; } fonts[8]; static int font_n;
static JSValue js_font(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // font(bytes) -> number, -1 if it is none
    size_t len; uint8_t *b = bytes_of(c, v[0], &len); if (!b || font_n == 8) return JS_NewInt32(c, -1); uint8_t *d = malloc(len); memcpy(d, b, len); if (!stbtt_InitFont(&fonts[font_n].f, d, stbtt_GetFontOffsetForIndex(d, 0))) { free(d); return JS_NewInt32(c, -1); } fonts[font_n].data = d; return JS_NewInt32(c, font_n++); }
static unsigned utf8(const char **p) { const uint8_t *s = (const uint8_t *)*p; unsigned a = *s++; int k = a >= 0xF0 ? 3 : a >= 0xE0 ? 2 : a >= 0xC0 ? 1 : 0; if (k) a &= 0x3F >> k; while (k-- && (*s & 0xC0) == 0x80) a = a << 6 | (*s++ & 63); *p = (const char *)s; return a; }
// a character the font lacks comes from native/symbols.ttf (DejaVu Sans Bold: arrows, triangles)
static stbtt_fontinfo *symbols(void) { static stbtt_fontinfo f; static int state; if (!state) { state = 1; char p[300]; full(p, sizeof p, "native/symbols.ttf"); FILE *h = fopen(p, "rb"); if (h) { fseek(h, 0, SEEK_END); long n = ftell(h); rewind(h); uint8_t *d = malloc(n); if (d && fread(d, 1, n, h) == (size_t)n && stbtt_InitFont(&f, d, 0)) state = 2; fclose(h); } } return state == 2 ? &f : NULL; }
static int glyph(stbtt_fontinfo **f, float *k, float px, unsigned ch) { int g = stbtt_FindGlyphIndex(*f, ch); if (g || ch < 0x80) return g; stbtt_fontinfo *o = symbols(); int q = o ? stbtt_FindGlyphIndex(o, ch) : 0; if (!q) return 0; *f = o; *k = stbtt_ScaleForMappingEmToPixels(o, px); return q; }
static JSValue js_text_shape(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // glyphs(font, px, text, spacing, stroke radius, measure only) -> {x, y, w, h, advance, alpha}; x, y from the pen start on the baseline
    int id; double px, sp, rad; JS_ToInt32(c, &id, v[0]); JS_ToFloat64(c, &px, v[1]); JS_ToFloat64(c, &sp, v[3]); JS_ToFloat64(c, &rad, v[4]); if (id < 0 || id >= font_n) return JS_NULL; stbtt_fontinfo *f0 = &fonts[id].f, *f, *was = NULL; float k0 = stbtt_ScaleForMappingEmToPixels(f0, px), k, pen = 0;
    const char *s = JS_ToCString(c, v[2]); int x0 = 1 << 20, y0 = x0, x1 = -x0, y1 = -x0, prev = 0; for (int pass = 0; pass < 1; pass++) for (const char *p = s; *p;) { f = f0; k = k0; int g = glyph(&f, &k, px, utf8(&p)), a, b, e, d, adv, lsb; if (prev && was == f) pen += k * stbtt_GetGlyphKernAdvance(f, prev, g); stbtt_GetGlyphBitmapBoxSubpixel(f, g, k, k, pen - floorf(pen), 0, &a, &b, &e, &d); int o = (int)floorf(pen); if (e > a) { if (o + a < x0) x0 = o + a; if (b < y0) y0 = b; if (o + e > x1) x1 = o + e; if (d > y1) y1 = d; } stbtt_GetGlyphHMetrics(f, g, &adv, &lsb); pen += adv * k + sp; prev = g; was = f; }
    if (x1 < x0) x0 = x1 = y0 = y1 = 0; int r = (int)ceil(rad), w = x1 - x0 + 2 * r, h = y1 - y0 + 2 * r; JSValue o = JS_NewObject(c); JS_SetPropertyStr(c, o, "x", JS_NewInt32(c, x0 - r)); JS_SetPropertyStr(c, o, "y", JS_NewInt32(c, y0 - r)); JS_SetPropertyStr(c, o, "w", JS_NewInt32(c, w)); JS_SetPropertyStr(c, o, "h", JS_NewInt32(c, h)); JS_SetPropertyStr(c, o, "advance", JS_NewFloat64(c, pen));
    if (!JS_ToBool(c, v[5]) && w > 0 && h > 0) { uint8_t *m = calloc(w, h); pen = 0; prev = 0;
        for (const char *p = s; *p;) { f = f0; k = k0; int g = glyph(&f, &k, px, utf8(&p)), gw, gh, gx, gy, adv, lsb; if (prev && was == f) pen += k * stbtt_GetGlyphKernAdvance(f, prev, g); int o2 = (int)floorf(pen); uint8_t *b = stbtt_GetGlyphBitmapSubpixel(f, k, k, pen - o2, 0, g, &gw, &gh, &gx, &gy);
            if (b) { for (int y = 0; y < gh; y++) for (int x = 0; x < gw; x++) { int X = o2 + gx + x - x0 + r, Y = gy + y - y0 + r; if (X >= 0 && X < w && Y >= 0 && Y < h && b[y * gw + x] > m[Y * w + X]) m[Y * w + X] = b[y * gw + x]; } stbtt_FreeBitmap(b, NULL); } stbtt_GetGlyphHMetrics(f, g, &adv, &lsb); pen += adv * k + sp; prev = g; was = f; }
        if (r) { uint8_t *q = calloc(w, h); for (int dy = -r; dy <= r; dy++) for (int dx = -r; dx <= r; dx++) { float e = rad + .5f - sqrtf(dx * dx + dy * dy); if (e <= 0) continue; int cov = e >= 1 ? 256 : (int)(e * 256); for (int y = dy > 0 ? dy : 0; y < h + (dy < 0 ? dy : 0); y++) for (int x = dx > 0 ? dx : 0; x < w + (dx < 0 ? dx : 0); x++) { int a = m[(y - dy) * w + x - dx] * cov >> 8; if (a > q[y * w + x]) q[y * w + x] = a; } } free(m); m = q; }
        JS_SetPropertyStr(c, o, "alpha", JS_NewArrayBufferCopy(c, m, (size_t)w * h)); free(m); }
    JS_FreeCString(c, s); return o; }
// PLUS_PM: 'lighter' into premultiplied pixels (the sums a browser keeps)
enum { OVER, SRC_IN, ATOP, DST_OUT, DST_IN, LIGHTER, COPY, MULTIPLY, DST_OVER, SCREEN, PLUS_PM }; static inline void mixpx(int op, uint8_t *d, int r, int g, int b, int a);
static JSValue js_ink(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // ink(dst, w, h, x, y, alpha, aw, ah, one rgba per canvas row, op): coverage painted in colour
    int k[10]; for (int i = 1; i < 10; i++) if (i != 5 && i != 8) JS_ToInt32(c, &k[i], v[i]); size_t l; uint8_t *d = bytes_of(c, v[0], &l), *a = bytes_of(c, v[5], &l), *q = bytes_of(c, v[8], &l); if (!d || !a || !q) return JS_UNDEFINED;
    for (int y = 0; y < k[7]; y++) { int Y = k[4] + y; if (Y < 0 || Y >= k[2]) continue; uint8_t *e = q + Y * 4; for (int x = 0; x < k[6]; x++) { int X = k[3] + x, g = a[y * k[6] + x]; if (g && X >= 0 && X < k[1]) mixpx(k[9], d + (size_t)(Y * k[1] + X) * 4, e[0], e[1], e[2], e[3] * g / 255); } } return JS_UNDEFINED; }

// ---- 2D canvas pixels (straight alpha): fill and scaled picture, for env.js Context2D ----
static uint64_t rcp_[256]; __attribute__((constructor)) static void rcp_init(void) { for (int i = 1; i < 256; i++) rcp_[i] = ((1ull << 32) + i - 1) / i; }
#define DIVR(n, dv) ((int)(((uint64_t)(n) * rcp_[dv]) >> 32))
static inline void mixpx(int op, uint8_t *d, int r, int g, int b, int a) {   // divisions by an alpha (1..255) are multiplications by rcp_ (exact below 2^20)
    if (op == OVER) { if (a >= 255) { d[0] = r; d[1] = g; d[2] = b; d[3] = 255; return; } if (a <= 0) return; int da = d[3] * (255 - a) / 255, o = a + da; if (!o) return; d[0] = DIVR(r * a + d[0] * da, o); d[1] = DIVR(g * a + d[1] * da, o); d[2] = DIVR(b * a + d[2] * da, o); d[3] = o; return; }
    int t; switch (op) { case SRC_IN: d[3] = a * d[3] / 255; d[0] = r; d[1] = g; d[2] = b; break; case ATOP: d[0] += (r - d[0]) * a / 255; d[1] += (g - d[1]) * a / 255; d[2] += (b - d[2]) * a / 255; break;
    case DST_OUT: d[3] = d[3] * (255 - a) / 255; break; case DST_IN: d[3] = d[3] * a / 255; break; case COPY: d[0] = r; d[1] = g; d[2] = b; d[3] = a; break;
    case LIGHTER: { if (a <= 0) break; int da = d[3]; if (!da) { d[0] = r; d[1] = g; d[2] = b; d[3] = a; break; }   // onto clear: the colour itself ((c*a + a/2) / a)
        if (da == 255) { t = (d[0] * 255 + r * a + 127) / 255; d[0] = t > 255 ? 255 : t; t = (d[1] * 255 + g * a + 127) / 255; d[1] = t > 255 ? 255 : t; t = (d[2] * 255 + b * a + 127) / 255; d[2] = t > 255 ? 255 : t; break; }   // onto opaque: a constant divisor
        int oa = da + a > 255 ? 255 : da + a; int c[3] = {r, g, b};   // premultiplied sums (each clamped as a canvas does), alpha added; stored straight again
        for (int i = 0; i < 3; i++) { t = d[i] * da + c[i] * a; if (t > 255 * 255) t = 255 * 255; t = DIVR(t + oa / 2, oa); d[i] = t > 255 ? 255 : t; } d[3] = oa; break; }
    case DST_OVER: { int da = d[3], q = a * (255 - da) / 255, o = da + q; if (o > 0 && o < 256 && q >= 0) { d[0] = DIVR(d[0] * da + r * q, o); d[1] = DIVR(d[1] * da + g * q, o); d[2] = DIVR(d[2] * da + b * q, o); d[3] = o; } else if (o) { d[0] = (d[0] * da + r * q) / o; d[1] = (d[1] * da + g * q) / o; d[2] = (d[2] * da + b * q) / o; d[3] = o; } break; }
    case SCREEN: d[0] = 255 - (255 - d[0]) * (255 - r * a / 255) / 255; d[1] = 255 - (255 - d[1]) * (255 - g * a / 255) / 255; d[2] = 255 - (255 - d[2]) * (255 - b * a / 255) / 255; if (a > d[3]) d[3] = a; break;
    case PLUS_PM: if (a > 0) { t = d[0] + (r * a + 127) / 255; d[0] = t > 255 ? 255 : t; t = d[1] + (g * a + 127) / 255; d[1] = t > 255 ? 255 : t; t = d[2] + (b * a + 127) / 255; d[2] = t > 255 ? 255 : t; t = d[3] + a; d[3] = t > 255 ? 255 : t; } break;
    case MULTIPLY: d[0] = d[0] * (255 - a + r * a / 255) / 255; d[1] = d[1] * (255 - a + g * a / 255) / 255; d[2] = d[2] * (255 - a + b * a / 255) / 255; break; } }
static JSValue js_fill(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // fill(pixels, width, x0, y0, x1, y1, op, r, g, b, a)
    int k[11]; for (int i = 1; i < 11; i++) JS_ToInt32(c, &k[i], v[i]); size_t len; uint8_t *d = bytes_of(c, v[0], &len); if (!d) return JS_UNDEFINED;
    for (int y = k[3]; y < k[5]; y++) for (int x = k[2]; x < k[4]; x++) mixpx(k[6], d + (size_t)(y * k[1] + x) * 4, k[7], k[8], k[9], k[10]); return JS_UNDEFINED; }
static JSValue js_blit(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // blit(dst, width, x0, y0, x1, y1, op, alpha, src, sw, sh, u0, v0, du, dv)
    int k[11]; double f[15]; for (int i = 1; i < 11; i++) if (i != 8) JS_ToInt32(c, &k[i], v[i]); for (int i = 11; i < 15; i++) JS_ToFloat64(c, &f[i], v[i]);
    size_t a, b; uint8_t *d = bytes_of(c, v[0], &a), *s = bytes_of(c, v[8], &b); if (!d || !s) return JS_UNDEFINED;
    // the source column of each x worked out once (same arithmetic); a see-through source pixel is skipped where it changes nothing
    int nxs = k[4] - k[2]; if (nxs <= 0) return JS_UNDEFINED; int *col = malloc(nxs * sizeof *col); for (int x = k[2]; x < k[4]; x++) { int p = (int)floor(f[11] + (x - k[2]) * f[13]); col[x - k[2]] = p < 0 || p >= k[9] ? -1 : p; }
    int op = k[6], al = k[7]; bool clear_noop = op == OVER || op == LIGHTER || op == ATOP || op == DST_OUT;
    for (int y = k[3]; y < k[5]; y++) { int q = (int)floor(f[12] + (y - k[3]) * f[14]); if (q < 0 || q >= k[10]) continue; const uint8_t *row = s + (size_t)q * k[9] * 4; uint8_t *o = d + ((size_t)y * k[1] + k[2]) * 4;
        for (int i = 0; i < nxs; i++, o += 4) { int p = col[i]; if (p < 0) continue; const uint8_t *e = row + (size_t)p * 4; int ea = e[3] * al / 255; if (!ea && clear_noop) continue; if (op == OVER && ea >= 255) { o[0] = e[0]; o[1] = e[1]; o[2] = e[2]; o[3] = 255; continue; } mixpx(op, o, e[0], e[1], e[2], ea); } }
    free(col); return JS_UNDEFINED; }

static JSValue js_mips(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // mips(ram, ram2, low words, high words, hi/lo Int32Array(4), pc, end, skip Int32Array, limit) -> pc
    size_t l; Mips m; m.ram = bytes_of(c, v[0], &l); m.ram2 = bytes_of(c, v[1], &l); int32_t *a = (int32_t *)bytes_of(c, v[2], &l), *b = (int32_t *)bytes_of(c, v[3], &l), *h = (int32_t *)bytes_of(c, v[4], &l); int32_t pc, end, lim; JS_ToInt32(c, &pc, v[5]); JS_ToInt32(c, &end, v[6]); uint32_t *sk = (uint32_t *)bytes_of(c, v[7], &l); JS_ToInt32(c, &lim, v[8]);
    #define J(x, y) ((int64_t)((uint64_t)(uint32_t)(y) << 32 | (uint32_t)(x)))
    for (int i = 0; i < 32; i++) m.r[i] = J(a[i], b[i]); m.hi = J(h[0], h[1]); m.lo = J(h[2], h[3]); int64_t k = 0; uint32_t r = mips_run(&m, pc, end, sk, l / 4, lim, &k);
    for (int i = 0; i < 32; i++) { a[i] = (int32_t)m.r[i]; b[i] = m.r[i] >> 32; } h[0] = m.hi; h[1] = m.hi >> 32; h[2] = m.lo; h[3] = m.lo >> 32; return JS_NewInt32(c, (int32_t)r); }
static JSValue js_differ(JSContext *c, JSValueConst t, int n, JSValueConst *v) { size_t a, b; uint8_t *x = bytes_of(c, v[0], &a), *y = bytes_of(c, v[1], &b); if (a == b && !memcmp(x, y, a)) return JS_NewInt32(c, -1); size_t i = 0; while (i < a && i < b && x[i] == y[i]) i++; return JS_NewInt64(c, i); }   // differ(a, b): first byte that differs, -1
static JSValue js_unmultiply(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // unmultiply(from, to)
    size_t a, b; uint8_t *s = bytes_of(c, v[0], &a), *d = bytes_of(c, v[1], &b); if (!s || !d) return JS_UNDEFINED; if (b < a) a = b;
    for (size_t i = 0; i + 3 < a; i += 4) { int q = s[i + 3]; if (q == 255) memcpy(d + i, s + i, 4); else if (q) { for (int k = 0; k < 3; k++) { int x = (s[i + k] * 255 + q / 2) / q; d[i + k] = x > 255 ? 255 : x; } d[i + 3] = q; } } return JS_UNDEFINED; }

// ---- the game's whole-picture loops (320x240 arcade pixels), done here for js/overrides.js ----
static JSValue js_rgb555(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // rgb555(u16 pixels, rgba[, clear]): opaque; clear: 0 pixels clear (alpha 0)
    size_t a, b; uint16_t *s = (uint16_t *)bytes_of(c, v[0], &a); uint8_t *d = bytes_of(c, v[1], &b); if (!s || !d) return JS_UNDEFINED;
    static uint8_t five[32]; static uint32_t lo[1024]; if (!five[31]) { for (int i = 0; i < 32; i++) five[i] = (uint8_t)lrint(i * 255 / 31.0); for (int i = 0; i < 1024; i++) lo[i] = five[i & 31] | (uint32_t)five[i >> 5] << 8; }
    size_t m = a / 2 < b / 4 ? a / 2 : b / 4; bool clr = n > 2 && JS_ToBool(c, v[2]);   // red and green from one table, a pixel in one store
    for (size_t i = 0; i < m; i++, d += 4) { unsigned x = s[i]; uint32_t p = lo[x & 1023] | (uint32_t)five[x >> 10 & 31] << 16 | (clr && !x ? 0u : 0xFF000000u); memcpy(d, &p, 4); } return JS_UNDEFINED; }
static JSValue js_motion(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // motion(this view's u16, the one before, i8 row shifts): undo the xor (native-stage-motion.js decode)
    size_t a; uint16_t *p = (uint16_t *)bytes_of(c, v[0], &a), *q = (uint16_t *)bytes_of(c, v[1], &a); int8_t *r = (int8_t *)bytes_of(c, v[2], &a); if (!p || !q || !r) return JS_UNDEFINED;
    for (int y = 0; y < 240; y++) for (int x = 0; x < 320; x++) { int e = x - r[y]; if (e >= 0 && e < 320) p[y * 320 + x] ^= q[y * 320 + e]; } return JS_UNDEFINED; }
static JSValue js_shares(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // shares(black, grey, dim, mul, col) -> [x0, y0, x1, y1]: native-announcer-ki1.js step()
    size_t l; uint16_t *a = (uint16_t *)bytes_of(c, v[0], &l), *g = (uint16_t *)bytes_of(c, v[1], &l), *d = (uint16_t *)bytes_of(c, v[2], &l); uint8_t *mul = bytes_of(c, v[3], &l), *col = bytes_of(c, v[4], &l); int b[4] = {320, 240, -1, -1};
    static uint8_t share[9], five[32]; if (!share[8]) { for (int i = 0; i < 9; i++) share[i] = (uint8_t)floor(i / 8.0 * 255 + .5); for (int i = 0; i < 32; i++) five[i] = (uint8_t)lrint(i * 255 / 31.0); }
    for (int i = 0; i < 76800; i++, mul += 4, col += 4) { mul[3] = 255; col[3] = 0; if (!a[i] && g[i] == 0x2108) { mul[0] = mul[1] = mul[2] = 255; col[0] = col[1] = col[2] = 0; continue; }
        int x = i % 320, y = i / 320; if (x < b[0]) b[0] = x; if (x > b[2]) b[2] = x; if (y < b[1]) b[1] = y; if (y > b[3]) b[3] = y;
        for (int k = 0, sh = 0; k < 3; k++, sh += 5) { int q = a[i] >> sh & 31, f = (g[i] >> sh & 31) - q; mul[k] = q <= 23 ? share[f < 0 ? 0 : f > 8 ? 8 : f] : q < 31 && (d[i] >> sh & 31) > q ? 255 : 0; col[k] = five[q]; } }
    JSValue r = JS_NewArray(c); for (int i = 0; i < 4; i++) JS_SetPropertyUint32(c, r, i, JS_NewInt32(c, b[i])); return r; }

// ---- the page (js/page.js): pictures are premultiplied RGBA ----
#define NUM(i) ({ double x_ = 0; JS_ToFloat64(c, &x_, v[i]); x_; })
// kiProj(P f64[13], scale, x, z, y, out i32[3]): a KI2 stage prop's screen point (native-stage-props.js screen: p() then the bridge's
// projector, native-stage3d-port-ki2-bridge.js; P holds the projector's pos[3], si, co, cp, sp, focal, zoom, cx, cy, near, limit as
// it made them). Each step is one IEEE operation in double rounded to single precision, in the script's order, which is what
// Math.fround around it gives (one double operation on single values, then rounded to single, is the single operation), so
// the same x, y and depth; 0, 0, 0 where the script returns them. Built with -ffp-contract=off, as the whole port is
#define FR(e) ((double)(float)(e))
static double kround(double v) { double n = floor(v), f = v - n; if (f == 0.5) return fmod(n, 2) == 0 ? n : n + 1; if (v >= 0 && v < 0.5) return 0; return floor(v + 0.5); }
static int32_t to_i32(double d) { if (!isfinite(d)) return 0; d = trunc(d); if (d >= -2147483648.0 && d <= 2147483647.0) return (int32_t)d; double m = fmod(d, 4294967296.0); if (m < 0) m += 4294967296.0; return (int32_t)(uint32_t)m; }
static JSValue js_ki_proj(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    size_t pl, ol; const double *P = (const double *)bytes_of(c, v[0], &pl); int32_t *o = (int32_t *)bytes_of(c, v[5], &ol);
    if (!P || !o || pl < 13 * sizeof(double) || ol < 3 * sizeof(int32_t)) return JS_FALSE;
    const double s = NUM(1), x = NUM(2), z = NUM(3), y = NUM(4);
    const double p0 = FR(FR(x) * s), p1 = FR(FR(FR(y) * s) + 3), p2 = FR(FR(z) * s);
    const double si = P[3], co = P[4], cp = P[5], sp = P[6], focal = P[7], zoom = P[8], cx = P[9], cy = P[10], near = P[11], limit = P[12];
    const double dx = FR(p0 - P[0]), dz = FR(p2 - P[2]), dy = FR(p1 - P[1]), fw = FR(FR(dx * si) + FR(dz * co)), depth = FR(FR(fw * cp) - FR(dy * sp));
    o[0] = o[1] = o[2] = 0; if (depth < near) return JS_TRUE;
    const double inv = FR(FR(focal / depth) * 65536), px = FR(FR(FR(FR(FR(dx * co) - FR(dz * si)) * inv) * zoom) + cx), py = FR(cy - FR(FR(FR(FR(fw * sp) + FR(dy * cp)) * inv) * zoom));
    if (!(fabs(px) < limit && fabs(py) < limit) || inv < 0 || !(inv < limit)) return JS_TRUE;
    o[0] = to_i32(kround(px)); o[1] = to_i32(kround(py)); o[2] = to_i32(kround(inv)); return JS_TRUE;
}
// ki2Move / ki2Vertical / ki2SmokeTail(fields u8[256][, clock]): a KI2 stage prop's move(), vertical() and the end of smoke() after
// its animation (native-stage-actors-ki2.js), on its 256 field bytes: the script's integer steps (32-bit wrapping as Math.imul,
// |0 and >> give them, bytes stored as its write() stores them), so the same bytes. false: not a 256-byte field array (the script
// does it then)
#define FR2(o) ((uint32_t)d[o] | (uint32_t)d[(o) + 1] << 8)
#define FR4(o) ((uint32_t)d[o] | (uint32_t)d[(o) + 1] << 8 | (uint32_t)d[(o) + 2] << 16 | (uint32_t)d[(o) + 3] << 24)
static void fw2(uint8_t *d, int o, uint32_t v) { d[o] = (uint8_t)v; d[o + 1] = (uint8_t)(v >> 8); }
static void fw4(uint8_t *d, int o, uint32_t v) { d[o] = (uint8_t)v; d[o + 1] = (uint8_t)(v >> 8); d[o + 2] = (uint8_t)(v >> 16); d[o + 3] = (uint8_t)(v >> 24); }
static int32_t s16_(uint32_t v) { return (int16_t)(uint16_t)v; }
static int32_t imul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }
static uint8_t *fields_(JSContext *c, JSValueConst v) { size_t l; uint8_t *d = bytes_of(c, v, &l); return d && l == 256 ? d : NULL; }
static JSValue js_ki2_move(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    uint8_t *d = fields_(c, v[0]); if (!d) return JS_FALSE;
    int32_t rate = (int32_t)FR2(0x40), dist = s16_(FR2(0x7e)); if (!dist) dist = imul_((int32_t)FR2(0x84), rate) >> 8;
    fw2(d, 0x7e, 0);
    fw4(d, 4, FR4(4) + (uint32_t)(imul_(dist, s16_(FR2(0x7c))) >> 8));
    fw4(d, 8, FR4(8) + (uint32_t)(imul_(dist, s16_(FR2(0x80))) >> 8));
    int32_t r = (int32_t)FR2(0x84) - (imul_(rate, (int32_t)FR2(0x86)) >> 8); fw2(d, 0x84, (uint32_t)(r > 0 ? r : 0));
    return JS_TRUE;
}
static JSValue js_ki2_vertical(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    uint8_t *d = fields_(c, v[0]); if (!d) return JS_FALSE;
    int32_t rate = s16_(FR2(0x40)), vv = (int32_t)((uint32_t)(FR4(0x10) << 8) - (uint32_t)imul_(s16_(FR2(0x3c)), rate));
    fw4(d, 0x10, (uint32_t)(vv >> 8));
    int32_t sum = (int32_t)((FR4(12) << 8) + (uint32_t)(imul_(vv, rate) >> 8)); fw4(d, 12, (uint32_t)(sum >> 8));
    return JS_TRUE;
}
static JSValue js_ki2_smoke_tail(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    uint8_t *d = fields_(c, v[0]); if (!d) return JS_FALSE; int32_t clock = to_i32(NUM(1));
    fw2(d, 0x5a, FR2(0x5a) + 128);
    if (d[0xa0]) d[0xa0]--; else if (d[0x3a] && !(clock & d[0x3a])) d[0x97]++;
    fw2(d, 0x58, FR2(0x58) + (uint32_t)s16_(FR2(0x38)));
    if (!FR4(0x20)) memset(d, 0, 256);
    return JS_TRUE;
}
// skyMask(pixels u16[76800], rgba[76800 * 4], W, LIM, horizon): native-stage-motion.js skyMask, in C (the stage sky's mask of each
// camera view took longer than a frame on the Switch, so a Tiger Shrine fight ran at 5 fps for over a minute while they were made).
// The same rules, the same pixels cleared: black patches above LIM joined to the top row, or tall slivers (>= 24 rows, >= 40 px,
// >= 3 px wide in a row); then black below them down to the horizon, reached from the cleared row LIM - 1. 4-neighbours, x < W
static JSValue js_sky_mask(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    size_t pl, rl; const uint16_t *px = (const uint16_t *)bytes_of(c, v[0], &pl); uint8_t *rgba = bytes_of(c, v[1], &rl); int W = NUM(2), LIM = NUM(3), hor = NUM(4);
    if (!px || !rgba || pl < 76800 * 2 || rl < 76800 * 4 || W < 1 || W > 320 || LIM < 1 || LIM > 240 || hor > 240) return JS_FALSE;
    static uint8_t seen[76800]; static int32_t cells[76800]; static int rows[240]; memset(seen, 0, sizeof seen);
    for (int s = 0; s < LIM * 320; s++) { if (s % 320 >= W || px[s] || seen[s]) continue;
        int nc = 0, y0 = LIM, y1 = 0, most = 0; bool top = false; cells[nc++] = s; seen[s] = 1;
        for (int k = 0; k < nc; k++) { int i = cells[k], x = i % 320, y = i / 320; if (!y) top = true; if (y < y0) y0 = y; if (y > y1) y1 = y; rows[y]++;
            int nb[4] = {x + 1 < W ? i + 1 : -1, x > 0 ? i - 1 : -1, y + 1 < LIM ? i + 320 : -1, y > 0 ? i - 320 : -1};
            for (int q = 0; q < 4; q++) { int j = nb[q]; if (j >= 0 && !px[j] && !seen[j]) { seen[j] = 1; cells[nc++] = j; } } }
        for (int y = y0; y <= y1; y++) { if (rows[y] > most) most = rows[y]; rows[y] = 0; }
        if (top || (y1 - y0 + 1 >= 24 && nc >= 40 && most >= 3)) for (int k = 0; k < nc; k++) memset(rgba + (size_t)cells[k] * 4, 0, 4); }
    if (hor > LIM) { static uint8_t vis[76800]; memset(vis, 0, sizeof vis); int nc = 0;
        for (int x = 0; x < W; x++) if (!rgba[((LIM - 1) * 320 + x) * 4 + 3]) cells[nc++] = (LIM - 1) * 320 + x;
        for (int k = 0; k < nc; k++) { int i = cells[k], x = i % 320, y = i / 320;
            int nb[4] = {x + 1 < W ? i + 1 : -1, x > 0 ? i - 1 : -1, y + 1 < hor ? i + 320 : -1, y > LIM ? i - 320 : -1};
            for (int q = 0; q < 4; q++) { int j = nb[q]; if (j < 0 || j < LIM * 320 || px[j] || vis[j]) continue; vis[j] = 1; cells[nc++] = j; memset(rgba + (size_t)j * 4, 0, 4); } } }
    return JS_TRUE; }
// scoreRows(mul, col, lo, hi, last, top, bot): js/overrides.js's KI1 score lettering: rows 36..last, columns lo..hi-1 of the
// arcade picture's multiply / colour layers (RGBA, 320 wide): a column's first and last row holding anything (top / bot, Int16,
// index column - lo), then those pixels cleared (multiply white, colour black). Returns x0 | x1 << 16, or -1 when nothing is there
static JSValue js_score_rows(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    size_t ml, cl, tl, bl; uint8_t *mul = bytes_of(c, v[0], &ml), *col = bytes_of(c, v[1], &cl); int16_t *top = (int16_t *)bytes_of(c, v[5], &tl), *bot = (int16_t *)bytes_of(c, v[6], &bl);
    int lo = NUM(2), hi = NUM(3), last = NUM(4), x0 = -1, x1 = -1; if (!mul || !col || !top || !bot || lo < 0 || hi > 320 || hi <= lo || last > 239 || (size_t)(hi - lo) * 2 > tl || (size_t)(hi - lo) * 2 > bl) return JS_NewInt32(c, -2);
    if ((size_t)(last + 1) * 320 * 4 > ml || (size_t)(last + 1) * 320 * 4 > cl) return JS_NewInt32(c, -2);
    for (int y = 36; y <= last; y++) for (int i = lo; i < hi; i++) { size_t p = ((size_t)y * 320 + i) * 4;
        if (col[p] | col[p + 1] | col[p + 2] || mul[p] != 255 || mul[p + 1] != 255 || mul[p + 2] != 255) { int k = i - lo; if (top[k] < 0) top[k] = y; bot[k] = y; if (x0 < 0 || k < x0) x0 = k; if (k > x1) x1 = k; }
        mul[p] = mul[p + 1] = mul[p + 2] = 255; col[p] = col[p + 1] = col[p + 2] = 0; }
    return JS_NewInt32(c, x0 < 0 ? -1 : x0 | x1 << 16); }
static const Shape *shape_of(JSContext *c, JSValueConst v, Shape *s) { size_t l; float *f = JS_IsObject(v) ? (float *)bytes_of(c, v, &l) : NULL; if (!f) return NULL; memcpy(s, f, sizeof *s); return s; }
static JSValue js_shape(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // shape(dst, w, h, shape, hole | null, keep | null, paint): Float32Arrays as in paint.h
    size_t l; uint8_t *d = bytes_of(c, v[0], &l); Shape a, b, k; const Shape *s = shape_of(c, v[3], &a), *h = shape_of(c, v[4], &b), *q = shape_of(c, v[5], &k); float *p = (float *)bytes_of(c, v[6], &l); if (d && s && p) paint_shape(d, NUM(1), NUM(2), s, h, q, p); return JS_UNDEFINED; }
// dashes(dst, W, H, k, m, w, h, widths x 4, radii x 4, width, dash, paint): paint.js dashes(), the same steps in C (a dashed
// circle's arcs went half a pixel at a time in script: most of the main menu's first frame on the Switch). ?jsdash: in script
typedef struct { double len; int arc; double x0, y0, x1, y1, R, a; } DashPart;
static JSValue js_dashes(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    size_t l, pl; uint8_t *d = bytes_of(c, v[0], &l); float *cp = (float *)bytes_of(c, v[17], &pl); int W = NUM(1), H = NUM(2); if (!d || !cp || pl < 12 * sizeof(float) || l < (size_t)W * H * 4) return JS_UNDEFINED;
    double k = NUM(3), m = NUM(4), w = NUM(5), h = NUM(6), bw[4] = {NUM(7), NUM(8), NUM(9), NUM(10)}, r[4] = {NUM(11), NUM(12), NUM(13), NUM(14)}, b = NUM(15); int dash = NUM(16);
    DashPart pt[8]; int np = 0; double i = b / 2, all = 0;
    #define DLINE(X0, Y0, X1, Y1) (pt[np++] = (DashPart){hypot((X1) - (X0), (Y1) - (Y0)), 0, X0, Y0, X1, Y1, 0, 0})
    #define DARC(CX, CY, RR, A) do { if ((RR) > i) pt[np++] = (DashPart){((RR) - i) * M_PI / 2, 1, CX, CY, 0, 0, RR, A}; } while (0)
    if (bw[0]) DLINE(r[0], i, w - r[1], i); if (bw[0] && bw[1]) DARC(w - r[1], r[1], r[1], -M_PI / 2); if (bw[1]) DLINE(w - i, r[1], w - i, h - r[2]); if (bw[1] && bw[2]) DARC(w - r[2], h - r[2], r[2], 0);
    if (bw[2]) DLINE(w - r[2], h - i, r[3], h - i); if (bw[2] && bw[3]) DARC(r[3], h - r[3], r[3], M_PI / 2); if (bw[3]) DLINE(i, h - r[3], i, r[0]); if (bw[3] && bw[0]) DARC(r[0], r[0], r[0], M_PI);
    #undef DLINE
    #undef DARC
    if (!np) return JS_UNDEFINED; for (int j = 0; j < np; j++) all += pt[j].len; double on = b * dash, cnt = floor(all / (on * (dash == 2 ? 1.5 : 2)) + .5); int N = cnt > 1 ? (int)cnt : 1; double step = all / N, al = cp[11] * 255.0;
    uint8_t cr = (uint8_t)(cp[8] * (double)cp[11]), cg = (uint8_t)(cp[9] * (double)cp[11]), cb = (uint8_t)(cp[10] * (double)cp[11]), ca = (uint8_t)al;
    for (int q = 0; q < N; q++) { double s0 = q * step; for (double u = 0; u < on; u += .5 / k) { double vv = s0 + u; if (vv > all) break; double acc = 0; int j = 0; while (j < np - 1 && acc + pt[j].len < vv) acc += pt[j++].len;
            const DashPart *P = &pt[j]; double tt = (vv - acc) / (P->len ? P->len : 1); if (tt > 1) tt = 1; double x, y, a;
            if (P->arc) { double qq = P->a + tt * M_PI / 2; x = P->x0 + (P->R - i) * cos(qq); y = P->y0 + (P->R - i) * sin(qq); a = qq + M_PI / 2; } else { x = P->x0 + (P->x1 - P->x0) * tt; y = P->y0 + (P->y1 - P->y0) * tt; a = atan2(P->y1 - P->y0, P->x1 - P->x0); }
            double z = b * k, ca_ = cos(a), sa = sin(a); bool fx = fabs(ca_) > .7;
            if (u == 0 && fabs(sin(2 * a)) < .02) { Shape S = fx ? (Shape){(float)((x + m) * k - (ca_ < 0 ? fmin(on, all) * k : 0)), (float)((y + m) * k - z / 2), (float)(on * k), (float)z, {0, 0, 0, 0}, 0} : (Shape){(float)((x + m) * k - z / 2), (float)((y + m) * k - (sa < 0 ? on * k : 0)), (float)z, (float)(on * k), {0, 0, 0, 0}, 0}; paint_shape(d, W, H, &S, NULL, NULL, cp); break; }
            double px_ = (x + m) * k, py = (y + m) * k; for (double e = -z / 2; e <= z / 2; e += .5) { double fX = floor(px_ - sa * e), fY = floor(py + ca_ * e); if (fX < 0 || fY < 0 || fX >= W || fY >= H) continue; size_t o = ((size_t)fY * W + (size_t)fX) * 4; if (d[o + 3] < al) { d[o] = cr; d[o + 1] = cg; d[o + 2] = cb; d[o + 3] = ca; } } } }
    return JS_UNDEFINED; }
static JSValue js_side(JSContext *c, JSValueConst t, int n, JSValueConst *v) { size_t l; uint8_t *d = bytes_of(c, v[0], &l); Shape a, b; float *p = (float *)bytes_of(c, v[5], &l), *q = (float *)bytes_of(c, v[7], &l); if (d && p && q && shape_of(c, v[3], &a) && shape_of(c, v[4], &b)) paint_side(d, NUM(1), NUM(2), &a, &b, p, NUM(6), q); return JS_UNDEFINED; }   // side(dst, w, h, outside, inside, rgba, which, widths)
static JSValue js_polygon(JSContext *c, JSValueConst t, int n, JSValueConst *v) { size_t l; uint8_t *d = bytes_of(c, v[0], &l); float *p = (float *)bytes_of(c, v[3], &l); if (d && p) paint_polygon(d, NUM(1), NUM(2), p, l / 8); return JS_UNDEFINED; }   // polygon(dst, w, h, points)
static const uint8_t *source(JSContext *c, JSValueConst o, int *w, int *h); static bool unpack_premul;
// js_picture's smooth samples (nx x ny bilinear ones a pixel), worked out in two passes: each source row needed filtered
// across once, into a few rows kept by row number (the columns' taps and weights reckoned once), then the rows mixed down.
// The same sum as sample by sample, in another order (a float's last bits apart); 1915 x 544 to 535 x 154 (the main
// menu's logo) took 113 ms on the Switch sample by sample
static void picture_smooth(uint8_t *d, int W, int H, const uint8_t *s, int sw, int sh, double X, double Y, double w, double h, int nx, int ny, const Shape *q) {
    double ux = sw / w, uy = sh / h; int xa = -1, xb = -1; for (int x = 0; x < W; x++) { double px = x + .5 - X; if (px >= 0 && px < w) { if (xa < 0) xa = x; xb = x; } } if (xa < 0) return;
    int n = xb - xa + 1, T = 2 * nx, R = 2 * ny + 2; int32_t *ti = malloc((size_t)n * T * sizeof *ti), *tag = malloc(R * sizeof *tag); float *tw = malloc((size_t)n * T * sizeof *tw), *rows = malloc((size_t)R * n * 4 * sizeof *rows), *acc = malloc((size_t)n * 4 * sizeof *acc);
    if (!ti || !tag || !tw || !rows || !acc) goto out; for (int i = 0; i < R; i++) tag[i] = -1;
    for (int t = 0; t < n; t++) { double px = xa + t + .5 - X; for (int i = 0; i < nx; i++) { double fx = (px + (i + .5) / nx - .5) * ux - .5; int a = floor(fx); float gx = fx - a; int A0 = a < 0 ? 0 : a >= sw ? sw - 1 : a, A1 = a + 1 < 0 ? 0 : a + 1 >= sw ? sw - 1 : a + 1;
        ti[t * T + 2 * i] = A0 * 4; tw[t * T + 2 * i] = 1 - gx; ti[t * T + 2 * i + 1] = A1 * 4; tw[t * T + 2 * i + 1] = gx; } }
    for (int y = 0; y < H; y++) { double py = y + .5 - Y; if (py < 0 || py >= h) continue; memset(acc, 0, (size_t)n * 4 * sizeof *acc);
        for (int j = 0; j < ny; j++) { double fy = (py + (j + .5) / ny - .5) * uy - .5; int b = floor(fy); float gy = fy - b; for (int e = 0; e < 2; e++) { float wy = e ? gy : 1 - gy; if (wy == 0) continue; int B = b + e; B = B < 0 ? 0 : B >= sh ? sh - 1 : B; int slot = B % R; float *r = rows + (size_t)slot * n * 4;
            if (tag[slot] != B) { tag[slot] = B; const uint8_t *src = s + (size_t)B * sw * 4; for (int t = 0; t < n; t++) { const int32_t *I = ti + t * T; const float *Z = tw + t * T; float o0 = 0, o1 = 0, o2 = 0, o3 = 0; for (int k = 0; k < T; k++) { const uint8_t *p = src + I[k]; float z = Z[k]; o0 += z * p[0]; o1 += z * p[1]; o2 += z * p[2]; o3 += z * p[3]; } r[t * 4] = o0; r[t * 4 + 1] = o1; r[t * 4 + 2] = o2; r[t * 4 + 3] = o3; } }
            for (int t = 0; t < n * 4; t++) acc[t] += wy * r[t]; } }
        uint8_t *e = d + ((size_t)y * W + xa) * 4; for (int t = 0; t < n; t++, e += 4) { float cv = q ? cover(q, xa + t + .5f, y + .5f) : 1; if (cv <= 0) continue; const float *o = acc + t * 4; float g = cv / (nx * ny), i = 1 - o[3] * g / 255; for (int m = 0; m < 4; m++) { float z = o[m] * g + e[m] * i + .5f; e[m] = z > 255 ? 255 : z; } } }
out: free(ti); free(tag); free(tw); free(rows); free(acc); }
static JSValue js_picture(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // picture(dst, w, h, source, x, y, width, height, repeat x, repeat y, keep shape | null, smooth)
    size_t l; uint8_t *d = bytes_of(c, v[0], &l); int W = NUM(1), H = NUM(2), sw, sh; bool was = unpack_premul; unpack_premul = true; const uint8_t *s = source(c, v[3], &sw, &sh); unpack_premul = was; double X = NUM(4), Y = NUM(5), w = NUM(6), h = NUM(7); bool rx = JS_ToBool(c, v[8]), ry = JS_ToBool(c, v[9]), smooth = JS_ToBool(c, v[11]); Shape k; const Shape *q = shape_of(c, v[10], &k); if (!d || !s || w <= 0 || h <= 0) return JS_UNDEFINED;
    if (!smooth && w == sw && h == sh && X == floor(X) && Y == floor(Y)) {   // a tile as it is: patterns over large boxes, mostly empty
        for (int y = 0; y < H; y++) { int py = y - (int)Y; if (ry) { py %= sh; if (py < 0) py += sh; } else if (py < 0 || py >= sh) continue; const uint8_t *row = s + (size_t)py * sw * 4; bool any = false; for (int i = 0; i < sw && !any; i++) any = row[i * 4 + 3]; if (!any) continue; int px = -(int)X; if (rx) { px %= sw; if (px < 0) px += sw; }
            uint8_t *e = d + (size_t)y * W * 4; for (int x = 0; x < W; x++, px++, e += 4) { if (px >= sw) { if (!rx) break; px = 0; } if (px < 0) continue; const uint8_t *p = row + px * 4; if (!p[3]) continue; float cv = q ? cover(q, x + .5f, y + .5f) : 1; if (cv <= 0) continue; float i = 1 - p[3] * cv / 255; for (int j = 0; j < 4; j++) { float z = p[j] * cv + e[j] * i + .5f; e[j] = z > 255 ? 255 : z; } } } return JS_UNDEFINED; }
    double ux = sw / w, uy = sh / h; int nx = smooth && ux > 1 ? (int)ceil(ux) : 1, ny = smooth && uy > 1 ? (int)ceil(uy) : 1; if (nx > 8) nx = 8; if (ny > 8) ny = 8;
    if (smooth && !rx && !ry) { picture_smooth(d, W, H, s, sw, sh, X, Y, w, h, nx, ny, q); return JS_UNDEFINED; }
    for (int y = 0; y < H; y++) { double py = y + .5 - Y; if (ry) { py = fmod(py, h); if (py < 0) py += h; } else if (py < 0 || py >= h) continue; for (int x = 0; x < W; x++) { double px = x + .5 - X; if (rx) { px = fmod(px, w); if (px < 0) px += w; } else if (px < 0 || px >= w) continue; float cv = q ? cover(q, x + .5f, y + .5f) : 1; if (cv <= 0) continue; float o[4] = {0};
            for (int j = 0; j < ny; j++) for (int i = 0; i < nx; i++) { double fx = (px + (i + .5) / nx - .5) * ux, fy = (py + (j + .5) / ny - .5) * uy; if (!smooth) { int a = fx, b = fy; a = a < 0 ? 0 : a >= sw ? sw - 1 : a; b = b < 0 ? 0 : b >= sh ? sh - 1 : b; for (int m = 0; m < 4; m++) o[m] += s[((size_t)b * sw + a) * 4 + m]; continue; }
                fx -= .5; fy -= .5; int a = floor(fx), b = floor(fy); float gx = fx - a, gy = fy - b; for (int e = 0; e < 4; e++) { int A = a + (e & 1), B = b + (e >> 1); float z = ((e & 1) ? gx : 1 - gx) * ((e >> 1) ? gy : 1 - gy); A = A < 0 ? 0 : A >= sw ? sw - 1 : A; B = B < 0 ? 0 : B >= sh ? sh - 1 : B; for (int m = 0; m < 4; m++) o[m] += z * s[((size_t)B * sw + A) * 4 + m]; } }
            uint8_t *e = d + ((size_t)y * W + x) * 4; float g = cv / (nx * ny), i = 1 - o[3] * g / 255; for (int m = 0; m < 4; m++) { float z = o[m] * g + e[m] * i + .5f; e[m] = z > 255 ? 255 : z; } } } return JS_UNDEFINED; }
// pictureAsync(id, w, h, image, x, y, width, height, keep shape | null, [12-float tones] | null): picture(…, false, false, shape, true)
// then tone() for each, into new pixels on a decode worker (the title's disclaimer: 1536 x 1024 to 960 x 720 under the stage's
// contrast filter, ~90 ms of one frame on the Switch); decoded() hands back an ArrayBuffer of w x h premultiplied pixels.
// false: not a decoded image (then in place). The image stays alive, and its close() waits, until the job is handed back
static JSValue js_picture_async(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    JSValue src = JS_DupValue(c, v[3]); Bitmap *b = JS_GetOpaque(src, bitmap_id); if (!b) { JSValue k = JS_GetPropertyStr(c, v[3], "bitmap_"); JS_FreeValue(c, src); src = k; b = JS_GetOpaque(src, bitmap_id); }
    int W = NUM(1), H = NUM(2), L = 0; double X = NUM(4), Y = NUM(5), w = NUM(6), h = NUM(7); if (JS_IsArray(v[9])) { int64_t m = 0; JS_GetLength(c, v[9], &m); L = (int)m; }
    if (!b || !b->px || b->closing || W <= 0 || H <= 0 || W > 8192 || H > 8192 || !(w > 0) || !(h > 0) || L > 8) { JS_FreeValue(c, src); return JS_FALSE; }
    PicJob *p = calloc(1, sizeof *p + sizeof(float) * 12 * L); p->bm = b; p->sw = b->w; p->sh = b->h; p->X = X; p->Y = Y; p->w = w; p->h = h; p->has_q = shape_of(c, v[8], &p->q) != NULL;
    double ux = b->w / w, uy = b->h / h; p->nx = ux > 1 ? (int)ceil(ux) : 1; p->ny = uy > 1 ? (int)ceil(uy) : 1; if (p->nx > 8) p->nx = 8; if (p->ny > 8) p->ny = 8;
    for (int i = 0; i < L; i++) { JSValue e = JS_GetPropertyUint32(c, v[9], i); size_t l; float *f = JS_IsObject(e) ? (float *)bytes_of(c, e, &l) : NULL; if (f && l >= 48) memcpy(p->m + 12 * p->tones++, f, 48); JS_FreeValue(c, e); }
    Job *j = calloc(1, sizeof *j); JS_ToInt32(c, &j->id, v[0]); j->kind = 7; j->w = W; j->h = H; j->len = (size_t)b->w * b->h * 4; j->in = (uint8_t *)p; j->hold = src; b->busy++; push(j); return JS_TRUE; }
static JSValue js_stain(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // stain(dst, w, h, x, y, alpha, aw, ah, r, g, b, a, sigma): coverage in one colour, blurred for shadows
    size_t l, al; uint8_t *d = bytes_of(c, v[0], &l), *a = bytes_of(c, v[5], &al); int W = NUM(1), H = NUM(2), x0 = NUM(3), y0 = NUM(4), w = NUM(6), h = NUM(7); float col[4] = {NUM(8), NUM(9), NUM(10), NUM(11)}; double sg = NUM(12); if (!d || !a || al < (size_t)w * h) return JS_UNDEFINED; uint8_t *own = NULL;
    if (sg > .3) { int m = ceil(sg * 3); own = calloc((size_t)(w + 2 * m) * (h + 2 * m), 1); for (int y = 0; y < h; y++) memcpy(own + (size_t)(y + m) * (w + 2 * m) + m, a + (size_t)y * w, w); w += 2 * m; h += 2 * m; x0 -= m; y0 -= m; blur_alpha(own, w, h, sg); a = own; }
    for (int y = 0; y < h; y++) { int Y = y0 + y; if (Y < 0 || Y >= H) continue; for (int x = 0; x < w; x++) { int X = x0 + x, g = a[(size_t)y * w + x]; if (g && X >= 0 && X < W) over(d + ((size_t)Y * W + X) * 4, col, g / 255.f); } } free(own); return JS_UNDEFINED; }
static JSValue js_cloud_shift(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // cloudShift(rgb555 frames, W, H, frames): native-test.js cloudWind's frame-to-frame cloud shift, summed (best dx per pair)
    size_t l; uint16_t *A = (uint16_t *)bytes_of(c, v[0], &l); int W = NUM(1), H = NUM(2), F = NUM(3); if (!A || W < 41 || H <= 0 || (size_t)F * W * H * 2 > l) return JS_UNDEFINED;
    #define LUM(q) (((q) & 31) + (((q) >> 5) & 31) + (((q) >> 10) & 31))
    int total = 0, pairs = 0; for (int f = 0; f + 1 < F && f < 8; f++) { int best = 0; int64_t bd = INT64_MAX; for (int dx = -12; dx <= 12; dx++) { int64_t d = 0; for (int y = 0; y < H; y += 4) { const uint16_t *a = A + (size_t)f * W * H + (size_t)y * W, *b = A + (size_t)(f + 1) * W * H + (size_t)y * W + dx; for (int x = 20; x < W - 20; x += 2) { int e = LUM(a[x]) - LUM(b[x]); d += e * e; } } if (d < bd) { bd = d; best = dx; } } total += best; pairs++; }
    #undef LUM
    JSValue r = JS_NewArray(c); JS_SetPropertyUint32(c, r, 0, JS_NewInt32(c, total)); JS_SetPropertyUint32(c, r, 1, JS_NewInt32(c, pairs)); return r; }
static JSValue js_rle3(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // rle3(bytes, at, out u16): runs of (count - 1, colour hi, colour lo) until out is full (KI1 bridge skies) -> true
    size_t l, lo; const uint8_t *b = bytes_of(c, v[0], &l); uint16_t *o = (uint16_t *)bytes_of(c, v[2], &lo); double at0 = NUM(1); if (!b || !o || at0 < 0) return JS_FALSE; size_t at = (size_t)at0, k = 0, len = lo / 2;
    while (k < len) { if (at + 2 >= l) return JS_FALSE; size_t m = b[at] + 1; uint16_t q = (uint16_t)(b[at + 1] << 8 | b[at + 2]); size_t e = k + m < len ? k + m : len; while (k < e) o[k++] = q; at += 3; } return JS_TRUE; }
static JSValue js_weather2(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // weather2(pool u32, mask u16, n, snow, base, bias, spread, shift, seed, count): native-weather-ki2.js step's flakes -> the new seed
    size_t lp, lm; uint32_t *pool = (uint32_t *)bytes_of(c, v[0], &lp); uint16_t *mask = (uint16_t *)bytes_of(c, v[1], &lm); int N = NUM(2), snow = NUM(3); uint32_t base = (uint32_t)NUM(4), bias = (uint32_t)NUM(5), spread = (uint32_t)NUM(6), shift = (uint32_t)(int32_t)NUM(7), seed = (uint32_t)NUM(8), count = (uint32_t)(int32_t)NUM(9);
    if (!pool || !mask || N < 0 || lp < (size_t)N * 12 || lm < 76800 * 2) return JS_UNDEFINED;
    static const int ro[5] = {0, 642, 1284, 1605, 1926}; static const uint16_t rc[5] = {0x18c6, 0x2108, 0x294a, 0x2d6b, 0x39ce}, outer[4] = {0, 0x2108, 0x2108, 0}, inner[4] = {0x2108, 0x6318, 0x6318, 0x2108};
    for (int i = 0; i < N; i++) { uint32_t *q = pool + i * 3, pos = q[0], vel = q[1]; bool empty = !pos; if (!empty) pos = pos + vel - shift;
        if (empty || (pos >> 24) >= 235) { seed = (seed >> 9) ^ seed ^ (seed << 23) ^ count; uint32_t r = seed, w = (r & spread) + base; vel = w * 0x20001u - bias; pos = ((r >> 8) & 255) << 8; q[1] = vel; }
        q[0] = pos; long px = (long)(pos >> 24) * 320 + 96 + ((pos >> 7) & 511);
        if (snow) { for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) { long at = px + y * 320 + x; if (at >= 0 && at < 76800) mask[at] |= (y == 0 || y == 3 ? outer : inner)[x]; } }
        else for (int k = 0; k < 5; k++) { long at = px + ro[k]; if (at >= 0 && at < 76800) mask[at] |= rc[k]; } }
    return JS_NewFloat64(c, seed); }
static JSValue js_feather(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // feather(rgba, w, h, fx, fy): alpha *= fx[x] * fy[y] (hud.js VS clips)
    size_t l, lx, ly; uint8_t *d = bytes_of(c, v[0], &l); int w = NUM(1), h = NUM(2); float *fx = (float *)bytes_of(c, v[3], &lx), *fy = (float *)bytes_of(c, v[4], &ly);
    if (!d || !fx || !fy || w <= 0 || h <= 0 || l < (size_t)w * h * 4 || lx < (size_t)w * 4 || ly < (size_t)h * 4) return JS_UNDEFINED;
    for (int y = 0; y < h; y++) { uint8_t *p = d + (size_t)y * w * 4 + 3; for (int x = 0; x < w; x++, p += 4) *p = (uint8_t)(*p * fx[x] * fy[y] + .5f); } return JS_UNDEFINED; }
static JSValue js_alpha(JSContext *c, JSValueConst t, int n, JSValueConst *v) { size_t l; uint8_t *d = bytes_of(c, v[0], &l); uint8_t *o = malloc(l / 4 + 1); for (size_t i = 0; i < l / 4; i++) o[i] = d[i * 4 + 3]; JSValue r = JS_NewArrayBufferCopy(c, o, l / 4); free(o); return r; }   // alpha(pixels) -> coverage
static JSValue js_tone(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // tone(pixels, 12 floats): CSS colour filters, rows of r g b offset, on premultiplied pixels
    size_t l, k; uint8_t *d = bytes_of(c, v[0], &l); float *m = (float *)bytes_of(c, v[1], &k); if (!d || !m || k < 48) return JS_UNDEFINED;
    tone_px(d, l, m); return JS_UNDEFINED; }
static void tone_px(uint8_t *d, size_t l, const float *m) {   // a pixel like the one before it gets the same answer (runs of one colour are most of a page's pictures)
    uint32_t was = 0, got = 0; for (size_t i = 0; i + 3 < l; i += 4) { uint32_t p; memcpy(&p, d + i, 4); if (p == was) { memcpy(d + i, &got, 4); continue; } was = p; float r = d[i], g = d[i + 1], b = d[i + 2], a = d[i + 3]; if (a) for (int j = 0; j < 3; j++) { float x = m[j * 4] * r + m[j * 4 + 1] * g + m[j * 4 + 2] * b + m[j * 4 + 3] * a; d[i + j] = x < 0 ? 0 : x > a ? a : x + .5f; } memcpy(&got, d + i, 4); } }
static int H; static JSValue js_texture(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // texture(0 | number, w, h, premultiplied pixels) or texture(0 | number, 0, 0, picture) -> number
    int x = NUM(0), w = NUM(1), h = NUM(2); const uint8_t *p; if (!x) x = gfx_tex_new(); size_t l; if (w) p = bytes_of(c, v[3], &l); else { bool was = unpack_premul; unpack_premul = true; p = source(c, v[3], &w, &h); unpack_premul = was; } if (p && w > 0 && h > 0) { gfx_tex_image(x, w, h, p); gfx_tex_filter(x, true); } return JS_NewInt32(c, x); }
static JSValue js_backdrop(JSContext *c, JSValueConst t, int n, JSValueConst *v) { gfx_backdrop(NUM(0), NUM(1), NUM(2), NUM(3), NUM(4)); return JS_UNDEFINED; }   // backdrop(texture, x, y, w, h): screen pixels, blurred (4:3 sides)
static JSValue js_quad(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // quad(texture, matrix of 6, x, y, w, h, u0, v0, u1, v1, alpha, blend, clip | null): in 1920 x 1080; blend 0 over, 1 add, 2 screen, 3 multiply
    size_t l; float *m = (float *)bytes_of(c, v[1], &l), *k = JS_IsObject(v[12]) ? (float *)bytes_of(c, v[12], &l) : NULL; float x = NUM(2), y = NUM(3), w = NUM(4), h = NUM(5), u0 = NUM(6), v0 = NUM(7), u1 = NUM(8), v1 = NUM(9), a = NUM(10); int b = NUM(11); if (!m || a <= 0) return JS_UNDEFINED;
    GfxUniforms u = {.sampleBounds = {0, 0, 1, 1}, .view = {1920, 1080}, .texel = {1, 1}, .sigma = 1, .indexDiv = 1, .ramp = -1, .pulsePixel = -1, .heatBounds = {0, 1}}; GfxState s = {.src = b == 3 ? 0x306 : 1, .dst = b == 1 ? 1 : b == 2 ? 0x301 : 0x303};
    if (k) { s.scissor = true; float f = H / 1080.f; s.sx = floorf(k[0] * f + .5f); s.sy = floorf(k[1] * f + .5f); s.sw = floorf(k[2] * f + .5f) - s.sx; s.sh = floorf(k[3] * f + .5f) - s.sy; if (s.sx < 0) { s.sw += s.sx; s.sx = 0; } if (s.sy < 0) { s.sh += s.sy; s.sy = 0; } if (s.sw <= 0 || s.sh <= 0) return JS_UNDEFINED; }
    float q[6 * GFX_FLOATS]; static const int at[6] = {0, 1, 2, 2, 1, 3}; for (int i = 0; i < 6; i++) { int e = at[i]; float X = x + (e & 1 ? w : 0), Y = y + (e >> 1 ? h : 0), *o = q + i * GFX_FLOATS; o[0] = m[0] * X + m[2] * Y + m[4]; o[1] = m[1] * X + m[3] * Y + m[5]; o[2] = e & 1 ? u1 : u0; o[3] = e >> 1 ? v1 : v0; o[4] = o[5] = o[6] = 1; o[7] = a; o[8] = o[9] = o[10] = o[11] = 0; }
    gfx_draw(&u, &s, NUM(0), 0, q, 6); return JS_UNDEFINED; }
static JSValue js_quads(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // quads(texture, matrix of 6, rects as x y w h alpha, alpha, blend, clip | null): many quad() of one texture (whole) in one draw
    size_t l, rl; float *m = (float *)bytes_of(c, v[1], &l), *r = (float *)bytes_of(c, v[2], &rl), *k = JS_IsObject(v[5]) ? (float *)bytes_of(c, v[5], &l) : NULL; float am = NUM(3); int b = NUM(4); if (!m || !r || am <= 0) return JS_UNDEFINED;
    GfxUniforms u = {.sampleBounds = {0, 0, 1, 1}, .view = {1920, 1080}, .texel = {1, 1}, .sigma = 1, .indexDiv = 1, .ramp = -1, .pulsePixel = -1, .heatBounds = {0, 1}}; GfxState s = {.src = b == 3 ? 0x306 : 1, .dst = b == 1 ? 1 : b == 2 ? 0x301 : 0x303};
    if (k) { s.scissor = true; float f = H / 1080.f; s.sx = floorf(k[0] * f + .5f); s.sy = floorf(k[1] * f + .5f); s.sw = floorf(k[2] * f + .5f) - s.sx; s.sh = floorf(k[3] * f + .5f) - s.sy; if (s.sx < 0) { s.sw += s.sx; s.sx = 0; } if (s.sy < 0) { s.sh += s.sy; s.sy = 0; } if (s.sw <= 0 || s.sh <= 0) return JS_UNDEFINED; }
    enum { Q = 1024 }; static float q[Q * 6 * GFX_FLOATS]; static const int at[6] = {0, 1, 2, 2, 1, 3}; int tex = NUM(0), nq = (int)(rl / sizeof(float) / 5), got = 0;
    for (int j = 0; j < nq; j++) { const float *e5 = r + j * 5; float x = e5[0], y = e5[1], w = e5[2], h = e5[3], a = e5[4] * am; if (a <= 0) continue;
        for (int i = 0; i < 6; i++) { int e = at[i]; float X = x + (e & 1 ? w : 0), Y = y + (e >> 1 ? h : 0), *o = q + (got * 6 + i) * GFX_FLOATS; o[0] = m[0] * X + m[2] * Y + m[4]; o[1] = m[1] * X + m[3] * Y + m[5]; o[2] = e & 1 ? 1 : 0; o[3] = e >> 1 ? 1 : 0; o[4] = o[5] = o[6] = 1; o[7] = a; o[8] = o[9] = o[10] = o[11] = 0; }
        if (++got == Q) { gfx_draw(&u, &s, tex, 0, q, got * 6); got = 0; } }
    if (got) gfx_draw(&u, &s, tex, 0, q, got * 6); return JS_UNDEFINED; }

// ---- the stages drawn in software (stage.h, js/stages.js) ----
#define ARG(T, i, n) ((T *)(JS_IsObject(v[i]) ? bytes_of(c, v[i], &(n)) : NULL))
static Pix pix_of(JSContext *c, JSValueConst v) { size_t l = 0; uint16_t *p = (uint16_t *)bytes_of(c, v, &l); return (Pix){p, p ? l / 2 : 0}; }
static JSValue js_sprite(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // sprite(0 plain, 1 additive, 2 glow, 3 shadow; x, y, w, h, pack | values, coverage, palette, x * 4096, y * 4096, scale, flip, pixels, right edge, rows[, width of a row: 320])
    SW = n > 15 && JS_IsNumber(v[15]) ? NUM(15) : 320; size_t a, b, p; int kind = NUM(0); Sprite f = {NUM(1), NUM(2), NUM(3), NUM(4)}; const uint8_t *q = ARG(uint8_t, 5, a); f.coverage = ARG(uint8_t, 6, b); const uint16_t *pal = ARG(uint16_t, 7, p); double x = NUM(8), y = NUM(9); int64_t s = NUM(10); Pix px = pix_of(c, v[12]); if (!q || !px.p || f.w <= 0 || f.h <= 0) return JS_UNDEFINED; f.pack = f.values = q; int pn = pal ? p / 2 : 0;
    if (kind == 1 && (a < (size_t)(f.w + 2) * f.h || b < (size_t)(f.w + 2) * f.h)) return JS_UNDEFINED; if (kind == 2) sprite_glow(&f, pal, pn, x, y, s, px); else if (kind == 3) sprite_shadow(&f, NUM(14), x, y, s, px); else sprite_draw(&f, pal, pn, x, y, s, JS_ToBool(c, v[11]), px, kind == 1, NUM(13)); return JS_UNDEFINED; }
static JSValue js_stage2(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // stage2(vertices, edges, faces, planes, bsp, textures, texels, columns, pixels, x, y, z, sin, cos[, width: 320])
    SW = K2.w = n > 14 && JS_IsNumber(v[14]) ? NUM(14) : 320; if (SW < 320 || SW > 1024) return JS_ThrowRangeError(c, "stage2: width"); size_t a, b, f, p, s, x; K2.verts = ARG(int32_t, 0, a); K2.edges = ARG(int32_t, 1, b); K2.faces = ARG(int32_t, 2, f); K2.planes = ARG(int64_t, 3, p); K2.bsp = ARG(int32_t, 4, s); K2.tex = ARG(int32_t, 5, x); K2.texels = ARG(uint16_t, 6, x); K2.cols = ARG(int32_t, 7, x); K2.px = pix_of(c, v[8]);
    K2.nv = a / 12; K2.ne = b / 8; K2.nf = f / 128; K2.nb = s / 16; K2.n = K2.at = 0; if (x < (size_t)(SW + 2) * 12 || K2.px.n < (int64_t)SW * SH || K2.nv > MAX_V || K2.ne > MAX_E || K2.nf > MAX_F) return JS_ThrowTypeError(c, "stage too large"); for (int i = 0; i < 3; i++) K2.pos[i] = NUM(9 + i); K2.sin = NUM(12); K2.cos = NUM(13); stage2_begin(); return JS_UNDEFINED; }
static JSValue js_stage2_run(JSContext *c, JSValueConst t, int n, JSValueConst *v) { SW = K2.w; return JS_NewInt32(c, stage2_run()); }
static JSValue js_sky_tiles(JSContext *c, JSValueConst t, int n, JSValueConst *v) { SW = n > 3 && JS_IsNumber(v[3]) ? NUM(3) : 320; sky2_tiles(pix_of(c, v[0]), pix_of(c, v[1]), NUM(2)); return JS_UNDEFINED; }
static JSValue js_sky_rows(JSContext *c, JSValueConst t, int n, JSValueConst *v) { SW = n > 7 && JS_IsNumber(v[7]) ? NUM(7) : 320; sky2_rows(pix_of(c, v[0]), pix_of(c, v[1]), NUM(2), NUM(3), NUM(4), NUM(5), NUM(6)); return JS_UNDEFINED; }
static JSValue js_project1(JSContext *c, JSValueConst t, int n, JSValueConst *v) { SW = 320; size_t a, b, o; Cam1 *k = ARG(Cam1, 0, a); float *p = ARG(float, 1, b); int32_t *q = ARG(int32_t, 2, o); if (k && p && q && a >= sizeof *k) project1(k, p, (b < o ? b : o) / 12, q); return JS_UNDEFINED; }   // project1(camera, points, out)
static JSValue js_stage1(JSContext *c, JSValueConst t, int n, JSValueConst *v) { SW = K1.w = n > 9 && JS_IsNumber(v[9]) ? NUM(9) : 320; if (SW < 320 || SW > 1024) return JS_ThrowRangeError(c, "stage1: width");   // stage1(made, x, y, z, vertices, order, pixels, fighters' depth, ramp offset)
    size_t l, e, r; void *p[14]; static const char *names[14] = {"nodes", "np", "kids", "groups", "gp", "gfaces", "faces", "texels", "texat", "ramps", "bounds", "refs", "roots", NULL}; for (int i = 0; names[i]; i++) { JSValue o = JS_GetPropertyStr(c, v[0], names[i]); p[i] = bytes_of(c, o, i == 11 ? &e : i == 12 ? &r : &l); JS_FreeValue(c, o); if (!p[i]) return JS_ThrowTypeError(c, "stage1: %s", names[i]); }
    K1.nodes = p[0]; K1.np = p[1]; K1.kids = p[2]; K1.groups = p[3]; K1.gp = p[4]; K1.gfaces = p[5]; K1.faces = p[6]; K1.texels = p[7]; K1.texat = p[8]; K1.ramps = p[9]; K1.bounds = p[10]; K1.refs = p[11]; K1.roots = p[12]; K1.ne = e / 4; K1.nr = r / 4; if (K1.ne > (int)sizeof K1.seen) return JS_ThrowTypeError(c, "stage too large");
    for (int i = 0; i < 3; i++) K1.pos[i] = NUM(1 + i); K1.v = ARG(int32_t, 4, l); K1.nv = l / 12; K1.order = ARG(int32_t, 5, l); Pix px = pix_of(c, v[6]); K1.px = px.p; K1.actor = NUM(7); K1.offset = NUM(8); K1.n = K1.at = 0; if (px.n < SW * SH || !K1.v) return JS_ThrowTypeError(c, "stage1: pixels"); stage1_begin(); return JS_UNDEFINED; }
static JSValue js_stage1_run(JSContext *c, JSValueConst t, int n, JSValueConst *v) { SW = K1.w; return JS_NewInt32(c, stage1_run()); }
static JSValue js_sky_layer(JSContext *c, JSValueConst t, int n, JSValueConst *v) { SW = n > 7 && JS_IsNumber(v[7]) ? NUM(7) : 320; sky1_layer(pix_of(c, v[0]), pix_of(c, v[1]), NUM(2), NUM(3), NUM(4), NUM(5), NUM(6)); return JS_UNDEFINED; }
static JSValue js_sky_patch(JSContext *c, JSValueConst t, int n, JSValueConst *v) { Pix a = pix_of(c, v[0]), p = pix_of(c, v[2]); int64_t at = NUM(1); int W = n > 3 && JS_IsNumber(v[3]) ? NUM(3) : 320, ex = (W - 320) >> 1; for (int y = 0; y < 39; y++) for (int x = 0; x < 58; x++) { int i = y * 6 * W + ex + 15 + x * 5; pput(a, at + y * 964 + x, ((pget(p, i + 2) & 0x7bde) >> 1) + ((pget(p, i) & 0x7bde) >> 1)); } return JS_UNDEFINED; }
static JSValue js_tint(JSContext *c, JSValueConst t, int n, JSValueConst *v) { Pix p = pix_of(c, v[0]); uint64_t k = (uint64_t)(uint16_t)NUM(1) * 0x1000100010001ull; for (int64_t i = 0; i + 3 < p.n; i += 4) put4(p, i, add5x4(get4(p, i), k)); return JS_UNDEFINED; }
static JSValue js_cloud(JSContext *c, JSValueConst t, int n, JSValueConst *v) { SW = 320;   // cloud(pixels, source, first row, first column, columns, height, width, place of row 0 column 0, step back per row, skip empty): four pixels at a time, with the arcade's carries
    Pix p = pix_of(c, v[0]), s = pix_of(c, v[1]); int y0 = NUM(2), x0 = NUM(3), x1 = NUM(4), h = NUM(5), w = NUM(6), back = NUM(8), stride = n > 9 ? NUM(9) : 320; int64_t at = NUM(7); for (int y = y0; y < h; y++) for (int x = x0; x < x1; x += 4) { int b = (y - y0) * back; uint64_t k = get4(s, (int64_t)y * w + x - b); if (k) { int64_t d = at + (int64_t)y * stride + x - b; put4(p, d, add5x4(get4(p, d), k)); } } return JS_UNDEFINED; }
static JSValue js_panorama(JSContext *c, JSValueConst t, int n, JSValueConst *v) { SW = 320; size_t l; uint8_t *g = ARG(uint8_t, 1, l); Pix o = pix_of(c, v[4]); if (g && l >= 8 && o.n >= SW * SH) panorama2(pix_of(c, v[0]), g, NUM(2), (int32_t)(int64_t)NUM(3), o.p); return JS_UNDEFINED; }
static JSValue js_overlay(JSContext *c, JSValueConst t, int n, JSValueConst *v) { SW = 320; Pix a = pix_of(c, v[0]), b = pix_of(c, v[1]), o = pix_of(c, v[2]); size_t l; uint8_t *al = ARG(uint8_t, 3, l); for (int64_t i = 0; i < a.n && i < b.n && i < o.n && i < (int64_t)l; i++) if (a.p[i] != 0x8000) { o.p[i] = b.p[i]; al[i] = a.p[i] == b.p[i] ? 255 : 128; } return JS_UNDEFINED; }
static JSValue js_canyon_wide(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // canyonWide(pixels, image, sky, descriptor (Int32Array, shaken), pan, scroll, width, EX)
    size_t l; int32_t *d = ARG(int32_t, 3, l); int W = NUM(6); if (d && l >= 68 && W >= 320 && W <= 1920) canyon_wide(pix_of(c, v[0]), pix_of(c, v[1]), pix_of(c, v[2]), d, NUM(4), NUM(5), W, NUM(7)); return JS_UNDEFINED; }
static JSValue js_canyon(JSContext *c, JSValueConst t, int n, JSValueConst *v) { SW = 320; size_t l; int32_t *d = ARG(int32_t, 2, l); if (d && l >= 72) canyon1(pix_of(c, v[0]), pix_of(c, v[1]), d, NUM(3), NUM(4)); return JS_UNDEFINED; }
static JSValue js_quad_verts(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // quadVerts(data, number, x, y, w, h, u0, v0, u1, v1, shear at the top, at the bottom, tint | null: white, flash | null: none): gl.js draw()'s six corners
    size_t l; float *d = ARG(float, 0, l), k[8]; int at = NUM(1) * 72; if (!d || at < 0 || (size_t)(at + 72) * 4 > l) return JS_UNDEFINED; double x = NUM(2), y = NUM(3), w = NUM(4), h = NUM(5), a = NUM(10), b = NUM(11); float u[2] = {NUM(6), NUM(8)}, z[2] = {NUM(7), NUM(9)};
    for (int j = 0; j < 2; j++) if (JS_IsNull(v[12 + j])) for (int i = 0; i < 4; i++) k[j * 4 + i] = !j; else for (int i = 0; i < 4; i++) { JSValue e = JS_GetPropertyUint32(c, v[12 + j], i); double q = NAN; JS_ToFloat64(c, &q, e); JS_FreeValue(c, e); k[j * 4 + i] = q; }
    float px[4] = {x + a, x + w + a, x + b, x + w + b}, py[4] = {y, y, y + h, y + h}; static const int o[6] = {0, 1, 2, 1, 3, 2}; d += at; for (int i = 0; i < 6; i++, d += 12) { int e = o[i]; d[0] = px[e]; d[1] = py[e]; d[2] = u[e & 1]; d[3] = z[e >> 1]; memcpy(d + 4, k, 32); } return JS_UNDEFINED; }
static JSValue js_quad_run(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // quadRun(data, number, rects as Float64 x y w h, first rect, tint r g b a): quadVerts (white, no flash, no shear) for rects from first on, while data has room; how many were written
    size_t l, rl; float *d = ARG(float, 0, l); double *r = ARG(double, 2, rl); int at = NUM(1), first = NUM(3), cap = d ? (int)(l / (72 * 4)) : 0, nr = r ? (int)(rl / 32) : 0, done = 0; float k[8] = {NUM(4), NUM(5), NUM(6), NUM(7), 0, 0, 0, 0}; if (!d || !r || at < 0) return JS_NewInt32(c, 0);
    static const int o[6] = {0, 1, 2, 1, 3, 2}; for (int q = first; q < nr && at < cap; q++, at++, done++) { const double *e = r + q * 4; double x = e[0], y = e[1], w = e[2], h = e[3]; float px[4] = {x, x + w, x, x + w}, py[4] = {y, y, y + h, y + h}; float *o2 = d + (size_t)at * 72;
        for (int i = 0; i < 6; i++, o2 += 12) { int j = o[i]; o2[0] = px[j]; o2[1] = py[j]; o2[2] = j & 1; o2[3] = j >> 1; memcpy(o2 + 4, k, 32); } }
    return JS_NewInt32(c, done); }
static JSValue js_sky_plan(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // skyPlan(commands, literals, sky, animated, plan, count, time, out): planRender of native-sky.js
    size_t cl, pl; int32_t *q = ARG(int32_t, 0, cl), *plan = ARG(int32_t, 4, pl); Pix lit = pix_of(c, v[1]), sky = pix_of(c, v[2]), an = pix_of(c, v[3]), o = pix_of(c, v[7]); int count = NUM(5); double time = NUM(6); if (!q || !plan || !o.p) return JS_UNDEFINED; if (count > (int)(pl / 4)) count = pl / 4; memset(o.p, 0, o.n * 2);
    double m = fmod(fmod(trunc(time), 196) + 196, 196); int64_t phase = (int64_t)floor(m / 4) * 40 * 324;
    for (int p = 0; p < count; p++) { int64_t at = (int64_t)plan[p] * 5; if (at < 0 || at + 5 > (int64_t)(cl / 4)) continue; const int32_t *k = q + at; int kind = k[0], len = k[3]; int64_t d = k[1], s = k[2], e = k[4]; if (d < 0) continue; if (d + len > o.n) len = o.n - d; uint16_t *w = o.p + d;
        if (kind == 0) { s += e != 2147483647 ? (int64_t)fmod(trunc(time * 16 / (double)(e + 110)), 320) : 0; for (int x = 0; x < len; x++) w[x] = pget(sky, s + x); } else if (kind == 1) for (int x = 0; x < len; x++) w[x] = pget(o, s + x); else if (kind == 2) for (int x = 0; x < len; x++) w[x] = (((pget(o, s + x) + 0x421) & 0x7bde) + (pget(o, s + x + 1) & 0x7bde)) >> 1;
        else if (kind == 3) for (int x = 0; x < len; x++) w[x] = (pget(o, s) >> 1 & 0x3def) + (pget(o, e) >> 1 & 0x3def); else if (kind == 4) memset(w, 0, len > 0 ? len * 2 : 0); else if (kind == 5) for (int x = 0; x < len; x++) w[x] = pget(lit, s + x); else if (kind == 6) for (int x = 0; x < len; x++) w[x] = pget(an, phase + s + x); } return JS_UNDEFINED; }
static int32_t varint(const uint8_t *b, size_t n, size_t *i) { uint32_t v = 0; int s = 0; uint8_t k; do { k = *i < n ? b[(*i)++] : 0; v |= (uint32_t)(k & 127) << (s & 31); s += 7; } while (k & 128); return (int32_t)(v >> 1 ^ -(v & 1)); }
static JSValue js_plan_decode(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // planDecode(bytes, out, blocks | null, offsets | null) -> count: decodePlan of native-sky.js
    size_t bl, ol, kl = 0, fl = 0; uint8_t *b = ARG(uint8_t, 0, bl), *k = ARG(uint8_t, 2, kl); int32_t *o = ARG(int32_t, 1, ol), *f = ARG(int32_t, 3, fl); if (!b || !o) return JS_NewInt32(c, 0); size_t m = 0, cap = ol / 4; int32_t was = 0; for (size_t i = 0; i < bl;) { was += varint(b, bl, &i); if (!k) { if (m < cap) o[m] = was; m++; continue; } if (!f || was < 0 || (size_t)was * 2 + 1 >= fl / 4) continue; size_t at = f[was * 2], end = at + f[was * 2 + 1]; int32_t id = 0; if (end > kl) end = kl; while (at < end) { id += varint(k, kl, &at); if (m < cap) o[m] = id; m++; } } return JS_NewInt32(c, m); }
static JSValue js_beam_row(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // beamRow(pixels, y, left, right, colours): row of native-lamp-beam-ki2.js
    Pix fb = pix_of(c, v[0]), col = pix_of(c, v[4]); int y = NUM(1); int32_t l = NUM(2), r = NUM(3); int64_t wide = (int64_t)r - l; if (y < 0 || y >= 240 || wide <= 0) return JS_UNDEFINED; uint32_t whole = (uint32_t)i32(wide) >> 16; if (!whole) return JS_UNDEFINED; int64_t st = 0x200000 / whole, u = 0; int a = l >> 16, b = r >> 16; if (a == b) return JS_UNDEFINED; if (l < 0) { if (b <= 0) return JS_UNDEFINED; while (a < 0) { a++; u += st; if (a == b) return JS_UNDEFINED; } } int end = r >= 0x1400000 ? 320 : b;
    for (int x = a; x < end; x++, u += st) { int k = pget(col, (uint32_t)u >> 16); int64_t i = y * 320 + x; int p = pget(fb, i), q = (int16_t)p + (int16_t)k, ca = ((p ^ k) ^ q) & 0x8420; pput(fb, i, q | (ca - (ca >> 5))); } return JS_UNDEFINED; }
static JSValue js_box(JSContext *c, JSValueConst t, int n, JSValueConst *v) { Pix p = pix_of(c, v[0]); int b[4] = {320, 240, -1, -1}; for (int64_t i = 0; i < p.n && i < 76800; i++) if (p.p[i]) { int x = i % 320, y = i / 320; if (x < b[0]) b[0] = x; if (x > b[2]) b[2] = x; if (y < b[1]) b[1] = y; if (y > b[3]) b[3] = y; } JSValue r = JS_NewArray(c); for (int i = 0; i < 4; i++) JS_SetPropertyUint32(c, r, i, JS_NewInt32(c, b[i])); return r; }   // box(pixels) -> [x0, y0, x1, y1] of what is not black
static JSValue js_box_pixels(JSContext *c, JSValueConst t, int n, JSValueConst *v) { Pix p = pix_of(c, v[0]); size_t l; uint8_t *d = ARG(uint8_t, 5, l); int bx = NUM(1), by = NUM(2), w = NUM(3), h = NUM(4); if (d && l >= 307200) for (int y = 0; y < h && y < 240; y++) for (int x = 0; x < w && x < 320; x++) { unsigned k = pget(p, (by + y) * 320 + bx + x); uint8_t *o = d + (y * 320 + x) * 4; for (int j = 0; j < 3; j++) o[j] = lrint((k >> j * 5 & 31) * 255 / 31.0); o[3] = 255; } return JS_UNDEFINED; }   // boxPixels(pixels, x, y, w, h, rgba 320 wide)
static JSValue js_ki2_draw(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // ki2Draw(pool, rawDepth | undefined, special chunk, character chunk, order): native-stage-particles-ki2.js drawList, the same objects (boot.js)
    size_t l; uint8_t *pool = ARG(uint8_t, 0, l); JSValue r = JS_NewArray(c); if (!pool) return r; bool deep = JS_IsObject(v[1]); int k = 0;
    static const char *names[] = {"slot", "type", "scaleX", "scaleY", "maskFrame", "bank", "chunk", "frame", "palette", "blend", "fade", "scale", "x", "z", "y", "flip", "order"}; enum { NN = 17 }; JSAtom at[NN]; for (int i = 0; i < NN; i++) at[i] = JS_NewAtom(c, names[i]);
    JSValue sBoot = JS_NewString(c, "boot"), sSpec = JS_NewString(c, "stage-special"), sChar = JS_NewString(c, "character"), sStage = JS_NewString(c, "stage"), bSpec = JS_NewString(c, "special"), bNorm = JS_NewString(c, "normal"), bAdd = JS_NewString(c, "add");
    for (size_t slot = 0; (slot + 1) * 28 <= l; slot++) { const uint8_t *f = pool + slot * 28; int type = f[0] & 127; if (!(type == 7 || (type >= 10 && type <= 16))) continue;
        int palette = f[3], life = f[1], anim = f[24]; bool normal = type != 16 && palette >= 128;
        int32_t raw = 0x100000; if (deep) { JSValue e = JS_GetPropertyUint32(c, v[1], (uint32_t)slot); if (!JS_IsUndefined(e)) JS_ToInt32(c, &raw, e); JS_FreeValue(c, e); }
        int32_t depth = raw >> 9; if (type == 7 && life < 8) depth = (int32_t)((uint32_t)depth * (uint32_t)life) >> 3;
        int64_t dd; if (type == 10 || type == 11) dd = (int64_t)((uint32_t)depth >> 1); else if (type == 12 || type == 13 || type == 14) dd = (int32_t)((uint32_t)depth << 1); else if (type == 15) { int32_t d2 = (int32_t)((uint32_t)depth << 1); dd = (int32_t)(uint32_t)((int64_t)d2 + (int64_t)((uint32_t)d2 >> 1)); } else dd = depth;
        if (normal) dd = (int32_t)((uint32_t)(int32_t)(uint32_t)dd << 1); double scale = (double)((uint32_t)(int32_t)(uint32_t)dd >> 1);
        JSAtom ka[NN]; JSValue va[NN]; int m = 0;
        #define PUT(i, val) (ka[m] = at[i], va[m++] = (val))
        PUT(0, JS_NewInt32(c, (int)slot)); PUT(1, JS_NewInt32(c, type)); PUT(2, JS_NewFloat64(c, scale)); PUT(3, JS_NewFloat64(c, scale)); if (type == 16) PUT(4, JS_NewInt32(c, ((anim & 248) >> 2) + 3));
        PUT(5, JS_DupValue(c, type == 7 || type == 14 ? sBoot : type == 15 ? sSpec : type == 16 ? sChar : sStage));
        PUT(6, type == 10 ? JS_NewInt32(c, 10) : type == 11 ? JS_NewInt32(c, 11) : type == 12 || type == 13 ? JS_NewInt32(c, f[25]) : type == 7 || type == 14 ? JS_NewInt32(c, 6) : type == 15 ? JS_DupValue(c, v[2]) : JS_DupValue(c, v[3]));
        PUT(7, JS_NewInt32(c, type == 7 || type == 14 ? 1 : type == 16 ? ((anim & 248) >> 2) + 1 : ((anim & 252) >> 2) + 1)); PUT(8, type == 16 ? JS_NULL : JS_NewInt32(c, normal ? palette & 127 : palette));
        PUT(9, JS_DupValue(c, type == 16 ? bSpec : normal ? bNorm : bAdd)); PUT(10, JS_NewInt32(c, type == 12 || type == 13 ? 16 : type == 7 ? (life < 16 ? (life ^ 15) << 1 : 0) : type == 14 ? ((life ^ 15) << 1) & 255 : 0));
        PUT(11, JS_NewFloat64(c, (type == 10 || type == 11 ? .5 : type == 12 || type == 13 || type == 14 ? 2 : type == 15 ? 3 : 1) * (normal ? 2 : 1)));
        PUT(12, JS_NewInt32(c, (int32_t)(f[4] | f[5] << 8 | f[6] << 16 | (uint32_t)f[7] << 24))); PUT(13, JS_NewInt32(c, (int32_t)(f[8] | f[9] << 8 | f[10] << 16 | (uint32_t)f[11] << 24))); PUT(14, JS_NewInt32(c, (int32_t)(f[12] | f[13] << 8 | f[14] << 16 | (uint32_t)f[15] << 24)));
        PUT(15, JS_NewBool(c, (int8_t)f[27] < 0)); PUT(16, JS_DupValue(c, v[4]));
        #undef PUT
        JS_SetPropertyUint32(c, r, k++, JS_NewObjectFrom(c, m, ka, va)); }
    for (int i = 0; i < NN; i++) JS_FreeAtom(c, at[i]); JSValue ss[] = {sBoot, sSpec, sChar, sStage, bSpec, bNorm, bAdd}; for (int i = 0; i < 7; i++) JS_FreeValue(c, ss[i]); return r; }
static JSValue js_used(JSContext *c, JSValueConst t, int n, JSValueConst *v) { size_t l; uint8_t *p = ARG(uint8_t, 0, l); JSValue r = JS_NewArray(c); int k = 0; for (size_t i = 0; p && i + 28 <= l; i += 28) { int q = p[i] & 127; if (q == 7 || (q >= 10 && q <= 16)) JS_SetPropertyUint32(c, r, k++, JS_NewInt32(c, i / 28)); } return r; }   // used(particle pool) -> slots in use
// The collector walks every object (0.2 s on the PC in a fight, more on the Switch): boot.js runs it where nobody sees it, on
// its own it only starts once the script holds GC_LIMIT (reference counting frees nearly everything without it).
#define GC_LIMIT ((size_t)900 << 20)
void JS_NxGC(JSRuntime *rt, double *o);   // third/quickjs/quickjs.c (KI port)
static JSValue js_gc_info(JSContext *c, JSValueConst t, int n, JSValueConst *v) { double o[5]; JS_NxGC(JS_GetRuntime(c), o); JSValue r = JS_NewArray(c); for (int i = 0; i < 5; i++) JS_SetPropertyUint32(c, r, i, JS_NewFloat64(c, o[i])); return r; }   // gcInfo() -> [automatic collections, their ms, the last one's ms, bytes now, next at]
static JSValue js_gc(JSContext *c, JSValueConst t, int n, JSValueConst *v) { double a = now_ms(); JSRuntime *rt = JS_GetRuntime(c); JS_RunGC(rt); JS_SetGCThreshold(rt, GC_LIMIT); return JS_NewFloat64(c, now_ms() - a); }
static JSValue js_springs(JSContext *c, JSValueConst t, int n, JSValueConst *v) { size_t l; float *m = ARG(float, 0, l); if (m && l >= 42 * 48) springs(m, NUM(1), NUM(2), NUM(3), JS_ToBool(c, v[4])); return JS_UNDEFINED; }   // springs(nodes, passes, dt, damping, flat)
// Direct Stream art (js/render/direct-stream.js decodeFrame / decodeAdditive, the same checks in the same order):
// artFrame(block, offset, palette rgb bytes, 0 palette frame | 1 additive) -> [x, y, w, h, rgba ArrayBuffer], or null
// where the script would throw (not a frame, a bad row ...)
static JSValue js_art_frame(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    size_t len, pl; const uint8_t *b = ARG(uint8_t, 0, len), *pal = ARG(uint8_t, 2, pl); int64_t off = NUM(1); int add = NUM(3);
    if (!b || !pal || off < 0 || off + 8 > (int64_t)len || pl < (add ? 48 : 128) * 3) return JS_NULL;
    int x = (int16_t)(b[off] | b[off + 1] << 8), y = (int16_t)(b[off + 2] | b[off + 3] << 8), w = b[off + 4] | b[off + 5] << 8, h = b[off + 6] | b[off + 7] << 8;
    if (!(w >= 1 && w <= 400 && h >= 1 && h <= 320)) return JS_NULL;
    int64_t p = off + 8, L = len; int W = add ? w : w + 2; uint8_t *rgba = calloc((size_t)W * h, 4), *idx = add ? NULL : calloc((size_t)W * h, 2), *al = idx ? idx + (size_t)W * h : NULL; if (!rgba || (!add && !idx)) { free(rgba); free(idx); return JS_NULL; }
#define BAD do { free(rgba); free(idx); return JS_NULL; } while (0)
    for (int row = 0; row < h; row++) {
        if (p >= L) BAD; int64_t end = p + b[p];
        if (add) {
            if (b[p] < 1 || end > L) BAD; if (b[p] == 1) { p = end; continue; }
            int64_t q = p + 1, cx = b[q++];
            while (q < end) { int u = b[q++]; if (!u) { if (q >= end) BAD; cx += b[q++]; continue; }
                int k = (u & 7) + 1; const uint8_t *col = pal + (16 + (u >> 3)) * 3;
                for (int i = 0; i < k; i++) { if (!(cx + i >= 0 && cx + i < w)) BAD; uint8_t *o = rgba + ((int64_t)(h - 1 - row) * w + cx + i) * 4; o[0] = col[0]; o[1] = col[1]; o[2] = col[2]; o[3] = 255; }
                cx += k; }
        } else {
            if (end > L || b[p] == 0) BAD; int64_t q = p + 1, cx = 1;
            while (q < end) {
                if (q + 3 > end) BAD; int fl = b[q], k = b[q + 2]; cx += b[q + 1];
                if (q + 3 + k > end) BAD; if (cx < 1 || cx + k > w + 1) BAD;
                for (int i = 0; i < k; i++) if (b[q + 3 + i] & 1) BAD;
#define PUT(px, ci, a) do { int64_t X_ = (px); if (X_ >= 0 && X_ < W) { size_t o_ = (size_t)(h - 1 - row) * W + X_; idx[o_] = (ci); al[o_] = (a); } } while (0)
                if (k) { int lb = (fl >> 1) & 3, rb = (fl >> 3) & 3; if (lb) PUT(cx - 1, b[q + 3] >> 1, lb); for (int i = 0; i < k; i++) PUT(cx + i, b[q + 3 + i] >> 1, 4); if (rb) PUT(cx + k, b[q + 3 + k - 1] >> 1, rb); }
#undef PUT
                cx += k; q += 3 + k;
            }
        }
        p = end;
    }
#undef BAD
    if (!add) for (size_t o = 0, m = (size_t)W * h; o < m; o++) if (al[o]) { const uint8_t *col = pal + idx[o] * 3; uint8_t *d = rgba + o * 4; d[0] = col[0]; d[1] = col[1]; d[2] = col[2]; d[3] = al[o] * 255 / 4; }
    free(idx); JSValue r = JS_NewArray(c); JS_SetPropertyUint32(c, r, 0, JS_NewInt32(c, x)); JS_SetPropertyUint32(c, r, 1, JS_NewInt32(c, y)); JS_SetPropertyUint32(c, r, 2, JS_NewInt32(c, W)); JS_SetPropertyUint32(c, r, 3, JS_NewInt32(c, h));
    JS_SetPropertyUint32(c, r, 4, JS_NewArrayBufferCopy(c, rgba, (size_t)W * h * 4)); free(rgba); return r; }
static JSValue js_alpha555(JSContext *c, JSValueConst t, int n, JSValueConst *v) { size_t l; js_rgb555(c, t, 2, (JSValueConst[]){v[0], v[2]}); uint8_t *a = ARG(uint8_t, 1, l), *d = ARG(uint8_t, 2, l); if (a && d) for (size_t i = 0; i < l / 4; i++) d[i * 4 + 3] = a[i]; return JS_UNDEFINED; }   // alpha555(u16 pixels, alpha, rgba)

// ---- canvas paths ----
static JSValue js_path(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // path(points, starts (negative: closed, as ~start), w, h, even-odd, stroke width | 0, join, cap, dash Float32Array | null) -> {x, y, w, h, alpha} | null
    size_t l, sl, dl = 0; float *p = (float *)bytes_of(c, v[0], &l); int32_t *s = (int32_t *)bytes_of(c, v[1], &sl); int total = l / 8, subs = sl / 4, W = NUM(2), H = NUM(3); bool eo = JS_ToBool(c, v[4]); float w = NUM(5); int join = NUM(6), cap = NUM(7); float *dash = JS_IsObject(v[8]) ? (float *)bytes_of(c, v[8], &dl) : NULL; int dn = dl / 4; if (!p || !s) return JS_NULL; Outline o = {.x0 = 1e9, .y0 = 1e9, .x1 = -1e9, .y1 = -1e9}; Segs g = {0}; bool round = w > 0 && join == 1 && cap == 1 && !strstr(query, "nocapsule");   // round joins and caps: capsules (paint.h)
    for (int i = 0; i < subs; i++) { bool closed = s[i] < 0; int a = closed ? ~s[i] : s[i], b = i + 1 < subs ? (s[i + 1] < 0 ? ~s[i + 1] : s[i + 1]) : total, k = b - a; const float *q = p + a * 2; if (k < 1) continue; if (w <= 0) { for (int j = 0; j < k; j++) { const float *e = q + (j + 1) % k * 2; outline_line(&o, q[j * 2], q[j * 2 + 1], e[0], e[1]); } continue; }
        if (round) { if (!dn) { segs_line(&g, q, k, closed); continue; } } else if (!dn) { stroke_line(&o, q, k, closed, w, join, cap); continue; } float *piece = malloc((k + 2) * 8 + 16); int m = 0, di = 0; float left = dash[0]; bool on = true; piece[0] = q[0]; piece[1] = q[1]; m = 1; int segs = closed ? k : k - 1; for (int j = 0; j < segs; j++) { float ax = q[j * 2], ay = q[j * 2 + 1], bx = q[(j + 1) % k * 2], by = q[(j + 1) % k * 2 + 1], L = hypotf(bx - ax, by - ay), at = 0; int guard = 0; while (L - at > left && guard++ < 20000) { at += left; float x = ax + (bx - ax) * at / L, y = ay + (by - ay) * at / L; if (on) { piece[m * 2] = x; piece[m * 2 + 1] = y; if (round) segs_line(&g, piece, m + 1, false); else stroke_line(&o, piece, m + 1, false, w, join, cap); } on = !on; piece[0] = x; piece[1] = y; m = 1; di = (di + 1) % dn; left = fmaxf(dash[di], .01f); } left -= L - at; if (on) { piece[m * 2] = bx; piece[m * 2 + 1] = by; m++; } } if (on && m > 1) { if (round) segs_line(&g, piece, m, false); else stroke_line(&o, piece, m, false, w, join, cap); } free(piece); }
    int x, y, aw, ah; uint8_t *a = round ? capsules_fill(&g, w / 2, W, H, &x, &y, &aw, &ah) : outline_fill(&o, W, H, eo, &x, &y, &aw, &ah); free(o.e); free(g.s); if (!a) return JS_NULL; JSValue r = JS_NewObject(c); JS_SetPropertyStr(c, r, "x", JS_NewInt32(c, x)); JS_SetPropertyStr(c, r, "y", JS_NewInt32(c, y)); JS_SetPropertyStr(c, r, "w", JS_NewInt32(c, aw)); JS_SetPropertyStr(c, r, "h", JS_NewInt32(c, ah)); JS_SetPropertyStr(c, r, "alpha", JS_NewArrayBufferCopy(c, a, (size_t)aw * ah)); free(a); return r; }
static void tiles_mark(uint8_t *tl, int ow, int bx0, int by0, int bx1, int by1, const float *q, float R) {   // the 8 x 8 tiles capsule_stamp's box touches (the same box)
    int xa = (int)floorf(fminf(q[0], q[2]) - R), xb = (int)ceilf(fmaxf(q[0], q[2]) + R), ya = (int)floorf(fminf(q[1], q[3]) - R), yb = (int)ceilf(fmaxf(q[1], q[3]) + R); if (xa < bx0) xa = bx0; if (ya < by0) ya = by0; if (xb > bx1) xb = bx1; if (yb > by1) yb = by1;
    if (xb <= xa || yb <= ya) return; int tw = (ow + 7) / 8; for (int ty = (ya - by0) / 8; ty <= (yb - 1 - by0) / 8; ty++) memset(tl + (size_t)ty * tw + (xa - bx0) / 8, 1, (xb - 1 - bx0) / 8 - (xa - bx0) / 8 + 1); }
// stroke_prefix(points, starts, w, h, width, on, off, state {}): a round-joined, round-capped stroke dashed [on, off] where every
// subpath is no longer than on + off, so only its first `on` shows: the title traces its logo this way, `on` growing each frame.
// state keeps the coverage of the whole path's box and how far it is drawn; a longer `on` adds only the segments past that
// (the union of capsules is the same either way). Returns {x, y, w, h, alpha} (alpha: state's own buffer), null when
// nothing shows, undefined when the path does not fit the case (the caller strokes it as usual).
static JSValue js_stroke_prefix(JSContext *c, JSValueConst t, int n, JSValueConst *v) {
    size_t l, sl; float *p = (float *)bytes_of(c, v[0], &l); int32_t *s = (int32_t *)bytes_of(c, v[1], &sl); if (!p || !s) return JS_UNDEFINED; int total = l / 8, subs = sl / 4, W = NUM(2), H = NUM(3); float w = NUM(4), on = NUM(5), off = NUM(6), r = w / 2, R = r + .5f; JSValueConst st = v[7];
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; for (int i = 0; i < subs; i++) { bool closed = s[i] < 0; int a = closed ? ~s[i] : s[i], b = i + 1 < subs ? (s[i + 1] < 0 ? ~s[i + 1] : s[i + 1]) : total, k = b - a; if (k < 1) continue; const float *q = p + a * 2; float len = 0;
        for (int j = 0; j < k; j++) { x0 = fminf(x0, q[j * 2]); x1 = fmaxf(x1, q[j * 2]); y0 = fminf(y0, q[j * 2 + 1]); y1 = fmaxf(y1, q[j * 2 + 1]); } int segs = closed ? k : k - 1; for (int j = 0; j < segs; j++) len += hypotf(q[(j + 1) % k * 2] - q[j * 2], q[(j + 1) % k * 2 + 1] - q[j * 2 + 1]); if (len > on + off) return JS_UNDEFINED; }
    int bx0 = (int)floorf(fmaxf(x0 - r - 1, 0)), by0 = (int)floorf(fmaxf(y0 - r - 1, 0)), bx1 = (int)ceilf(fminf(x1 + r + 1, W)), by1 = (int)ceilf(fminf(y1 + r + 1, H)); if (bx1 <= bx0 || by1 <= by0) return JS_NULL; int ow = bx1 - bx0, oh = by1 - by0;
    JSValue buf = JS_GetPropertyStr(c, st, "alpha"); size_t bl = 0; uint8_t *out = JS_IsObject(buf) ? bytes_of(c, buf, &bl) : NULL; double done = 0; { JSValue d = JS_GetPropertyStr(c, st, "done"); JS_ToFloat64(c, &done, d); JS_FreeValue(c, d); }
    int32_t sx = -1, sy = -1, sw = -1; { JSValue q; q = JS_GetPropertyStr(c, st, "x"); JS_ToInt32(c, &sx, q); JS_FreeValue(c, q); q = JS_GetPropertyStr(c, st, "y"); JS_ToInt32(c, &sy, q); JS_FreeValue(c, q); q = JS_GetPropertyStr(c, st, "w"); JS_ToInt32(c, &sw, q); JS_FreeValue(c, q); }
    if (!out || bl != (size_t)ow * oh || sx != bx0 || sy != by0 || sw != ow || on < done) { JS_FreeValue(c, buf); uint8_t *z = calloc((size_t)ow, oh); buf = JS_NewArrayBufferCopy(c, z, (size_t)ow * oh); free(z); out = bytes_of(c, buf, &bl); done = 0;
        { size_t tn = (size_t)((ow + 7) / 8) * ((oh + 7) / 8); uint8_t *tz = calloc(tn, 1); JS_SetPropertyStr(c, buf, "tiles_", JS_NewArrayBufferCopy(c, tz, tn)); free(tz); }   // 8 x 8 tiles of it, 1 once drawn in: pour() steps over the rest
        JS_SetPropertyStr(c, st, "alpha", JS_DupValue(c, buf)); JS_SetPropertyStr(c, st, "x", JS_NewInt32(c, bx0)); JS_SetPropertyStr(c, st, "y", JS_NewInt32(c, by0)); JS_SetPropertyStr(c, st, "w", JS_NewInt32(c, ow)); JS_SetPropertyStr(c, st, "h", JS_NewInt32(c, oh)); }
    uint8_t *tl = NULL; { JSValue tv = JS_GetPropertyStr(c, buf, "tiles_"); size_t tn = 0; if (JS_IsObject(tv)) tl = bytes_of(c, tv, &tn); if (tn != (size_t)((ow + 7) / 8) * ((oh + 7) / 8)) tl = NULL; JS_FreeValue(c, tv); }
#define capsule_stamp(o_, ow_, bx0_, by0_, bx1_, by1_, q_, R_) do { capsule_stamp(o_, ow_, bx0_, by0_, bx1_, by1_, q_, R_); if (tl) tiles_mark(tl, ow_, bx0_, by0_, bx1_, by1_, q_, R_); } while (0)
    // each subpath from `done` to `on` along it (a dash starts again on every subpath)
    for (int i = 0; i < subs && on > done; i++) { bool closed = s[i] < 0; int a = closed ? ~s[i] : s[i], b = i + 1 < subs ? (s[i + 1] < 0 ? ~s[i + 1] : s[i + 1]) : total, k = b - a; if (k < 1) continue; const float *q = p + a * 2;
        if (k == 1 || (!closed && k == 2 && q[0] == q[2] && q[1] == q[3])) { if (done == 0) { float d[4] = {q[0], q[1], q[0], q[1]}; capsule_stamp(out, ow, bx0, by0, bx1, by1, d, R); } continue; }
        float at = 0; int segs = closed ? k : k - 1; for (int j = 0; j < segs && at < on; j++) { float ax = q[j * 2], ay = q[j * 2 + 1], ex = q[(j + 1) % k * 2], ey = q[(j + 1) % k * 2 + 1], L = hypotf(ex - ax, ey - ay), end = at + L;
            if (end > done && L > 0) { float t0 = done > at ? (done - at) / L : 0, t1 = on < end ? (on - at) / L : 1; float sa[2] = {ax + (ex - ax) * t0, ay + (ey - ay) * t0}, sb[2] = {ax + (ex - ax) * t1, ay + (ey - ay) * t1};
                float dx = sb[0] - sa[0], dy = sb[1] - sa[1], SL = sqrtf(dx * dx + dy * dy); int m = SL > 12 ? (int)ceilf(SL / 12) : 1; for (int z = 0; z < m; z++) { float d[4] = {sa[0] + dx * z / m, sa[1] + dy * z / m, sa[0] + dx * (z + 1) / m, sa[1] + dy * (z + 1) / m}; capsule_stamp(out, ow, bx0, by0, bx1, by1, d, R); } }
            else if (done == 0 && L == 0 && j == 0) { float d[4] = {ax, ay, ax, ay}; capsule_stamp(out, ow, bx0, by0, bx1, by1, d, R); }
            at = end; } }
#undef capsule_stamp
    if (on > done) done = on; JS_SetPropertyStr(c, st, "done", JS_NewFloat64(c, done));
    JSValue res = JS_NewObject(c); JS_SetPropertyStr(c, res, "x", JS_NewInt32(c, bx0)); JS_SetPropertyStr(c, res, "y", JS_NewInt32(c, by0)); JS_SetPropertyStr(c, res, "w", JS_NewInt32(c, ow)); JS_SetPropertyStr(c, res, "h", JS_NewInt32(c, oh)); JS_SetPropertyStr(c, res, "alpha", buf); return res; }
// ---- pour core begin: the pixels of pour() (the benchmark in the scratchpad builds this part alone)
static bool pour_slow;
static void pour_px(uint8_t *d, int W, int H, int x0, int y0, const uint8_t *a, int w, int h, const float *p, float op, int mode, const uint8_t *clip, float blur, const uint8_t *tiles) { uint8_t *own = NULL;
    if (a && blur > .3f) { int m = ceilf(blur * 3); own = calloc((size_t)(w + 2 * m) * (h + 2 * m), 1); for (int y = 0; y < h; y++) memcpy(own + (size_t)(y + m) * (w + 2 * m) + m, a + (size_t)y * w, w); w += 2 * m; h += 2 * m; x0 -= m; y0 -= m; blur_alpha(own, w, h, blur); a = own; }
    int kind = p[0], sn = p[6]; const float *st = p + 7; float lx = p[4] - p[2], ly = p[5] - p[3], ll = lx * lx + ly * ly, cc[4]; memcpy(cc, st + 1, 16); bool whole = mode == SRC_IN || mode == DST_IN || mode == COPY; static float table[257][4]; if (kind) for (int i = 0; i <= 256; i++) stops_at(st, sn, i / 256.f, table[i]);
    int ya = whole ? 0 : y0 < 0 ? 0 : y0, yb = whole ? H : y0 + h > H ? H : y0 + h, xa = whole ? 0 : x0 < 0 ? 0 : x0, xb = whole ? W : x0 + w > W ? W : x0 + w;
    // a solid colour through a coverage (strokes, glyphs; the title's traced outline is 51 a frame, most of each box empty): only
    // the coverage's own rows and columns, empty bytes stepped over eight at a time, the alpha of each coverage level from a table,
    // the blend chosen once. The same pixels as the general loop below. ?nopourfast: always that loop
    if (a && !clip && !whole && !kind && !pour_slow) {
        const int R = cc[0], G = cc[1], B = cc[2]; const float qa = cc[3] * op; int at[256]; uint32_t pm[256]; for (int i = 0; i < 256; i++) { int al = at[i] = (int)(qa * i + .5f);
            pm[i] = al <= 0 ? 0 : (uint32_t)((R * al + 127) / 255) | (uint32_t)((G * al + 127) / 255) << 8 | (uint32_t)((B * al + 127) / 255) << 16 | (uint32_t)(al > 255 ? 255 : al) << 24; }
        // the coverage's rows [ry0, ry1) and columns [rx0, rx1) on the canvas; with tiles (8 x 8 of the coverage, 0 where it is empty: strokePrefix) only theirs
        const int rx0 = xa - x0, rx1 = xb - x0, ry0 = ya - y0, ry1 = yb - y0, tw = (w + 7) / 8, th = (h + 7) / 8; if (own) tiles = NULL;
#define POUR_SPAN(ry, xs, xe, ...) { const uint8_t *ar = a + (size_t)(ry) * w; uint8_t *er = d + ((size_t)((ry) + y0) * W + x0) * 4; int x = (xs); \
            for (; x + 8 <= (xe); x += 8) { uint64_t z; memcpy(&z, ar + x, 8); if (!z) continue; for (int j = x; j < x + 8; j++) if (ar[j]) { uint8_t *e = er + j * 4; int k = ar[j]; __VA_ARGS__; } } \
            for (; x < (xe); x++) if (ar[x]) { uint8_t *e = er + x * 4; int k = ar[x]; __VA_ARGS__; } }
#define POUR_ROWS(...) if (tiles) { for (int ty = ry0 / 8; ty < th && ty * 8 < ry1; ty++) { const uint8_t *tr = tiles + (size_t)ty * tw; int ya_ = ty * 8 > ry0 ? ty * 8 : ry0, yb_ = ty * 8 + 8 < ry1 ? ty * 8 + 8 : ry1; \
                for (int tx = rx0 / 8; tx < tw && tx * 8 < rx1; tx++) { if (!tr[tx]) continue; int xs = tx * 8 > rx0 ? tx * 8 : rx0, xe = tx * 8 + 8 < rx1 ? tx * 8 + 8 : rx1; for (int ry = ya_; ry < yb_; ry++) POUR_SPAN(ry, xs, xe, __VA_ARGS__) } } } \
            else for (int ry = ry0; ry < ry1; ry++) POUR_SPAN(ry, rx0, rx1, __VA_ARGS__)
        // PLUS_PM: four saturating byte sums at once (the low seven bits added, the top bits and carries put back, a carry out fills the byte)
        if (mode == PLUS_PM) POUR_ROWS({ uint32_t u, v = pm[k]; memcpy(&u, e, 4); uint32_t t = (u & 0x7F7F7F7Fu) + (v & 0x7F7F7F7Fu), m = (u ^ v) & 0x80808080u, cy = ((u & v) | (m & t)) & 0x80808080u; u = (t ^ m) | ((cy >> 7) * 0xFF); memcpy(e, &u, 4); })
        else if (mode == LIGHTER) POUR_ROWS(mixpx(LIGHTER, e, R, G, B, at[k])) else if (mode == OVER) POUR_ROWS(mixpx(OVER, e, R, G, B, at[k])) else POUR_ROWS(mixpx(mode, e, R, G, B, at[k]))
#undef POUR_ROWS
#undef POUR_SPAN
        free(own); return; }
    // a linear gradient along x only (ly 0) is the same on every row: its stop per column comes from the same sum, once
    const float **qcol = NULL; if (kind == 1 && ly == 0 && ll > 0 && xb > xa) { qcol = malloc((xb - xa) * sizeof *qcol); for (int x = xa; x < xb; x++) { float X = x + .5f, Y = ya + .5f, u = ((X - p[2]) * lx + (Y - p[3]) * ly) / ll; qcol[x - xa] = table[u <= 0 ? 0 : u >= 1 ? 256 : (int)(u * 256)]; } }
    const float *qrow = NULL; bool vert = kind == 1 && lx == 0 && ll > 0;   // a linear gradient along y only: its stop is the same along a row
    bool sparse = a && !whole && !clip;   // coverage of a stroke is mostly empty: runs of eight clear bytes are stepped over
    for (int y = ya; y < yb; y++) { uint8_t *e = d + ((size_t)y * W + xa) * 4; qrow = NULL; const uint8_t *arow = sparse && y - y0 >= 0 && y - y0 < h ? a + (size_t)(y - y0) * w : NULL; if (sparse && !arow) continue;
        for (int x = xa; x < xb; x++, e += 4) { if (arow) { int ax = x - x0; if (ax >= 0 && !arow[ax]) { while (x + 8 < xb && ax + 8 <= w) { uint64_t z; memcpy(&z, arow + ax, 8); if (z) break; x += 8; ax += 8; e += 32; } if (!arow[ax < w ? ax : w - 1] || ax >= w) continue; } } if (mode == DST_IN && !e[3]) continue; int ax = x - x0, ay = y - y0, k = ax < 0 || ay < 0 || ax >= w || ay >= h ? 0 : a ? a[(size_t)ay * w + ax] : 255; if (clip) k = k * clip[(size_t)y * W + x] / 255; if (!k && (!whole || (clip && !clip[(size_t)y * W + x]))) continue;
            const float *q = cc; if (qcol) q = qcol[x - xa]; else if (vert) { if (!qrow) { float Y = y + .5f, u = ((Y - p[3]) * ly) / ll; qrow = table[u <= 0 ? 0 : u >= 1 ? 256 : (int)(u * 256)]; } q = qrow; } else if (kind) { float X = x + .5f, Y = y + .5f, u = kind == 1 ? (ll > 0 ? ((X - p[2]) * lx + (Y - p[3]) * ly) / ll : 0) : hypotf((X - p[2]) / fmaxf(p[4], .01f), (Y - p[3]) / fmaxf(p[5], .01f)); q = table[u <= 0 ? 0 : u >= 1 ? 256 : (int)(u * 256)]; } float z = q[3] * op * k; mixpx(mode, e, q[0], q[1], q[2], (int)(z + .5f)); } }
    free(qcol);
    free(own); }
// ---- pour core end
static JSValue js_pour(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // pour(pixels, w, h, x, y, alpha | null, aw, ah, paint (paint.h), opacity, op, clip coverage | null, blur): straight alpha canvas
    size_t l, al = 0; uint8_t *d = bytes_of(c, v[0], &l), *a = JS_IsObject(v[5]) ? bytes_of(c, v[5], &al) : NULL; int W = NUM(1), H = NUM(2), x0 = NUM(3), y0 = NUM(4), w = NUM(6), h = NUM(7); float *p = (float *)bytes_of(c, v[8], &l); float op = NUM(9); int mode = NUM(10); uint8_t *clip = JS_IsObject(v[11]) ? bytes_of(c, v[11], &l) : NULL; float blur = NUM(12); if (!d || !p || (a && al < (size_t)w * h)) return JS_UNDEFINED; static int slow = -1, notiles; if (slow < 0) { slow = strstr(query, "nopourfast") != NULL; notiles = strstr(query, "nopourtiles") != NULL; } pour_slow = slow;
    const uint8_t *tiles = NULL; if (a && !notiles) { JSValue tv = JS_GetPropertyStr(c, v[5], "tiles_"); size_t tl = 0; if (JS_IsObject(tv)) { tiles = bytes_of(c, tv, &tl); if (tl != (size_t)((w + 7) / 8) * ((h + 7) / 8)) tiles = NULL; } JS_FreeValue(c, tv); }   // the value stays alive on the coverage
    pour_px(d, W, H, x0, y0, a, w, h, p, op, mode, clip, blur, tiles); return JS_UNDEFINED; }
static JSValue js_clip(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // clip(coverage of the whole canvas, w, h, x, y, alpha | null, aw, ah): keeps what both have
    size_t l; uint8_t *d = bytes_of(c, v[0], &l), *a = JS_IsObject(v[5]) ? bytes_of(c, v[5], &l) : NULL; int W = NUM(1), H = NUM(2), x0 = NUM(3), y0 = NUM(4), w = NUM(6), h = NUM(7); if (d) for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { int ax = x - x0, ay = y - y0; size_t i = (size_t)y * W + x; d[i] = a && ax >= 0 && ay >= 0 && ax < w && ay < h ? d[i] * a[(size_t)ay * w + ax] / 255 : 0; } return JS_UNDEFINED; }
static JSValue js_fire(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // fire(cells, w, h, cool, palette as RGBA bytes, pixels): one step of the title's fire (title-fx.js stepFire)
    size_t l, pl, dl; uint8_t *f = bytes_of(c, v[0], &l), *pal = bytes_of(c, v[4], &pl), *d = bytes_of(c, v[5], &dl); int w = NUM(1), h = NUM(2); uint32_t cool = NUM(3) * 65536; if (!f || !pal || !d || l < (size_t)w * h || dl < (size_t)w * h * 4) return JS_UNDEFINED; static uint32_t s = 2463534242u;
    memset(f + (size_t)(h - 1) * w, 45, w); for (int y = 1; y < h; y++) for (int x = 0; x < w; x++) { int src = y * w + x, q = f[src]; if (!q) { f[src - w] = 0; continue; } s ^= s << 13; s ^= s >> 17; s ^= s << 5; int r = (s >> 16) * 3 >> 16, to = src - w - r + 1, z = q - (r & 1) - ((s & 0xFFFF) < cool); f[to < 0 ? 0 : to] = z < 0 ? 0 : z; }
    for (int i = 0; i < w * h; i++) if ((size_t)f[i] * 4 + 4 <= pl) memcpy(d + i * 4, pal + f[i] * 4, 4); return JS_UNDEFINED; }
// ---- KI2's skies (js/render/native-sky.js) ----
// grain(Uint8ClampedArray, state, amplitude) -> state: the Arcade Ladders closet's grain loops (cabinet-scene.js: for each pixel
// n = (r() - .5) * amplitude added to R, G and B, r() its 16807 generator), number for number as the script did them: the sum
// in doubles (not fused), stored as a clamped array stores (round half to even). In script they were ~70% of the closet's
// multi-second opening on the Switch
static uint8_t clamp8_(double v) { if (!(v > 0)) return 0; if (v >= 255) return 255; double f = floor(v), h = f + .5; if (h < v) return (uint8_t)(f + 1); if (v < h) return (uint8_t)f; return ((int64_t)f & 1) ? (uint8_t)(f + 1) : (uint8_t)f; }
static JSValue js_grain(JSContext *c, JSValueConst t, int n, JSValueConst *v) { size_t len; uint8_t *d = bytes_of(c, v[0], &len); double s0 = 0, amp = 0; JS_ToFloat64(c, &s0, v[1]); JS_ToFloat64(c, &amp, v[2]); if (!d) return JS_NewFloat64(c, s0);
    uint64_t s = (uint64_t)s0; for (size_t i = 0; i < len; i += 4) { s = s * 16807 % 2147483647; volatile double k = ((double)s / 2147483647 - .5) * amp; double e = k;
        d[i] = clamp8_(d[i] + e); if (i + 1 < len) d[i + 1] = clamp8_(d[i + 1] + e); if (i + 2 < len) d[i + 2] = clamp8_(d[i + 2] + e); }
    return JS_NewFloat64(c, (double)s); }
static JSValue js_base64(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // base64(text) -> ArrayBuffer
    size_t l, k = 0; const char *s = JS_ToCStringLen(c, &l, v[0]); if (!s) return JS_EXCEPTION; static int8_t tab[256]; if (!tab['A']) { memset(tab, -1, 256); const char *a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; for (int i = 0; i < 64; i++) tab[(uint8_t)a[i]] = i; } uint8_t *o = malloc(l / 4 * 3 + 4); uint32_t w = 0; int b = 0; for (size_t i = 0; i < l; i++) { int x = tab[(uint8_t)s[i]]; if (x < 0) continue; w = w << 6 | x; if ((b += 6) >= 8) { b -= 8; o[k++] = w >> b; } } JS_FreeCString(c, s); JSValue r = JS_NewArrayBufferCopy(c, o, k); free(o); return r; }
typedef struct { const int32_t *nodes; const uint16_t *sky, *anim; size_t sky_n, anim_n, count; uint16_t *values; uint32_t *marks, epoch; double time; size_t phase; int32_t ob[64]; double ov[64]; uint8_t oh[64]; } Sky;
// a scrolling layer's offset this frame, kept per speed in a small direct-mapped table (a sky has dozens of speeds and thousands of
// pixels), the remainder taken in whole numbers when the quotient is one (it is: trunc), else by fmod: the same sum either way
static double sky_off(Sky *k, int32_t b) { unsigned h = (unsigned)b & 63; if (k->oh[h] && k->ob[h] == b) return k->ov[h];
    double q = trunc(k->time * 16 / ((double)b + 110)), v = fabs(q) < 9e15 ? (double)((int64_t)q % 320) : fmod(q, 320); k->oh[h] = 1; k->ob[h] = b; k->ov[h] = v; return v; }
static uint32_t sky_color(Sky *k, int32_t i) { if (i < 0) return (uint32_t)(-(int64_t)i - 1); if ((size_t)i >= k->count) return 0; if (k->marks[i] == k->epoch) return k->values[i]; const int32_t *q = k->nodes + (size_t)i * 3; int32_t a = q[1], b = q[2]; uint32_t r;
    if (q[0] == 4) { size_t at = k->phase + a; r = at < k->anim_n ? k->anim[at] : 0; } else if (q[0] == 0) { double at = a + sky_off(k, b); r = at >= 0 && at < k->sky_n ? k->sky[(size_t)at] : 0; } else if (q[0] == 2) r = (((sky_color(k, a) + 0x421) & 0x7BDE) + (sky_color(k, b) & 0x7BDE)) >> 1; else r = (sky_color(k, a) >> 1 & 0x3DEF) + (sky_color(k, b) >> 1 & 0x3DEF);
    k->marks[i] = k->epoch; return k->values[i] = r; }
static JSValue js_sky(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // sky(base, sky, nodes, spans, time, out, values, animated | null, period, marks, epoch): expressionRender
    size_t bl, sl, nl, pl, ol, vl, al = 0, ml; const uint8_t *base = bytes_of(c, v[0], &bl); Sky k = {.sky = (void *)bytes_of(c, v[1], &sl), .nodes = (void *)bytes_of(c, v[2], &nl)}; const int32_t *sp = (void *)bytes_of(c, v[3], &pl); k.time = NUM(4); uint16_t *out = (void *)bytes_of(c, v[5], &ol); k.values = (void *)bytes_of(c, v[6], &vl); if (JS_IsObject(v[7])) k.anim = (void *)bytes_of(c, v[7], &al); double per = NUM(8); k.marks = (void *)bytes_of(c, v[9], &ml); k.epoch = NUM(10); if (!base || !out || !sp || bl > ol) return JS_ThrowTypeError(c, "sky");
    k.sky_n = sl / 2; k.anim_n = al / 2; k.count = nl / 12; if (vl / 2 < k.count) k.count = vl / 2; if (ml / 4 < k.count) k.count = ml / 4; k.phase = (size_t)floor(fmod(fmod(k.time, per) + per, per) / 2) * 128 * 324; memcpy(out, base, bl); size_t on = ol / 2; for (size_t i = 0; i + 2 < pl / 4; i += 3) for (int j = 0; j < sp[i + 1]; j++) { size_t at = (size_t)sp[i] + j; if (at < on) out[at] = sky_color(&k, sp[i + 2] + j); } return JS_UNDEFINED; }
static JSValue js_cut(JSContext *c, JSValueConst t, int n, JSValueConst *v) { size_t l; uint8_t *s = bytes_of(c, v[0], &l); int W = NUM(1), x = NUM(2), y = NUM(3), w = NUM(4), h = NUM(5); uint8_t *o = malloc((size_t)w * h + 1); for (int j = 0; j < h; j++) memcpy(o + (size_t)j * w, s + (size_t)(y + j) * W + x, w); JSValue r = JS_NewArrayBufferCopy(c, o, (size_t)w * h); free(o); return r; }   // cut(coverage, width, x, y, w, h)
static JSValue js_layer(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // layer(pixels, w, h, from (same size), clip | null, op): one canvas over another
    size_t l; uint8_t *d = bytes_of(c, v[0], &l), *s = bytes_of(c, v[3], &l), *k = JS_IsObject(v[4]) ? bytes_of(c, v[4], &l) : NULL; size_t N = (size_t)NUM(1) * (size_t)NUM(2); int op = NUM(5); bool whole = op == SRC_IN || op == DST_IN || op == COPY; if (d && s) for (size_t i = 0; i < N; i++) { int a = s[i * 4 + 3]; if (k) { if (!k[i]) continue; a = a * k[i] / 255; } if (a || whole) mixpx(op, d + i * 4, s[i * 4], s[i * 4 + 1], s[i * 4 + 2], a); } return JS_UNDEFINED; }
static JSValue js_blur(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // blur(straight alpha pixels, w, h, sigma), in place
    size_t l; uint8_t *d = bytes_of(c, v[0], &l); int W = NUM(1), H = NUM(2); size_t N = (size_t)W * H; if (!d || l < N * 4) return JS_UNDEFINED; uint8_t *ch = malloc(N * 4); for (size_t i = 0; i < N; i++) { int a = d[i * 4 + 3]; for (int j = 0; j < 3; j++) ch[N * j + i] = d[i * 4 + j] * a / 255; ch[N * 3 + i] = a; } for (int j = 0; j < 4; j++) blur_alpha(ch + N * j, W, H, NUM(3)); for (size_t i = 0; i < N; i++) { int a = ch[N * 3 + i]; for (int j = 0; j < 3; j++) { int x = a ? ch[N * j + i] * 255 / a : 0; d[i * 4 + j] = x > 255 ? 255 : x; } d[i * 4 + 3] = a; } free(ch); return JS_UNDEFINED; }
static JSValue js_warp(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // warp(pixels, w, h, op, alpha, source pixels, sw, sh, matrix from canvas to source pixels (6), sx0, sy0, sx1, sy1): turned pictures
    size_t l; uint8_t *d = bytes_of(c, v[0], &l), *s = bytes_of(c, v[5], &l); int W = NUM(1), H = NUM(2), op = NUM(3), sw = NUM(6), sh = NUM(7); float al = NUM(4), *m = (float *)bytes_of(c, v[8], &l), x0 = NUM(9), y0 = NUM(10), x1 = NUM(11), y1 = NUM(12); if (!d || !s || !m) return JS_UNDEFINED; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { float X = x + .5f, Y = y + .5f, u = m[0] * X + m[2] * Y + m[4], w = m[1] * X + m[3] * Y + m[5]; if (u < x0 || w < y0 || u >= x1 || w >= y1) continue; u -= .5f; w -= .5f; int a = floorf(u), b = floorf(w); float fx = u - a, fy = w - b, o[4] = {0}; for (int e = 0; e < 4; e++) { int A = a + (e & 1), B = b + (e >> 1); A = A < 0 ? 0 : A >= sw ? sw - 1 : A; B = B < 0 ? 0 : B >= sh ? sh - 1 : B; uint8_t *q = s + ((size_t)B * sw + A) * 4; float k = ((e & 1) ? fx : 1 - fx) * ((e >> 1) ? fy : 1 - fy) * q[3]; o[0] += q[0] * k; o[1] += q[1] * k; o[2] += q[2] * k; o[3] += k; } if (o[3] > .5f) mixpx(op, d + ((size_t)y * W + x) * 4, o[0] / o[3], o[1] / o[3], o[2] / o[3], o[3] * al); } return JS_UNDEFINED; }

// ---- the WebGL calls gl.js makes ----
static GfxUniforms U; static GfxState S = {1, 0};
static int unit, bound[2]; static bool scissor_on; static uint8_t *tmp; static size_t tmp_n;
static float verts[4096 * 6 * GFX_FLOATS];
static int W = 1280, H = 720;
// ---- recording (&capture) ----
// Every picture and the sound as the console would have shown them, for videos: the clock the game sees leaves out the time
// spent copying and saving (the workers wait meanwhile); a picture goes up at the first vsync after it is ready, one a vsync,
// with three buffers (the next frame starts once the picture before goes up); the mixer runs in step with the game's clock.
// nx.capture(true, name) / nx.capture(false), or &rec=<name> from the start. Writes capture/<name>.idx (a line a picture:
// number, ms it goes up, ms of work, part, offset, bytes), <name>.<part>.mjpg (JPEGs one after another), <name>.wav.
static bool cap_rec; static double cap_prev_s = -1e9, cap_a0, cap_origin, cap_spent; static int cap_n, cap_part = -1, cap_q = 92; static long cap_bytes, cap_wav_n0; static FILE *cap_f, *cap_idx, *cap_wav; static char cap_name[64];
#ifdef __SWITCH__
#include <turbojpeg.h>
static tjhandle cap_tj; static unsigned char *cap_jpg;
#endif
static void cap_part_open(void) { if (cap_f) fclose(cap_f); char p[300], r[128]; snprintf(r, sizeof r, "capture/%s.%d.mjpg", cap_name, ++cap_part); full(p, sizeof p, r); cap_f = fopen(p, "wb"); if (cap_f) setvbuf(cap_f, NULL, _IOFBF, 1 << 20); cap_bytes = 0; }
static void cap_start(const char *name) {
    if (!cap_on || cap_rec) return; snprintf(cap_name, sizeof cap_name, "%s", name && *name ? name : "clip"); char p[300], r[128]; full(p, sizeof p, "capture"); mkdir(p, 0777);
    snprintf(r, sizeof r, "capture/%s.idx", cap_name); full(p, sizeof p, r); cap_idx = fopen(p, "w"); snprintf(r, sizeof r, "capture/%s.wav", cap_name); full(p, sizeof p, r); cap_wav = fopen(p, "wb");
    if (!cap_idx || !cap_wav) { say("capture: cannot write %s", p); if (cap_idx) fclose(cap_idx); if (cap_wav) fclose(cap_wav); cap_idx = cap_wav = NULL; return; }
    static const char hdr[44]; fwrite(hdr, 1, 44, cap_wav); setvbuf(cap_wav, NULL, _IOFBF, 256 << 10); cap_wav_n0 = audio_samples(); cap_origin = cap_a0 + cap_wav_n0 * 1000.0 / 48000;
    fprintf(cap_idx, "# ki-port capture %dx%d jpeg q%d: picture, ms it goes up (from the sound's start, 48 kHz stereo), ms of work, part, offset, bytes\n", W, H, cap_q);
    cap_part = -1; cap_n = 0; cap_part_open(); audio_record(cap_wav); cap_rec = true; say("capture: recording %s", cap_name); }
static void cap_stop(void) {
    if (!cap_rec) return; cap_rec = false; audio_record(NULL); long n = (audio_samples() - cap_wav_n0) * 4; uint32_t h[11] = {0x46464952, (uint32_t)n + 36, 0x45564157, 0x20746d66, 16, 0x00020001, 48000, 48000 * 4, 0x00100004, 0x61746164, (uint32_t)n};
    fseek(cap_wav, 0, SEEK_SET); fwrite(h, 1, 44, cap_wav); fclose(cap_wav); fclose(cap_idx); if (cap_f) fclose(cap_f); cap_wav = cap_idx = cap_f = NULL; say("capture: %s done, %d pictures, %.1f s of sound, recording took %.1f ms a picture", cap_name, cap_n, n / 4 / 48000., cap_spent / (cap_n ? cap_n : 1)); cap_spent = 0; }
static void cap_write(const uint8_t *px, double s, double w) {
    unsigned long n = 0;
#ifdef __SWITCH__
    if (!px) return; if (!cap_tj) { cap_tj = tjInitCompress(); cap_jpg = tjAlloc((int)tjBufSize(W, H, TJSAMP_444)); }
    if (!cap_f || cap_bytes > (3000L << 20)) cap_part_open(); if (!cap_f || !cap_tj || !cap_jpg) return;
    unsigned char *o = cap_jpg; n = tjBufSize(W, H, TJSAMP_444); if (tjCompress2(cap_tj, px, W, W * 4, H, TJPF_RGBX, &o, &n, TJSAMP_444, cap_q, TJFLAG_NOREALLOC)) return; fwrite(o, 1, n, cap_f);
#else
    (void)px;   // the PC: the timing only
#endif
    fprintf(cap_idx, "%d %.3f %.3f %d %ld %lu\n", cap_n++, s - cap_origin, w, cap_part, cap_bytes, n); cap_bytes += (long)n; }
static void cap_step(double waited) {   // after a frame's picture went up
    const double T = 1000.0 / 60; double r = real_ms(), w = r - cap_r0 - waited; if (w < 0) w = 0;
    double p = cap_v + w, s = ceil(p / T - 1e-3) * T, next = p > cap_prev_s ? p : cap_prev_s; if (s < cap_prev_s + T) s = cap_prev_s + T; cap_prev_s = s;
    LOCK; audio_mix_to((next - cap_a0) / 1000); if (cap_rec) cap_write(gfx_capture_wait(), s, w); UNLOCK;
    cap_v = next; cap_r0 = real_ms(); if (cap_rec) cap_spent += cap_r0 - r; }
static JSValue js_shot(JSContext *c, JSValueConst t, int n, JSValueConst *v) { gfx_shot(); return JS_UNDEFINED; }   // shot(): PC, the next frame to KI_SHOT_DIR (gfx_null.c), for comparisons
static JSValue js_capture(JSContext *c, JSValueConst t, int n, JSValueConst *v) {   // capture(on, name) -> recording?
    if (JS_ToBool(c, v[0])) { const char *s = n > 1 && JS_IsString(v[1]) ? JS_ToCString(c, v[1]) : NULL; cap_start(s); if (s) JS_FreeCString(c, s); } else cap_stop(); return JS_NewBool(c, cap_rec); }
#define I(i) ({ int x_ = 0; JS_ToInt32(c, &x_, v[i]); x_; })
#define F(i) ({ double x_ = 0; JS_ToFloat64(c, &x_, v[i]); (float)x_; })
#define GLF(name) static JSValue name(JSContext *c, JSValueConst t, int n, JSValueConst *v)
static const struct { const char *name; int at; } locs[] = {
#define L(n, f) {n, offsetof(GfxUniforms, f)}
    L("uSampleBounds", sampleBounds), L("uOrRect", orRect), L("uHeat", heat), L("uHeatBounds", heatBounds), L("uView", view), L("uTexel", texel), L("uSigma", sigma), L("uIndexDiv", indexDiv),
    L("uMetalTime", metalTime), L("uRamp", ramp), L("uRampFade", rampFade), L("uIndexAlpha", indexAlpha), L("uFilter", filter), L("uPulsePixel", pulsePixel), L("uOrMask", orMask), L("uArt", art),
    L("uAppearance", appearance), L("uRecolorN", recolorN), L("uRecolor", recolor), {"uRampTex", -1}};
GLF(g_loc) { const char *s = JS_ToCString(c, v[1]); JSValue r = JS_NULL; for (size_t i = 0; i < sizeof locs / sizeof *locs; i++) if (!strcmp(s, locs[i].name)) r = JS_NewInt32(c, locs[i].at); JS_FreeCString(c, s); return r; }
#define AT(T) int at = I(0); if (at < 0) return JS_UNDEFINED; T *p = (T *)((char *)&U + at)
GLF(g_u1i) { AT(int); p[0] = I(1); return JS_UNDEFINED; }
GLF(g_u2i) { AT(int); p[0] = I(1); p[1] = I(2); return JS_UNDEFINED; }
GLF(g_u1f) { AT(float); p[0] = F(1); return JS_UNDEFINED; }
GLF(g_u2f) { AT(float); p[0] = F(1); p[1] = F(2); return JS_UNDEFINED; }
GLF(g_u4f) { AT(float); for (int i = 0; i < 4; i++) p[i] = F(i + 1); return JS_UNDEFINED; }
GLF(g_u4fv) { AT(float); size_t len; uint8_t *b = bytes_of(c, v[1], &len); if (b) memcpy(p, b, len > sizeof U.recolor ? sizeof U.recolor : len); return JS_UNDEFINED; }
GLF(g_active) { unit = I(0) - 0x84C0; return JS_UNDEFINED; }
GLF(g_bind) { bound[unit & 1] = JS_IsNull(v[1]) ? 0 : I(1); return JS_UNDEFINED; }
GLF(g_newtex) { return JS_NewInt32(c, gfx_tex_new()); }
GLF(g_deltex) { int x = I(0); if (x) gfx_tex_free(x); return JS_UNDEFINED; }
GLF(g_store) { if (I(0) == 0x9241) unpack_premul = JS_ToBool(c, v[1]); return JS_UNDEFINED; }
static const uint8_t *source(JSContext *c, JSValueConst o, int *w, int *h) {   // Bitmap, ImageData or a canvas / image of env.js (its .bitmap_)
    Bitmap *b = JS_GetOpaque(o, bitmap_id); if (b) { *w = b->w; *h = b->h; return b->px; }
    JSValue k = JS_GetPropertyStr(c, o, "bitmap_"); if (JS_IsObject(k)) { const uint8_t *r = source(c, k, w, h); JS_FreeValue(c, k); return r; } JS_FreeValue(c, k);
    JSValue d = JS_GetPropertyStr(c, o, "data"), a = JS_GetPropertyStr(c, o, "width"), e = JS_GetPropertyStr(c, o, "height");
    *w = *h = 0; JS_ToInt32(c, w, a); JS_ToInt32(c, h, e); size_t len = 0; const uint8_t *s = JS_IsObject(d) ? bytes_of(c, d, &len) : NULL; JS_FreeValue(c, d);
    size_t need = 4L * *w * *h; if (!s || len < need) return NULL;
    if (unpack_premul && !opaque_(s, need / 4)) { if (tmp_n < need) tmp = realloc(tmp, tmp_n = need); premultiply(tmp, s, need / 4); return tmp; } return s;   // opaque: as it is
}
// for gles.c (the WebGL canvases)
uint8_t *gl_bytes(JSContext *c, JSValueConst v, size_t *len) { return bytes_of(c, v, len); }
const uint8_t *gl_image(JSContext *c, JSValueConst o, int *w, int *h, bool *premul) {
    Bitmap *b = JS_GetOpaque(o, bitmap_id); if (b) { *w = b->w; *h = b->h; *premul = true; return b->px; }
    JSValue k = JS_GetPropertyStr(c, o, "bitmap_"); if (JS_IsObject(k)) { const uint8_t *r = gl_image(c, k, w, h, premul); JS_FreeValue(c, k); return r; } JS_FreeValue(c, k);
    bool was = unpack_premul; unpack_premul = false; const uint8_t *r = source(c, o, w, h); unpack_premul = was; *premul = false; return r; }
void gl_say(const char *f, ...) { char b[1024]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); say("%s", b); }
GLF(g_image) { int w, h; const uint8_t *p = NULL;
    if (n >= 9) { w = I(3); h = I(4); } else { p = source(c, v[5], &w, &h); if (!p) return JS_ThrowTypeError(c, "texImage2D: no pixels (%dx%d)", w, h); }
    gfx_tex_image(bound[unit], w, h, p); return JS_UNDEFINED; }
GLF(g_sub) { int w, h; const uint8_t *p; if (n >= 9) { w = I(4); h = I(5); size_t len; p = bytes_of(c, v[8], &len); } else p = source(c, v[6], &w, &h);
    if (!p) return JS_ThrowTypeError(c, "texSubImage2D: no pixels (%dx%d)", w, h); gfx_tex_sub(bound[unit], w, h, p); return JS_UNDEFINED; }
// texSubRect_(x, y, w, h, pixels): a part of the bound texture (rows top first, packed w*h*4, as they are); not WebGL's
// texSubImage2D, which makes the texture again at w x h (overrides.js: Santa Jago's sweets)
GLF(g_subrect) { int x = I(0), y = I(1), w = I(2), h = I(3); size_t len; const uint8_t *p = bytes_of(c, v[4], &len); if (!p || w < 1 || h < 1 || len < (size_t)w * h * 4) return JS_FALSE;
    gfx_tex_rect(bound[unit], x, y, w, h, p); return JS_TRUE; }
GLF(g_param) { if (I(1) == 0x2800) gfx_tex_filter(bound[unit], I(2) != 0x2600); return JS_UNDEFINED; }
GLF(g_copy) { gfx_tex_copy_screen(bound[unit]); return JS_UNDEFINED; }
GLF(g_clear) { gfx_clear(); return JS_UNDEFINED; }
GLF(g_enable) { if (I(0) == 0x0C11) S.scissor = true; return JS_UNDEFINED; }
GLF(g_disable) { if (I(0) == 0x0C11) S.scissor = false; return JS_UNDEFINED; }
GLF(g_scissor) { S.sx = I(0); S.sw = I(2); S.sh = I(3); S.sy = H - I(1) - S.sh; return JS_UNDEFINED; }
GLF(g_blend) { S.src = I(0); S.dst = I(1); return JS_UNDEFINED; }
GLF(g_equation) { S.subtract = I(0) == 0x800B; return JS_UNDEFINED; }
GLF(g_data) { size_t len; uint8_t *b = bytes_of(c, v[2], &len); int count = I(4) * 4; if (b) memcpy(verts, b, count > (int)sizeof verts ? sizeof verts : count); return JS_UNDEFINED; }
GLF(g_draw) { gfx_draw(&U, &S, bound[0], bound[1], verts, I(2)); return JS_UNDEFINED; }
GLF(g_nop) { return JS_NewInt32(c, 1); }
GLF(js_stats) { char b[300]; gfx_stats(b, sizeof b); return JS_NewString(c, b); }
// process memory in MB: [used, total] (the application pool under a title takeover; the applet pool from the album)
GLF(js_mem) { uint64_t u = 0, tot = 0;
#ifdef __SWITCH__
    svcGetInfo(&u, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0); svcGetInfo(&tot, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
#endif
    struct mallinfo mi = mallinfo();   // [2] heap in use (malloc, deko3d blocks), [3] heap obtained from the system so far
    JSValue r = JS_NewArray(c); JS_SetPropertyUint32(c, r, 0, JS_NewFloat64(c, u / 1048576.)); JS_SetPropertyUint32(c, r, 1, JS_NewFloat64(c, tot / 1048576.)); JS_SetPropertyUint32(c, r, 2, JS_NewFloat64(c, (double)(size_t)mi.uordblks / 1048576.)); JS_SetPropertyUint32(c, r, 3, JS_NewFloat64(c, (double)(size_t)mi.arena / 1048576.)); return r; }
static const JSCFunctionListEntry gl_functions[] = {
#define E(n, f, k) JS_CFUNC_DEF(n, k, f)
    E("getUniformLocation", g_loc, 2), E("uniform1i", g_u1i, 2), E("uniform2i", g_u2i, 3), E("uniform1f", g_u1f, 2), E("uniform2f", g_u2f, 3), E("uniform4f", g_u4f, 5), E("uniform4fv", g_u4fv, 2),
    E("activeTexture", g_active, 1), E("bindTexture", g_bind, 2), E("createTexture", g_newtex, 0), E("deleteTexture", g_deltex, 1), E("pixelStorei", g_store, 2), E("texImage2D", g_image, 6), E("texSubRect_", g_subrect, 5), E("texSubImage2D", g_sub, 7),
    E("texParameteri", g_param, 3), E("copyTexSubImage2D", g_copy, 8), E("clear", g_clear, 1), E("enable", g_enable, 1), E("disable", g_disable, 1), E("scissor", g_scissor, 4), E("blendFunc", g_blend, 2),
    E("blendEquation", g_equation, 1), E("blendEquationSeparate", g_equation, 2), E("bufferSubData", g_data, 5), E("drawArrays", g_draw, 3),
    E("viewport", g_nop, 4), E("clearColor", g_nop, 4), E("useProgram", g_nop, 1), E("bindVertexArray", g_nop, 1), E("bindBuffer", g_nop, 2), E("bufferData", g_nop, 3), E("createBuffer", g_nop, 0), E("createVertexArray", g_nop, 0),
    E("createShader", g_nop, 1), E("shaderSource", g_nop, 2), E("compileShader", g_nop, 1), E("getShaderParameter", g_nop, 2), E("createProgram", g_nop, 0), E("attachShader", g_nop, 2), E("linkProgram", g_nop, 1),
    E("getProgramParameter", g_nop, 2), E("getAttribLocation", g_nop, 2), E("enableVertexAttribArray", g_nop, 1), E("vertexAttribPointer", g_nop, 6), E("deleteProgram", g_nop, 1), E("deleteShader", g_nop, 1)};

// ---- gamepads: standard mapping by position (Switch B = button 0) ----
static uint64_t pad_word, pad_word2; static float stick[4], stick2[4]; static bool pad2_on;   // player 2: a second controller (Local Versus, Tournament)
// the touch screen, read with the pad each frame: up to 4 fingers, [id, x, y] in screen pixels (1280 x 720). On the PC KI_TOUCH
// scripts it for tests: "from-to:x,y" or "from-to:x,y>x2,y2" (moving from the first point to the second), ';' between
static int touch_n; static float touch_xy[8]; static uint32_t touch_id[4];
GLF(js_gles_test) { char b[600]; gles_test(b, sizeof b); return JS_NewString(c, b); }
GLF(js_touch) { JSValue a = JS_NewArray(c); for (int i = 0; i < touch_n; i++) { JSValue t = JS_NewArray(c); JS_SetPropertyUint32(c, t, 0, JS_NewInt32(c, (int32_t)touch_id[i])); JS_SetPropertyUint32(c, t, 1, JS_NewFloat64(c, touch_xy[2 * i]));
        JS_SetPropertyUint32(c, t, 2, JS_NewFloat64(c, touch_xy[2 * i + 1])); JS_SetPropertyUint32(c, a, (uint32_t)i, t); } return a; }
// [buttons, 4 stick axes] for player 1, then the same for player 2 and whether a second controller is there
GLF(js_pad) { JSValue a = JS_NewArray(c); JS_SetPropertyUint32(c, a, 0, JS_NewInt64(c, pad_word)); for (int i = 0; i < 4; i++) JS_SetPropertyUint32(c, a, i + 1, JS_NewFloat64(c, stick[i]));
    JS_SetPropertyUint32(c, a, 5, JS_NewInt64(c, pad_word2)); for (int i = 0; i < 4; i++) JS_SetPropertyUint32(c, a, i + 6, JS_NewFloat64(c, stick2[i])); JS_SetPropertyUint32(c, a, 10, JS_NewBool(c, pad2_on)); return a; }
GLF(js_now) { return JS_NewFloat64(c, now_ms()); }
GLF(js_print) { const char *s = JS_ToCString(c, v[0]); say("%s", s ? s : "?"); JS_FreeCString(c, s); return JS_UNDEFINED; }
GLF(js_quit) { quit = true; return JS_UNDEFINED; }
GLF(js_relaunch) { relaunch_ = quit = true; return JS_UNDEFINED; }
GLF(js_bitmaps) { return JS_NewInt64(c, bitmap_bytes); }
// nx.hash(bytes[, more bytes...]): a 64-bit hash of the bytes (8 at a time; hex text), for caches keyed on large state
GLF(js_noise) {   // noise(rgba): grey noise, opaque (mainmenu.js's VHS noise textures: 230k script steps on the Switch, ~0.3 s)
    size_t len; uint8_t *b = bytes_of(c, v[0], &len); if (!b) return JS_ThrowTypeError(c, "noise: not bytes"); static uint64_t x; if (!x) x = (uint64_t)(now_ms() * 1000) | 1;
    for (size_t i = 0; i + 4 <= len; i += 4) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; uint8_t g = (uint8_t)(x >> 56); b[i] = b[i + 1] = b[i + 2] = g; b[i + 3] = 255; } return JS_UNDEFINED; }
GLF(js_hash) { uint64_t h = 0x9E3779B97F4A7C15ull; for (int k = 0; k < n; k++) { size_t len; uint8_t *b = bytes_of(c, v[k], &len); if (!b) return JS_ThrowTypeError(c, "hash: not bytes");
        size_t i = 0; for (; i + 8 <= len; i += 8) { uint64_t w; memcpy(&w, b + i, 8); h = (h ^ w) * 0x100000001B3ull; h ^= h >> 29; }
        for (; i < len; i++) h = (h ^ b[i]) * 0x100000001B3ull; h = (h ^ len) * 0xFF51AFD7ED558CCDull; h ^= h >> 32; }
    char hx[20]; snprintf(hx, sizeof hx, "%016llx", (unsigned long long)h); return JS_NewString(c, hx); }
#ifdef QJS_REFERRERS
JSValue JS_DebugPath(JSContext *ctx, JSValueConst v, int max);
GLF(js_debug_path) { return JS_DebugPath(c, v[0], 40); }
JSValue JS_DebugFind(JSContext *ctx, const char *names, int nth);
GLF(js_debug_find) { const char *s = JS_ToCString(c, v[0]); int32_t k = 0; if (n > 1) JS_ToInt32(c, &k, v[1]); JSValue r = s ? JS_DebugFind(c, s, k) : JS_UNDEFINED; JS_FreeCString(c, s); return r; }
JSValue JS_DebugCounts(JSContext *ctx);
GLF(js_debug_counts) { return JS_DebugCounts(c); }
#endif
// memory by kind, MB: script heap (QuickJS's own count), ArrayBuffers in it, objects (count), decoded pictures, decoded sound, GPU texture blocks
// memParts(true): what a full collection walks instead (objects, properties, array elements, functions, shapes)
GLF(js_mem_parts) { JSMemoryUsage u; JS_ComputeMemoryUsage(JS_GetRuntime(c), &u); char b[300];
    if (n > 0 && JS_ToBool(c, v[0])) { snprintf(b, sizeof b, "objects %lld, properties %lld, arrays %lld with %lld elements, functions %lld (bytecode %lld), shapes %lld, memory blocks %lld", (long long)u.obj_count, (long long)u.prop_count, (long long)u.fast_array_count, (long long)u.fast_array_elements, (long long)u.js_func_count, (long long)u.js_func_code_size, (long long)u.shape_count, (long long)u.malloc_count); return JS_NewString(c, b); }
    snprintf(b, sizeof b, "script %.0f MB (buffers %.0f MB, %lld objects, %lld strings %.0f MB), pictures %.0f MB, sound %.0f MB, gpu blocks %.0f MB, host buffers %.0f MB", u.malloc_size / 1048576., u.binary_object_size / 1048576., (long long)u.obj_count, (long long)u.str_count, u.str_size / 1048576., bitmap_bytes / 1048576., sound_bytes / 1048576., gfx_block_mb(), ext_bytes / 1048576.);
    return JS_NewString(c, b); }
static void report(JSContext *c, const char *where) { JSValue e = JS_GetException(c), k = JS_GetPropertyStr(c, e, "stack"); const char *m = JS_ToCString(c, e), *st = JS_ToCString(c, k);
    say("ERROR in %s: %s\n%s", where, m ? m : "?", st ? st : ""); JS_FreeCString(c, m); JS_FreeCString(c, st); JS_FreeValue(c, k); JS_FreeValue(c, e); }
// Compiled scripts (?noqbc: none): native/qbc.bin keeps each script's QuickJS bytecode, keyed by its name and the hash of the
// exact source it ran (patches included), so a script compiles once per change and later starts only read it back. One
// file, records appended ("KIQB" + version, then name hash, source hash, length, magic, bytes); a record cut short by a
// power-off ends the file there. It starts over when the QuickJS version changes or it passes 256 MB.
static FILE *qbc_f; static struct QbcRec { uint64_t name, src; long off; uint32_t len; bool used; } *qbc_ix; static int qbc_n, qbc_cap; static long qbc_end, qbc_indexed; static bool qbc_tried, *qbc_was;
static uint64_t fnv64(const void *d, size_t n, uint64_t x) { const uint8_t *q = d; for (size_t i = 0; i < n; i++) x = (x ^ q[i]) * 0x100000001b3ull; return x; }
static uint32_t qbc_version(void) { const char *v = JS_GetVersion(); return (uint32_t)fnv64(v, strlen(v), 0xcbf29ce484222325ull ^ sizeof(void *) ^ 0x5354525031ull); }   // ^ 'STRP1': bytecode without its source text
static void qbc_open_(void) {
    if (qbc_tried) return; qbc_tried = true; if (strstr(query, "noqbc")) return; char p[300]; full(p, sizeof p, "native/qbc.bin");
    uint32_t want[2] = {0x4251494b, qbc_version()}, h[2]; FILE *f = fopen(p, "r+b"); long size = 0;
    if (f) { fseek(f, 0, SEEK_END); size = ftell(f); rewind(f); if (size > (256l << 20) || fread(h, 4, 2, f) != 2 || memcmp(h, want, 8)) { fclose(f); f = NULL; } }
    char ip[300]; full(ip, sizeof ip, "native/qbc.idx"); if (!f) { remove(ip); f = fopen(p, "w+b"); if (!f) return; fwrite(want, 4, 2, f); fflush(f); size = 8; }
    long at = 8; struct { uint64_t name, src; uint32_t len, magic; } r;
    // qbc.idx (written by qbc_tidy): the records up to a size, so only those appended since are read one by one; trusted when
    // the file is at least that long and the last record it names is there as named
    FILE *x = fopen(ip, "rb"); if (x) { struct { uint32_t magic, ver; int64_t end; uint32_t n, pad; } ih; struct QbcRec *l = NULL;
        if (fread(&ih, sizeof ih, 1, x) == 1 && ih.magic == 0x5844494b && ih.ver == want[1] && ih.end <= size && ih.n > 0 && ih.n < 1000000 && (l = malloc(ih.n * sizeof *l)) && fread(l, sizeof *l, ih.n, x) == ih.n) {
            const struct QbcRec *e = l + ih.n - 1; fseek(f, e->off - (long)sizeof r, SEEK_SET);
            if (fread(&r, sizeof r, 1, f) == 1 && r.magic == 0x51425243 && r.name == e->name && r.src == e->src && r.len == e->len && e->off + (long)e->len == ih.end) { qbc_ix = l; l = NULL; qbc_n = qbc_cap = ih.n; qbc_was = calloc(qbc_n + 1, 1); for (int i = 0; i < qbc_n; i++) { if (qbc_was) qbc_was[i] = qbc_ix[i].used; qbc_ix[i].used = false; } at = qbc_indexed = ih.end; } }
        free(l); fclose(x); }
    while (at + (long)sizeof r <= size) { fseek(f, at, SEEK_SET); if (fread(&r, sizeof r, 1, f) != 1 || r.magic != 0x51425243 || at + (long)sizeof r + (long)r.len > size) break;
        if (qbc_n == qbc_cap) qbc_ix = realloc(qbc_ix, (qbc_cap = qbc_cap ? qbc_cap * 2 : 512) * sizeof *qbc_ix);
        qbc_ix[qbc_n++] = (struct QbcRec){r.name, r.src, at + (long)sizeof r, r.len}; at += sizeof r + r.len; }
    qbc_end = at; qbc_f = f; }
// Read ahead (?qbclazy: as needed): a thread started with the program opens qbc.bin as qbc_open did and reads all of it
// (up to 64 MB) in 1 MB pieces, while graphics, sound and the first scripts set up. A start's ~270 records were ~350 ms of
// separate reads on the Switch's SD card. The file is the thread's alone until it is done (qbc_wait(2)): the script engine
// takes records from memory as far as read, appends wait; the memory goes with qbc_tidy. Records come after the file's
// valid end as it was opened, so none of them is in the memory read.
static double t_main; static uint8_t *qpre_mem; static long qpre_len, qpre_have, qpre_bytes; static int qpre_state; static bool qpre_on, *qpre_in; static double qpre_ms;   // state: 1 opened, 2 done with the file
static void qpre_sleep(void) {
#ifdef __SWITCH__
    svcSleepThread(100000);
#else
    usleep(100);
#endif
}
static void qbc_wait(int st) { if (qpre_on) while (__atomic_load_n(&qpre_state, __ATOMIC_ACQUIRE) < st) qpre_sleep(); }
// Only the records the last start used (qbc.idx keeps whose they were, as of qbc_tidy) and those added since are read, in
// file order, gaps under 64 KB read through: the rest (about half the file) is read as needed, as before
static void qpre_body(void) {
    qbc_open_(); long n = qbc_end; uint8_t *m = qbc_f && n > 8 && n <= (64l << 20) ? malloc(n) : NULL; bool *in = m ? calloc(qbc_n + 1, 1) : NULL; if (!in) { free(m); m = NULL; }
    if (m) for (int i = 0; i < qbc_n; i++) in[i] = !qbc_was || qbc_ix[i].off >= qbc_indexed || qbc_was[i];
    qpre_mem = m; qpre_in = in; qpre_len = m ? n : 0; __atomic_store_n(&qpre_state, 1, __ATOMIC_RELEASE);
    for (int i = 0; m && i < qbc_n;) { if (!in[i]) { i++; continue; } long a = qbc_ix[i].off - 24, b = qbc_ix[i].off + (long)qbc_ix[i].len; int j = i + 1;
        for (; j < qbc_n; j++) { if (!in[j]) continue; if (qbc_ix[j].off - 24 - b > (64l << 10)) break; b = qbc_ix[j].off + (long)qbc_ix[j].len; }
        if (a < 0) a = 0; bool ok = !fseek(qbc_f, a, SEEK_SET); for (long at = a; ok && at < b;) { long k = b - at < (1l << 20) ? b - at : (1l << 20); ok = fread(m + at, 1, k, qbc_f) == (size_t)k; at += k; }
        if (!ok) break; qpre_bytes += b - a; __atomic_store_n(&qpre_have, b, __ATOMIC_RELEASE); i = j; }
    qpre_ms = now_ms() - t_main; __atomic_store_n(&qpre_state, 2, __ATOMIC_RELEASE); }
#ifdef __SWITCH__
static Thread qpre_th; static void qpre_thread(void *a) { qpre_body(); }
static void qpre_start(void) { if (strstr(query, "noqbc") || strstr(query, "qbclazy")) return; if (R_FAILED(threadCreate(&qpre_th, qpre_thread, NULL, NULL, 0x10000, 0x2C, 1))) return; qpre_on = true; if (R_FAILED(threadStart(&qpre_th))) { threadClose(&qpre_th); qpre_on = false; } }
#else
static void *qpre_thread(void *a) { qpre_body(); return NULL; }
static void qpre_start(void) { if (strstr(query, "noqbc") || strstr(query, "qbclazy")) return; pthread_t t; qpre_on = true; if (pthread_create(&t, NULL, qpre_thread, NULL)) qpre_on = false; else pthread_detach(t); }
#endif
static void qbc_open(void) { if (qpre_on) qbc_wait(1); else qbc_open_(); }
static uint8_t *qbc_get(uint64_t name, uint64_t src, size_t *len, bool *own) {
    for (int i = qbc_n - 1; i >= 0; i--) if (qbc_ix[i].name == name && qbc_ix[i].src == src) { qbc_ix[i].used = true; long end = qbc_ix[i].off + (long)qbc_ix[i].len; *own = true;
        if (qpre_mem && qpre_in[i] && end <= qpre_len) { while (__atomic_load_n(&qpre_have, __ATOMIC_ACQUIRE) < end && __atomic_load_n(&qpre_state, __ATOMIC_ACQUIRE) < 2) qpre_sleep();
            if (__atomic_load_n(&qpre_have, __ATOMIC_ACQUIRE) >= end) { *len = qbc_ix[i].len; *own = false; return qpre_mem + qbc_ix[i].off; } }
        qbc_wait(2); if (!qbc_f) return NULL; uint8_t *d = malloc(qbc_ix[i].len); fseek(qbc_f, qbc_ix[i].off, SEEK_SET);
        if (fread(d, 1, qbc_ix[i].len, qbc_f) != qbc_ix[i].len) { free(d); return NULL; } *len = qbc_ix[i].len; return d; }
    return NULL; }
static void qbc_put(uint64_t name, uint64_t src, const uint8_t *d, size_t len) {
    qbc_wait(2); if (!qbc_f) return; struct { uint64_t name, src; uint32_t len, magic; } r = {name, src, (uint32_t)len, 0x51425243}; fseek(qbc_f, qbc_end, SEEK_SET);
    if (fwrite(&r, sizeof r, 1, qbc_f) != 1 || fwrite(d, 1, len, qbc_f) != len) { fclose(qbc_f); qbc_f = NULL; return; } fflush(qbc_f);
    if (qbc_n == qbc_cap) qbc_ix = realloc(qbc_ix, (qbc_cap = qbc_cap ? qbc_cap * 2 : 512) * sizeof *qbc_ix);
    qbc_ix[qbc_n++] = (struct QbcRec){name, src, qbc_end + (long)sizeof r, (uint32_t)len, true}; qbc_end += sizeof r + len; }
// after start-up: records nobody used this run that a newer record of the same script replaces are dropped (the file is
// copied without them) once they are over a quarter of it; then qbc.idx is written for the next start
static void qbc_tidy(bool copy) {   // copy: at exit (the copy took 3.6 s on the Switch, 4 s into a start, after an update changed many scripts)
    qbc_wait(2); free(qpre_mem); qpre_mem = NULL; qpre_len = 0; free(qpre_in); qpre_in = NULL;
#ifdef __SWITCH__
    if (qpre_on) { threadWaitForExit(&qpre_th); threadClose(&qpre_th); qpre_on = false; }
#endif
    if (!qbc_f) return; char p[300], np[300], ip[300]; full(p, sizeof p, "native/qbc.bin"); full(np, sizeof np, "native/qbc.new"); full(ip, sizeof ip, "native/qbc.idx");
    long stale = 0; bool *drop = calloc(qbc_n + 1, 1); for (int i = 0; i < qbc_n; i++) if (!qbc_ix[i].used) for (int j = i + 1; j < qbc_n; j++) if (qbc_ix[j].name == qbc_ix[i].name) { drop[i] = true; stale += qbc_ix[i].len + 24; break; }
    double t = now_ms(); bool copied = false;
    if (copy && stale > qbc_end / 4 && stale > (1 << 20)) { FILE *o = fopen(np, "wb"); uint32_t h[2] = {0x4251494b, qbc_version()}; bool ok = o && fwrite(h, 4, 2, o) == 2; long at = 8; int k = 0; uint8_t *buf = NULL; size_t cap = 0; struct QbcRec *nl = malloc((qbc_n + 1) * sizeof *nl);
        for (int i = 0; ok && i < qbc_n; i++) { if (drop[i]) continue; struct QbcRec e = qbc_ix[i]; if (e.len > cap) buf = realloc(buf, cap = e.len); struct { uint64_t name, src; uint32_t len, magic; } r = {e.name, e.src, e.len, 0x51425243};
            fseek(qbc_f, e.off, SEEK_SET); ok = fread(buf, 1, e.len, qbc_f) == e.len && fwrite(&r, sizeof r, 1, o) == 1 && fwrite(buf, 1, e.len, o) == e.len; e.off = at + (long)sizeof r; at += sizeof r + e.len; nl[k++] = e; }
        free(buf); if (o) fclose(o);
        if (ok) { fclose(qbc_f); qbc_f = NULL; remove(ip); remove(p); if (!rename(np, p)) { qbc_f = fopen(p, "r+b"); free(qbc_ix); qbc_ix = nl; nl = NULL; qbc_n = qbc_cap = k; qbc_end = at; qbc_indexed = 0; copied = true; } }
        else remove(np);   // the old file and its index stay as they were
        free(nl); if (!qbc_f) { free(drop); return; } }
    free(drop);
    bool moved = false; for (int i = 0; qbc_was && i < qbc_n && !moved; i++) moved = qbc_ix[i].off < qbc_indexed && qbc_ix[i].used != qbc_was[i];   // which a start uses: kept for the read-ahead
    if ((qbc_end != qbc_indexed || moved) && qbc_n) { FILE *x = fopen(ip, "wb"); struct { uint32_t magic, ver; int64_t end; uint32_t n, pad; } ih = {0x5844494b, qbc_version(), qbc_end, (uint32_t)qbc_n, 0};
        if (x) { bool ok = fwrite(&ih, sizeof ih, 1, x) == 1 && fwrite(qbc_ix, sizeof *qbc_ix, qbc_n, x) == (size_t)qbc_n; fclose(x); if (!ok) remove(ip); else qbc_indexed = qbc_end; } }
    say("qbc: %d records, %.1f MB%s, %.0f ms", qbc_n, qbc_end / 1e6, copied ? " (stale ones dropped)" : stale > qbc_end / 4 && stale > (1 << 20) ? " (stale ones dropped at exit)" : "", now_ms() - t); }
// key: what the source is (0: its hash; a pack file: the pack and where in it, so a start need not read it). src NULL:
// only the cache is looked at, and JS_UNINITIALIZED comes back when the source is needed
static double st_io, st_de, st_hash, st_comp; static int st_n; static size_t st_bytes;   // ?startlog: where the scripts' start goes
static struct { uint64_t name, src; } srcs_[128]; static int srcs_n;   // the source hash of each script run from its text (nx.sourceHash)
static int eval_type = JS_EVAL_TYPE_GLOBAL;   // JS_EVAL_TYPE_MODULE while a module (three.js) is compiled
static JSValue compile(JSContext *c, const char *src, size_t len, const char *name, uint64_t key, bool *hit) {
    qbc_open(); *hit = false; if (!qbc_f) return src ? JS_Eval(c, src, len, name, eval_type | JS_EVAL_FLAG_COMPILE_ONLY) : JS_UNINITIALIZED;
    double q0 = now_ms(); uint64_t nh = fnv64(name, strlen(name), 0xcbf29ce484222325ull), sh = key ? key : fnv64(src, len, 0xcbf29ce484222325ull ^ len); double q1 = now_ms(); if (!key && src && srcs_n < 128) { srcs_[srcs_n].name = nh; srcs_[srcs_n++].src = sh; } size_t bl; bool own; uint8_t *bc = qbc_get(nh, sh, &bl, &own); double q2 = now_ms(); st_hash += q1 - q0; st_io += q2 - q1;
    if (bc) { JSValue fn = JS_ReadObject(c, bc, bl, JS_READ_OBJ_BYTECODE); st_de += now_ms() - q2; st_n++; st_bytes += bl; if (own) free(bc); if (!JS_IsException(fn)) { *hit = true; return fn; } JS_FreeValue(c, JS_GetException(c)); }
    if (!src) return JS_UNINITIALIZED;
    JSValue fn = JS_Eval(c, src, len, name, eval_type | JS_EVAL_FLAG_COMPILE_ONLY); if (JS_IsException(fn)) return fn;
    size_t sz; uint8_t *out = JS_WriteObject(c, &sz, fn, JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_STRIP_SOURCE); if (out) { qbc_put(nh, sh, out, sz); js_free(c, out); } else JS_FreeValue(c, JS_GetException(c));   // no source text: every function's (nested ones over and over) was most of the file
    return fn; }
// ES modules (import() of three.js by the game's 3D scenes): a relative name is taken against the importing file's folder;
// the source comes from nxModuleSource_(name) (env.js: the pack's file with boot.js's patches), compiled into qbc.bin too
static char *mod_normalize(JSContext *c, const char *base, const char *name, void *op) {
    if (name[0] != '.') return js_strdup(c, name);
    char b[1024]; const char *sl = strrchr(base, '/'); snprintf(b, sizeof b, "%.*s%s%s", sl ? (int)(sl - base) : 0, base, sl ? "/" : "", name);
    char *seg[64]; int ns = 0; char out[1024]; size_t o = 0;
    for (char *t = strtok(b, "/"); t && ns < 64; t = strtok(NULL, "/")) { if (!strcmp(t, ".")) continue; if (!strcmp(t, "..") && ns && strcmp(seg[ns - 1], "..")) { ns--; continue; } seg[ns++] = t; }
    out[0] = 0; for (int i = 0; i < ns; i++) o += snprintf(out + o, o < sizeof out ? sizeof out - o : 0, "%s%s", i ? "/" : "", seg[i]); return js_strdup(c, out); }
static JSModuleDef *mod_load(JSContext *c, const char *name, void *op) {
    JSValue g = JS_GetGlobalObject(c), f = JS_GetPropertyStr(c, g, "nxModuleSource_"), a = JS_NewString(c, name); JS_FreeValue(c, g);
    JSValue src = JS_IsFunction(c, f) ? JS_Call(c, f, JS_UNDEFINED, 1, &a) : JS_NULL; JS_FreeValue(c, f); JS_FreeValue(c, a);
    if (JS_IsException(src)) return NULL; if (!JS_IsString(src)) { JS_FreeValue(c, src); JS_ThrowReferenceError(c, "could not load module '%s'", name); return NULL; }
    size_t len; const char *s = JS_ToCStringLen(c, &len, src); double t0 = now_ms(); bool hit = false; eval_type = JS_EVAL_TYPE_MODULE; JSValue fn = compile(c, s, len, name, 0, &hit); eval_type = JS_EVAL_TYPE_GLOBAL;
    JS_FreeCString(c, s); JS_FreeValue(c, src); if (JS_IsException(fn)) return NULL;
    if (strstr(query, "&modlog")) say("module %s: %s in %.0f ms", name, hit ? "from qbc.bin" : "compiled", now_ms() - t0);
    JSModuleDef *m = JS_VALUE_GET_PTR(fn); JS_FreeValue(c, fn); return m; }
// run(name): a script of the game, in the global scope. run(name, source): a patched copy. run(name, source | null, patches):
// a patched copy of a pack's file kept in qbc.bin by the file and its patches (a text naming them), so a start need not read
// and patch it: with null, false comes back when it is not kept (then the source is wanted)
GLF(js_run) {
    double tr = now_ms(); char p[768]; const char *s = JS_ToCString(c, v[0]); size_t len = 0; char *b = NULL; int pak; PakFile *pk = pak_find(s, &pak); full(p, sizeof p, s);
    bool patched = n > 1 && JS_IsString(v[1]); uint64_t key = 0; JSValue fn = JS_UNINITIALIZED; bool hit = false; double ta = now_ms(), tc = 0;
    if (n > 2 && !patched && (!pk || !JS_IsString(v[2]))) { JS_FreeCString(c, s); return JS_FALSE; }   // not a pack's: the source is wanted
    if (n > 2 && JS_IsString(v[2]) && pk) { size_t kl; const char *ks = JS_ToCStringLen(c, &kl, v[2]); struct { uint64_t id, off; uint64_t size; } k = {paks[pak].id, pk->off, pk->size};
        key = (fnv64(&k, sizeof k, 0x6b69706b71626331ull) ^ fnv64(ks, kl, 0x7061746368657321ull)) | 1; JS_FreeCString(c, ks);
        if (!patched) { double q = now_ms(); fn = compile(c, NULL, 0, s, key, &hit); tc = now_ms() - q; if (!hit) { JS_FreeCString(c, s); return JS_FALSE; } } }
    if (patched) { const char *q = JS_ToCStringLen(c, &len, v[1]); b = malloc(len + 1); memcpy(b, q, len + 1); JS_FreeCString(c, q); }
    else if (hit) {}
    else if (pk) { struct { uint64_t id, off; uint64_t size; } k = {paks[pak].id, pk->off, pk->size}; key = fnv64(&k, sizeof k, 0x6b69706b71626331ull) | 1; double q = now_ms(); fn = compile(c, NULL, 0, s, key, &hit); tc = now_ms() - q;
        if (!hit) { len = pk->size; b = malloc(len + 1); pak_read(pak, pk->off, (uint8_t *)b, len); b[len] = 0; } }
    else { FILE *f = fopen(p, "rb"); if (!f) { JS_FreeCString(c, s); return JS_NewBool(c, false); } fseek(f, 0, SEEK_END); len = ftell(f); rewind(f); b = malloc(len + 1); len = fread(b, 1, len, f); b[len] = 0; fclose(f); }
    static double compiling; static int hits, runs; double t0 = now_ms() - tc; if (!hit) fn = compile(c, b, len, s, key, &hit); double t1 = now_ms(); (void)ta; JSValue r = JS_IsException(fn) ? fn : JS_EvalFunction(c, fn); double t2 = now_ms();
    compiling += t1 - t0; hits += hit; runs++; const char *rt = strstr(query, "runtimes");   // ?runtimes[=ms]: the scripts that took longer than that
    if (rt && t2 - tr >= (rt[8] == '=' ? atof(rt + 9) : 0)) say("RUNT %s %zu file %.1f %s %.1f run %.1f (all: %d of %d from qbc.bin, %.0f ms compiling)", s, len, t0 - tr, hit ? "read" : "compile", t1 - t0, t2 - t1, hits, runs, compiling);
    free(b); if (JS_IsException(r)) report(c, s); JS_FreeCString(c, s); JS_FreeValue(c, r); return JS_NewBool(c, true); }
GLF(js_qbc_tidy) { qbc_tidy(false); return JS_UNDEFINED; }
GLF(js_source_hash) {   // sourceHash(name): the hash of the text a script ran from (its latest run), or null
    const char *s = JS_ToCString(c, v[0]); if (!s) return JS_EXCEPTION; uint64_t nh = fnv64(s, strlen(s), 0xcbf29ce484222325ull); JS_FreeCString(c, s);
    for (int i = srcs_n - 1; i >= 0; i--) if (srcs_[i].name == nh) { char hx[20]; snprintf(hx, sizeof hx, "%016llx", (unsigned long long)srcs_[i].src); return JS_NewString(c, hx); } return JS_NULL; }
static void rejected(JSContext *c, JSValueConst p, JSValueConst reason, bool handled, void *o) {
    if (handled) return; JSValue g = JS_GetGlobalObject(c), f = JS_GetPropertyStr(c, g, "onRejection_"); JSValueConst a[2] = {p, reason}; JS_FreeValue(c, JS_Call(c, f, g, 2, a)); JS_FreeValue(c, f); JS_FreeValue(c, g); }
#ifdef __SWITCH__
// buttons pressed between two frames (a press shorter than a long frame, say while a fight loads) still count: a thread
// samples the pad every 4 ms and the frame takes what it saw held since the last one
static uint64_t pad_latch, pad_latch2; static volatile bool input_run;
static void input_thread(void *a) { PadState p, p2; padInitializeDefault(&p); padInitialize(&p2, HidNpadIdType_No2); while (input_run) { padUpdate(&p); padUpdate(&p2); __atomic_fetch_or(&pad_latch, padGetButtons(&p), __ATOMIC_RELAXED); __atomic_fetch_or(&pad_latch2, padGetButtons(&p2), __ATOMIC_RELAXED); svcSleepThread(4000000); } }
#endif
static double lw_js, lw_sleep;   // the loading window's time in timers / decoded pictures, and asleep waiting for them (the stats line)
static double t_main;   // start-up times: "start: ..." lines
static double call_t; static int hang_ms;   // KI_HANG=<ms> (PC): stop any one call into the game after that long and say where it was
// KI_PROF=<file> (PC) or &prof in the options: where the script is, sampled every 4 ms inside calls longer than 60 ms (&prof=N: N ms;
// &proffrom=F: from frame F on; &profdepth=D: D lines of stack, 7 by default, with Error.stackTraceLimit raised to match):
// "<ms into the call>@<frame>|<stack>"
static FILE *prof; static double prof_t;
static int prof_frame;   // the frame a profile sample was taken in (prof.txt: ms@frame|stack)
static void sample(JSContext *c) { double t = now_ms(); static double least; static int from; if (!least) { const char *q = strstr(query, "&prof="); least = q ? atof(q + 6) : 60; q = strstr(query, "&proffrom="); from = q ? atoi(q + 10) : 0; } if (prof_frame < from) return; /* &proffrom=N: only from the Nth frame shown */ if (t - call_t < least || t - prof_t < 2) return; prof_t = t; static JSValue fn; static bool in; if (in) return; in = true; if (!JS_IsObject(fn)) { const char *q = "(() => new Error().stack)"; fn = JS_Eval(c, q, strlen(q), "prof", 0); } JSValue e = JS_UNDEFINED, k = JS_Call(c, fn, JS_UNDEFINED, 0, NULL); in = false; const char *z = JS_ToCString(c, k);
    if (z) { fprintf(prof, "%.0f@%d|", t - call_t, prof_frame); int lines = 0; static int depth; if (!depth) { const char *d = strstr(query, "&profdepth="); depth = d ? atoi(d + 11) : 7; if (depth < 1) depth = 7; } for (const char *q = z; *q && lines < depth; q++) { if (*q == '\n') { lines++; fputc(';', prof); } else fputc(*q, prof); } fputc('\n', prof); fflush(prof); JS_FreeCString(c, z); }   /* flushed: a run that ends abruptly keeps its samples */ JS_FreeValue(c, k); JS_FreeValue(c, e); }
static int watchdog(JSContext *c, void *o) { if (prof) sample(c); if (!hang_ms || now_ms() - call_t < hang_ms) return 0; call_t = now_ms(); say("watchdog:"); return 1; }
static void jobs(JSRuntime *rt) { JSContext *c; int r; call_t = now_ms(); while ((r = JS_ExecutePendingJob(rt, &c))) { if (r < 0) report(c, "promise job"); } }
#ifdef __SWITCH__
static int nx_random(void *o, uint8_t *b, size_t n) { randomGet(b, n); return 0; }
#endif
static void game(void *arg) {
    JSRuntimeOptions o = {.version = JS_RUNTIME_OPTIONS_VERSION};
#ifdef __SWITCH__
    o.random_bytes = nx_random;
#endif
    JSRuntime *rt = JS_NewRuntime3(&o); JS_SetModuleLoaderFunc(rt, mod_normalize, mod_load, NULL); JS_SetMaxStackSize(rt, 6 << 20); JS_SetGCThreshold(rt, GC_LIMIT); JS_SetHostPromiseRejectionTracker(rt, rejected, NULL);
    if (getenv("KI_HANG")) { hang_ms = atoi(getenv("KI_HANG")); JS_SetInterruptHandler(rt, watchdog, NULL); } call_t = now_ms();
    if (getenv("KI_PROF")) prof = fopen(getenv("KI_PROF"), "w"); else if (strstr(query, "&prof")) { char pp[300]; full(pp, sizeof pp, "native/prof.txt"); prof = fopen(pp, "w"); } if (prof) JS_SetInterruptHandler(rt, watchdog, NULL);
    JSContext *c = JS_NewContext(rt); JSValue g = JS_GetGlobalObject(c), x = JS_NewObject(c), gl = JS_NewObject(c);
    JS_NewClassID(rt, &bitmap_id); JS_NewClass(rt, bitmap_id, &bitmap_class); JS_NewClassID(rt, &sound_id); JS_NewClass(rt, sound_id, &sound_class); JS_SetClassProto(c, sound_id, JS_NewObject(c)); JSValue bp = JS_NewObject(c);
    JS_SetPropertyStr(c, bp, "close", JS_NewCFunction(c, js_bitmap_close, "close", 0)); JS_SetPropertyStr(c, bp, "pixels", JS_NewCFunction(c, js_bitmap_pixels, "pixels", 0)); JS_SetClassProto(c, bitmap_id, bp);
    JS_SetPropertyFunctionList(c, gl, gl_functions, sizeof gl_functions / sizeof *gl_functions);
    static const JSCFunctionListEntry fns[] = {E("read", js_read, 1), E("size", js_size, 1), E("wsOpen", js_ws_open, 2), E("wsSend", js_ws_send, 2), E("wsClose", js_ws_close, 3), E("http", js_http, 5), E("netCancel", js_net_cancel, 1), E("netPoll", js_net_poll, 1), E("random", js_random, 1), E("keyboard", js_keyboard, 3), E("fnv16", js_fnv16, 2), E("fnvBytes", js_fnv_bytes, 2), E("sha256", js_sha256, 1), E("ecGenerate", js_ec_generate, 0), E("ecSign", js_ec_sign, 2), E("ecVerify", js_ec_verify, 3), E("ecPublic", js_ec_public, 1), E("write", js_write, 2), E("list", js_list, 1), E("remove", js_remove, 1), E("text", js_text, 1), E("bytes", js_bytes, 1), E("gunzip", js_gunzip, 1), E("inflate", js_inflate, 4), E("bitmap", js_bitmap, 4), E("decode", js_decode, 2),
        E("decoded", js_decoded, 1), E("artFrame", js_art_frame, 4), E("glesTest", js_gles_test, 0), E("pad", js_pad, 0), E("touch", js_touch, 0), E("now", js_now, 0), E("print", js_print, 1), E("quit", js_quit, 0), E("relaunch", js_relaunch, 0), E("run", js_run, 2), E("sourceHash", js_source_hash, 1), E("strokePrefix", js_stroke_prefix, 8), E("qbcTidy", js_qbc_tidy, 0), E("stats", js_stats, 0), E("mem", js_mem, 0), E("memParts", js_mem_parts, 0)
#ifdef QJS_REFERRERS
        , E("debugPath", js_debug_path, 1), E("debugCounts", js_debug_counts, 0), E("debugFind", js_debug_find, 2)
#endif
        
#ifdef MEMTRACE
        , E("bigAllocs", js_big_allocs, 0)
#endif
        , E("hash", js_hash, 1), E("scoreRows", js_score_rows, 7), E("skyMask", js_sky_mask, 5), E("kiProj", js_ki_proj, 6), E("ki2Move", js_ki2_move, 1), E("ki2Vertical", js_ki2_vertical, 1), E("ki2SmokeTail", js_ki2_smoke_tail, 2), E("gcInfo", js_gc_info, 0), E("capture", js_capture, 2), E("shot", js_shot, 0), E("noise", js_noise, 1), E("bitmapBytes", js_bitmaps, 0), E("fill", js_fill, 11), E("blit", js_blit, 15), E("rgb555", js_rgb555, 2), E("alpha555", js_alpha555, 3), E("sprite", js_sprite, 15), E("stage2", js_stage2, 14), E("stage2Run", js_stage2_run, 0), E("skyTiles", js_sky_tiles, 3), E("skyRows", js_sky_rows, 7), E("project1", js_project1, 3), E("stage1", js_stage1, 9), E("stage1Run", js_stage1_run, 0), E("skyLayer", js_sky_layer, 7), E("skyPatch", js_sky_patch, 3), E("tint", js_tint, 2), E("cloud", js_cloud, 10), E("panorama", js_panorama, 5), E("overlay", js_overlay, 4), E("canyon", js_canyon, 5), E("canyonWide", js_canyon_wide, 8), E("springs", js_springs, 5), E("gc", js_gc, 0), E("skyPlan", js_sky_plan, 8), E("planDecode", js_plan_decode, 4), E("beamRow", js_beam_row, 5), E("box", js_box, 1), E("boxPixels", js_box_pixels, 6), E("used", js_used, 1), E("quadVerts", js_quad_verts, 14), E("quadRun", js_quad_run, 8), E("motion", js_motion, 3), E("shares", js_shares, 5), E("soundDecode", js_sound_decode, 2), E("soundPitch", js_sound_pitch, 3), E("soundPeek", js_sound_peek, 3), E("play", js_play, 9), E("gain", js_gain, 3), E("stop", js_stop, 1), E("ended", js_ended, 0), E("atime", js_atime, 0), E("voices", js_voices, 0), E("font", js_font, 1), E("glyphs", js_text_shape, 6), E("ink", js_ink, 10), E("unmultiply", js_unmultiply, 2), E("mips", js_mips, 9), E("arc", js_arc, 6), E("arcBlocks", js_arc_blocks, 1), E("differ", js_differ, 2), E("shape", js_shape, 7), E("dashes", js_dashes, 18), E("polygon", js_polygon, 4), E("side", js_side, 8), E("picture", js_picture, 12), E("pictureAsync", js_picture_async, 10), E("inflateAsync", js_inflate_async, 5), E("stain", js_stain, 13), E("alpha", js_alpha, 1), E("feather", js_feather, 5), E("rle3", js_rle3, 3), E("weather2", js_weather2, 10), E("readAsync", js_read_async, 4), E("gunzipAsync", js_gunzip_async, 2), E("saveGz", js_save_gz, 3), E("ki1Rows", js_ki1_rows, 5), E("ki2Draw", js_ki2_draw, 5), E("workStats", js_work_stats, 0), E("cloudShift", js_cloud_shift, 4), E("tone", js_tone, 2), E("texture", js_texture, 4), E("backdrop", js_backdrop, 5), E("quad", js_quad, 13), E("quads", js_quads, 6), E("path", js_path, 9), E("pour", js_pour, 13), E("clip", js_clip, 8), E("layer", js_layer, 6), E("cut", js_cut, 6), E("fire", js_fire, 6), E("base64", js_base64, 1), E("grain", js_grain, 3), E("sky", js_sky, 11), E("blur", js_blur, 4), E("warp", js_warp, 13)};
    JS_SetPropertyFunctionList(c, x, fns, sizeof fns / sizeof *fns);
#ifdef __SWITCH__
    // Mesa's options, before its first context (a Mesa with a shader cache, such as the Switch Mesa 26 SDK, keeps the
    // compiled programs of the 3D scenes in native/glcache between sessions; &glcache0: none; &gldriver=zink|nvc0; &glthread=0|1)
    { char d[300]; full(d, sizeof d, "native/glcache"); setenv("MESA_SHADER_CACHE_DIR", d, 0); setenv("MESA_SHADER_CACHE_MAX_SIZE", "128M", 0); if (strstr(query, "glcache0")) setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
      const char *v = strstr(query, "gldriver="); if (v) { char b[16]; snprintf(b, sizeof b, "%.*s", (int)strcspn(v + 9, "&"), v + 9); setenv("MESA_SWITCH_GL_DRIVER", b, 1); }
      v = strstr(query, "glthread="); if (v) setenv("MESA_SWITCH_GLTHREAD", v[9] == '1' ? "1" : "0", 1); }
#endif
    gles_query_ = query; gles_install(c, x); JS_SetPropertyStr(c, x, "gl", gl); JS_SetPropertyStr(c, x, "query", JS_NewString(c, query)); JS_SetPropertyStr(c, x, "release", JS_NewInt32(c, NX_RELEASE)); JS_SetPropertyStr(c, x, "arcAbi", JS_NewInt32(c, arc_abi()));
    { size_t rl = strlen(root); const char *me = !strncmp(self_nro, root, rl) && self_nro[rl] == '/' ? self_nro + rl + 1 : self_nro; JS_SetPropertyStr(c, x, "self", JS_NewString(c, me)); }   // under the root: relative, as nx.read takes it
    JS_SetPropertyStr(c, x, "width", JS_NewInt32(c, W)); JS_SetPropertyStr(c, x, "height", JS_NewInt32(c, H));
    JS_SetPropertyStr(c, x, "maxFrames", JS_NewInt32(c, max_frames)); JS_SetPropertyStr(c, g, "nx", x);
    say("start: script engine %.0f ms", now_ms() - t_main); JSValueConst a = JS_NewString(c, "native/env.js"); JS_FreeValue(c, js_run(c, JS_UNDEFINED, 1, &a)); a = JS_NewString(c, "native/boot.js"); JS_FreeValue(c, js_run(c, JS_UNDEFINED, 1, &a)); double tj = now_ms(); jobs(rt); if (strstr(query, "startlog")) say("start: waiting jobs %.0f ms", now_ms() - tj); say("start: game scripts done %.0f ms", now_ms() - t_main); if (strstr(query, "startlog")) say("start: %d scripts from qbc.bin (%.1f of %.1f MB, %d records): reading %.0f ms (%.1f MB read ahead by %.0f ms), making them %.0f ms, source hashes %.0f ms", st_n, st_bytes / 1048576.0, qbc_end / 1048576.0, qbc_n, st_io, qpre_bytes / 1048576.0, qpre_ms, st_de, st_hash);
    JSValue frame = JS_GetPropertyStr(c, g, "frame_"); JSValue pump = JS_GetPropertyStr(c, g, "pump_"), timers = JS_GetPropertyStr(c, g, "timers_"); double t0 = now_ms(), slow = 0, busy = 0; int count = 0, late = 0, over = 0; double shown = now_ms(); extern double gfx_waited;
#ifdef __SWITCH__
    PadState pad, pad2; padConfigureInput(2, HidNpadStyleSet_NpadStandard); padInitializeDefault(&pad); padInitialize(&pad2, HidNpadIdType_No2); hidInitializeTouchScreen();   // player 1: controller 1 or handheld; player 2: controller 2
    static Thread in_th; input_run = true; bool in_ok = R_SUCCEEDED(threadCreate(&in_th, input_thread, NULL, NULL, 0x4000, 0x2B, 2)); if (in_ok) threadStart(&in_th);
    gfx_window();   // the screen: after the Thorhax intro, which the game waits for here, just before its first frame (intro_hold)
#endif
    while (!quit) {
#ifdef __SWITCH__
        if (!appletMainLoop()) break; padUpdate(&pad); padUpdate(&pad2); uint64_t k = padGetButtons(&pad) | __atomic_exchange_n(&pad_latch, 0, __ATOMIC_RELAXED), k2 = padGetButtons(&pad2) | __atomic_exchange_n(&pad_latch2, 0, __ATOMIC_RELAXED); pad_word = pad_word2 = 0;
        // by letter (the user's choice, 2026-12-23): Switch A is the game's A (confirm), B its B (back), X its X, Y its Y; js/boot.js names
        // the Nintendo prompts the same way, so every prompt shows the Switch button to press
        static const struct { uint64_t nx; int b; } map[] = {{HidNpadButton_A, 0}, {HidNpadButton_B, 1}, {HidNpadButton_X, 2}, {HidNpadButton_Y, 3}, {HidNpadButton_L, 4}, {HidNpadButton_R, 5}, {HidNpadButton_ZL, 6}, {HidNpadButton_ZR, 7},
            {HidNpadButton_Minus, 8}, {HidNpadButton_Plus, 9}, {HidNpadButton_StickL, 10}, {HidNpadButton_StickR, 11}, {HidNpadButton_Up, 12}, {HidNpadButton_Down, 13}, {HidNpadButton_Left, 14}, {HidNpadButton_Right, 15}};
        for (size_t i = 0; i < sizeof map / sizeof *map; i++) { if (k & map[i].nx) pad_word |= 1u << map[i].b; if (k2 & map[i].nx) pad_word2 |= 1u << map[i].b; }
        for (int i = 0; i < 2; i++) { HidAnalogStickState s = padGetStickPos(&pad, i); stick[i * 2] = s.x / 32767.f; stick[i * 2 + 1] = -s.y / 32767.f; s = padGetStickPos(&pad2, i); stick2[i * 2] = s.x / 32767.f; stick2[i * 2 + 1] = -s.y / 32767.f; }
        if (intro_wait_up) { if (!((padGetButtons(&pad) | padGetButtons(&pad2)) & 0xFFFF)) intro_wait_up = false; k = k2 = 0; }   // the button that ended the intro: not the game's
        pad2_on = padIsConnected(&pad2);
        { HidTouchScreenState ts; touch_n = 0; if (hidGetTouchScreenStates(&ts, 1) && ts.count > 0) { touch_n = ts.count > 4 ? 4 : ts.count; for (int i = 0; i < touch_n; i++) { touch_id[i] = ts.touches[i].finger_id; touch_xy[2 * i] = (float)ts.touches[i].x; touch_xy[2 * i + 1] = (float)ts.touches[i].y; } } }
        if ((k & (HidNpadButton_Plus | HidNpadButton_Minus)) == (HidNpadButton_Plus | HidNpadButton_Minus) && (k & HidNpadButton_L) && (k & HidNpadButton_R)) break;   // L + R + Plus + Minus leaves
#endif
#ifndef __SWITCH__
        { static const char *script; static int f; if (!script && !(script = getenv("KI_PAD"))) script = ""; pad_word = 0; for (const char *q = script; *q;) { int a, b; unsigned m; if (sscanf(q, "%d-%d:%x", &a, &b, &m) == 3 && f >= a && f < b) pad_word |= m; q = strchr(q, ','); if (!q) break; q++; } f++; }   // KI_PAD="60-64:2,120-124:2000": buttons (hex) held in those frames
        { static const char *script; static int f; if (!script && !(script = getenv("KI_PAD2"))) script = ""; pad_word2 = 0; pad2_on = *script != 0; for (const char *q = script; *q;) { int a, b; unsigned m; if (sscanf(q, "%d-%d:%x", &a, &b, &m) == 3 && f >= a && f < b) pad_word2 |= m; q = strchr(q, ','); if (!q) break; q++; } f++; }   // KI_PAD2: player 2's, and there is a second controller
        { static const char *script; static int f; if (!script && !(script = getenv("KI_TOUCH"))) script = ""; touch_n = 0;
            for (const char *q = script; *q;) { int a, b; float x, y, x2, y2; int n = sscanf(q, "%d-%d:%f,%f>%f,%f", &a, &b, &x, &y, &x2, &y2);
                if (n >= 4 && f >= a && f < b && touch_n < 4) { float t = n == 6 && b - 1 > a ? (float)(f - a) / (float)(b - 1 - a) : 0; touch_id[touch_n] = 0; touch_xy[2 * touch_n] = n == 6 ? x + (x2 - x) * t : x; touch_xy[2 * touch_n + 1] = n == 6 ? y + (y2 - y) * t : y; touch_n++; }
                q = strchr(q, ';'); if (!q) break; q++; } f++; }   // KI_TOUCH="100-106:640,360;200-260:400,300>400,100": a tap, then a drag
#endif
        gfx_waited = 0; double t = now_ms(), lj0 = lw_js, ls0 = lw_sleep, lw_tmax = 0, lw_pmax = 0; call_t = t; JSValue r = JS_Call(c, frame, g, 0, NULL); if (JS_IsException(r)) report(c, "frame"); JS_FreeValue(c, r); jobs(rt);
        double d = now_ms() - t - gfx_waited; busy += d; if (d > 16.6) over++;
        if (count == 0 && t_main > 0) say("start: first frame's script %.0f ms (from %.0f ms)", now_ms() - t, t - t_main);
        static double win; if (!win) { const char *q = strstr(query, "&loadwin="); win = q ? atof(q + 9) : 11; if (win < 4 || win > 16) win = 11; }   // &loadwin=N (ms): the window below
        while (now_ms() - t < win) {   // loading: hand over pictures as they finish, not once a frame; timers due meanwhile run too
            LOCK; bool more = todo || done_ || working; UNLOCK; int32_t ran = 0; double w0 = now_ms();
            JSValue tr = JS_Call(c, timers, g, 0, NULL); if (JS_IsException(tr)) report(c, "timers"); else JS_ToInt32(c, &ran, tr); JS_FreeValue(c, tr); jobs(rt);
            { double z = now_ms() - w0; if (z > lw_tmax) lw_tmax = z; }
            if (!more && !ran) break; if (!more) continue;
            double w1 = now_ms(); JSValue g2 = JS_Call(c, pump, g, 0, NULL); if (JS_IsException(g2)) report(c, "pump"); JS_FreeValue(c, g2); jobs(rt);
            { double z = now_ms() - w1; if (z > lw_pmax) lw_pmax = z; }
            lw_js += now_ms() - w0; if (ran) continue; w0 = now_ms();
#ifdef __SWITCH__
            svcSleepThread(200000);
#else
            usleep(200);
#endif
            lw_sleep += now_ms() - w0;
        } if (d > slow) slow = d;
        if (cap_rec) gfx_capture_arm();
        double tp = now_ms(); gfx_present();
        { static double ft = -1, last; if (ft < 0) { const char *q = strstr(query, "&ftime="); ft = q ? atof(q + 7) : 0; }   // &ftime=N: frames over N ms, in parts
          double e = now_ms(); if (ft > 0 && last > 0 && e - last > ft) say("ftime %d: %.0f ms = before %.0f, script %.0f (gpu waits %.0f), loading window %.0f (longest timers %.0f, pictures %.0f) + asleep %.0f, present %.0f", count, e - last, t - last, d + gfx_waited, gfx_waited, lw_js - lj0, lw_tmax, lw_pmax, lw_sleep - ls0, e - tp);
          last = e; }
        if (cap_on) cap_step(gfx_waited);
        count++; prof_frame++; if (count == 1 && t_main > 0) { say("start: first picture %.0f ms", now_ms() - t_main); t_main = -1; pak1_start(); } { static int frames_shown; if (++frames_shown == 240) qbc_tidy(false); } { double q = now_ms(); if (q - shown > 25) late++; shown = q; }   // qbc_tidy: once, 4 s in
        static double every; if (!every) { const char *q = strstr(query, "&statms="); every = q ? atof(q + 8) : 5000; if (every < 100) every = 5000; }   // the stats line: every 5 s, or &statms=N
        if (now_ms() - t0 >= every) { char b[300]; gfx_stats(b, sizeof b); JSMemoryUsage m = {0}; static int lines; if (lines++ % 12 == 0) JS_ComputeMemoryUsage(rt, &m);   // walks every object: now and then
            say("[%6.1f] %.1f fps, script %.2f ms (max %.1f, %d over 16.6), %d late, js %.0f MB, bitmaps %.0f MB, %s", now_ms() / 1000, count * 1000 / (now_ms() - t0), busy / count, slow, over, late, m.memory_used_size / 1048576., bitmap_bytes / 1048576., b);
            if (lw_js + lw_sleep > count) say("  loading window: %.2f ms a frame in timers / pictures, %.2f ms asleep waiting", lw_js / count, lw_sleep / count); lw_js = lw_sleep = 0;
            t0 = now_ms(); count = late = over = 0; busy = slow = 0; shown = t0; }
    }
#ifdef __SWITCH__
    input_run = false; if (in_ok) { threadWaitForExit(&in_th); threadClose(&in_th); }
#endif
    say("leaving"); quit = true; if (prof) fclose(prof); cap_stop(); qbc_tidy(true);
    // the WebGL canvases' GL let go here, on the thread their contexts are current on: one still current on a thread that has
    // ended cannot be destroyed (EGL waits for that thread to release it), and with the Switch Mesa 26 its GPU session then
    // stayed open after the port quit with a 3D scene up (the Arcade Ladders closet), and hbmenu crashed as it started again
    gles_exit();
}
#ifdef __SWITCH__
// hbmenu starts every program in one and the same process: memory that an earlier one marked uncached (for its GPU) and did
// not give back comes to us as ordinary heap, and is some 30 times slower to work in. Called before anything is uncached here.
static void clean_heap(void) {
    u64 at = 0, size = 0, found = 0, fixed = 0; if (envHasHeapOverride()) { at = (u64)envGetHeapOverrideAddr(); size = envGetHeapOverrideSize(); } else { svcGetInfo(&at, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0); svcGetInfo(&size, InfoType_HeapRegionSize, CUR_PROCESS_HANDLE, 0); }
    for (u64 end = at + size; at < end;) { MemoryInfo m; u32 page; if (R_FAILED(svcQueryMemory(&m, &page, at)) || !m.size) break; u64 to = m.addr + m.size < end ? m.addr + m.size : end; if ((m.type & 0xFF) == MemType_Heap && (m.attr & MemAttr_IsUncached)) { found += to - at; if (R_SUCCEEDED(svcSetMemoryAttribute((void *)at, to - at, 8, 0))) fixed += to - at; } at = to; }
    if (found) printf("heap: %llu MB left uncached by an earlier program, %llu MB put right\n", (unsigned long long)(found >> 20), (unsigned long long)(fixed >> 20)); }
#endif
// An update (js/update.js) is downloaded into native/update/stage/ while the game runs and listed in native/update/apply.txt,
// a line a file: from, to, backup (paths under the root, a tab between; no backup: the old file is not kept). It is put in
// place here, at exit, when nothing has those files open any more (the NRO's RomFS, Mesa's shader cache). Anything that
// fails puts back what was moved and leaves native/update/result.json saying so; apply.txt goes either way.
static void mkdirs_(char *p) { for (char *q = strchr(p + 1, '/'); q; q = strchr(q + 1, '/')) { if (q > p && q[-1] == ':') continue; *q = 0; mkdir(p, 0777); *q = '/'; } }
static bool exists_(const char *p) { struct stat st; return !stat(p, &st); }
static void update_swap(void) {
    char lp[300]; full(lp, sizeof lp, "native/update/apply.txt"); FILE *f = fopen(lp, "r"); if (!f) return;
    typedef struct { char from[300], to[300], bak[300]; bool moved, kept; } Swap; Swap *e = NULL; int n = 0, cap = 0; char line[1024];
    while (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; char *t1 = strchr(line, '\t'); if (!t1) continue; *t1++ = 0; char *t2 = strchr(t1, '\t'); if (t2) *t2++ = 0;
        if (!line[0] || !t1[0] || strstr(line, "..") || strstr(t1, "..") || (t2 && strstr(t2, ".."))) continue;
        if (n == cap) { cap = cap ? cap * 2 : 64; Swap *g = realloc(e, cap * sizeof *e); if (!g) break; e = g; }
        Swap *w = &e[n++]; memset(w, 0, sizeof *w); full(w->from, sizeof w->from, line); full(w->to, sizeof w->to, t1); if (t2 && t2[0]) full(w->bak, sizeof w->bak, t2); }
    fclose(f); remove(lp);
    char why[400] = ""; int i = 0;
    for (; i < n && !why[0]; i++) { Swap *w = &e[i];
        if (!exists_(w->from)) { snprintf(why, sizeof why, "%s was not downloaded", w->from + strlen(root) + 1); break; }
        if (exists_(w->to)) { if (w->bak[0]) { remove(w->bak); mkdirs_(w->bak); if (rename(w->to, w->bak)) { snprintf(why, sizeof why, "could not move %s aside", w->to + strlen(root) + 1); break; } w->kept = true; }
            else if (remove(w->to)) { snprintf(why, sizeof why, "could not replace %s", w->to + strlen(root) + 1); break; } }
        mkdirs_(w->to); if (rename(w->from, w->to)) { snprintf(why, sizeof why, "could not put %s in place", w->to + strlen(root) + 1); if (w->kept) rename(w->bak, w->to); w->kept = false; break; }
        w->moved = true; }
    if (why[0]) {   // put back what was done, newest first
        for (int j = i; j >= 0; j--) { if (j >= n) continue; Swap *w = &e[j]; if (w->moved) rename(w->to, w->from); if (w->kept) rename(w->bak, w->to); }
        char rp[300]; full(rp, sizeof rp, "native/update/result.json"); FILE *r = fopen(rp, "w");
        if (r) { fprintf(r, "{\"state\":\"failed\",\"result\":\"failed\",\"message\":\"The update could not be put in place (%s). Nothing was changed.\",\"updatedAt\":\"swap-%lld\"}\n", why, (long long)time(NULL)); fclose(r); }
        printf("update: %s\n", why); }
    else printf("update: %d files put in place\n", n);
    free(e); }
#ifdef __SWITCH__
void ki_say(const char *f, ...) { char b[1024]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); say("%s", b); }   // the intro's log lines
// The Thorhax intro (thorhax_intro/README.md): the game waits here, just before its first frame (or whatever first needs the
// screen: gfx_before_window), until it ends; then the window and the sound are the game's. Closing the software from the
// HOME menu meanwhile ends it.
static void intro_hold(void) {
    if (!intro_on) return; intro_on = false; double t = now_ms();
    while (thorhax_intro_playing()) { if (!appletMainLoop()) { quit = true; break; } svcSleepThread(5000000); }
    thorhax_intro_finish(); audio_init(); intro_wait_up = true; say("start: intro over, the game waited %.0f ms for it", now_ms() - t);
}
#endif
int main(int argc, char **argv) {
    t_main = now_ms();
#ifdef __SWITCH__
    if (argc > 0 && argv[0] && !strncmp(argv[0], "sdmc:/", 6) && strlen(argv[0]) < sizeof self_nro) strcpy(self_nro, argv[0]);
    socketInitializeDefault(); nxlinkStdio(); setvbuf(stdout, NULL, _IOLBF, 512); appletSetMediaPlaybackState(true); clean_heap();
    FILE *qf = fopen("sdmc:/switch/ki-ultimate/native/query.txt", "r"); if (qf) { char q[512]; if (fgets(q, sizeof q, qf)) { q[strcspn(q, "\r\n")] = 0; if (q[0]) strcpy(query, q); } fclose(qf); }   // other options, without rebuilding
#else
    if (argc > 1) snprintf(root, sizeof root, "%s", argv[1]); snprintf(self_nro, sizeof self_nro, "%s/ki-port.nro", root); if (argc > 2) snprintf(query, sizeof query, "%s", argv[2]); if (argc > 3) max_frames = atoi(argv[3]);
#endif
    if (strstr(query, "&capture") || strstr(query, "&rec=")) { cap_v = cap_r0 = cap_a0 = real_ms(); cap_on = true; const char *q = strstr(query, "&capq="); if (q && atoi(q + 6) >= 50 && atoi(q + 6) <= 100) cap_q = atoi(q + 6); audio_lockstep(); }   // recording
    bool early = strstr(query, "bgearly"); if (early) qpre_start();   // the read-aheads: else once the shaders are read (the SD card serves one reader at a time)
    { char a[300]; full(a, sizeof a, "native/update/apply.txt"); remove(a); }   // one left by a run that never got to its exit: not applied now
    gfx_tall_tiles = strstr(query, "&tiles16");
    char p[300]; full(p, sizeof p, "native/log.txt"); logf_ = fopen(p, "w"); log_start();
#ifdef __SWITCH__
    {   // the Thorhax intro, while everything up to the game's first frame loads. Not in recordings, nor when the port starts
        // itself again (nx.relaunch: an update, the game's reload); intro_off.txt in the game folder or nointro in the query: test runs
        full(p, sizeof p, "intro_off.txt"); FILE *f = fopen(p, "r"); if (f) fclose(f);
        bool again = argc > 1 && !strcmp(argv[argc - 1], "nointro"); intro_on = !f && !cap_on && !again && !strstr(query, "nointro");
        if (intro_on) { padConfigureInput(2, HidNpadStyleSet_NpadStandard); nwindowGetDefault(); thorhax_intro_start(); gfx_defer_window = true; gfx_before_window = intro_hold; }
        else say("start: no intro (%s)", f ? "intro_off.txt" : cap_on ? "recording" : again ? "started again" : "query"); }
#endif
    gfx_init(W, H); say("start: graphics %.0f ms", now_ms() - t_main); if (!early) qpre_start(); if (!intro_on) audio_init(); pak_open(); say("start: sound and packs %.0f ms", now_ms() - t_main);
    { const char *q = strstr(query, "&rec="); if (q) { char nm[64]; snprintf(nm, sizeof nm, "%.*s", (int)strcspn(q + 5, "&"), q + 5); cap_start(nm); } }
#ifdef __SWITCH__
    for (int i = 0; i < workers; i++) { threadCreate(&th[i], worker, NULL, NULL, 1 << 20, 0x2D, i % 2 + 1); threadStart(&th[i]); }
    static Thread m; threadCreate(&m, game, NULL, NULL, 8 << 20, 0x2C, 0); threadStart(&m); threadWaitForExit(&m); threadClose(&m);
    thorhax_intro_finish();   // still playing if the game ended before its first frame: stopped, and its threads gone before the NRO is
#else
    for (int i = 0; i < workers; i++) pthread_create(&th[i], NULL, worker, NULL); game(NULL);
#endif
    for (int i = 0; i < workers; i++) { Job *j = calloc(1, sizeof *j); j->id = -1; push(j); }
#ifdef __SWITCH__
    for (int i = 0; i < workers; i++) { threadWaitForExit(&th[i]); threadClose(&th[i]); }
    // the read-ahead threads too: hbmenu runs the next program in this same process, and a thread left open at exit
    // (its stack still mapped) gets the software closed with an error
    if (pak1_async) { threadWaitForExit(&pak1_th); threadClose(&pak1_th); pak1_async = false; }
    if (qpre_on) { threadWaitForExit(&qpre_th); threadClose(&qpre_th); qpre_on = false; }
#else
    for (int i = 0; i < workers; i++) pthread_join(th[i], NULL);
#endif
    net_exit();   // the network's threads too (closed and joined)
    gles_exit();   // the WebGL canvases' GL (Mesa's threads joined)
    arc_exit();   // the arcade modules' executable memory given back (arc.c)
    audio_exit(); gfx_exit(); log_stop(); if (logf_) fclose(logf_);
    update_swap();   // after gfx_exit: the NRO's RomFS is closed
#ifdef __SWITCH__
    if (relaunch_ && envHasNextLoad()) { static char again[600]; snprintf(again, sizeof again, "%s nointro", self_nro); envSetNextLoad(self_nro, again); }   // hbloader starts it again after this exits (without the intro)
    socketExit();
#endif
    return relaunch_ ? 3 : 0;   // the PC build: 3 asks the test script to start it again
}
