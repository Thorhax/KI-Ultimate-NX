// net.h: the network for the game's online modes (env.js WebSocket, and fetch to other hosts): WebSocket and HTTP(S)
// clients, each connection on its own thread. TLS: the Switch's ssl service (the system's trusted certificates), OpenSSL on the PC.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { NET_OPEN = 1, NET_TEXT, NET_BINARY, NET_CLOSE, NET_ERROR, NET_HTTP };
typedef struct NetEvent {
    struct NetEvent *next;
    int id, kind, code;       // code: NET_CLOSE the close code (1006: dropped), NET_HTTP the status
    char *text;               // NET_OPEN the protocol, NET_CLOSE the reason, NET_ERROR why, NET_HTTP the response headers ("name: value\n" lines)
    uint8_t *data; size_t len; // NET_TEXT / NET_BINARY the message, NET_HTTP the body
} NetEvent;

void net_init(void);
void net_exit(void);   // closes every connection and waits for their threads
int net_ws_open(const char *url, const char *protocols);   // ws:// or wss://: an id, or -1 (not such a URL)
void net_ws_send(int id, const void *data, size_t len, bool text);
void net_ws_close(int id, int code, const char *reason);
int net_http(const char *method, const char *url, const char *headers, const void *body, size_t len, int timeout_ms);   // http:// or https://: an id, or -1
void net_cancel(int id);   // an HTTP request no longer wanted (its event is dropped)
NetEvent *net_take(void);  // the events since the last call, oldest first; free each with net_free
void net_free(NetEvent *e);
void net_random(void *b, size_t n);
bool net_busy(void);       // a connection is open (the frame loop keeps polling)
