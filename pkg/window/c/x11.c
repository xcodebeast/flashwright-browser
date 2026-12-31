// Windows on an X11 desktop. One thread per process talks to the desktop, from the first window on. The page sends it
// messages and pictures, and gets a person's input and the window's moves back. Messages are little-endian: a byte that
// says what it is, a u32 that says which window, and the rest.
#include "x11.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/wait.h>
#include <unistd.h>

// pkg/net/desk.blood has the same numbers.
enum { IN_OPEN = 1, IN_CLOSE, IN_PLACE, IN_TITLE, IN_CURSOR, IN_RAISE, IN_COPY, IN_PASTE, IN_SIZE, IN_ASK };
enum { OUT_OPENED = 1, OUT_FAILED, OUT_PLACED, OUT_CLOSE, OUT_POINTER, OUT_KEY, OUT_FOCUS, OUT_PASTED, OUT_SEEN, OUT_ASKED };
enum { NORMAL, MAXIMIZED, FULLSCREEN, MINIMIZED };
enum { MOVE, DOWN, UP, LEAVE, WHEEL };
#define ANYWHERE INT32_MIN

#define DECLARE(type, name, args) static type (*name) args;
X_FUNCTIONS(DECLARE)
SHM_FUNCTIONS(DECLARE)
static XID (*XcursorLibraryLoadCursor)(Display *, const char *);

typedef struct Msg { struct Msg *next; size_t len, cap, at; uint8_t *data; } Msg;
typedef struct { Msg *first, *last; } Queue;

typedef struct Win {
    struct Win *next;
    uint32_t id;
    XID x;
    XIC ic;
    int left, top, w, h, state;        // what shows the page, on the screen
    int edge_l, edge_t, edge_r, edge_b; // the desktop's frame around it
    bool mapped, framed;
    // The picture as the page last gave it, shared with the page's side.
    uint32_t *px; int pw, ph;
    int x0, y0, x1, y1;                // what of it isn't on the screen yet
    bool unfinished;                   // more of it is on its way
    // What the X server reads.
    XImage *image; XShm shm; bool shared, busy;
    int clicks; unsigned click_button; Time click_time; int click_x, click_y;
    Time paste_for;
} Win;

typedef struct {
    int out[2], in[2];
    pthread_mutex_t lock;
    pthread_t thread;
    bool running, rung, stop;
    Queue inbox, outbox;
    Win *wins;
    // Of the thread alone.
    Display *d; XID root; int screen, shm_event; bool managed; GC gc; XIM im;
    char *copied; size_t copied_len;
    uint8_t held[32];
    Msg *incoming; uint32_t incoming_for;
    pid_t asking; int answer; Msg *answered; uint32_t asked_by; // a dialog of the desktop that is open
    Time last;
} Port;

enum { WM_PROTOCOLS, WM_DELETE, WM_STATE, NET_STATE, NET_MAX_V, NET_MAX_H, NET_FULL, NET_HIDDEN, NET_ACTIVE, NET_NAME, NET_PID, NET_FRAME, NET_ASK_FRAME, NET_CHECK,
    CLIPBOARD, TARGETS, UTF8, TEXT, INCR, OURS, ATOMS };
static const char *const atom_names[ATOMS] = { "WM_PROTOCOLS", "WM_DELETE_WINDOW", "WM_STATE", "_NET_WM_STATE", "_NET_WM_STATE_MAXIMIZED_VERT", "_NET_WM_STATE_MAXIMIZED_HORZ",
    "_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_HIDDEN", "_NET_ACTIVE_WINDOW", "_NET_WM_NAME", "_NET_WM_PID", "_NET_FRAME_EXTENTS", "_NET_REQUEST_FRAME_EXTENTS", "_NET_SUPPORTING_WM_CHECK",
    "CLIPBOARD", "TARGETS", "UTF8_STRING", "TEXT", "INCR", "FLASHWRIGHT_PASTE" };
static Atom atoms[ATOMS];
enum { XA_ATOM = 4, XA_CARDINAL = 6, XA_STRING = 31, XA_WINDOW = 33 };

// Messages.
static void *need(void *p) { if (!p) abort(); return p; }
static Msg *msg_new(size_t cap) { Msg *m = need(calloc(1, sizeof *m)); m->data = need(malloc(cap ? cap : 1)); m->cap = cap; return m; }
static void put(Msg *m, const void *p, size_t n) {
    if (m->len + n > m->cap) { m->cap = (m->len + n) * 3 / 2 + 64; m->data = need(realloc(m->data, m->cap)); }
    if (n) memcpy(m->data + m->len, p, n);
    m->len += n;
}
static void put_u32(Msg *m, uint32_t v) { put(m, &v, 4); }
static void put_text(Msg *m, const char *s, size_t n) { put_u32(m, n); put(m, s, n); }
static void get(Msg *m, void *to, size_t n) {
    if (m->len - m->at < n) { memset(to, 0, n); m->at = m->len; return; }
    memcpy(to, m->data + m->at, n); m->at += n;
}
static uint8_t get_u8(Msg *m) { uint8_t v; get(m, &v, 1); return v; }
static int32_t get_i32(Msg *m) { int32_t v; get(m, &v, 4); return v; }
static char *get_text(Msg *m, size_t *len) {
    size_t n = (uint32_t)get_i32(m);
    if (n > m->len - m->at) n = m->len - m->at;
    char *s = need(malloc(n + 1));
    memcpy(s, m->data + m->at, n); s[n] = 0; m->at += n;
    if (len) *len = n;
    return s;
}
static void msg_free(Msg *m) { if (m) { free(m->data); free(m); } }
static void push(Queue *q, Msg *m) { if (q->last) q->last->next = m; else q->first = m; q->last = m; }
static Msg *pop(Queue *q) { Msg *m = q->first; if (m && !(q->first = m->next)) q->last = NULL; return m; }
static Msg *out_new(uint8_t op, uint32_t id) { Msg *m = msg_new(64); put(m, &op, 1); put_u32(m, id); return m; }
static void out_send(Port *p, Msg *m) {
    pthread_mutex_lock(&p->lock);
    push(&p->outbox, m);
    bool ring = !p->rung;
    p->rung = true;
    pthread_mutex_unlock(&p->lock);
    if (ring && write(p->out[1], "", 1) < 0) {} // never full: one byte is in it at most
}
static void out_flag(Port *p, uint8_t op, uint32_t id, uint8_t on) { Msg *m = out_new(op, id); put(m, &on, 1); out_send(p, m); }

// The libraries, opened once per process.
static const char *load(void) {
    static bool loaded;
    if (loaded) return NULL;
    void *x = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
    if (!x) return "libX11.so.6 isn't installed";
#define FIND(type, name, args) if (!(name = (type (*) args)dlsym(x, #name))) return "libX11.so.6 has no " #name;
    X_FUNCTIONS(FIND)
#undef FIND
    void *e = dlopen("libXext.so.6", RTLD_NOW | RTLD_LOCAL);
#define FIND(type, name, args) name = e ? (type (*) args)dlsym(e, #name) : NULL;
    SHM_FUNCTIONS(FIND)
#undef FIND
    void *c = dlopen("libXcursor.so.1", RTLD_NOW | RTLD_LOCAL);
    if (c) XcursorLibraryLoadCursor = (XID (*)(Display *, const char *))dlsym(c, "XcursorLibraryLoadCursor");
    loaded = true;
    return NULL;
}

// Windows come and go on the desktop's side too, so what failed for a gone one is nothing to end the process for.
static int last_error;
static int on_error(Display *d, XError *e) { (void)d; last_error = e->code; return 0; }

static Win *win_of(Port *p, XID x) { for (Win *w = p->wins; w; w = w->next) if (w->x == x) return w; return NULL; }
static Win *win_by(Port *p, uint32_t id) { for (Win *w = p->wins; w; w = w->next) if (w->id == id) return w; return NULL; }

static unsigned long read_property(Port *p, XID x, Atom name, Atom type, int del, Atom *is, uint8_t **data) {
    int format; unsigned long n = 0, left;
    *data = NULL;
    if (XGetWindowProperty(p->d, x, name, 0, 1 << 28, del, type, is, &format, &n, &left, data)) n = 0;
    return n;
}

static void tell_root(Port *p, Win *w, Atom type, long a, long b, long c) {
    XEvent e = { .client = { .a = { .type = ClientMessage, .display = p->d, .window = w->x }, .type = type, .format = 32 } };
    e.client.data.l[0] = a; e.client.data.l[1] = b; e.client.data.l[2] = c; e.client.data.l[3] = 1;
    XSendEvent(p->d, p->root, 0, 3L << 19, &e); // substructure notify and redirect
}

static void say_place(Port *p, Win *w, uint8_t op) {
    Msg *m = out_new(op, w->id);
    int32_t v[] = { w->left - w->edge_l, w->top - w->edge_t, w->w + w->edge_l + w->edge_r, w->h + w->edge_t + w->edge_b, w->w, w->h, w->state,
        XDisplayWidth(p->d, p->screen), XDisplayHeight(p->d, p->screen) };
    put(m, v, sizeof v);
    out_send(p, m);
}

// Pictures.
static void drop_image(Port *p, Win *w) {
    if (!w->image) return;
    if (w->shared) { XShmDetach(p->d, &w->shm); XSync(p->d, 0); shmdt(w->shm.addr); } else free(w->image->data);
    XFree(w->image);
    w->image = NULL; w->busy = false;
}
static bool make_image(Port *p, Win *w, int pw, int ph) {
    Visual *v = XDefaultVisual(p->d, p->screen);
    unsigned depth = XDefaultDepth(p->d, p->screen);
    drop_image(p, w);
    if (p->shm_event && (w->image = XShmCreateImage(p->d, v, depth, 2, NULL, &w->shm, pw, ph))) {
        w->shm.shmid = shmget(IPC_PRIVATE, (size_t)w->image->bytes_per_line * ph, IPC_CREAT | 0600);
        w->shm.addr = w->shm.shmid < 0 ? (char *)-1 : shmat(w->shm.shmid, NULL, 0);
        bool ok = w->shm.addr != (char *)-1;
        if (ok) {
            w->image->data = w->shm.addr;
            last_error = 0;
            XShmAttach(p->d, &w->shm);
            XSync(p->d, 0);
            ok = !last_error; // a desktop on another machine
            if (!ok) shmdt(w->shm.addr);
        }
        if (w->shm.shmid >= 0) shmctl(w->shm.shmid, IPC_RMID, NULL); // goes with the last who has it
        w->shared = ok;
        if (ok) return true;
        XFree(w->image); w->image = NULL;
        p->shm_event = 0;
    }
    char *data = malloc((size_t)pw * ph * 4);
    w->image = data ? XCreateImage(p->d, v, depth, 2, 0, data, pw, ph, 32, 0) : NULL;
    if (!w->image) free(data);
    w->shared = false;
    return w->image;
}
static void show(Port *p, Win *w) {
    if (!w->mapped || w->busy) return;
    pthread_mutex_lock(&p->lock);
    if (w->unfinished) { pthread_mutex_unlock(&p->lock); return; }
    int x0 = w->x0, y0 = w->y0, x1 = w->x1, y1 = w->y1, pw = w->pw, ph = w->ph;
    bool any = w->px && x1 > x0 && y1 > y0;
    if (any && (!w->image || w->image->width != pw || w->image->height != ph)) {
        x0 = y0 = 0; x1 = pw; y1 = ph;
        any = make_image(p, w, pw, ph) && w->image->bits_per_pixel == 32;
        // A page that is smaller than its window ends where the grey begins.
        XSetWindowBackground(p->d, w->x, 0xffe6e6e6);
        if (pw < w->w) XClearArea(p->d, w->x, pw, 0, 0, 0, 0);
        if (ph < w->h) XClearArea(p->d, w->x, 0, ph, 0, 0, 0);
    }
    if (any) {
        for (int y = y0; y < y1; y++) memcpy(w->image->data + (size_t)y * w->image->bytes_per_line + x0 * 4, w->px + (size_t)y * pw + x0, (x1 - x0) * 4);
        w->x0 = w->y0 = 1 << 30; w->x1 = w->y1 = 0;
    }
    pthread_mutex_unlock(&p->lock);
    if (!any) return;
    if (w->shared) { XShmPutImage(p->d, w->x, p->gc, w->image, x0, y0, x0, y0, x1 - x0, y1 - y0, 1); w->busy = true; }
    else XPutImage(p->d, w->x, p->gc, w->image, x0, y0, x0, y0, x1 - x0, y1 - y0);
}
static void grow(Win *w, int x0, int y0, int x1, int y1) {
    if (x0 < w->x0) w->x0 = x0;
    if (y0 < w->y0) w->y0 = y0;
    if (x1 > w->x1) w->x1 = x1 < w->pw ? x1 : w->pw;
    if (y1 > w->y1) w->y1 = y1 < w->ph ? y1 : w->ph;
}

// Where a window is, and in which state. Sizes from the page include the desktop's frame.
static void set_state(Port *p, Win *w, int state) {
    int was = w->state;
    if (state == was) return;
    if (p->managed) {
        if (was == MAXIMIZED) tell_root(p, w, atoms[NET_STATE], 0, atoms[NET_MAX_V], atoms[NET_MAX_H]);
        if (was == FULLSCREEN) tell_root(p, w, atoms[NET_STATE], 0, atoms[NET_FULL], 0);
        if (was == MINIMIZED) XMapRaised(p->d, w->x);
        if (state == MAXIMIZED) tell_root(p, w, atoms[NET_STATE], 1, atoms[NET_MAX_V], atoms[NET_MAX_H]);
        if (state == FULLSCREEN) tell_root(p, w, atoms[NET_STATE], 1, atoms[NET_FULL], 0);
        if (state == MINIMIZED) XIconifyWindow(p->d, w->x, p->screen);
        return; // the desktop says when it has done so
    }
    if (was == MINIMIZED) XMapRaised(p->d, w->x);
    if (state == MINIMIZED) XUnmapWindow(p->d, w->x);
    if (state == MAXIMIZED || state == FULLSCREEN) XMoveResizeWindow(p->d, w->x, 0, 0, XDisplayWidth(p->d, p->screen), XDisplayHeight(p->d, p->screen));
    w->state = state;
    say_place(p, w, OUT_PLACED);
}
static void place(Port *p, Win *w, int x, int y, int width, int height, int state) {
    set_state(p, w, state);
    if (state != NORMAL) return;
    if (x != ANYWHERE && y != ANYWHERE) XMoveWindow(p->d, w->x, x, y);
    if (width == ANYWHERE || height == ANYWHERE) return;
    int cw = width - w->edge_l - w->edge_r, ch = height - w->edge_t - w->edge_b;
    XResizeWindow(p->d, w->x, cw > 1 ? cw : 1, ch > 1 ? ch : 1);
}
static void learn(Port *p, Win *w) {
    Atom is; uint8_t *data;
    unsigned long n = read_property(p, w->x, atoms[NET_FRAME], XA_CARDINAL, 0, &is, &data);
    if (n == 4) { long *e = (long *)data; w->edge_l = e[0]; w->edge_r = e[1]; w->edge_t = e[2]; w->edge_b = e[3]; }
    if (data) XFree(data);
    int state = NORMAL, tall = 0;
    n = read_property(p, w->x, atoms[NET_STATE], XA_ATOM, 0, &is, &data);
    for (unsigned long i = 0; i < n; i++) {
        Atom a = ((Atom *)data)[i];
        if (a == atoms[NET_MAX_V] || a == atoms[NET_MAX_H]) tall++;
        if (a == atoms[NET_FULL]) state = FULLSCREEN;
        if (a == atoms[NET_HIDDEN]) state = MINIMIZED;
    }
    if (data) XFree(data);
    if (state == NORMAL && tall == 2) state = MAXIMIZED;
    if (p->managed) w->state = state;
}

static void open_window(Port *p, uint32_t id, Msg *m) {
    int x = get_i32(m), y = get_i32(m), width = get_i32(m), height = get_i32(m), state = get_u8(m);
    char *title = get_text(m, NULL);
    Win *w = need(calloc(1, sizeof *w));
    w->id = id; w->w = width > 0 ? width : 1; w->h = height > 0 ? height : 1; w->x0 = w->y0 = 1 << 30;
    bool placed = x != ANYWHERE && y != ANYWHERE;
    w->x = XCreateSimpleWindow(p->d, p->root, placed ? x : 0, placed ? y : 0, w->w, w->h, 0, 0, 0xffffffff);
    // Keys, buttons, moves, enter and leave, exposure, visibility, structure, focus, properties.
    XSelectInput(p->d, w->x, 1L | 2 | 4 | 8 | 1L << 5 | 1L << 6 | 1L << 15 | 1L << 16 | 1L << 17 | 1L << 21 | 1L << 22);
    XSetWMProtocols(p->d, w->x, &atoms[WM_DELETE], 1);
    XSizeHints hints = { .flags = 1L << 3 | (placed ? 1L : 0) }; // a size, and a place that was asked for
    hints.w = w->w; hints.h = w->h; hints.x = x; hints.y = y;
    XSetWMNormalHints(p->d, w->x, &hints);
    XClassHint class = { "flashwright-browser", "Flashwright-browser" };
    XSetClassHint(p->d, w->x, &class);
    long pid = getpid();
    XChangeProperty(p->d, w->x, atoms[NET_PID], XA_CARDINAL, 32, 0, (uint8_t *)&pid, 1);
    XStoreName(p->d, w->x, title);
    XChangeProperty(p->d, w->x, atoms[NET_NAME], atoms[UTF8], 8, 0, (uint8_t *)title, strlen(title));
    free(title);
    Atom first[2] = { atoms[state == FULLSCREEN ? NET_FULL : NET_MAX_V], atoms[NET_MAX_H] };
    if (state == MAXIMIZED || state == FULLSCREEN) XChangeProperty(p->d, w->x, atoms[NET_STATE], XA_ATOM, 32, 0, (uint8_t *)first, state == MAXIMIZED ? 2 : 1);
    if (p->im) w->ic = XCreateIC(p->im, "inputStyle", 0x0008L | 0x0400L, "clientWindow", w->x, "focusWindow", w->x, NULL);
    if (p->managed) tell_root(p, w, atoms[NET_ASK_FRAME], 0, 0, 0);
    if (!p->gc) p->gc = XCreateGC(p->d, w->x, 0, NULL);
    pthread_mutex_lock(&p->lock);
    w->next = p->wins; p->wins = w;
    pthread_mutex_unlock(&p->lock);
    w->left = placed ? x : 0; w->top = placed ? y : 0;
    XMapRaised(p->d, w->x);
    if (!p->managed) { XSetInputFocus(p->d, w->x, 1, 0); if (state != NORMAL) set_state(p, w, state); }
    else if (state == MINIMIZED) XIconifyWindow(p->d, w->x, p->screen);
    say_place(p, w, OUT_OPENED);
}
static void close_window(Port *p, Win *w) {
    pthread_mutex_lock(&p->lock);
    for (Win **at = &p->wins; *at; at = &(*at)->next) if (*at == w) { *at = w->next; break; }
    pthread_mutex_unlock(&p->lock);
    drop_image(p, w);
    if (w->ic) XDestroyIC(w->ic);
    // What was copied outlives the window it came from.
    if (p->wins && p->copied && XGetSelectionOwner(p->d, atoms[CLIPBOARD]) == w->x) XSetSelectionOwner(p->d, atoms[CLIPBOARD], p->wins->x, 0);
    XDestroyWindow(p->d, w->x);
    free(w->px); free(w);
}

static void set_cursor(Port *p, Win *w, const char *name) {
    // Names are those of CSS, which cursor themes have too. The numbers are of the shapes that every X server has.
    static const struct { const char *name; unsigned shape; } plain[] = { { "default", 68 }, { "pointer", 60 }, { "text", 152 }, { "wait", 150 }, { "crosshair", 34 }, { "move", 52 },
        { "help", 92 }, { "ew-resize", 108 }, { "col-resize", 108 }, { "ns-resize", 116 }, { "row-resize", 116 }, { "not-allowed", 0 }, { "grab", 60 }, { "grabbing", 52 } };
    XID c = XcursorLibraryLoadCursor ? XcursorLibraryLoadCursor(p->d, name) : 0;
    for (size_t i = 0; !c && i < sizeof plain / sizeof *plain; i++) if (!strcmp(plain[i].name, name)) c = XCreateFontCursor(p->d, plain[i].shape);
    XDefineCursor(p->d, w->x, c ? c : XCreateFontCursor(p->d, 68));
}

// The clipboard.
static void answer(Port *p, XSelRequest *q) {
    XEvent e = { .sel = { .a = { .type = SelectionNotify, .display = p->d, .window = q->requestor }, .selection = q->selection, .target = q->target, .time = q->time } };
    Atom to = q->property ? q->property : q->target;
    long most = XExtendedMaxRequestSize(p->d);
    if (!most) most = XMaxRequestSize(p->d);
    if (q->target == atoms[TARGETS]) {
        Atom list[] = { atoms[TARGETS], atoms[UTF8], atoms[TEXT], XA_STRING };
        XChangeProperty(p->d, q->requestor, to, XA_ATOM, 32, 0, (uint8_t *)list, 4);
        e.sel.property = to;
    } else if (p->copied && (q->target == atoms[UTF8] || q->target == atoms[TEXT] || q->target == XA_STRING) && (long)p->copied_len < most * 4 - 64) {
        XChangeProperty(p->d, q->requestor, to, q->target == XA_STRING ? XA_STRING : atoms[UTF8], 8, 0, (uint8_t *)p->copied, p->copied_len);
        e.sel.property = to;
    }
    XSendEvent(p->d, q->requestor, 0, 0, &e);
}
static void pasted(Port *p, uint32_t id, const uint8_t *s, size_t n) { Msg *m = out_new(OUT_PASTED, id); put_text(m, (const char *)s, n); out_send(p, m); }
static void paste(Port *p, Win *w) {
    XID owner = XGetSelectionOwner(p->d, atoms[CLIPBOARD]);
    if (!owner) pasted(p, w->id, NULL, 0);
    else if (win_of(p, owner)) pasted(p, w->id, (uint8_t *)p->copied, p->copied_len);
    else XConvertSelection(p->d, atoms[CLIPBOARD], atoms[UTF8], atoms[OURS], w->x, p->last);
}
static void on_selection(Port *p, Win *w, XSelection *s) {
    if (!s->property) { pasted(p, w->id, NULL, 0); return; }
    Atom is; uint8_t *data;
    unsigned long n = read_property(p, w->x, atoms[OURS], 0, 1, &is, &data);
    if (is == atoms[INCR]) { msg_free(p->incoming); p->incoming = msg_new(1 << 16); p->incoming_for = w->id; } // in parts, each as a new value of the property
    else pasted(p, w->id, data, n);
    if (data) XFree(data);
}
static void on_part(Port *p, Win *w) {
    Atom is; uint8_t *data;
    unsigned long n = read_property(p, w->x, atoms[OURS], 0, 1, &is, &data);
    if (n) put(p->incoming, data, n);
    else { pasted(p, w->id, p->incoming->data, p->incoming->len); msg_free(p->incoming); p->incoming = NULL; }
    if (data) XFree(data);
}

// Input.
static void say_pointer(Port *p, Win *w, uint8_t kind, XInput *e, int32_t button, int32_t clicks, int32_t dx, int32_t dy) {
    Msg *m = out_new(OUT_POINTER, w->id);
    int32_t v[] = { e->x, e->y, button, clicks, (int32_t)e->state, dx, dy };
    put(m, &kind, 1); put(m, v, sizeof v);
    out_send(p, m);
}
static void on_button(Port *p, Win *w, XInput *e, bool down) {
    unsigned b = e->detail;
    if (b >= 4 && b <= 7) { // a wheel is a button for each direction
        int across = b >= 6, by = b % 2 ? 1 : -1;
        if (down) say_pointer(p, w, WHEEL, e, 0, 0, across ? by : 0, across ? 0 : by);
        return;
    }
    if (down) {
        bool again = b == w->click_button && e->time - w->click_time < 500 && abs(e->x - w->click_x) < 5 && abs(e->y - w->click_y) < 5;
        w->clicks = again ? w->clicks + 1 : 1;
        w->click_button = b; w->click_time = e->time; w->click_x = e->x; w->click_y = e->y;
        if (!p->managed) XSetInputFocus(p->d, w->x, 1, e->time);
    }
    say_pointer(p, w, down ? DOWN : UP, e, b, w->clicks, 0, 0);
}
static void on_key(Port *p, Win *w, XInput *e, bool down) {
    char text[128];
    XID sym = 0;
    int status, n = 0;
    if (down && w->ic) n = Xutf8LookupString(w->ic, e, text, sizeof text, &sym, &status);
    else n = XLookupString(e, text, sizeof text, &sym, NULL);
    if (!w->ic && n == 1 && (uint8_t)text[0] > 127) { text[1] = (char)(0x80 | (text[0] & 63)); text[0] = (char)(0xc0 | (uint8_t)text[0] >> 6); n = 2; } // Latin-1
    uint8_t code = e->detail, bit = 1 << (code & 7), kind = !down ? 1 : p->held[code >> 3] & bit ? 2 : 0;
    if (down) p->held[code >> 3] |= bit; else p->held[code >> 3] &= ~bit;
    Msg *m = out_new(OUT_KEY, w->id);
    put(m, &kind, 1); put_u32(m, e->detail - 8); put_u32(m, sym); put_u32(m, e->state);
    put_text(m, text, down && n > 0 && n <= (int)sizeof text ? n : 0);
    out_send(p, m);
}

static void on_event(Port *p, XEvent *e) {
    if (p->shm_event && e->type == p->shm_event) { Win *w = win_of(p, e->any.window); if (w) { w->busy = false; show(p, w); } return; }
    if (e->type == MappingNotify) { XRefreshKeyboardMapping(&e->map); return; }
    if (e->type == SelectionRequest) { answer(p, &e->ask); return; }
    Win *w = win_of(p, e->any.window);
    if (!w) return;
    switch (e->type) {
    case KeyPress: case KeyRelease: p->last = e->in.time; on_key(p, w, &e->in, e->type == KeyPress); break;
    case ButtonPress: case ButtonRelease: p->last = e->in.time; on_button(p, w, &e->in, e->type == ButtonPress); break;
    case MotionNotify: {
        XEvent next;
        while (XPending(p->d) && (XPeekEvent(p->d, &next), next.type == MotionNotify && next.any.window == w->x)) XNextEvent(p->d, e);
        say_pointer(p, w, MOVE, &e->in, 0, 0, 0, 0);
        break;
    }
    case EnterNotify: say_pointer(p, w, MOVE, &(XInput){ .x = e->cross.x, .y = e->cross.y, .state = e->cross.state }, 0, 0, 0, 0); break;
    case LeaveNotify: if (e->cross.mode == 0) say_pointer(p, w, LEAVE, &(XInput){ .state = e->cross.state }, 0, 0, 0, 0); break;
    case FocusIn: if (w->ic) XSetICFocus(w->ic); if (e->focus.mode == 0 || e->focus.mode == 3) out_flag(p, OUT_FOCUS, w->id, 1); break;
    case FocusOut: memset(p->held, 0, sizeof p->held); if (e->focus.mode == 0 || e->focus.mode == 3) out_flag(p, OUT_FOCUS, w->id, 0); break;
    case Expose: grow(w, e->expose.x, e->expose.y, e->expose.x + e->expose.w, e->expose.y + e->expose.h); break;
    case MapNotify: w->mapped = true; grow(w, 0, 0, 1 << 30, 1 << 30); out_flag(p, OUT_SEEN, w->id, 1); if (!p->managed) XSetInputFocus(p->d, w->x, 1, 0); break;
    case UnmapNotify: w->mapped = false; out_flag(p, OUT_SEEN, w->id, 0); break;
    case VisibilityNotify: if (w->mapped) out_flag(p, OUT_SEEN, w->id, e->sight.state != 2); break;
    case ConfigureNotify: {
        XEvent next;
        while (XPending(p->d) && (XPeekEvent(p->d, &next), next.type == ConfigureNotify && next.any.window == w->x)) XNextEvent(p->d, e);
        int x, y; XID child;
        XTranslateCoordinates(p->d, w->x, p->root, 0, 0, &x, &y, &child);
        bool changed = x != w->left || y != w->top || e->conf.w != w->w || e->conf.h != w->h;
        w->left = x; w->top = y; w->w = e->conf.w; w->h = e->conf.h;
        if (changed) say_place(p, w, OUT_PLACED);
        break;
    }
    case PropertyNotify:
        if (e->prop.atom == atoms[OURS] && e->prop.state == 0 && p->incoming && p->incoming_for == w->id) on_part(p, w);
        if (e->prop.atom == atoms[NET_FRAME] || e->prop.atom == atoms[NET_STATE]) { learn(p, w); say_place(p, w, OUT_PLACED); }
        break;
    case SelectionClear: free(p->copied); p->copied = NULL; p->copied_len = 0; break;
    case SelectionNotify: on_selection(p, w, &e->sel); break;
    case ClientMessage: if ((Atom)e->client.data.l[0] == atoms[WM_DELETE]) out_send(p, out_new(OUT_CLOSE, w->id)); break;
    }
}

static const char *open_display(Display **d) {
    const char *why = load();
    if (why) return why;
    XInitThreads();
    XSetErrorHandler(on_error);
    // Flashwright and Playwright look for these words.
    return (*d = XOpenDisplay(NULL)) ? NULL : "Missing X server or $DISPLAY";
}
// How much larger than usual this desktop shows things, in thousandths. Desktops say it in the resource Xft.dpi, those that show X11
// programs through XWayland in GDK_SCALE. Some do both, which means the same.
static int scale_of(Display *d) {
    double k = 1;
    for (const char *s = XResourceManagerString(d); s && *s; s = strchr(s, '\n'), s = s ? s + 1 : NULL)
        if (!strncmp(s, "Xft.dpi:", 8)) k = strtod(s + 8, NULL) / 96;
    const char *gdk = getenv("GDK_SCALE");
    double whole = gdk ? strtod(gdk, NULL) : 1;
    if (whole > k) k = whole;
    return k > 1 ? (int)((k < 4 ? k : 4) * 1000 + .5) : 1000;
}
static const char *connect_to(Port *p) {
    const char *why = open_display(&p->d);
    if (why) return why;
    p->screen = XDefaultScreen(p->d);
    p->root = XRootWindow(p->d, p->screen);
    for (int i = 0; i < ATOMS; i++) atoms[i] = XInternAtom(p->d, atom_names[i], 0);
    if (XShmQueryExtension && XShmQueryExtension(p->d) && XShmGetEventBase && XShmCreateImage && XShmAttach && XShmDetach && XShmPutImage) p->shm_event = XShmGetEventBase(p->d);
    XkbSetDetectableAutoRepeat(p->d, 1, NULL);
    // Accents typed with dead keys. Not a server of input methods: waiting for one that hangs would hang the window.
    setlocale(LC_CTYPE, "");
    if (strcmp(setlocale(LC_CTYPE, NULL), "C") == 0) setlocale(LC_CTYPE, "C.UTF-8");
    XSetLocaleModifiers("@im=none");
    p->im = XOpenIM(p->d, NULL, NULL, NULL);
    Atom is; uint8_t *data;
    p->managed = read_property(p, p->root, atoms[NET_CHECK], XA_WINDOW, 0, &is, &data) == 1;
    if (data) XFree(data);
    return NULL;
}

// The desktop's own dialogs, by the program that its users have for scripts.
enum { ASK_FILE, ASK_FILES, ASK_FOLDER, ASK_COLOR };
enum { CHOSEN, CANCELLED, NO_PROGRAM };
extern char **environ;
static bool start_program(Port *p, char *const *args) {
    int out[2];
    if (pipe(out)) return false;
    posix_spawn_file_actions_t files; posix_spawnattr_t how; sigset_t none;
    posix_spawn_file_actions_init(&files); posix_spawnattr_init(&how); sigemptyset(&none);
    posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&files, out[1], 1);
    // A client waits for the end of these.
    for (int fd = 3; fd < 256; fd++) posix_spawn_file_actions_addclose(&files, fd);
    posix_spawnattr_setsigmask(&how, &none);
    posix_spawnattr_setflags(&how, POSIX_SPAWN_SETSIGMASK);
    bool ok = !posix_spawnp(&p->asking, args[0], &files, &how, args, environ);
    posix_spawn_file_actions_destroy(&files); posix_spawnattr_destroy(&how);
    close(out[1]);
    if (!ok) { close(out[0]); p->asking = 0; return false; }
    fcntl(out[0], F_SETFL, O_NONBLOCK); fcntl(out[0], F_SETFD, FD_CLOEXEC);
    p->answer = out[0];
    return true;
}
static void say_answer(Port *p, uint32_t id, uint8_t how, const char *s, size_t n) { Msg *m = out_new(OUT_ASKED, id); put(m, &how, 1); put_text(m, s, n); out_send(p, m); }
static void ask(Port *p, Win *w, Msg *m) {
    int what = get_u8(m);
    char *title = get_text(m, NULL), *names = get_text(m, NULL), *now = get_text(m, NULL);
    if (p->asking) { say_answer(p, w->id, CANCELLED, "", 0); goto done; }
    char window[32], filter[1024], shown[256];
    snprintf(window, sizeof window, "%lu", w->x);
    snprintf(filter, sizeof filter, "--file-filter=%s", names);
    snprintf(shown, sizeof shown, "--color=%s", now);
    char *zenity[12] = { "zenity", "--title", title }, *kdialog[12] = { "kdialog", "--title", title, "--attach", window };
    char **z = zenity + 3, **k = kdialog + 5;
    if (what == ASK_COLOR) { *z++ = "--color-selection"; *z++ = shown; *k++ = "--getcolor"; *k++ = "--default"; *k++ = now; }
    else {
        *z++ = "--file-selection";
        if (what == ASK_FOLDER) { *z++ = "--directory"; *k++ = "--getexistingdirectory"; *k++ = "."; }
        else {
            if (what == ASK_FILES) { *z++ = "--multiple"; *z++ = "--separator=\n"; *k++ = "--multiple"; *k++ = "--separate-output"; }
            if (*names) { *z++ = filter; *z++ = "--file-filter=*"; }
            *k++ = "--getopenfilename"; *k++ = "."; if (*names) *k++ = names;
        }
    }
    const char *desk = getenv("XDG_CURRENT_DESKTOP");
    bool kde = desk && strstr(desk, "KDE");
    if (start_program(p, kde ? kdialog : zenity) || start_program(p, kde ? zenity : kdialog)) { p->asked_by = w->id; p->answered = msg_new(256); }
    else say_answer(p, w->id, NO_PROGRAM, "", 0);
done:
    free(title); free(names); free(now);
}
static void on_answer(Port *p) {
    uint8_t b[4096]; ssize_t n;
    while ((n = read(p->answer, b, sizeof b)) > 0) put(p->answered, b, n);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    int status = 0;
    while (waitpid(p->asking, &status, 0) < 0 && errno == EINTR) {}
    close(p->answer);
    say_answer(p, p->asked_by, WIFEXITED(status) && !WEXITSTATUS(status) && p->answered->len ? CHOSEN : CANCELLED, (char *)p->answered->data, p->answered->len);
    msg_free(p->answered); p->answered = NULL; p->asking = 0;
}
static void stop_asking(Port *p) {
    if (!p->asking) return;
    kill(p->asking, SIGKILL);
    while (waitpid(p->asking, NULL, 0) < 0 && errno == EINTR) {}
    close(p->answer); msg_free(p->answered); p->answered = NULL; p->asking = 0;
}

static void on_message(Port *p, Msg *m) {
    uint8_t op = get_u8(m);
    uint32_t id = get_i32(m);
    if (op == IN_OPEN) { open_window(p, id, m); return; }
    Win *w = win_by(p, id);
    if (!w) return;
    switch (op) {
    case IN_CLOSE: if (p->asking && p->asked_by == id) stop_asking(p); close_window(p, w); break;
    case IN_ASK: ask(p, w, m); break;
    case IN_PLACE: { int x = get_i32(m), y = get_i32(m), width = get_i32(m), height = get_i32(m); place(p, w, x, y, width, height, get_u8(m)); break; }
    case IN_SIZE: { int width = get_i32(m), height = get_i32(m); if (width > 0 && height > 0) XResizeWindow(p->d, w->x, width, height); break; }
    case IN_TITLE: { size_t n; char *s = get_text(m, &n); XStoreName(p->d, w->x, s); XChangeProperty(p->d, w->x, atoms[NET_NAME], atoms[UTF8], 8, 0, (uint8_t *)s, n); free(s); break; }
    case IN_CURSOR: { char *s = get_text(m, NULL); set_cursor(p, w, s); free(s); break; }
    case IN_RAISE: XMapRaised(p->d, w->x); if (p->managed) tell_root(p, w, atoms[NET_ACTIVE], 1, p->last, 0); else XSetInputFocus(p->d, w->x, 1, 0); break;
    case IN_COPY: free(p->copied); p->copied = get_text(m, &p->copied_len); XSetSelectionOwner(p->d, atoms[CLIPBOARD], w->x, p->last); break;
    case IN_PASTE: paste(p, w); break;
    }
}

static void *run(void *arg) {
    Port *p = arg;
    const char *why = connect_to(p);
    bool stop = false;
    while (!stop) {
        pthread_mutex_lock(&p->lock);
        Queue in = p->inbox;
        p->inbox = (Queue){0};
        stop = p->stop;
        pthread_mutex_unlock(&p->lock);
        for (Msg *m; (m = pop(&in)); msg_free(m)) {
            if (p->d) on_message(p, m);
            else if (m->data[0] == IN_OPEN) { get_u8(m); Msg *no = out_new(OUT_FAILED, get_i32(m)); put_text(no, why, strlen(why)); out_send(p, no); }
        }
        if (p->d) {
            while (XPending(p->d)) { XEvent e; XNextEvent(p->d, &e); if (!XFilterEvent(&e, 0)) on_event(p, &e); }
            for (Win *w = p->wins; w; w = w->next) show(p, w);
            XFlush(p->d);
            if (XPending(p->d)) continue; // came while drawing
        }
        struct pollfd on[] = { { p->in[0], POLLIN, 0 }, { p->d ? XConnectionNumber(p->d) : -1, POLLIN, 0 }, { p->asking ? p->answer : -1, POLLIN, 0 } };
        if (!stop) poll(on, 3, -1);
        if (p->asking && on[2].revents) on_answer(p);
        char b[64];
        while (read(p->in[0], b, sizeof b) > 0) {}
    }
    stop_asking(p);
    if (p->d) {
        while (p->wins) close_window(p, p->wins);
        if (p->im) XCloseIM(p->im);
        XCloseDisplay(p->d);
    }
    free(p->copied); msg_free(p->incoming);
    return NULL;
}

static int desktop_scale = 1000;
int64_t fww_missing(uint8_t *into, size_t cap) {
    Display *d = NULL;
    const char *why = open_display(&d);
    if (d) { desktop_scale = scale_of(d); XCloseDisplay(d); }
    size_t n = why ? strlen(why) : 0;
    if (n > cap) n = cap;
    if (n) memcpy(into, why, n);
    return (int64_t)n;
}

int32_t fww_scale(void) { return desktop_scale; }

// What the page's side calls, always from the same thread.
uint64_t fww_open(void) {
    Port *p = calloc(1, sizeof *p);
    if (!p) return 0;
    if (pipe(p->out)) { free(p); return 0; }
    if (pipe(p->in)) { close(p->out[0]); close(p->out[1]); free(p); return 0; }
    for (int i = 0; i < 2; i++) for (int k = 0; k < 2; k++) { int f = i ? p->in[k] : p->out[k]; fcntl(f, F_SETFL, O_NONBLOCK); fcntl(f, F_SETFD, FD_CLOEXEC); }
    pthread_mutex_init(&p->lock, NULL);
    p->running = !pthread_create(&p->thread, NULL, run, p);
    return (uint64_t)(uintptr_t)p;
}
int32_t fww_descriptor(uint64_t h) { return ((Port *)(uintptr_t)h)->out[0]; }
static void wake(Port *p) { if (write(p->in[1], "", 1) < 0) {} } // full means it wakes anyway
void fww_send(uint64_t h, const uint8_t *data, size_t len) {
    Port *p = (Port *)(uintptr_t)h;
    Msg *m = msg_new(len);
    put(m, data, len);
    pthread_mutex_lock(&p->lock);
    push(&p->inbox, m);
    pthread_mutex_unlock(&p->lock);
    wake(p);
}
// Shows `rgba` in a part of a window's picture, or without it moves there what was dx, dy before. Only what differs goes to the screen.
void fww_picture(uint64_t h, uint32_t id, uint32_t all_w, uint32_t all_h, int32_t x, int32_t y, int32_t w, int32_t height, int32_t dx, int32_t dy, int32_t more, const uint8_t *rgba, size_t len) {
    Port *p = (Port *)(uintptr_t)h;
    if (!all_w || !all_h || all_w > 16384 || all_h > 16384 || x < 0 || y < 0 || w <= 0 || height <= 0 || w > (int)all_w - x || height > (int)all_h - y) return;
    bool moves = !len;
    if (moves ? x - dx < 0 || y - dy < 0 || x - dx + w > (int)all_w || y - dy + height > (int)all_h : len < (size_t)w * height * 4) return;
    uint32_t *line = need(malloc((size_t)w * 4));
    pthread_mutex_lock(&p->lock);
    Win *win = win_by(p, id);
    if (win) {
        bool whole = !win->px || win->pw != (int)all_w || win->ph != (int)all_h;
        if (whole) { free(win->px); win->px = need(calloc((size_t)all_w * all_h, 4)); win->pw = all_w; win->ph = all_h; win->x0 = win->y0 = 1 << 30; win->x1 = win->y1 = 0; grow(win, 0, 0, all_w, all_h); }
        for (int k = 0; k < height; k++) {
            int row = y + (moves && dy > 0 ? height - 1 - k : k);
            uint32_t *to = win->px + (size_t)row * all_w + x;
            if (moves) memcpy(line, win->px + (size_t)(row - dy) * all_w + (x - dx), (size_t)w * 4);
            else {
                const uint8_t *from = rgba + (size_t)k * w * 4;
                for (int i = 0; i < w; i++) line[i] = 0xff000000u | (uint32_t)from[i * 4] << 16 | (uint32_t)from[i * 4 + 1] << 8 | from[i * 4 + 2];
            }
            if (!memcmp(line, to, (size_t)w * 4)) continue;
            int a = 0, b = w;
            while (line[a] == to[a]) a++;
            while (line[b - 1] == to[b - 1]) b--;
            grow(win, x + a, row, x + b, row + 1);
            memcpy(to, line, (size_t)w * 4);
        }
        win->unfinished = more;
    }
    pthread_mutex_unlock(&p->lock);
    free(line);
    if (!more) wake(p);
}
int64_t fww_next(uint64_t h) {
    Port *p = (Port *)(uintptr_t)h;
    pthread_mutex_lock(&p->lock);
    int64_t n = p->outbox.first ? (int64_t)p->outbox.first->len : -1;
    if (n < 0 && p->rung) { char b[16]; while (read(p->out[0], b, sizeof b) > 0) {} p->rung = false; }
    pthread_mutex_unlock(&p->lock);
    return n;
}
void fww_take(uint64_t h, uint8_t *into, size_t len) {
    Port *p = (Port *)(uintptr_t)h;
    pthread_mutex_lock(&p->lock);
    Msg *m = pop(&p->outbox);
    pthread_mutex_unlock(&p->lock);
    if (m) memcpy(into, m->data, len < m->len ? len : m->len);
    msg_free(m);
}
void fww_close(uint64_t h) {
    Port *p = (Port *)(uintptr_t)h;
    if (!p) return;
    pthread_mutex_lock(&p->lock);
    p->stop = true;
    pthread_mutex_unlock(&p->lock);
    wake(p);
    if (p->running) pthread_join(p->thread, NULL);
    for (Msg *m; (m = pop(&p->inbox)); msg_free(m)) {}
    for (Msg *m; (m = pop(&p->outbox)); msg_free(m)) {}
    for (int i = 0; i < 2; i++) { close(p->in[i]); close(p->out[i]); }
    pthread_mutex_destroy(&p->lock);
    free(p);
}
