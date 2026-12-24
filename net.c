// net.c: WebSocket (RFC 6455) and HTTP/1.1 clients for the game's online modes; see net.h. Each connection is one thread
// that does all of its own I/O: it sends what the script queued, waits up to 2 ms for data, and turns what came into
// events the script takes once a frame (net_take). Rollback netplay sends one small message a frame each way.
#include "net.h"
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#ifdef __SWITCH__
#include <switch.h>
typedef Mutex nmutex_t;
#define NM_INIT(m) mutexInit(&(m))
#define NM_LOCK(m) mutexLock(&(m))
#define NM_UNLOCK(m) mutexUnlock(&(m))
#else
#include <openssl/err.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <pthread.h>
#include <sys/random.h>
typedef pthread_mutex_t nmutex_t;
#define NM_INIT(m) pthread_mutex_init(&(m), NULL)
#define NM_LOCK(m) pthread_mutex_lock(&(m))
#define NM_UNLOCK(m) pthread_mutex_unlock(&(m))
#endif

static double net_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

void net_random(void *b, size_t n) {
#ifdef __SWITCH__
    randomGet(b, n);
#else
    if (RAND_bytes(b, (int)n) != 1) { size_t got = 0; while (got < n) { ssize_t r = getrandom((char *)b + got, n - got, 0); if (r <= 0) break; got += r; } }
#endif
}

// ---- SHA-1 and base64 (the WebSocket handshake's key and answer) ----
static void sha1(const uint8_t *m, size_t n, uint8_t out[20]) {
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0}; size_t total = ((n + 8) / 64 + 1) * 64; uint8_t *b = calloc(total, 1); memcpy(b, m, n); b[n] = 0x80;
    uint64_t bits = (uint64_t)n * 8; for (int i = 0; i < 8; i++) b[total - 1 - i] = (uint8_t)(bits >> (8 * i));
    #define ROL(x, k) (((x) << (k)) | ((x) >> (32 - (k))))
    for (size_t o = 0; o < total; o += 64) { uint32_t w[80]; for (int i = 0; i < 16; i++) w[i] = (uint32_t)b[o + 4 * i] << 24 | (uint32_t)b[o + 4 * i + 1] << 16 | (uint32_t)b[o + 4 * i + 2] << 8 | b[o + 4 * i + 3];
        for (int i = 16; i < 80; i++) w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) { uint32_t f, k; if (i < 20) { f = (bb & c) | (~bb & d); k = 0x5A827999; } else if (i < 40) { f = bb ^ c ^ d; k = 0x6ED9EBA1; } else if (i < 60) { f = (bb & c) | (bb & d) | (c & d); k = 0x8F1BBCDC; } else { f = bb ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t t = ROL(a, 5) + f + e + k + w[i]; e = d; d = c; c = ROL(bb, 30); bb = a; a = t; }
        h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e; }
    #undef ROL
    free(b); for (int i = 0; i < 5; i++) { out[4 * i] = h[i] >> 24; out[4 * i + 1] = h[i] >> 16; out[4 * i + 2] = h[i] >> 8; out[4 * i + 3] = h[i]; } }
static void b64(const uint8_t *s, size_t n, char *o) { static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; size_t j = 0;
    for (size_t i = 0; i < n; i += 3) { uint32_t v = s[i] << 16 | (i + 1 < n ? s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0); o[j++] = A[v >> 18 & 63]; o[j++] = A[v >> 12 & 63]; o[j++] = i + 1 < n ? A[v >> 6 & 63] : '='; o[j++] = i + 2 < n ? A[v & 63] : '='; } o[j] = 0; }

// ---- a TCP connection, with TLS or without ----
typedef struct { int fd; bool tls;
#ifdef __SWITCH__
    SslContext ctx; SslConnection conn; bool has_ctx, has_conn; int sfd;
#else
    SSL *ssl;
#endif
} Stream;
#ifdef __SWITCH__
static nmutex_t ssl_m; static bool ssl_on, ssl_failed;
static bool ssl_ready(void) { NM_LOCK(ssl_m); if (!ssl_on && !ssl_failed) { if (R_SUCCEEDED(sslInitialize(3))) ssl_on = true; else ssl_failed = true; } bool ok = ssl_on; NM_UNLOCK(ssl_m); return ok; }
#else
static SSL_CTX *ssl_ctx; static nmutex_t ssl_m;
static bool ssl_ready(void) { NM_LOCK(ssl_m); if (!ssl_ctx) { ssl_ctx = SSL_CTX_new(TLS_client_method()); if (ssl_ctx) { SSL_CTX_set_default_verify_paths(ssl_ctx); SSL_CTX_set_verify(ssl_ctx, SSL_VERIFY_PEER, NULL); SSL_CTX_set_min_proto_version(ssl_ctx, TLS1_2_VERSION); } } bool ok = ssl_ctx; NM_UNLOCK(ssl_m); return ok; }
#endif
static void st_close(Stream *s) {
#ifdef __SWITCH__
    if (s->has_conn) { if (s->sfd >= 0) close(s->sfd); sslConnectionClose(&s->conn); s->has_conn = false; s->sfd = -1; s->fd = -1; }
    if (s->has_ctx) { sslContextClose(&s->ctx); s->has_ctx = false; }
#else
    if (s->ssl) { SSL_shutdown(s->ssl); SSL_free(s->ssl); s->ssl = NULL; }
#endif
    if (s->fd >= 0) { close(s->fd); s->fd = -1; } }
// connect within timeout_ms; false with why in err
static bool st_connect(Stream *s, const char *host, int port, bool tls, int timeout_ms, volatile bool *cancel, char *err, size_t en) {
    memset(s, 0, sizeof *s); s->fd = -1;
#ifdef __SWITCH__
    s->sfd = -1;
#endif
    s->tls = tls; char ps[16]; snprintf(ps, sizeof ps, "%d", port); struct addrinfo hints = {0}, *ai = NULL; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    int g = getaddrinfo(host, ps, &hints, &ai); if (g || !ai) { snprintf(err, en, "could not find %s", host); return false; }
    double until = net_now() + timeout_ms; bool ok = false;
    for (struct addrinfo *a = ai; a && !ok && !*cancel; a = a->ai_next) { int fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol); if (fd < 0) continue; int fl = fcntl(fd, F_GETFL, 0); fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        int r = connect(fd, a->ai_addr, a->ai_addrlen); if (r < 0 && errno != EINPROGRESS) { close(fd); continue; }
        while (r < 0 && !*cancel) { int left = (int)(until - net_now()); if (left <= 0) break; struct pollfd p = {fd, POLLOUT, 0}; int q = poll(&p, 1, left < 100 ? left : 100); if (q < 0) break; if (q == 0) continue; int e = 0; socklen_t el = sizeof e; getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el); r = e ? -2 : 0; break; }
        if (r != 0) { close(fd); continue; } fcntl(fd, F_SETFL, fl & ~O_NONBLOCK); int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one); s->fd = fd; ok = true; }
    freeaddrinfo(ai); if (!ok) { snprintf(err, en, *cancel ? "cancelled" : "could not connect to %s:%d", host, port); return false; }
    if (!tls) return true;
    if (!ssl_ready()) { snprintf(err, en, "TLS is not available"); st_close(s); return false; }
#ifdef __SWITCH__
    Result rc = sslCreateContext(&s->ctx, SslVersion_Auto); if (R_FAILED(rc)) { snprintf(err, en, "TLS context 0x%x", rc); st_close(s); return false; } s->has_ctx = true;
    rc = sslContextCreateConnection(&s->ctx, &s->conn); if (R_FAILED(rc)) { snprintf(err, en, "TLS connection 0x%x", rc); st_close(s); return false; } s->has_conn = true;
    int sfd = socketSslConnectionSetSocketDescriptor(&s->conn, s->fd); if (sfd < 0 && errno != ENOENT) { snprintf(err, en, "TLS socket %d", errno); st_close(s); return false; } s->fd = -1; s->sfd = sfd;   // the socket now belongs to the ssl service
    size_t hl = strlen(host); if (hl > 0xfe) hl = 0xfe; rc = sslConnectionSetHostName(&s->conn, host, (u32)hl + 1); if (R_FAILED(rc)) { snprintf(err, en, "TLS host name 0x%x", rc); st_close(s); return false; }
    rc = sslConnectionSetIoMode(&s->conn, SslIoMode_Blocking); if (R_FAILED(rc)) { snprintf(err, en, "TLS io mode 0x%x", rc); st_close(s); return false; }
    rc = sslConnectionDoHandshake(&s->conn, NULL, NULL, NULL, 0); if (R_FAILED(rc)) { snprintf(err, en, "TLS handshake with %s failed (0x%x)", host, rc); st_close(s); return false; }
#else
    s->ssl = SSL_new(ssl_ctx); SSL_set_tlsext_host_name(s->ssl, host); SSL_set1_host(s->ssl, host); SSL_set_fd(s->ssl, s->fd);
    if (SSL_connect(s->ssl) != 1) { unsigned long e = ERR_get_error(); char b[160]; ERR_error_string_n(e, b, sizeof b); snprintf(err, en, "TLS handshake with %s failed (%s)", host, b); st_close(s); return false; }
#endif
    return true; }
// 1: data waiting, 0: none within ms, -1: the connection failed
static int st_wait(Stream *s, int ms) {
#ifdef __SWITCH__
    if (s->tls) { s32 pend = 0; if (R_SUCCEEDED(sslConnectionPending(&s->conn, &pend)) && pend > 0) return 1; u32 out = 0; Result rc = sslConnectionPoll(&s->conn, SslPollEvent_Read, &out, ms); if (R_FAILED(rc)) { static int told; if (told++ < 3) printf("net: ssl poll 0x%x\n", rc); return out ? 1 : 0; } return out & (SslPollEvent_Read | SslPollEvent_Except) ? 1 : 0; }
#else
    if (s->tls && SSL_pending(s->ssl) > 0) return 1;
#endif
    struct pollfd p = {s->fd, POLLIN, 0}; int r = poll(&p, 1, ms); if (r < 0) return errno == EINTR ? 0 : -1; return r > 0 ? 1 : 0; }
// bytes read (> 0), 0: the other side closed, -1: failed
static int st_read(Stream *s, void *b, size_t n) {
#ifdef __SWITCH__
    if (s->tls) { u32 got = 0; Result rc = sslConnectionRead(&s->conn, b, (u32)n, &got); if (R_FAILED(rc)) return -1; return (int)got; }
#else
    if (s->tls) { int r = SSL_read(s->ssl, b, (int)n); if (r > 0) return r; int e = SSL_get_error(s->ssl, r); return e == SSL_ERROR_ZERO_RETURN ? 0 : -1; }
#endif
    ssize_t r = recv(s->fd, b, n, 0); return r < 0 ? -1 : (int)r; }
static bool st_write(Stream *s, const void *b, size_t n) { const uint8_t *p = b;
    while (n) {
#ifdef __SWITCH__
        if (s->tls) { u32 put = 0; if (R_FAILED(sslConnectionWrite(&s->conn, p, (u32)n, &put)) || !put) return false; p += put; n -= put; continue; }
#else
        if (s->tls) { int r = SSL_write(s->ssl, p, (int)n); if (r <= 0) return false; p += r; n -= r; continue; }
#endif
        ssize_t r = send(s->fd, p, n, 0); if (r <= 0) { if (r < 0 && errno == EINTR) continue; return false; } p += r; n -= r; }
    return true; }

// ---- connections and events ----
typedef struct Out { struct Out *next; uint8_t op; size_t len; uint8_t data[]; } Out;   // a frame to send: 1 text, 2 binary, 8 close
typedef struct Conn { struct Conn *next; int id; bool ws, tls; char host[256]; int port; char *path; char *protocols; char *method, *headers; uint8_t *body; size_t blen; int timeout_ms;
    volatile bool cancel, finished; bool started; Out *out, *out_tail;
#ifdef __SWITCH__
    Thread th;
#else
    pthread_t th;
#endif
} Conn;
static nmutex_t m; static Conn *conns; static NetEvent *ev_head, *ev_tail; static int next_id = 1; static bool inited;

static void emit(Conn *c, int kind, int code, const char *text, const void *data, size_t len) {
    if (c->cancel && !c->ws) return;   // an abandoned fetch: nobody waits for it
    NetEvent *e = calloc(1, sizeof *e); e->id = c->id; e->kind = kind; e->code = code; e->text = text ? strdup(text) : NULL; if (data || len) { e->data = malloc(len + 1); if (len) memcpy(e->data, data, len); e->data[len] = 0; e->len = len; }
    NM_LOCK(m); if (ev_tail) ev_tail->next = e; else ev_head = e; ev_tail = e; NM_UNLOCK(m); }
void net_free(NetEvent *e) { if (!e) return; free(e->text); free(e->data); free(e); }
NetEvent *net_take(void) { NM_LOCK(m); NetEvent *e = ev_head; ev_head = ev_tail = NULL;
    // threads that have finished are joined here
    for (Conn **p = &conns; *p;) { Conn *c = *p; if (!c->finished) { p = &c->next; continue; } *p = c->next;
#ifdef __SWITCH__
        if (c->started) { threadWaitForExit(&c->th); threadClose(&c->th); }
#else
        if (c->started) pthread_join(c->th, NULL);
#endif
        for (Out *o = c->out; o;) { Out *n = o->next; free(o); o = n; } free(c->path); free(c->protocols); free(c->method); free(c->headers); free(c->body); free(c); }
    NM_UNLOCK(m); return e; }
bool net_busy(void) { NM_LOCK(m); bool b = conns || ev_head; NM_UNLOCK(m); return b; }

// "wss://host:port/path?q" -> parts; false if not one of the schemes asked for
static bool parse_url(const char *url, bool ws, Conn *c) {
    const char *p = url; bool tls; if (ws ? !strncasecmp(p, "wss://", 6) : !strncasecmp(p, "https://", 8)) { tls = true; p += ws ? 6 : 8; } else if (ws ? !strncasecmp(p, "ws://", 5) : !strncasecmp(p, "http://", 7)) { tls = false; p += ws ? 5 : 7; } else return false;
    const char *e = p; while (*e && *e != '/' && *e != '?' && *e != '#') e++; const char *at = memchr(p, '@', e - p); if (at) p = at + 1;   // no user:password@
    const char *colon = NULL; for (const char *q = p; q < e; q++) if (*q == ':') colon = q;
    size_t hl = (colon ? colon : e) - p; if (!hl || hl >= sizeof c->host) return false; memcpy(c->host, p, hl); c->host[hl] = 0; c->port = colon ? atoi(colon + 1) : tls ? 443 : 80; if (c->port <= 0 || c->port > 65535) return false;
    const char *hash = strchr(e, '#'); size_t pl = hash ? (size_t)(hash - e) : strlen(e); c->path = malloc(pl + 2); if (!pl || *e != '/') { c->path[0] = '/'; memcpy(c->path + 1, e, pl); c->path[pl + 1] = 0; } else { memcpy(c->path, e, pl); c->path[pl] = 0; }
    c->tls = tls; c->ws = ws; return true; }

// a whole HTTP header block (up to the blank line) from s into buf; what came after it stays at buf + *hl .. *have
static bool read_head(Stream *s, char **buf, size_t *have, size_t *hl, int timeout_ms, volatile bool *cancel) {
    size_t cap = 4096; *buf = malloc(cap + 1); *have = 0; double until = net_now() + timeout_ms;
    for (;;) { (*buf)[*have] = 0; char *end = strstr(*buf, "\r\n\r\n"); if (end) { *hl = end + 4 - *buf; return true; } if (*have > 65536 || *cancel) return false;
        int left = (int)(until - net_now()); if (left <= 0) return false; int w = st_wait(s, left < 50 ? left : 50); if (w < 0) return false; if (!w) continue;
        if (cap - *have < 2048) { cap *= 2; *buf = realloc(*buf, cap + 1); } int r = st_read(s, *buf + *have, cap - *have); if (r <= 0) return false; *have += r; } }
static const char *header(const char *head, const char *name, size_t *len) {   // a header's value in a raw block (case ignored)
    size_t n = strlen(name); for (const char *l = strstr(head, "\r\n"); l && l[2] && !(l[2] == '\r'); l = strstr(l + 2, "\r\n")) { const char *k = l + 2; if (!strncasecmp(k, name, n) && k[n] == ':') { const char *v = k + n + 1; while (*v == ' ' || *v == '\t') v++; const char *e = strstr(v, "\r\n"); *len = e ? (size_t)(e - v) : strlen(v); return v; } }
    return NULL; }

static bool has_word(const char *v, size_t n, const char *w) { size_t k = strlen(w); for (size_t i = 0; i + k <= n; i++) if (!strncasecmp(v + i, w, k)) return true; return false; }
static void ws_frame(Stream *s, uint8_t op, const uint8_t *d, size_t n, bool *ok) {   // client frames are masked
    uint8_t h[14]; size_t hl = 0; h[hl++] = 0x80 | op; if (n < 126) h[hl++] = 0x80 | (uint8_t)n; else if (n < 65536) { h[hl++] = 0x80 | 126; h[hl++] = n >> 8; h[hl++] = n; } else { h[hl++] = 0x80 | 127; for (int i = 7; i >= 0; i--) h[hl++] = (uint8_t)((uint64_t)n >> (8 * i)); }
    uint8_t mask[4]; net_random(mask, 4); memcpy(h + hl, mask, 4); hl += 4; uint8_t *f = malloc(hl + n + 1); memcpy(f, h, hl); for (size_t i = 0; i < n; i++) f[hl + i] = d[i] ^ mask[i & 3];
    if (!st_write(s, f, hl + n)) *ok = false; free(f); }

static void ws_run(Conn *c) {
    Stream s; char err[300]; if (!st_connect(&s, c->host, c->port, c->tls, 15000, &c->cancel, err, sizeof err)) { emit(c, NET_ERROR, 0, err, NULL, 0); emit(c, NET_CLOSE, 1006, "", NULL, 0); return; }
    uint8_t key[16]; net_random(key, 16); char k64[32]; b64(key, 16, k64); char portpart[16] = ""; if (c->port != (c->tls ? 443 : 80)) snprintf(portpart, sizeof portpart, ":%d", c->port);
    size_t rl = strlen(c->path) + strlen(c->host) + (c->protocols ? strlen(c->protocols) : 0) + 400; char *req = malloc(rl);
    snprintf(req, rl, "GET %s HTTP/1.1\r\nHost: %s%s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n%s%s%sUser-Agent: KI-Ultimate-NX\r\n\r\n", c->path, c->host, portpart, k64, c->protocols && *c->protocols ? "Sec-WebSocket-Protocol: " : "", c->protocols && *c->protocols ? c->protocols : "", c->protocols && *c->protocols ? "\r\n" : "");
    bool ok = st_write(&s, req, strlen(req)); free(req); char *head = NULL; size_t have = 0, hl = 0;
    if (!ok || !read_head(&s, &head, &have, &hl, 15000, &c->cancel)) { emit(c, NET_ERROR, 0, "no answer to the WebSocket handshake", NULL, 0); emit(c, NET_CLOSE, 1006, "", NULL, 0); free(head); st_close(&s); return; }
    // the answer: 101, and Sec-WebSocket-Accept = base64(SHA-1(key + the protocol's GUID))
    char want[64]; { char kk[80]; snprintf(kk, sizeof kk, "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", k64); uint8_t h[20]; sha1((uint8_t *)kk, strlen(kk), h); b64(h, 20, want); }
    size_t al = 0, pl = 0; const char *acc = header(head, "Sec-WebSocket-Accept", &al), *proto = header(head, "Sec-WebSocket-Protocol", &pl);
    if (strncmp(head, "HTTP/1.1 101", 12) || !acc || al != strlen(want) || strncmp(acc, want, al)) { char why[120]; const char *eol = strstr(head, "\r\n"); snprintf(why, sizeof why, "WebSocket refused: %.*s", eol ? (int)(eol - head) : 40, head); emit(c, NET_ERROR, 0, why, NULL, 0); emit(c, NET_CLOSE, 1006, "", NULL, 0); free(head); st_close(&s); return; }
    { char pr[256] = ""; if (proto && pl < sizeof pr) { memcpy(pr, proto, pl); pr[pl] = 0; } emit(c, NET_OPEN, 0, pr, NULL, 0); }
    // frames: rb holds what has been read and not yet parsed; msg the pieces of a fragmented message
    size_t rcap = 65536, rlen = have - hl; uint8_t *rb = malloc(rcap); if (rlen > rcap) { rcap = rlen * 2; rb = realloc(rb, rcap); } memcpy(rb, head + hl, rlen); free(head);
    uint8_t *msg = NULL; size_t mlen = 0; int mop = 0; bool sent_close = false, done = false; int close_code = 1006; char close_reason[128] = ""; double close_at = 0;
    while (!done) {
        // what the script queued
        NM_LOCK(m); Out *o = c->out; c->out = c->out_tail = NULL; bool cancel = c->cancel; NM_UNLOCK(m);
        for (; o; ) { Out *n = o->next; if (!sent_close && ok) { ws_frame(&s, o->op, o->data, o->len, &ok); if (o->op == 8) { sent_close = true; close_at = net_now(); } } free(o); o = n; }
        if (cancel && !sent_close && ok) { uint8_t b[2] = {0x03, 0xE8}; ws_frame(&s, 8, b, 2, &ok); sent_close = true; close_at = net_now(); }
        if (!ok) { emit(c, NET_ERROR, 0, "the connection failed", NULL, 0); break; }
        if (sent_close && net_now() - close_at > 3000) break;   // no answer to our close
        int w = st_wait(&s, 2); if (w < 0) { emit(c, NET_ERROR, 0, "the connection failed", NULL, 0); break; } if (!w) continue;
        if (rcap - rlen < 4096) { rcap *= 2; rb = realloc(rb, rcap); } int r = st_read(&s, rb + rlen, rcap - rlen); if (r <= 0) { if (r < 0) emit(c, NET_ERROR, 0, "the connection failed", NULL, 0); break; } rlen += r;
        size_t at = 0;
        while (!done && rlen - at >= 2) { const uint8_t *f = rb + at; bool fin = f[0] & 0x80; int op = f[0] & 15; bool masked = f[1] & 0x80; uint64_t n = f[1] & 127; size_t h = 2;
            if (n == 126) { if (rlen - at < 4) break; n = (uint64_t)f[2] << 8 | f[3]; h = 4; } else if (n == 127) { if (rlen - at < 10) break; n = 0; for (int i = 0; i < 8; i++) n = n << 8 | f[2 + i]; h = 10; }
            if (n > (64u << 20)) { emit(c, NET_ERROR, 0, "a message too large", NULL, 0); done = true; break; }
            size_t mk = masked ? 4 : 0; if (rlen - at < h + mk + n) break; uint8_t *p = (uint8_t *)f + h + mk; if (masked) for (uint64_t i = 0; i < n; i++) p[i] ^= f[h + (i & 3)];
            if (op == 8) { close_code = n >= 2 ? (p[0] << 8 | p[1]) : 1005; if (n > 2) { size_t k = n - 2 < sizeof close_reason - 1 ? n - 2 : sizeof close_reason - 1; memcpy(close_reason, p + 2, k); close_reason[k] = 0; } if (!sent_close && ok) { ws_frame(&s, 8, p, n >= 2 ? 2 : 0, &ok); sent_close = true; } done = true; }
            else if (op == 9) { if (ok && !sent_close) ws_frame(&s, 10, p, n, &ok); }
            else if (op == 10) {}
            else if (op == 0 || op == 1 || op == 2) { if (op) { mop = op; mlen = 0; } msg = realloc(msg, mlen + n + 1); memcpy(msg + mlen, p, n); mlen += n; if (fin) { emit(c, mop == 2 ? NET_BINARY : NET_TEXT, 0, NULL, msg, mlen); mlen = 0; } }
            at += h + mk + n; }
        if (at) { memmove(rb, rb + at, rlen - at); rlen -= at; } }
    free(rb); free(msg); st_close(&s); emit(c, NET_CLOSE, close_code == 1005 && !sent_close ? 1006 : close_code, close_reason, NULL, 0); }

static void http_run(Conn *c) {
    char err[300]; int redirects = 0; int timeout = c->timeout_ms > 0 ? c->timeout_ms : 30000; double until = net_now() + timeout;
    for (;;) {
        Stream s; if (!st_connect(&s, c->host, c->port, c->tls, timeout, &c->cancel, err, sizeof err)) { emit(c, NET_ERROR, 0, err, NULL, 0); return; }
        char portpart[16] = ""; if (c->port != (c->tls ? 443 : 80)) snprintf(portpart, sizeof portpart, ":%d", c->port);
        size_t rl = strlen(c->path) + strlen(c->host) + (c->headers ? strlen(c->headers) : 0) + 400; char *req = malloc(rl); int k = snprintf(req, rl, "%s %s HTTP/1.1\r\nHost: %s%s\r\nConnection: close\r\nUser-Agent: KI-Ultimate-NX\r\nAccept-Encoding: identity\r\n%s", c->method, c->path, c->host, portpart, c->headers ? c->headers : "");
        if (c->body) k += snprintf(req + k, rl - k, "Content-Length: %zu\r\n", c->blen); snprintf(req + k, rl - k, "\r\n");
        bool ok = st_write(&s, req, strlen(req)) && (!c->body || !c->blen || st_write(&s, c->body, c->blen)); free(req);
        char *head = NULL; size_t have = 0, hl = 0; int left = (int)(until - net_now());
        if (!ok || left <= 0 || !read_head(&s, &head, &have, &hl, left, &c->cancel)) { free(head); st_close(&s); emit(c, NET_ERROR, 0, c->cancel ? "cancelled" : "no answer", NULL, 0); return; }
        int status = 0; sscanf(head, "HTTP/%*s %d", &status); size_t vl = 0; const char *v;
        // a redirect: followed for GET and HEAD (fetch's default), five at most
        if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) && redirects < 5 && (v = header(head, "Location", &vl))) {
            char loc[2048]; if (vl >= sizeof loc) vl = sizeof loc - 1; memcpy(loc, v, vl); loc[vl] = 0; free(head); st_close(&s); redirects++;
            if (loc[0] == '/') { free(c->path); c->path = strdup(loc); } else { Conn t = {0}; if (!parse_url(loc, false, &t)) { emit(c, NET_ERROR, 0, "a bad redirect", NULL, 0); return; } free(c->path); c->path = t.path; memcpy(c->host, t.host, sizeof c->host); c->port = t.port; c->tls = t.tls; }
            if (status == 303) { free(c->method); c->method = strdup("GET"); free(c->body); c->body = NULL; c->blen = 0; } continue; }
        // the body: by Content-Length, chunked, or up to the close
        bool chunked = (v = header(head, "Transfer-Encoding", &vl)) && has_word(v, vl, "chunked"), head_only = !strcasecmp(c->method, "HEAD") || status == 204 || status == 304; long long clen = -1; if ((v = header(head, "Content-Length", &vl))) clen = atoll(v);
        size_t cap = 65536, len = have - hl; uint8_t *b = malloc(cap > len ? cap : len + 1); if (cap < len) cap = len; memcpy(b, head + hl, len);
        bool fail = false; while (!fail && !c->cancel && !(clen >= 0 && (long long)len >= clen) && !head_only) { int l2 = (int)(until - net_now()); if (l2 <= 0) { fail = true; break; } int w = st_wait(&s, l2 < 50 ? l2 : 50); if (w < 0) { fail = true; break; } if (!w) continue; if (cap - len < 16384) { cap *= 2; b = realloc(b, cap); } int r = st_read(&s, b + len, cap - len); if (r < 0) { fail = clen >= 0; break; } if (r == 0) break; len += r; if (chunked && len >= 5 && !memcmp(b + len - 5, "0\r\n\r\n", 5)) break; }
        st_close(&s); if (fail || c->cancel) { free(head); free(b); emit(c, NET_ERROR, 0, c->cancel ? "cancelled" : "the answer was cut off", NULL, 0); return; }
        if (clen >= 0 && (long long)len > clen) len = (size_t)clen;
        if (chunked) { size_t in = 0, out = 0; while (in < len) { char *e; unsigned long n = strtoul((char *)b + in, &e, 16); const char *nl = memchr(b + in, '\n', len - in); if (!nl) break; in = (const uint8_t *)nl - b + 1; if (!n || in + n > len) break; memmove(b + out, b + in, n); out += n; in += n + 2; } len = out; }
        // the headers as "name: value\n" lines, for the script's Headers
        char *lines = malloc(hl + 1); size_t li = 0; const char *l = strstr(head, "\r\n"); while (l && l[2] && l[2] != '\r') { const char *e = strstr(l + 2, "\r\n"); if (!e) break; memcpy(lines + li, l + 2, e - l - 2); li += e - l - 2; lines[li++] = '\n'; l = e; } lines[li] = 0;
        emit(c, NET_HTTP, status, lines, b, len); free(lines); free(head); free(b); return; } }

#ifdef __SWITCH__
static void run(void *a) { Conn *c = a; if (c->ws) ws_run(c); else http_run(c); c->finished = true; }
#else
static void *run(void *a) { Conn *c = a; if (c->ws) ws_run(c); else http_run(c); c->finished = true; return NULL; }
#endif
static int start(Conn *c) {
    NM_LOCK(m); c->id = next_id++; c->next = conns; conns = c; NM_UNLOCK(m);
#ifdef __SWITCH__
    bool made = R_SUCCEEDED(threadCreate(&c->th, run, c, NULL, 0x20000, 0x2C, 2)); if (made && R_FAILED(threadStart(&c->th))) { threadClose(&c->th); made = false; }
    if (made) c->started = true; else { c->finished = true; emit(c, NET_ERROR, 0, "no thread", NULL, 0); if (c->ws) emit(c, NET_CLOSE, 1006, "", NULL, 0); }
#else
    if (!pthread_create(&c->th, NULL, run, c)) c->started = true; else { c->finished = true; emit(c, NET_ERROR, 0, "no thread", NULL, 0); if (c->ws) emit(c, NET_CLOSE, 1006, "", NULL, 0); }
#endif
    return c->id; }

void net_init(void) { if (inited) return; NM_INIT(m); NM_INIT(ssl_m); inited = true; }
int net_ws_open(const char *url, const char *protocols) { if (!inited) net_init(); Conn *c = calloc(1, sizeof *c); if (!parse_url(url, true, c)) { free(c->path); free(c); return -1; } c->protocols = protocols && *protocols ? strdup(protocols) : NULL; return start(c); }
int net_http(const char *method, const char *url, const char *headers, const void *body, size_t len, int timeout_ms) {
    if (!inited) net_init(); Conn *c = calloc(1, sizeof *c); if (!parse_url(url, false, c)) { free(c->path); free(c); return -1; }
    c->method = strdup(method && *method ? method : "GET"); c->headers = headers && *headers ? strdup(headers) : NULL; if (body) { c->body = malloc(len + 1); memcpy(c->body, body, len); c->blen = len; } c->timeout_ms = timeout_ms; return start(c); }
static Conn *find(int id) { for (Conn *c = conns; c; c = c->next) if (c->id == id) return c; return NULL; }
static void queue(int id, uint8_t op, const void *d, size_t n) { NM_LOCK(m); Conn *c = find(id); if (c && c->ws && !c->finished) { Out *o = malloc(sizeof *o + n + 1); o->next = NULL; o->op = op; o->len = n; if (n) memcpy(o->data, d, n); if (c->out_tail) c->out_tail->next = o; else c->out = o; c->out_tail = o; } NM_UNLOCK(m); }
void net_ws_send(int id, const void *data, size_t len, bool text) { queue(id, text ? 1 : 2, data, len); }
void net_ws_close(int id, int code, const char *reason) { uint8_t b[125]; size_t n = 0; if (code > 0) { b[0] = code >> 8; b[1] = code; n = 2; size_t rl = reason ? strlen(reason) : 0; if (rl > 123) rl = 123; memcpy(b + 2, reason, rl); n += rl; } queue(id, 8, b, n); }
void net_cancel(int id) { NM_LOCK(m); Conn *c = find(id); if (c) c->cancel = true; NM_UNLOCK(m); }
void net_exit(void) {
    if (!inited) return; NM_LOCK(m); for (Conn *c = conns; c; c = c->next) c->cancel = true; NM_UNLOCK(m);
    for (;;) { NM_LOCK(m); bool all = true; for (Conn *c = conns; c; c = c->next) if (!c->finished) all = false; NM_UNLOCK(m); if (all) break;
#ifdef __SWITCH__
        svcSleepThread(5000000);
#else
        usleep(5000);
#endif
    }
    for (NetEvent *e = net_take(); e;) { NetEvent *n = e->next; net_free(e); e = n; }
#ifdef __SWITCH__
    NM_LOCK(ssl_m); if (ssl_on) { sslExit(); ssl_on = false; } NM_UNLOCK(ssl_m);
#endif
}
