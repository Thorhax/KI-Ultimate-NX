// audio.c: decoded sounds and a mixer, behind env.js's AudioContext. JS works out each voice's left/right gain every frame
// from the game's own gain and pan nodes; the mixer ramps to it.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio.h"
#define STB_VORBIS_HEADER_ONLY
#include "third/stb_vorbis.c"
#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#include "third/dr_wav.h"
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#include "third/dr_flac.h"
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "third/dr_mp3.h"
enum { VOICES = 96, RATE = 48000, CHUNK = 512 };
typedef struct { Sound *s; int id; bool on, loop; double pos, step, from, to; int64_t start; float l, r, tl, tr; } Voice;
static Voice v[VOICES]; static int next_id = 1; static int64_t clock_; static int ended[512], ended_n; static volatile bool run;
#ifdef __SWITCH__
#include <switch.h>
static Mutex m; static Thread th; static AudioOutBuffer ab[4]; static int16_t *mem;
#define LOCK mutexLock(&m)
#define UNLOCK mutexUnlock(&m)
#else
#include <pthread.h>
#include <time.h>
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; static pthread_t th; static FILE *wav; static long wav_n;
#define LOCK pthread_mutex_lock(&m)
#define UNLOCK pthread_mutex_unlock(&m)
#endif

// ---- sounds ----
static unsigned le16(const uint8_t *p) { return p[0] | p[1] << 8; } static unsigned le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }
// the player's own files (custom music, UI sounds, voice banks): MP3, FLAC, and WAVs other than 8/16-bit PCM (dr_libs,
// public domain / MIT-0), to 16-bit; more than two channels are mixed down to stereo
static bool decoded(Sound *s, int16_t *o, uint64_t frames, unsigned ch, unsigned rate) {
    if (!o || !frames || !ch || frames > 0x7fffffff / 8) { free(o); return false; }
    if (ch > 2) { for (uint64_t i = 0; i < frames; i++) { int l = 0, r = 0; for (unsigned c = 0; c < ch; c++) { if (c & 1) r += o[i * ch + c]; else l += o[i * ch + c]; }
            unsigned h = (ch + 1) / 2; l /= (int)h; r /= (int)(ch / 2); o[2 * i] = (int16_t)l; o[2 * i + 1] = (int16_t)r; } ch = 2; }
    s->pcm = o; s->len = (int)frames; s->ch = (int)ch; s->rate = (int)rate; return true; }
static bool decode_other(Sound *s, const uint8_t *b, size_t n) {
    if (n > 12 && !memcmp(b, "RIFF", 4)) { drwav_uint64 f; unsigned ch, rate; drwav_int16 *o = drwav_open_memory_and_read_pcm_frames_s16(b, n, &ch, &rate, &f, NULL); return decoded(s, o, f, ch, rate); }
    if (n > 4 && !memcmp(b, "fLaC", 4)) { drflac_uint64 f; unsigned ch, rate; drflac_int16 *o = drflac_open_memory_and_read_pcm_frames_s16(b, n, &ch, &rate, &f, NULL); return decoded(s, o, f, ch, rate); }
    if (n > 4 && (!memcmp(b, "ID3", 3) || (b[0] == 0xff && (b[1] & 0xe0) == 0xe0))) { drmp3_config c; drmp3_uint64 f; drmp3_int16 *o = drmp3_open_memory_and_read_pcm_frames_s16(b, n, &c, &f, NULL); return decoded(s, o, f, c.channels, c.sampleRate); }
    return false; }
bool sound_decode(Sound *s, const uint8_t *b, size_t n) {   // WAV (8/16 bit PCM) or Ogg Vorbis; the rest in decode_other
    if (n > 44 && !memcmp(b, "RIFF", 4)) { int bits = 16; for (size_t p = 12; p + 8 <= n;) { size_t len = le32(b + p + 4); const uint8_t *d = b + p + 8; if (len > n - p - 8) len = n - p - 8;
            if (!memcmp(b + p, "fmt ", 4)) { s->ch = le16(d + 2); s->rate = le32(d + 4); bits = le16(d + 14); }
            else if (!memcmp(b + p, "data", 4)) { if (!s->ch || (bits != 16 && bits != 8)) return decode_other(s, b, n); s->len = (int)(len / (s->ch * bits / 8)); int k = s->len * s->ch; int16_t *o = malloc(2L * k + 2); if (bits == 16) memcpy(o, d, 2L * k); else for (int i = 0; i < k; i++) o[i] = (d[i] - 128) << 8; s->pcm = o; return true; }
            p += 8 + len + (len & 1); } return decode_other(s, b, n); }
    short *o = NULL; int k = stb_vorbis_decode_memory(b, (int)n, &s->ch, &s->rate, &o); if (k <= 0) { free(o); return decode_other(s, b, n); } s->len = k; s->pcm = o; return true; }
void sound_pitch(Sound *o, const Sound *s, double ratio) {   // dcs.js DCS.pitched: same length, other pitch (40 ms Hann grains, lined up)
    int sr = s->rate, N = lrint(sr * .04), H, T = lrint(sr * .008), len = s->len, ch = s->ch; if (N < 64) N = 64; H = N >> 1; float *w = malloc(N * sizeof *w), *y = calloc((size_t)len * ch + 1, sizeof *y); for (int k = 0; k < N; k++) w[k] = .5f - .5f * cosf(2 * (float)M_PI * k / N);
    #define AT(c, p) ({ double p_ = (p); int i_ = (int)p_; float f_ = p_ - i_; p_ >= 0 && i_ + 1 < len ? s->pcm[i_ * ch + (c)] * (1 - f_) + s->pcm[(i_ + 1) * ch + (c)] * f_ : 0.f; })
    double prev = -1; for (int o2 = 0, g = 0; o2 < len; o2 += H, g++) { int best = o2; if (prev >= 0) { double want = prev + H * ratio; float score = -INFINITY; int a = o2 - T < 0 ? 0 : o2 - T, b = o2 + T > len - 1 ? len - 1 : o2 + T;
            for (int q = a; q <= b; q += 2) { float c = 0; for (int k = 0; k < H; k += 4) c += AT(0, q + k * ratio) * AT(0, want + k * ratio); if (c > score) { score = c; best = q; } } }
        prev = best; for (int c = 0; c < ch; c++) for (int k = 0; k < N && o2 + k < len; k++) y[(o2 + k) * ch + c] += AT(c, best + k * ratio) * (!g && k < H ? 1 : w[k]); }
    int16_t *p = malloc(2L * len * ch + 2); for (long i = 0; i < (long)len * ch; i++) p[i] = y[i] > 32767 ? 32767 : y[i] < -32768 ? -32768 : (int16_t)y[i]; free(w); free(y); o->ch = ch; o->rate = sr; o->len = len; o->pcm = p; }
void sound_ref(Sound *s) { __atomic_add_fetch(&s->refs, 1, __ATOMIC_RELAXED); }
long sound_bytes;   // PCM held by live sounds (nx.memParts)
void sound_count(Sound *s) { if (s && s->pcm) __atomic_add_fetch(&sound_bytes, 2L * s->len * s->ch, __ATOMIC_RELAXED); }
void sound_unref(Sound *s) { if (!__atomic_sub_fetch(&s->refs, 1, __ATOMIC_ACQ_REL)) { if (s->pcm) __atomic_sub_fetch(&sound_bytes, 2L * s->len * s->ch, __ATOMIC_RELAXED); free(s->pcm); free(s); } }

// ---- voices ----
static void stop_(Voice *x) { if (ended_n < 512) ended[ended_n++] = x->id; x->on = false; sound_unref(x->s); }
int voice_play(Sound *s, double when, double offset, bool loop, double from, double to, double rate, float l, float r) {
    LOCK; int id = 0; for (int i = 0; i < VOICES; i++) if (!v[i].on) { sound_ref(s); id = next_id++; double len = s->len, a = from * s->rate, b = to > 0 ? to * s->rate : len; if (b > len) b = len; if (a >= b) { a = 0; b = len; }
        v[i] = (Voice){s, id, true, loop && b > a + 1, offset * s->rate, rate * s->rate / RATE, a, b, (int64_t)(when * RATE), l, r, l, r}; break; } UNLOCK; return id; }
void voice_gain(int id, float l, float r) { LOCK; for (int i = 0; i < VOICES; i++) if (v[i].on && v[i].id == id) { v[i].tl = l; v[i].tr = r; } UNLOCK; }
void voice_stop(int id) { LOCK; for (int i = 0; i < VOICES; i++) if (v[i].on && v[i].id == id) stop_(&v[i]); UNLOCK; }
int audio_ended(int *o, int n) { LOCK; int k = ended_n < n ? ended_n : n; memcpy(o, ended, k * sizeof *o); ended_n = 0; UNLOCK; return k; }
int audio_voices(void) { int n = 0; for (int i = 0; i < VOICES; i++) n += v[i].on; return n; }
double audio_time(void) { LOCK; double t = (double)clock_ / RATE; UNLOCK; return t; }
static void mix(int16_t *out) {
    static float b[CHUNK * 2]; memset(b, 0, sizeof b); LOCK;
    for (int i = 0; i < VOICES; i++) { Voice *x = &v[i]; if (!x->on) continue; int k = 0; if (x->start > clock_) { if (x->start >= clock_ + CHUNK) continue; k = (int)(x->start - clock_); }
        const int16_t *p = x->s->pcm; int ch = x->s->ch, len = x->s->len, c2 = ch > 1; float dl = (x->tl - x->l) / CHUNK, dr = (x->tr - x->r) / CHUNK;
        for (; k < CHUNK; k++) { if (x->loop) { while (x->pos >= x->to) x->pos -= x->to - x->from; } else if (x->pos >= len) { stop_(x); break; }
            int q = (int)x->pos, z = q + 1; float f = x->pos - q; if (x->loop ? z >= x->to : z >= len) z = x->loop ? (int)x->from : q;
            b[k * 2] += (p[q * ch] * (1 - f) + p[z * ch] * f) * x->l; b[k * 2 + 1] += (p[q * ch + c2] * (1 - f) + p[z * ch + c2] * f) * x->r; x->l += dl; x->r += dr; x->pos += x->step; } x->l = x->tl; x->r = x->tr; }
    clock_ += CHUNK; UNLOCK;
    static float duck = 1; float peak = 0; for (int i = 0; i < CHUNK * 2; i++) if (fabsf(b[i]) > peak) peak = fabsf(b[i]); float want = peak > 32000 ? 32000 / peak : 1, from = duck; duck = want < duck ? want : duck + (want - duck) * .08f;   // limiter
    for (int i = 0; i < CHUNK * 2; i++) { float g = from + (duck - from) * (i >> 1) / CHUNK, s = b[i] * (want < from ? duck : g); out[i] = s > 32767 ? 32767 : s < -32768 ? -32768 : (int16_t)s; } }
#ifdef __SWITCH__
static void loop(void *a) { while (run) { AudioOutBuffer *o = NULL; unsigned n = 0; if (R_FAILED(audoutWaitPlayFinish(&o, (u32 *)&n, 200000000)) || !o) continue; mix(o->buffer); armDCacheFlush(o->buffer, 4096); audoutAppendAudioOutBuffer(o); } }
void audio_init(void) { if (R_FAILED(audoutInitialize())) return; audoutStartAudioOut(); mem = aligned_alloc(4096, 4 * 4096); memset(mem, 0, 4 * 4096); run = true; for (int i = 0; i < 4; i++) { ab[i] = (AudioOutBuffer){.buffer = mem + i * 2048, .buffer_size = 4096, .data_size = CHUNK * 4}; armDCacheFlush(ab[i].buffer, 4096); audoutAppendAudioOutBuffer(&ab[i]); }
    threadCreate(&th, loop, NULL, NULL, 64 << 10, 0x20, 1); threadStart(&th); }
void audio_exit(void) { if (!run) return; run = false; threadWaitForExit(&th); threadClose(&th); audoutStopAudioOut(); audoutExit(); }
#else
static void *loop(void *a) { struct timespec n; clock_gettime(CLOCK_MONOTONIC, &n); int16_t o[CHUNK * 2]; while (run) { mix(o); if (wav) { fwrite(o, 1, sizeof o, wav); wav_n += sizeof o; } n.tv_nsec += CHUNK * 1000000000L / RATE; if (n.tv_nsec >= 1000000000) { n.tv_nsec -= 1000000000; n.tv_sec++; } clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &n, NULL); } return NULL; }
void audio_init(void) { if (getenv("KI_WAV")) { wav = fopen(getenv("KI_WAV"), "wb"); char h[44] = {0}; fwrite(h, 1, 44, wav); } run = true; pthread_create(&th, NULL, loop, NULL); }   // PC: no speaker; KI_WAV=<file> keeps what would be heard
void audio_exit(void) { run = false; pthread_join(th, NULL); if (wav) { uint32_t h[11] = {0x46464952, (uint32_t)wav_n + 36, 0x45564157, 0x20746d66, 16, 0x00020001, RATE, RATE * 4, 0x00100004, 0x61746164, (uint32_t)wav_n}; fseek(wav, 0, SEEK_SET); fwrite(h, 1, 44, wav); fclose(wav); } }
#endif
#undef STB_VORBIS_HEADER_ONLY
#undef L
#undef R
#undef C
#include "third/stb_vorbis.c"
