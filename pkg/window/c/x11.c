// The process with the windows, on an X11 desktop. There is one for each browser that shows windows, started before its first
// page. It trusts nothing that a page's process sends: whoever took one over may see and touch only the windows of that page.
#include "x11.h"
#include "desk.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <sys/ipc.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>

// The same everywhere, and newer than some headers.
#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif
#ifndef SYS_close_range
#define SYS_close_range 436
#endif

enum { NORMAL, MAXIMIZED, FULLSCREEN, MINIMIZED };
enum { MOVE, DOWN, UP, LEAVE, WHEEL };
#define ANYWHERE INT32_MIN
enum { MOST_WINDOWS = 256, MOST_PAGES = 1024, LONGEST_TITLE = 1024, LONGEST_PASTE = 1 << 25 };
enum { RECENTLY = 5000 }; // milliseconds in which something may follow from what a person did

#define DECLARE(type, name, args) static type (*name) args;
X_FUNCTIONS(DECLARE)
SHM_FUNCTIONS(DECLARE)
static XID (*XcursorLibraryLoadCursor)(Display *, const char *);

// `sandboxed`: the number of its process if that can't open files by itself, or 0.
typedef struct Page { struct Page *next; int fd, passed, windows; pid_t sandboxed; bool gone; Stream in; Queue out; size_t owed; } Page;

typedef struct Win {
    struct Win *next;
    Page *page;
    uint32_t id;                       // the page's number for it
    XID x;
    XIC ic;
    int left, top, w, h, state;        // what shows the page, on the screen
    int edge_l, edge_t, edge_r, edge_b; // the desktop's frame around it
    bool framed;                       // whether the desktop has told of it
    bool asked;                        // whether the page waits to hear what became of a size
    int outer_w, outer_h;              // the size with the frame that was asked for before that, or 0
    bool mapped, focused;
    // The picture, which the page's process writes.
    const Share *share; int pw, ph;
    int x0, y0, x1, y1;                // what of it isn't on the screen yet
    // What the X server reads.
    XImage *image; XShm shm; bool shared, busy;
    int clicks; unsigned click_button; Time click_time; int click_x, click_y;
    int64_t acted;                     // when a person last pressed something in it
    int64_t pastes;                    // when a person last asked for the clipboard, 0 once the page has it
} Win;

typedef struct {
    Page *pages;
    Win *wins;
    Display *d; XID root, own; int screen, shm_event; bool managed, lettered; GC gc; XIM im;
    XID cursors[64];
    char *copied; size_t copied_len;
    uint8_t held[32];
    Msg *incoming; Win *incoming_for;
    pid_t asking; int answer; Msg *answered; Win *asked_by; // a dialog of the desktop that is open
    Time last;
} Port;

enum { WM_PROTOCOLS, WM_DELETE, WM_STATE, NET_STATE, NET_MAX_V, NET_MAX_H, NET_FULL, NET_HIDDEN, NET_ACTIVE, NET_NAME, NET_PID, NET_FRAME, NET_ASK_FRAME, NET_CHECK,
    CLIPBOARD, TARGETS, UTF8, TEXT, INCR, OURS, ATOMS };
static const char *const atom_names[ATOMS] = { "WM_PROTOCOLS", "WM_DELETE_WINDOW", "WM_STATE", "_NET_WM_STATE", "_NET_WM_STATE_MAXIMIZED_VERT", "_NET_WM_STATE_MAXIMIZED_HORZ",
    "_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_HIDDEN", "_NET_ACTIVE_WINDOW", "_NET_WM_NAME", "_NET_WM_PID", "_NET_FRAME_EXTENTS", "_NET_REQUEST_FRAME_EXTENTS", "_NET_SUPPORTING_WM_CHECK",
    "CLIPBOARD", "TARGETS", "UTF8_STRING", "TEXT", "INCR", "FLASHWRIGHT_PASTE" };
static Atom atoms[ATOMS];
enum { XA_ATOM = 4, XA_CARDINAL = 6, XA_STRING = 31, XA_WINDOW = 33 };

static int64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000 + 1; }
static char *get_text(Msg *m, size_t most, size_t *len) {
    size_t n = (uint32_t)get_i32(m), at = m->at;
    if (n > m->len - at) n = m->len - at;
    m->at += n;
    if (n > most) for (n = most; n && (m->data[at + n] & 0xc0) == 0x80;) n--; // not within a letter
    char *s = need(malloc(n + 1));
    memcpy(s, m->data + at, n); s[n] = 0;
    if (len) *len = n;
    return s;
}
static Msg *out_new(uint8_t op, Win *w) { return msg_for(op, w->id); }
static void out_send(Page *to, Msg *m) {
    to->owed += m->len;
    push(&to->out, m);
    if (to->owed > 2 * LONGEST_PASTE || !send_queued(&to->out, to->fd)) to->gone = true;
    if (!to->out.first) to->owed = 0;
}
static void out_flag(Win *w, uint8_t op, uint8_t on) { Msg *m = out_new(op, w); put(m, &on, 1); out_send(w->page, m); }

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
static Win *win_by(Port *p, Page *of, uint32_t id) { for (Win *w = p->wins; w; w = w->next) if (w->page == of && w->id == id) return w; return NULL; }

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
    Msg *m = out_new(op, w);
    int32_t v[] = { w->left - w->edge_l, w->top - w->edge_t, w->w + w->edge_l + w->edge_r, w->h + w->edge_t + w->edge_b, w->w, w->h, w->state,
        XDisplayWidth(p->d, p->screen), XDisplayHeight(p->d, p->screen) };
    put(m, v, sizeof v);
    out_send(w->page, m);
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
    if (!w->mapped || w->busy || !w->share) return;
    int x0 = w->x0, y0 = w->y0, x1 = w->x1, y1 = w->y1, pw = w->pw, ph = w->ph;
    if (x1 <= x0 || y1 <= y0) return;
    // What the page is changing right now comes with the message that follows.
    uint32_t writes = __atomic_load_n(&w->share->writes, __ATOMIC_ACQUIRE);
    if (writes & 1) return;
    if (!w->image || w->image->width != pw || w->image->height != ph) {
        x0 = y0 = 0; x1 = pw; y1 = ph;
        if (!make_image(p, w, pw, ph) || w->image->bits_per_pixel != 32) return;
        // A page that is smaller than its window ends where the grey begins.
        XSetWindowBackground(p->d, w->x, 0xffe6e6e6);
        if (pw < w->w) XClearArea(p->d, w->x, pw, 0, 0, 0, 0);
        if (ph < w->h) XClearArea(p->d, w->x, 0, ph, 0, 0, 0);
        w->x0 = w->y0 = 0; w->x1 = pw; w->y1 = ph;
    }
    const uint32_t *px = (const uint32_t *)((const char *)w->share + PIXELS_AT);
    for (int y = y0; y < y1; y++) memcpy(w->image->data + (size_t)y * w->image->bytes_per_line + x0 * 4, px + (size_t)y * pw + x0, (x1 - x0) * 4);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&w->share->writes, __ATOMIC_RELAXED) != writes) return;
    w->x0 = w->y0 = 1 << 30; w->x1 = w->y1 = 0;
    if (w->shared) { XShmPutImage(p->d, w->x, p->gc, w->image, x0, y0, x0, y0, x1 - x0, y1 - y0, 1); w->busy = true; }
    else XPutImage(p->d, w->x, p->gc, w->image, x0, y0, x0, y0, x1 - x0, y1 - y0);
}
static void drop_share(Win *w) { if (w->share) munmap((void *)w->share, share_size(w->pw, w->ph)); w->share = NULL; }
static void take_share(Win *w, int pw, int ph) {
    int fd = w->page->passed;
    w->page->passed = -1;
    struct stat is;
    // A memory file that nobody can shorten while it is read here, and that holds what was said.
    int seals = fd < 0 ? -1 : fcntl(fd, F_GET_SEALS);
    if (seals >= 0 && seals & F_SEAL_SHRINK && pw > 0 && ph > 0 && pw <= LARGEST && ph <= LARGEST && (size_t)pw * ph <= MOST_PIXELS && !fstat(fd, &is) && (size_t)is.st_size >= share_size(pw, ph)) {
        void *at = mmap(NULL, share_size(pw, ph), PROT_READ, MAP_SHARED, fd, 0);
        if (at != MAP_FAILED) { drop_share(w); w->share = at; w->pw = pw; w->ph = ph; w->x0 = w->y0 = 1 << 30; w->x1 = w->y1 = 0; }
    }
    if (fd >= 0) close(fd);
}
static void grow(Win *w, int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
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
// X11 has 16 bits for each.
static int on_desk(int v) { return v == ANYWHERE ? v : v < -32000 ? -32000 : v > 32000 ? 32000 : v; }
static int size_of(int v) { return v < 1 ? 1 : v > LARGEST ? LARGEST : v; }
// The desktop may refuse or change a size, and says nothing where there's nothing to do.
static void set_size(Port *p, Win *w, int width, int height) {
    width = size_of(width); height = size_of(height);
    if (!w->asked && width == w->w && height == w->h) { say_place(p, w, OUT_PLACED); return; }
    w->asked = true;
    XResizeWindow(p->d, w->x, width, height);
}
static void set_outer(Port *p, Win *w, int width, int height) { set_size(p, w, width - w->edge_l - w->edge_r, height - w->edge_t - w->edge_b); }
static void place(Port *p, Win *w, int x, int y, int width, int height, int state) {
    set_state(p, w, state);
    if (state != NORMAL) return;
    if (x != ANYWHERE && y != ANYWHERE) XMoveWindow(p->d, w->x, on_desk(x), on_desk(y));
    if (width == ANYWHERE || height == ANYWHERE) return;
    if (p->managed && !w->framed) { w->outer_w = size_of(width); w->outer_h = size_of(height); }
    set_outer(p, w, size_of(width), size_of(height));
}
static void learn(Port *p, Win *w) {
    Atom is; uint8_t *data;
    unsigned long n = read_property(p, w->x, atoms[NET_FRAME], XA_CARDINAL, 0, &is, &data);
    if (n == 4) { long *e = (long *)data; w->edge_l = e[0]; w->edge_r = e[1]; w->edge_t = e[2]; w->edge_b = e[3]; w->framed = true; }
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
    if (w->framed && w->outer_w) { if (state == NORMAL) set_outer(p, w, w->outer_w, w->outer_h); w->outer_w = 0; }
}

static void name_window(Port *p, Win *w, Msg *m) {
    size_t n;
    char *title = get_text(m, LONGEST_TITLE, &n);
    XStoreName(p->d, w->x, title);
    XChangeProperty(p->d, w->x, atoms[NET_NAME], atoms[UTF8], 8, 0, (uint8_t *)title, n);
    free(title);
}
static void take_letters(Port *p, Win *w) { w->ic = XCreateIC(p->im, "inputStyle", 0x0008L | 0x0400L, "clientWindow", w->x, "focusWindow", w->x, NULL); }
// Accents typed with dead keys. Not a server of input methods: waiting for one that hangs would hang the windows. It takes
// longer than all the rest of the start, so it waits for a quiet moment or the first key.
static void learn_letters(Port *p) {
    if (p->lettered) return;
    p->lettered = true;
    setlocale(LC_CTYPE, "");
    if (strcmp(setlocale(LC_CTYPE, NULL), "C") == 0) setlocale(LC_CTYPE, "C.UTF-8");
    XSetLocaleModifiers("@im=none");
    p->im = XOpenIM(p->d, NULL, NULL, NULL);
    if (p->im) for (Win *w = p->wins; w; w = w->next) { take_letters(p, w); if (w->ic && w->focused) XSetICFocus(w->ic); }
}
static void open_window(Port *p, Page *page, uint32_t id, Msg *m) {
    if (win_by(p, page, id)) return;
    if (page->windows == MOST_WINDOWS) {
        Msg *no = msg_for(OUT_FAILED, id);
        put_text(no, "Too many windows", 16);
        out_send(page, no);
        return;
    }
    int x = on_desk(get_i32(m)), y = on_desk(get_i32(m)), width = get_i32(m), height = get_i32(m), state = get_u8(m) & 3;
    Win *w = need(calloc(1, sizeof *w));
    w->page = page; w->id = id; w->w = size_of(width); w->h = size_of(height); w->x0 = w->y0 = 1 << 30;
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
    name_window(p, w, m);
    Atom first[2] = { atoms[state == FULLSCREEN ? NET_FULL : NET_MAX_V], atoms[NET_MAX_H] };
    if (state == MAXIMIZED || state == FULLSCREEN) XChangeProperty(p->d, w->x, atoms[NET_STATE], XA_ATOM, 32, 0, (uint8_t *)first, state == MAXIMIZED ? 2 : 1);
    if (p->im) take_letters(p, w);
    if (p->managed) tell_root(p, w, atoms[NET_ASK_FRAME], 0, 0, 0);
    if (!p->gc) p->gc = XCreateGC(p->d, w->x, 0, NULL);
    w->next = p->wins; p->wins = w; page->windows++;
    w->left = placed ? x : 0; w->top = placed ? y : 0;
    XMapRaised(p->d, w->x);
    if (!p->managed) { XSetInputFocus(p->d, w->x, 1, 0); if (state != NORMAL) set_state(p, w, state); }
    else if (state == MINIMIZED) XIconifyWindow(p->d, w->x, p->screen);
    say_place(p, w, OUT_OPENED);
}
static void stop_asking(Port *p) {
    if (!p->asking) return;
    kill(p->asking, SIGKILL);
    while (waitpid(p->asking, NULL, 0) < 0 && errno == EINTR) {}
    close(p->answer); msg_free(p->answered); p->answered = NULL; p->asking = 0; p->asked_by = NULL;
}
static void close_window(Port *p, Win *w) {
    if (p->asked_by == w) stop_asking(p);
    if (p->incoming_for == w) { msg_free(p->incoming); p->incoming = NULL; p->incoming_for = NULL; }
    for (Win **at = &p->wins; *at; at = &(*at)->next) if (*at == w) { *at = w->next; break; }
    w->page->windows--;
    drop_image(p, w);
    drop_share(w);
    if (w->ic) XDestroyIC(w->ic);
    XDestroyWindow(p->d, w->x);
    free(w);
}

// Names are those of CSS, which cursor themes have too; no other name goes any further. The numbers are of the shapes that every X server has.
static void set_cursor(Port *p, Win *w, const char *name) {
    static const struct { const char *name; unsigned shape; } known[] = { { "default", 68 }, { "none", 0 }, { "pointer", 60 }, { "text", 152 }, { "vertical-text", 152 }, { "wait", 150 },
        { "progress", 150 }, { "crosshair", 34 }, { "cell", 90 }, { "move", 52 }, { "all-scroll", 52 }, { "help", 92 }, { "context-menu", 68 }, { "alias", 68 }, { "copy", 68 }, { "no-drop", 0 },
        { "not-allowed", 0 }, { "grab", 60 }, { "grabbing", 52 }, { "ew-resize", 108 }, { "col-resize", 108 }, { "ns-resize", 116 }, { "row-resize", 116 }, { "n-resize", 138 }, { "s-resize", 16 },
        { "e-resize", 96 }, { "w-resize", 70 }, { "ne-resize", 136 }, { "nw-resize", 134 }, { "se-resize", 14 }, { "sw-resize", 12 }, { "nesw-resize", 136 }, { "nwse-resize", 134 },
        { "zoom-in", 68 }, { "zoom-out", 68 } };
    size_t i = 0;
    for (size_t k = 0; k < sizeof known / sizeof *known; k++) if (!strcmp(known[k].name, name)) i = k;
    if (!p->cursors[i] && i == 1) {
        XID nothing = XCreateBitmapFromData(p->d, p->own, "", 1, 1);
        XColor black = { 0 };
        p->cursors[i] = XCreatePixmapCursor(p->d, nothing, nothing, &black, &black, 0, 0);
    }
    if (!p->cursors[i] && XcursorLibraryLoadCursor) p->cursors[i] = XcursorLibraryLoadCursor(p->d, known[i].name);
    if (!p->cursors[i]) p->cursors[i] = XCreateFontCursor(p->d, known[i].shape);
    XDefineCursor(p->d, w->x, p->cursors[i]);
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
static void pasted(Win *w, const uint8_t *s, size_t n) { Msg *m = out_new(OUT_PASTED, w); put_text(m, (const char *)s, n > LONGEST_PASTE ? 0 : n); out_send(w->page, m); }
// A page gets what the desktop has copied once for each time that a person pastes in its window, never because it asks.
static void paste(Port *p, Win *w) {
    bool asked = w->pastes && now() - w->pastes < RECENTLY;
    w->pastes = 0;
    XID owner = asked ? XGetSelectionOwner(p->d, atoms[CLIPBOARD]) : 0;
    if (!owner) pasted(w, NULL, 0);
    else if (owner == p->own) pasted(w, (uint8_t *)p->copied, p->copied_len);
    else XConvertSelection(p->d, atoms[CLIPBOARD], atoms[UTF8], atoms[OURS], w->x, p->last);
}
// What scripts copy by themselves, or a test's clicks, stays within the browser.
static void copy(Port *p, Win *w, Msg *m) {
    if (!w->acted || now() - w->acted > RECENTLY) return;
    free(p->copied);
    p->copied = get_text(m, LONGEST, &p->copied_len);
    XSetSelectionOwner(p->d, atoms[CLIPBOARD], p->own, p->last);
}
static void on_selection(Port *p, Win *w, XSelection *s) {
    if (!s->property) { pasted(w, NULL, 0); return; }
    Atom is; uint8_t *data;
    unsigned long n = read_property(p, w->x, atoms[OURS], 0, 1, &is, &data);
    if (is == atoms[INCR]) { msg_free(p->incoming); p->incoming = msg_new(1 << 16); p->incoming_for = w; } // in parts, each as a new value of the property
    else pasted(w, data, n);
    if (data) XFree(data);
}
static void on_part(Port *p, Win *w) {
    Atom is; uint8_t *data;
    unsigned long n = read_property(p, w->x, atoms[OURS], 0, 1, &is, &data);
    if (n) put(p->incoming, data, n);
    else { pasted(w, p->incoming->data, p->incoming->len); msg_free(p->incoming); p->incoming = NULL; p->incoming_for = NULL; }
    if (data) XFree(data);
}

// Input.
static void say_pointer(Win *w, uint8_t kind, XInput *e, int32_t button, int32_t clicks, int32_t dx, int32_t dy) {
    if (kind == MOVE && w->page->owed > 1 << 16) return; // a page that is busy needs the last place, not each on the way
    Msg *m = out_new(OUT_POINTER, w);
    int32_t v[] = { e->x, e->y, button, clicks, (int32_t)e->state, dx, dy };
    put(m, &kind, 1); put(m, v, sizeof v);
    out_send(w->page, m);
}
static void on_button(Port *p, Win *w, XInput *e, bool down) {
    unsigned b = e->detail;
    if (b >= 4 && b <= 7) { // a wheel is a button for each direction
        int across = b >= 6, by = b % 2 ? 1 : -1;
        if (down) say_pointer(w, WHEEL, e, 0, 0, across ? by : 0, across ? 0 : by);
        return;
    }
    if (down) {
        w->acted = now();
        bool again = b == w->click_button && e->time - w->click_time < 500 && abs(e->x - w->click_x) < 5 && abs(e->y - w->click_y) < 5;
        w->clicks = again ? w->clicks + 1 : 1;
        w->click_button = b; w->click_time = e->time; w->click_x = e->x; w->click_y = e->y;
        if (!p->managed) XSetInputFocus(p->d, w->x, 1, e->time);
    }
    say_pointer(w, down ? DOWN : UP, e, b, w->clicks, 0, 0);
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
    if (down) w->acted = now();
    enum { CTRL = 4, KEY_V = 47 };
    if (down && e->state & CTRL && (sym == 'v' || sym == 'V' || code == KEY_V + 8)) w->pastes = w->acted;
    Msg *m = out_new(OUT_KEY, w);
    put(m, &kind, 1); put_u32(m, e->detail - 8); put_u32(m, sym); put_u32(m, e->state);
    put_text(m, text, down && n > 0 && n <= (int)sizeof text ? n : 0);
    out_send(w->page, m);
}

static void on_event(Port *p, XEvent *e) {
    if (p->shm_event && e->type == p->shm_event) { Win *w = win_of(p, e->any.window); if (w) { w->busy = false; show(p, w); } return; }
    if (e->type == MappingNotify) { XRefreshKeyboardMapping(&e->map); return; }
    if (e->type == SelectionRequest) { answer(p, &e->ask); return; }
    if (e->type == SelectionClear) { free(p->copied); p->copied = NULL; p->copied_len = 0; return; }
    Win *w = win_of(p, e->any.window);
    if (!w) return;
    switch (e->type) {
    case KeyPress: case KeyRelease: p->last = e->in.time; on_key(p, w, &e->in, e->type == KeyPress); break;
    case ButtonPress: case ButtonRelease: p->last = e->in.time; on_button(p, w, &e->in, e->type == ButtonPress); break;
    case MotionNotify: {
        XEvent next;
        while (XPending(p->d) && (XPeekEvent(p->d, &next), next.type == MotionNotify && next.any.window == w->x)) XNextEvent(p->d, e);
        say_pointer(w, MOVE, &e->in, 0, 0, 0, 0);
        break;
    }
    case EnterNotify: say_pointer(w, MOVE, &(XInput){ .x = e->cross.x, .y = e->cross.y, .state = e->cross.state }, 0, 0, 0, 0); break;
    case LeaveNotify: if (e->cross.mode == 0) say_pointer(w, LEAVE, &(XInput){ .state = e->cross.state }, 0, 0, 0, 0); break;
    case FocusIn: w->focused = true; if (w->ic) XSetICFocus(w->ic); if (e->focus.mode == 0 || e->focus.mode == 3) out_flag(w, OUT_FOCUS, 1); break;
    case FocusOut: w->focused = false; memset(p->held, 0, sizeof p->held); if (e->focus.mode == 0 || e->focus.mode == 3) out_flag(w, OUT_FOCUS, 0); break;
    case Expose: grow(w, e->expose.x, e->expose.y, e->expose.x + e->expose.w, e->expose.y + e->expose.h); break;
    case MapNotify: w->mapped = true; grow(w, 0, 0, 1 << 30, 1 << 30); out_flag(w, OUT_SEEN, 1); if (!p->managed) XSetInputFocus(p->d, w->x, 1, 0); break;
    case UnmapNotify: w->mapped = false; out_flag(w, OUT_SEEN, 0); break;
    case VisibilityNotify: if (w->mapped) out_flag(w, OUT_SEEN, e->sight.state != 2); break;
    case ConfigureNotify: {
        XEvent next;
        while (XPending(p->d) && (XPeekEvent(p->d, &next), next.type == ConfigureNotify && next.any.window == w->x)) XNextEvent(p->d, e);
        int x, y; XID child;
        XTranslateCoordinates(p->d, w->x, p->root, 0, 0, &x, &y, &child);
        bool changed = x != w->left || y != w->top || e->conf.w != w->w || e->conf.h != w->h;
        w->left = x; w->top = y; w->w = e->conf.w; w->h = e->conf.h;
        if (changed || w->asked) say_place(p, w, OUT_PLACED);
        w->asked = false;
        break;
    }
    case PropertyNotify:
        if (e->prop.atom == atoms[OURS] && e->prop.state == 0 && p->incoming_for == w) on_part(p, w);
        if (e->prop.atom == atoms[NET_FRAME] || e->prop.atom == atoms[NET_STATE]) { learn(p, w); say_place(p, w, OUT_PLACED); }
        break;
    case SelectionNotify: on_selection(p, w, &e->sel); break;
    case ClientMessage: if ((Atom)e->client.data.l[0] == atoms[WM_DELETE]) out_send(w->page, out_new(OUT_CLOSE, w)); break;
    }
}

static const char *open_display(Display **d) {
    const char *why = load();
    if (why) return why;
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
    Atom is; uint8_t *data;
    p->managed = read_property(p, p->root, atoms[NET_CHECK], XA_WINDOW, 0, &is, &data) == 1;
    if (data) XFree(data);
    p->own = XCreateSimpleWindow(p->d, p->root, 0, 0, 1, 1, 0, 0, 0); // never seen, it has what was copied
    return NULL;
}

// The desktop's own dialogs, by the program that its users have for scripts.
enum { ASK_FILE, ASK_FILES, ASK_FOLDER, ASK_COLOR };
enum { CHOSEN, CANCELLED, NO_PROGRAM, REFUSED };
extern char **environ;
static bool start_program(Port *p, char *const *args) {
    int out[2];
    if (pipe2(out, O_CLOEXEC)) return false;
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&files, out[1], 1);
    bool ok = !posix_spawnp(&p->asking, args[0], &files, NULL, args, environ);
    posix_spawn_file_actions_destroy(&files);
    close(out[1]);
    if (!ok) { close(out[0]); p->asking = 0; return false; }
    fcntl(out[0], F_SETFL, O_NONBLOCK);
    p->answer = out[0];
    return true;
}
static void say_answer(Win *w, uint8_t how, const char *s, size_t n) { Msg *m = out_new(OUT_ASKED, w); put(m, &how, 1); put_text(m, s, n); out_send(w->page, m); }
static bool only(const char *s, const char *allowed) { return !s[strspn(s, allowed)]; }
static void ask(Port *p, Win *w, Msg *m) {
    static const char letters[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    static char *const titles[] = { "Choose a file", "Choose files", "Choose a folder", "Choose a color" };
    int what = get_u8(m) & 3;
    char *title = titles[what], *names = get_text(m, 900, NULL), *now_is = get_text(m, 7, NULL);
    char allowed[80];
    snprintf(allowed, sizeof allowed, "%s*._+ -", letters);
    if (*names != '*' || !only(names, allowed)) *names = 0;
    if (strlen(now_is) != 7 || *now_is != '#' || !only(now_is + 1, "0123456789abcdefABCDEF")) { free(now_is); now_is = need(strdup("#000000")); }
    if (p->asking || !w->acted || now() - w->acted > RECENTLY) { say_answer(w, REFUSED, "", 0); goto done; }
    char window[32], filter[1024], shown[256];
    snprintf(window, sizeof window, "%lu", w->x);
    snprintf(filter, sizeof filter, "--file-filter=%s", names);
    snprintf(shown, sizeof shown, "--color=%s", now_is);
    char *zenity[12] = { "zenity", "--title", title }, *kdialog[12] = { "kdialog", "--title", title, "--attach", window };
    char **z = zenity + 3, **k = kdialog + 5;
    if (what == ASK_COLOR) { *z++ = "--color-selection"; *z++ = shown; *k++ = "--getcolor"; *k++ = "--default"; *k++ = now_is; }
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
    if (start_program(p, kde ? kdialog : zenity) || start_program(p, kde ? zenity : kdialog)) { p->asked_by = w; p->answered = msg_new(256); }
    else say_answer(w, NO_PROGRAM, "", 0);
done:
    free(names); free(now_is);
}
// Files for a page in the sandbox come from the browser's first process. That hears of a person's choice here, before the page does and
// never from it.
static void tell_browser(pid_t of, const char *text, size_t n) {
    char b[1 << 15];
    size_t at = 4;
    memcpy(b, &of, 4);
    for (const char *line = text, *end = text + n, *stop; line < end; line = stop + 1) {
        if (!(stop = memchr(line, '\n', end - line))) stop = end;
        size_t len = stop - line;
        if (*line != '/' || len > 4096) continue;
        if (at + len + 1 > sizeof b) { send(0, b, at, MSG_NOSIGNAL); at = 4; }
        memcpy(b + at, line, len);
        b[at + len] = '\n';
        at += len + 1;
    }
    if (at > 4) send(0, b, at, MSG_NOSIGNAL);
}
static void on_answer(Port *p) {
    uint8_t b[4096]; ssize_t n;
    while ((n = read(p->answer, b, sizeof b)) > 0) put(p->answered, b, n);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    int status = 0;
    while (waitpid(p->asking, &status, 0) < 0 && errno == EINTR) {}
    close(p->answer);
    bool chosen = WIFEXITED(status) && !WEXITSTATUS(status) && p->answered->len;
    if (chosen && p->asked_by->page->sandboxed) tell_browser(p->asked_by->page->sandboxed, (char *)p->answered->data, p->answered->len);
    say_answer(p->asked_by, chosen ? CHOSEN : CANCELLED, (char *)p->answered->data, p->answered->len);
    msg_free(p->answered); p->answered = NULL; p->asking = 0; p->asked_by = NULL;
}
static void on_message(Port *p, Page *from, Msg *m) {
    uint8_t op = get_u8(m);
    uint32_t id = get_i32(m);
    if (op == IN_OPEN) { open_window(p, from, id, m); return; }
    Win *w = win_by(p, from, id);
    if (!w) return;
    switch (op) {
    case IN_CLOSE: close_window(p, w); break;
    case IN_ASK: ask(p, w, m); break;
    case IN_PLACE: { int x = get_i32(m), y = get_i32(m), width = get_i32(m), height = get_i32(m); place(p, w, x, y, width, height, get_u8(m) & 3); break; }
    case IN_SIZE: { int width = get_i32(m), height = get_i32(m); w->outer_w = 0; set_size(p, w, width, height); break; }
    case IN_TITLE: name_window(p, w, m); break;
    case IN_CURSOR: { char *s = get_text(m, 32, NULL); set_cursor(p, w, s); free(s); break; }
    case IN_RAISE: XMapRaised(p->d, w->x); if (p->managed) tell_root(p, w, atoms[NET_ACTIVE], 1, p->last, 0); else XSetInputFocus(p->d, w->x, 1, 0); break;
    case IN_COPY: copy(p, w, m); break;
    case IN_PASTE: paste(p, w); break;
    case IN_SHARE: { int pw = get_i32(m), ph = get_i32(m); take_share(w, pw, ph); break; }
    case IN_CHANGED: { int x0 = get_i32(m), y0 = get_i32(m), x1 = get_i32(m), y1 = get_i32(m); grow(w, x0, y0, x1, y1); break; }
    }
}

// Pages.
static void on_door(Port *p) {
    static Stream s;
    int fd = -1;
    receive(&s, 0, &fd);
    bool sandboxed = s.len > s.at && s.data[s.at] == 's'; // nothing else is said there
    s.at = s.len;
    if (fd < 0) return;
    int domain = 0, type = 0, count = 0;
    socklen_t n = sizeof(int);
    getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &domain, &n);
    getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &n);
    for (Page *g = p->pages; g; g = g->next) count++;
    if (domain != AF_UNIX || type != SOCK_STREAM || count == MOST_PAGES) { close(fd); return; }
    Page *g = need(calloc(1, sizeof *g));
    g->fd = fd; g->passed = -1; g->next = p->pages; p->pages = g;
    // The kernel says whose it is, so that no page gets what was chosen in another.
    struct ucred who = { 0 };
    n = sizeof who;
    if (sandboxed && !getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &who, &n)) g->sandboxed = who.pid;
}
static void on_page(Port *p, Page *g) {
    bool bad = false;
    int got = receive(&g->in, g->fd, &g->passed);
    for (Msg *m; !g->gone && (m = next_message(&g->in, LONGEST, &bad)); msg_free(m)) on_message(p, g, m);
    if (got < 0 || bad) g->gone = true;
}
static void drop_pages(Port *p) {
    for (Page **at = &p->pages, *g; (g = *at);) {
        if (!g->gone) { at = &g->next; continue; }
        *at = g->next;
        for (Win *w = p->wins, *next; w; w = next) { next = w->next; if (w->page == g) close_window(p, w); }
        close(g->fd);
        if (g->passed >= 0) close(g->passed);
        empty(&g->out); free(g->in.data); free(g);
    }
}

// Lives as long as the browser, whose first process gets the scale of the desktop, and why there can be no windows if so.
int32_t fww_serve(void) {
    static Port p;
    prctl(PR_SET_NAME, "browser-windows");
    // Of the browser this has only the door.
    if (syscall(SYS_close_range, 3, ~0u, 0)) for (int fd = 3; fd < 1024; fd++) close(fd);
    int browser = syscall(SYS_pidfd_open, getppid(), 0);
    const char *why = connect_to(&p);
    struct { int32_t scale; char why[200]; } answer = { p.d ? scale_of(p.d) : 1000, "" };
    if (why) snprintf(answer.why, sizeof answer.why, "%s", why);
    if (send(0, &answer, 4 + strlen(answer.why), MSG_NOSIGNAL) < 0 || why) return 1;
    setsockopt(0, SOL_SOCKET, SO_SNDTIMEO, &(struct timeval){ .tv_sec = 2 }, sizeof(struct timeval));
    for (int door = 0;;) {
        while (XPending(p.d)) {
            XEvent e;
            XNextEvent(p.d, &e);
            if (e.type == KeyPress) learn_letters(&p);
            if (!XFilterEvent(&e, 0)) on_event(&p, &e);
        }
        for (Win *w = p.wins; w; w = w->next) show(&p, w);
        drop_pages(&p);
        XFlush(p.d);
        if (XPending(p.d)) continue; // came while drawing
        struct pollfd on[4 + MOST_PAGES] = { { door, POLLIN, 0 }, { browser, POLLIN, 0 }, { XConnectionNumber(p.d), POLLIN, 0 }, { p.asking ? p.answer : -1, POLLIN, 0 } };
        Page *of[MOST_PAGES];
        int n = 0;
        for (Page *g = p.pages; g; g = g->next, n++) { of[n] = g; on[4 + n] = (struct pollfd){ g->fd, g->out.first ? POLLIN | POLLOUT : POLLIN, 0 }; }
        int ready = poll(on, 4 + n, p.lettered || !p.wins ? -1 : 500);
        if (!ready) learn_letters(&p);
        if (ready <= 0) continue;
        if (on[1].revents) break;
        if (p.asking && on[3].revents) on_answer(&p);
        for (int i = 0; i < n; i++) {
            if (on[4 + i].revents & POLLOUT) { if (!send_queued(&of[i]->out, of[i]->fd)) of[i]->gone = true; if (!of[i]->out.first) of[i]->owed = 0; }
            if (on[4 + i].revents & ~POLLOUT) on_page(&p, of[i]);
        }
        if (on[0].revents & POLLIN) on_door(&p);
        // Every page has the door and could shut it, so its end only says something where the kernel can't tell of the browser's.
        if (on[0].revents & ~POLLIN) { if (browser < 0) break; door = -1; }
    }
    stop_asking(&p);
    return 0;
}
