// The page's side of its windows, and how the browser starts the process that has them (x11.c). A page's process never talks
// to the desktop: any X11 client can read all keys and screens and type into other programs, so a page that took over its
// process could too. Everything here runs on one thread, the one that calls.
#include "desk.h"
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>

typedef struct Shown {
    struct Shown *next;
    uint32_t id;
    Share *share; uint32_t *px; int w, h;
    int x0, y0, x1, y1;                  // what the window doesn't know of yet
    bool finished;
} Shown;
typedef struct {
    int fd, ready, bell;                 // the socket; readable when `next` has something; rung for messages of our own
    bool waits;                          // for room in the socket
    Queue in, out;
    Stream stream;
    Shown *shown;
} Port;

static Shown *shown_by(Port *p, uint32_t id) { for (Shown *s = p->shown; s; s = s->next) if (s->id == id) return s; return NULL; }
static void clean(Shown *s) { s->x0 = s->y0 = 1 << 30; s->x1 = s->y1 = 0; s->finished = false; }
static void drop_share(Shown *s) { if (s->share) munmap(s->share, share_size(s->w, s->h)); s->share = NULL; }
static void watch(Port *p, int fd, int how, uint32_t events) { struct epoll_event e = { .events = events }; epoll_ctl(p->ready, how, fd, &e); }
static void tell(Port *p, Msg *m) { push(&p->in, m); uint64_t one = 1; if (write(p->bell, &one, 8) < 0) {} }

// Without that process there are no windows, as if a person had closed them all.
static void lose(Port *p) {
    if (p->fd < 0) return;
    close(p->fd); p->fd = -1;
    empty(&p->out);
    for (Shown *s = p->shown; s; s = s->next) tell(p, msg_for(OUT_CLOSE, s->id));
}
static void say_changed(Port *p, Shown *s) {
    Msg *m = msg_for(IN_CHANGED, s->id);
    int32_t v[] = { s->x0, s->y0, s->x1, s->y1 };
    put(m, v, sizeof v);
    push(&p->out, m);
    clean(s);
}
// Changes wait for the socket in the picture itself, so that a slow desktop doesn't pile them up.
static void flush(Port *p) {
    if (p->fd < 0) return;
    for (bool more = true; more;) {
        if (!send_queued(&p->out, p->fd)) { lose(p); return; }
        more = false;
        if (!p->out.first) for (Shown *s = p->shown; s; s = s->next) if (s->finished) { say_changed(p, s); more = true; }
    }
    bool waits = p->out.first;
    if (waits != p->waits) { p->waits = waits; watch(p, p->fd, EPOLL_CTL_MOD, waits ? EPOLLIN | EPOLLOUT : EPOLLIN); }
}

uint64_t fww_open(void) {
    Port *p = need(calloc(1, sizeof *p));
    int two[2];
    p->ready = epoll_create1(EPOLL_CLOEXEC);
    p->bell = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    p->fd = -1;
    watch(p, p->bell, EPOLL_CTL_ADD, EPOLLIN);
    // In the page sandbox this is no door but the page's own connection, the only one it gets: pkg/app/c/sandbox.c.
    int type = 0;
    socklen_t n = sizeof type;
    getsockopt(DOOR, SOL_SOCKET, SO_TYPE, &type, &n);
    if (type == SOCK_STREAM) { p->fd = DOOR; watch(p, p->fd, EPOLL_CTL_ADD, EPOLLIN); return (uint64_t)(uintptr_t)p; }
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, two)) return (uint64_t)(uintptr_t)p;
    struct iovec part = { "", 1 };
    union { struct cmsghdr c; char space[CMSG_SPACE(sizeof(int))]; } with = { .c = { .cmsg_len = CMSG_LEN(sizeof(int)), .cmsg_level = SOL_SOCKET, .cmsg_type = SCM_RIGHTS } };
    memcpy(CMSG_DATA(&with.c), &two[1], sizeof(int));
    struct msghdr h = { .msg_iov = &part, .msg_iovlen = 1, .msg_control = &with, .msg_controllen = sizeof with.space };
    if (sendmsg(DOOR, &h, MSG_NOSIGNAL) == 1) { p->fd = two[0]; watch(p, p->fd, EPOLL_CTL_ADD, EPOLLIN); }
    else close(two[0]);
    close(two[1]);
    return (uint64_t)(uintptr_t)p;
}
int32_t fww_descriptor(uint64_t h) { return ((Port *)(uintptr_t)h)->ready; }

void fww_send(uint64_t h, const uint8_t *data, size_t len) {
    Port *p = (Port *)(uintptr_t)h;
    if (len < 5 || len > LONGEST) return; // more than any program would take from the clipboard
    uint32_t id; memcpy(&id, data + 1, 4);
    if (data[0] == IN_OPEN && p->fd < 0) {
        static const char why[] = "The process that shows windows has ended";
        Msg *no = msg_for(OUT_FAILED, id);
        put_text(no, why, sizeof why - 1);
        tell(p, no);
        return;
    }
    if (data[0] == IN_OPEN) { Shown *s = need(calloc(1, sizeof *s)); s->id = id; s->next = p->shown; p->shown = s; clean(s); }
    if (data[0] == IN_CLOSE) for (Shown **at = &p->shown; *at; at = &(*at)->next) if ((*at)->id == id) {
        Shown *s = *at;
        *at = s->next; drop_share(s); free(s);
        break;
    }
    if (p->fd < 0) return;
    Msg *m = msg_new(len);
    put(m, data, len);
    push(&p->out, m);
    flush(p);
}

// Sealed, so that the other side can read it without fear of its getting shorter.
static bool new_share(Port *p, Shown *s, int w, int h) {
    drop_share(s);
    int fd = memfd_create("window", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) return false;
    bool ok = !ftruncate(fd, share_size(w, h)) && !fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL);
    void *at = ok ? mmap(NULL, share_size(w, h), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    if (at == MAP_FAILED) { close(fd); return false; }
    s->share = at; s->px = (uint32_t *)((char *)at + PIXELS_AT); s->w = w; s->h = h;
    Msg *m = msg_for(IN_SHARE, s->id);
    put_u32(m, w); put_u32(m, h);
    m->fd = fd;
    push(&p->out, m);
    return true;
}
static void begin(Shown *s) { if (!(s->share->writes & 1)) { __atomic_store_n(&s->share->writes, s->share->writes + 1, __ATOMIC_RELAXED); __atomic_thread_fence(__ATOMIC_RELEASE); } }

// Shows `rgba` in a part of a window's picture, or without it moves there what was dx, dy before. Only what differs goes to the screen.
void fww_picture(uint64_t h, uint32_t id, uint32_t all_w, uint32_t all_h, int32_t x, int32_t y, int32_t w, int32_t height, int32_t dx, int32_t dy, int32_t more, const uint8_t *rgba, size_t len) {
    Port *p = (Port *)(uintptr_t)h;
    if (!all_w || !all_h || all_w > LARGEST || all_h > LARGEST || (size_t)all_w * all_h > MOST_PIXELS || x < 0 || y < 0 || w <= 0 || height <= 0 || w > (int)all_w - x || height > (int)all_h - y) return;
    bool moves = !len;
    if (moves ? x - dx < 0 || y - dy < 0 || x - dx + w > (int)all_w || y - dy + height > (int)all_h : len < (size_t)w * height * 4) return;
    Shown *s = shown_by(p, id);
    if (!s || p->fd < 0) return;
    if (!s->share || s->w != (int)all_w || s->h != (int)all_h) {
        if (!new_share(p, s, all_w, all_h)) return;
        begin(s);
        s->x0 = s->y0 = 0; s->x1 = all_w; s->y1 = all_h;
    }
    uint32_t *line = need(malloc((size_t)w * 4));
    for (int k = 0; k < height; k++) {
        int row = y + (moves && dy > 0 ? height - 1 - k : k);
        uint32_t *to = s->px + (size_t)row * all_w + x;
        if (moves) memcpy(line, s->px + (size_t)(row - dy) * all_w + (x - dx), (size_t)w * 4);
        else {
            const uint8_t *from = rgba + (size_t)k * w * 4;
            for (int i = 0; i < w; i++) {
                uint32_t v; memcpy(&v, from + i * 4, 4);
                line[i] = 0xff000000u | (v & 0xff) << 16 | (v & 0xff00) | (v >> 16 & 0xff);
            }
        }
        if (!memcmp(line, to, (size_t)w * 4)) continue;
        int a = 0, b = w;
        while (line[a] == to[a]) a++;
        while (line[b - 1] == to[b - 1]) b--;
        if (x + a < s->x0) s->x0 = x + a;
        if (x + b > s->x1) s->x1 = x + b;
        if (row < s->y0) s->y0 = row;
        if (row >= s->y1) s->y1 = row + 1;
        begin(s);
        memcpy(to, line, (size_t)w * 4);
    }
    free(line);
    if (more || !(s->share->writes & 1)) return;
    __atomic_store_n(&s->share->writes, s->share->writes + 1, __ATOMIC_RELEASE);
    s->finished = true;
    flush(p);
}

int64_t fww_next(uint64_t h) {
    Port *p = (Port *)(uintptr_t)h;
    if (!p->in.first) {
        uint64_t n;
        if (read(p->bell, &n, 8) < 0) {}
        flush(p);
        bool bad = false;
        for (int got = 1; p->fd >= 0 && got > 0 && !p->in.first;) {
            got = receive(&p->stream, p->fd, NULL);
            for (Msg *m; (m = next_message(&p->stream, 1 << 30, &bad)); push(&p->in, m)) {}
            if (got < 0 || bad) lose(p);
        }
    }
    return p->in.first ? (int64_t)p->in.first->len : -1;
}
void fww_take(uint64_t h, uint8_t *into, size_t len) {
    Msg *m = pop(&((Port *)(uintptr_t)h)->in);
    if (m) memcpy(into, m->data, len < m->len ? len : m->len);
    msg_free(m);
}
void fww_close(uint64_t h) {
    Port *p = (Port *)(uintptr_t)h;
    if (!p) return;
    if (p->fd >= 0) close(p->fd);
    close(p->bell); close(p->ready);
    empty(&p->in); empty(&p->out);
    for (Shown *s; (s = p->shown); free(s)) { p->shown = s->next; drop_share(s); }
    free(p->stream.data); free(p);
}

// Of the browser's first process.
static int desktop_scale = 1000;
int32_t fww_scale(void) { return desktop_scale; }
extern char **environ;
static const char *start(char *answer, size_t cap) {
    int two[2]; pid_t child;
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, two)) return "No process for windows could start";
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, two[1], 0);
    posix_spawn_file_actions_addopen(&files, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&files, 2, "/dev/null", O_WRONLY, 0);
    char *args[] = { "flashwright-browser", "__window", NULL };
    bool ok = !posix_spawn(&child, "/proc/self/exe", &files, NULL, args, environ);
    posix_spawn_file_actions_destroy(&files);
    close(two[1]);
    struct pollfd on = { two[0], POLLIN, 0 };
    ssize_t n = ok && poll(&on, 1, 20000) == 1 ? recv(two[0], answer, cap, 0) : -1;
    if (n < 4) { close(two[0]); return "The desktop doesn't answer"; }
    memcpy(&desktop_scale, answer, 4);
    if (n == 4 && dup2(two[0], DOOR) < 0) n = -1; // without close-on-exec: every page inherits it
    close(two[0]);
    if (n < 0) return "No process for windows could start";
    answer[n] = 0;
    return answer + 4;
}
// Starts the process for windows. Why there can't be any, "" when there can: its length, and the text in `into`.
int64_t fww_start(uint8_t *into, size_t cap) {
    char answer[256];
    const char *why = start(answer, sizeof answer - 1);
    size_t n = strlen(why);
    if (n > cap) n = cap;
    if (n) memcpy(into, why, n);
    return (int64_t)n;
}
