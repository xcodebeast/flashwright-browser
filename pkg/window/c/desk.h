// What a page's process (desk.c) and the process with the windows (x11.c) have in common: messages on a socket, and pictures
// in shared memory. On the socket each message has its length before it. Messages are little-endian: a byte that says what it
// is, a u32 that says which window, and the rest.
#pragma once
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

// pkg/net/desk.blood has the same numbers, but for the last two, which stay in here.
enum { IN_OPEN = 1, IN_CLOSE, IN_PLACE, IN_TITLE, IN_CURSOR, IN_RAISE, IN_COPY, IN_PASTE, IN_SIZE, IN_ASK, IN_SHARE, IN_CHANGED };
enum { OUT_OPENED = 1, OUT_FAILED, OUT_PLACED, OUT_CLOSE, OUT_POINTER, OUT_KEY, OUT_FOCUS, OUT_PASTED, OUT_SEEN, OUT_ASKED };

// Every process of the browser inherits this descriptor. A page sends one end of a socket pair through it and keeps the other.
enum { DOOR = 200 };
enum { LARGEST = 16384, MOST_PIXELS = 1 << 26, LONGEST = 1 << 24 };
// A picture: this, and from PIXELS_AT on its rows, in the order of bytes that X11 takes.
typedef struct { uint32_t writes; } Share; // odd while the page writes
enum { PIXELS_AT = 4096 };
static inline size_t share_size(int w, int h) { return PIXELS_AT + (size_t)w * h * 4; }

static inline void *need(void *p) { if (!p) abort(); return p; }

// `fd` goes with the message, and is closed with it.
typedef struct Msg { struct Msg *next; size_t len, cap, at; uint8_t *data; int fd; } Msg;
typedef struct { Msg *first, *last; } Queue;
static inline Msg *msg_new(size_t cap) { Msg *m = need(calloc(1, sizeof *m)); m->data = need(malloc(cap ? cap : 1)); m->cap = cap; m->fd = -1; return m; }
static inline void put(Msg *m, const void *p, size_t n) {
    if (m->len + n > m->cap) { m->cap = (m->len + n) * 3 / 2 + 64; m->data = need(realloc(m->data, m->cap)); }
    if (n) memcpy(m->data + m->len, p, n);
    m->len += n;
}
static inline void put_u32(Msg *m, uint32_t v) { put(m, &v, 4); }
static inline void put_text(Msg *m, const char *s, size_t n) { put_u32(m, n); put(m, s, n); }
static inline void get(Msg *m, void *to, size_t n) {
    if (m->len - m->at < n) { memset(to, 0, n); m->at = m->len; return; }
    memcpy(to, m->data + m->at, n); m->at += n;
}
static inline uint8_t get_u8(Msg *m) { uint8_t v; get(m, &v, 1); return v; }
static inline int32_t get_i32(Msg *m) { int32_t v; get(m, &v, 4); return v; }
static inline void msg_free(Msg *m) { if (m) { if (m->fd >= 0) close(m->fd); free(m->data); free(m); } }
static inline Msg *msg_for(uint8_t op, uint32_t id) { Msg *m = msg_new(64); put(m, &op, 1); put_u32(m, id); return m; }
static inline void push(Queue *q, Msg *m) { if (q->last) q->last->next = m; else q->first = m; q->last = m; }
static inline Msg *pop(Queue *q) { Msg *m = q->first; if (m && !(q->first = m->next)) q->last = NULL; return m; }
static inline void empty(Queue *q) { for (Msg *m; (m = pop(q)); msg_free(m)) {} }

// Sends what the socket takes now. False when the other side is gone.
static inline bool send_queued(Queue *q, int fd) {
    for (Msg *m; (m = q->first); msg_free(pop(q))) {
        uint32_t len = m->len;
        while (m->at < 4 + m->len) { // `at` counts the length too
            struct iovec parts[2] = { { (uint8_t *)&len + (m->at < 4 ? m->at : 4), m->at < 4 ? 4 - m->at : 0 }, { m->data + (m->at > 4 ? m->at - 4 : 0), m->len - (m->at > 4 ? m->at - 4 : 0) } };
            struct msghdr h = { .msg_iov = parts, .msg_iovlen = 2 };
            union { struct cmsghdr c; char space[CMSG_SPACE(sizeof(int))]; } with = { 0 };
            if (m->fd >= 0) {
                h.msg_control = &with; h.msg_controllen = sizeof with.space;
                with.c = (struct cmsghdr){ .cmsg_len = CMSG_LEN(sizeof(int)), .cmsg_level = SOL_SOCKET, .cmsg_type = SCM_RIGHTS };
                memcpy(CMSG_DATA(&with.c), &m->fd, sizeof(int));
            }
            ssize_t n = sendmsg(fd, &h, MSG_DONTWAIT | MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) return errno == EAGAIN;
            if (m->fd >= 0) { close(m->fd); m->fd = -1; }
            m->at += n;
        }
    }
    return true;
}

// Takes what waits on a socket, and the one descriptor that came along into `passed`. 1: something, 0: nothing waits, -1: the other side is gone.
typedef struct { uint8_t *data; size_t at, len, cap; } Stream;
static inline int receive(Stream *s, int fd, int *passed) {
    if (s->at == s->len) { s->at = s->len = 0; if (s->cap > 1 << 18) { free(s->data); s->data = NULL; s->cap = 0; } }
    if (s->cap - s->len < 2048) {
        if (s->at) { memmove(s->data, s->data + s->at, s->len - s->at); s->len -= s->at; s->at = 0; }
        if (s->cap - s->len < 2048) { s->cap = s->cap ? s->cap * 2 : 4096; s->data = need(realloc(s->data, s->cap)); }
    }
    struct iovec part = { s->data + s->len, s->cap - s->len };
    union { struct cmsghdr c; char space[CMSG_SPACE(4 * sizeof(int))]; } with;
    struct msghdr h = { .msg_iov = &part, .msg_iovlen = 1, .msg_control = &with, .msg_controllen = sizeof with.space };
    ssize_t n = recvmsg(fd, &h, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    if (n < 0) return errno == EAGAIN || errno == EINTR ? 0 : -1;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&h); c; c = CMSG_NXTHDR(&h, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
        for (size_t i = 0; CMSG_LEN((i + 1) * sizeof(int)) <= c->cmsg_len; i++) {
            int got; memcpy(&got, CMSG_DATA(c) + i * sizeof(int), sizeof(int));
            if (passed) { if (*passed >= 0) close(*passed); *passed = got; } else close(got);
        }
    }
    s->len += n;
    return n ? 1 : -1;
}
// The next whole message, or NULL. `most`: a longer one is nothing a page of ours sends, and ends the connection.
static inline Msg *next_message(Stream *s, size_t most, bool *bad) {
    uint32_t len;
    if (s->len - s->at < 4) return NULL;
    memcpy(&len, s->data + s->at, 4);
    if (len < 5 || len > most) { *bad = true; return NULL; }
    if (s->len - s->at - 4 < len) return NULL;
    Msg *m = msg_new(len);
    put(m, s->data + s->at + 4, len);
    s->at += 4 + len;
    return m;
}
