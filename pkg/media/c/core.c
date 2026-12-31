#include "fwm.h"
#include <fcntl.h>
#include <unistd.h>

struct Port {
    int fds[2];
    pthread_mutex_t lock;
    pthread_cond_t idle;
    Msg *first, *last;
    bool rung;
    int threads;
    Codecs *codecs;
    Recorders *recorders;
    Calls *calls;
    Coders *coders;
};

void out_bytes(Out *o, const void *p, size_t n) { if (n) memcpy(out_room(o, n), p, n); }
uint8_t *out_room(Out *o, size_t n) {
    if (o->len + n > o->cap) {
        o->cap = (o->len + n) * 3 / 2 + 64;
        o->p = realloc(o->p, o->cap);
        if (!o->p) abort();
    }
    uint8_t *at = o->p + o->len;
    o->len += n;
    return at;
}
void out_begin(Out *o, uint8_t op, uint32_t id) { *o = (Out){0}; out_u8(o, op); out_u32(o, id); }
void out_send(Port *port, Out *o) {
    Msg *m = calloc(1, sizeof *m);
    if (!m) abort();
    m->data = o->p; m->len = o->len;
    *o = (Out){0};
    pthread_mutex_lock(&port->lock);
    if (port->last) port->last->next = m; else port->first = m;
    port->last = m;
    bool ring = !port->rung;
    port->rung = true;
    pthread_mutex_unlock(&port->lock);
    if (ring && write(port->fds[1], "", 1) < 0) {} // the pipe never fills: one byte is in it at most
}
char *in_str(In *i) {
    uint32_t n = in_u32(i);
    if (n > (size_t)(i->end - i->p)) n = i->end - i->p;
    char *s = malloc(n + 1);
    if (!s) abort();
    memcpy(s, i->p, n); s[n] = 0; i->p += n;
    return s;
}

typedef struct { void *(*work)(void *); void *arg; } Start;
static void *trampoline(void *p) { Start s = *(Start *)p; free(p); return s.work(s.arg); }
void port_run(Port *port, void *(*work)(void *), void *arg) {
    pthread_mutex_lock(&port->lock);
    port->threads++;
    pthread_mutex_unlock(&port->lock);
    Start *s = malloc(sizeof *s);
    if (!s) abort();
    *s = (Start){work, arg};
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, 1 << 20);
    if (pthread_create(&t, &a, trampoline, s)) { free(s); work(arg); } // no thread to be had: do it here
    pthread_attr_destroy(&a);
}
void port_done(Port *port) {
    pthread_mutex_lock(&port->lock);
    port->threads--;
    pthread_cond_broadcast(&port->idle);
    pthread_mutex_unlock(&port->lock);
}

uint64_t fwm_open(void) {
    Port *p = calloc(1, sizeof *p);
    if (!p) return 0;
    if (pipe(p->fds)) { free(p); return 0; }
    for (int i = 0; i < 2; i++) { fcntl(p->fds[i], F_SETFL, O_NONBLOCK); fcntl(p->fds[i], F_SETFD, FD_CLOEXEC); }
    pthread_mutex_init(&p->lock, NULL);
    pthread_cond_init(&p->idle, NULL);
    return (uint64_t)(uintptr_t)p;
}
int32_t fwm_descriptor(uint64_t h) { return ((Port *)(uintptr_t)h)->fds[0]; }
void fwm_send(uint64_t h, const uint8_t *data, size_t len) {
    Port *p = (Port *)(uintptr_t)h;
    In in = {data, data + len};
    uint8_t op = in_u8(&in);
    uint32_t id = in_u32(&in);
    if (op < IN_REC_OPEN) { if (!p->codecs) p->codecs = codecs_new(p); codecs_message(p->codecs, op, id, in); }
    else if (op < IN_RTC_FIRST) { if (!p->recorders) p->recorders = recorders_new(p); recorders_message(p->recorders, op, id, in); }
    else if (op >= IN_CODER_OPEN) { if (!p->coders) p->coders = coders_new(p); coders_message(p->coders, op, id, in); }
    else { if (!p->calls) p->calls = calls_new(p); calls_message(p->calls, op, id, in); }
}
int64_t fwm_next(uint64_t h) {
    Port *p = (Port *)(uintptr_t)h;
    pthread_mutex_lock(&p->lock);
    int64_t n = p->first ? (int64_t)p->first->len : -1;
    if (n < 0 && p->rung) {
        char b[16];
        while (read(p->fds[0], b, sizeof b) > 0) {}
        p->rung = false;
    }
    pthread_mutex_unlock(&p->lock);
    return n;
}
void fwm_take(uint64_t h, uint8_t *into, size_t len) {
    Port *p = (Port *)(uintptr_t)h;
    pthread_mutex_lock(&p->lock);
    Msg *m = p->first;
    p->first = m->next;
    if (!p->first) p->last = NULL;
    pthread_mutex_unlock(&p->lock);
    memcpy(into, m->data, len < m->len ? len : m->len);
    free(m->data); free(m);
}
void fwm_close(uint64_t h) {
    Port *p = (Port *)(uintptr_t)h;
    if (!p) return;
    if (p->calls) calls_stop(p->calls);
    if (p->codecs) codecs_stop(p->codecs);
    if (p->coders) coders_stop(p->coders);
    pthread_mutex_lock(&p->lock);
    while (p->threads) pthread_cond_wait(&p->idle, &p->lock);
    pthread_mutex_unlock(&p->lock);
    if (p->calls) calls_free(p->calls);
    if (p->codecs) codecs_free(p->codecs);
    if (p->coders) coders_free(p->coders);
    if (p->recorders) recorders_free(p->recorders);
    while (p->first) { Msg *m = p->first; p->first = m->next; free(m->data); free(m); }
    close(p->fds[0]); close(p->fds[1]);
    pthread_mutex_destroy(&p->lock); pthread_cond_destroy(&p->idle);
    free(p);
}
