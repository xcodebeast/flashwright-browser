// The process with the windows against pages that keep to the rules, and against one that doesn't. tests/window/run.sh starts it.
#include "../../pkg/window/c/desk.h"
#include "../../pkg/window/c/x11.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>

int64_t fww_start(uint8_t *, size_t); int32_t fww_scale(void); int32_t fww_serve(void);
uint64_t fww_open(void); int32_t fww_descriptor(uint64_t); void fww_send(uint64_t, const uint8_t *, size_t); int64_t fww_next(uint64_t); void fww_take(uint64_t, uint8_t *, size_t); void fww_close(uint64_t);
void fww_picture(uint64_t, uint32_t, uint32_t, uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, const uint8_t *, size_t);

int32_t fwb_sandbox(const char *, size_t); int64_t fwb_windows_told(uint8_t *, size_t);

static int failed;
#define CHECK(what, ok) do { bool held = ok; printf("%s %s\n", held ? "ok  " : "FAIL", what); if (!held) failed++; } while (0)
static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static void *x11, *xtest;
#define X(type, name, ...) ((type (*)())dlsym(x11, #name))(__VA_ARGS__)
static Display *d;
static void press(int code, int down) { ((int (*)())dlsym(xtest, "XTestFakeKeyEvent"))(d, code + 8, down, 0L); X(int, XFlush, d); }
static void paste_keys(void) { press(29, 1); press(47, 1); press(47, 0); press(29, 0); }
static uint32_t pixel(int x, int y) {
    XImage *i = X(XImage *, XGetImage, d, X(XID, XDefaultRootWindow, d), x, y, 1, 1, ~0UL, 2);
    return *(uint32_t *)i->data & 0xffffff;
}

static void say(uint64_t p, Msg *m) { fww_send(p, m->data, m->len); msg_free(m); }
static void open_at(uint64_t p, uint32_t id, int x, int y, int w, int h) {
    Msg *m = msg_for(IN_OPEN, id);
    int32_t v[] = { x, y, w, h };
    put(m, v, sizeof v); put(m, "", 1); put_text(m, "A page", 6);
    say(p, m);
}
// The next message of a kind, NULL when none comes in time.
static Msg *await(uint64_t p, uint8_t op, int most) {
    for (double end = ms() + most; ms() < end;) {
        int64_t n = fww_next(p);
        if (n < 0) { poll(&(struct pollfd){ fww_descriptor(p), POLLIN, 0 }, 1, 20); continue; }
        Msg *m = msg_new(n); m->len = n;
        fww_take(p, m->data, n);
        if (get_u8(m) == op) { get_i32(m); return m; }
        msg_free(m);
    }
    return NULL;
}
static int pasted(uint64_t p, uint32_t id) { say(p, msg_for(IN_PASTE, id)); Msg *m = await(p, OUT_PASTED, 2000); int n = m ? get_i32(m) : -1; msg_free(m); return n; }

static int bad_page(void) {
    int two[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, two);
    struct iovec part = { "", 1 };
    union { struct cmsghdr c; char space[CMSG_SPACE(sizeof(int))]; } with = { .c = { CMSG_LEN(sizeof(int)), SOL_SOCKET, SCM_RIGHTS } };
    memcpy(CMSG_DATA(&with.c), &two[1], sizeof(int));
    sendmsg(DOOR, &(struct msghdr){ .msg_iov = &part, .msg_iovlen = 1, .msg_control = &with, .msg_controllen = sizeof with.space }, 0);
    close(two[1]);
    return two[0];
}
static void raw(int fd, Msg *m) { Queue q = { 0 }; push(&q, m); send_queued(&q, fd); empty(&q); }
static bool cut_off(int fd) { char b[4096]; struct pollfd on = { fd, POLLIN, 0 }; while (poll(&on, 1, 1000) == 1) if (recv(fd, b, sizeof b, 0) <= 0) return true; return false; }
static Msg *share(uint32_t id, int w, int h, size_t bytes, int seals) {
    int fd = memfd_create("bad", MFD_ALLOW_SEALING);
    if (ftruncate(fd, bytes) || (seals && fcntl(fd, F_ADD_SEALS, seals))) exit(3);
    Msg *m = msg_for(IN_SHARE, id);
    put_u32(m, w); put_u32(m, h); m->fd = fd;
    return m;
}
static Msg *changed(uint32_t id, int x0, int y0, int x1, int y1) { Msg *m = msg_for(IN_CHANGED, id); int32_t v[] = { x0, y0, x1, y1 }; put(m, v, sizeof v); return m; }
static void fill(uint8_t *px, int n, uint8_t r, uint8_t g, uint8_t b) { for (int i = 0; i < n; i++) { px[i * 4] = r; px[i * 4 + 1] = g; px[i * 4 + 2] = b; px[i * 4 + 3] = 255; } }
static bool becomes(int x, int y, uint32_t color) { for (double end = ms() + 1500; ms() < end; usleep(5000)) if (pixel(x, y) == color) return true; return false; }
static int processes(void) { FILE *f = popen("ps -eo comm,stat | grep -c '^browser-windows *[^Z ]*$'", "r"); int n = 0; if (fscanf(f, "%d", &n) != 1) n = -1; pclose(f); return n; }

// A page in the page sandbox: what it couldn't do, or 0.
static int sandboxed_page(void) {
    enum { W = 200, H = 100 };
    static uint8_t px[W * H * 4];
    if (fwb_sandbox("W", 2)) return 1;
    int type = 0, two[2];
    socklen_t n = sizeof type;
    if (getsockopt(DOOR, SOL_SOCKET, SO_TYPE, &type, &n) || type != SOCK_STREAM || !socketpair(AF_UNIX, SOCK_STREAM, 0, two)) return 2;
    uint64_t p = fww_open();
    open_at(p, 1, 600, 400, W, H);
    fill(px, W * H, 0x44, 0x55, 0x66);
    fww_picture(p, 1, W, H, 0, 0, W, H, 0, 0, 0, px, sizeof px);
    if (!await(p, OUT_OPENED, 3000)) return 3;
    say(p, msg_for(IN_RAISE, 1));
    if (!await(p, OUT_KEY, 3000)) return 4;
    Msg *m = msg_for(IN_ASK, 1);
    put(m, "", 1); put_text(m, "", 0); put_text(m, "", 0);
    say(p, m);
    m = await(p, OUT_ASKED, 3000);
    if (!m || get_u8(m) || get_i32(m) != 14 || memcmp(m->data + m->at, "/etc/hostname\n", 14)) return 5;
    fww_close(p);
    p = fww_open();
    open_at(p, 1, 0, 0, W, H);
    return await(p, OUT_FAILED, 1000) ? 0 : 6; // its connection was the only one
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "__window")) return fww_serve();
    setvbuf(stdout, NULL, _IOLBF, 0);
    uint8_t why[256] = { 0 };
    double before = ms();
    if (fww_start(why, sizeof why - 1)) { printf("no windows: %s\n", why); return 1; }
    printf("     the process answers after %.1f ms\n", ms() - before);
    x11 = dlopen("libX11.so.6", RTLD_NOW); xtest = dlopen("libXtst.so.6", RTLD_NOW);
    d = X(Display *, XOpenDisplay, NULL);

    enum { W = 400, H = 300 };
    static uint8_t px[W * H * 4];
    uint64_t good = fww_open();
    before = ms();
    open_at(good, 1, 0, 0, W, H);
    fill(px, W * H, 0x11, 0x22, 0x33);
    fww_picture(good, 1, W, H, 0, 0, W, H, 0, 0, 0, px, sizeof px);
    CHECK("a window opens", await(good, OUT_OPENED, 3000));
    CHECK("its picture shows", becomes(200, 150, 0x112233));
    printf("     after %.1f ms\n", ms() - before);
    fill(px, 100, 0xff, 0, 0);
    fww_picture(good, 1, W, H, 20, 30, 10, 10, 0, 0, 1, px, 400);
    CHECK("a part that isn't finished waits", (usleep(100000), pixel(25, 35)) == 0x112233);
    fww_picture(good, 1, W, H, 120, 30, 10, 10, 100, 0, 0, NULL, 0);
    CHECK("a part, and what moved from it", becomes(25, 35, 0xff0000) && becomes(125, 35, 0xff0000) && pixel(75, 35) == 0x112233);

    int bad = bad_page();
    raw(bad, msg_for(IN_CLOSE, 1));
    raw(bad, changed(1, 0, 0, 99999, 99999));
    CHECK("another page's window can't be closed", !await(good, OUT_CLOSE, 300));
    Msg *m = msg_for(IN_OPEN, 1);
    int32_t v[] = { -2000000000, 2000000000, -5, 2000000000 };
    put(m, v, sizeof v); put(m, "\xff", 1); put_u32(m, 0xffffffff); put(m, "title", 5);
    raw(bad, m);
    raw(bad, share(1, 400, 300, 5000, F_SEAL_SHRINK));       // shorter than it says
    raw(bad, changed(1, 0, 0, 400, 300));
    raw(bad, share(1, 400, 300, share_size(400, 300), 0));   // can get shorter
    raw(bad, changed(1, 0, 0, 400, 300));
    raw(bad, share(1, 1 << 30, 1 << 30, 5000, F_SEAL_SHRINK));
    raw(bad, share(1, 16, 16, share_size(16, 16), F_SEAL_SHRINK));
    raw(bad, changed(1, -70000, -5, 1 << 30, 1 << 30));
    m = msg_for(IN_CURSOR, 1); put_text(m, "../../../../../etc/passwd", 25); raw(bad, m);
    for (int i = 0; i < 300; i++) { m = msg_for(IN_CURSOR, 1); put_text(m, i % 2 ? "none" : "text", 4); raw(bad, m); }
    m = msg_for(IN_COPY, 1); put_text(m, "stolen", 6); raw(bad, m);
    m = msg_for(IN_ASK, 1); put(m, "\7", 1); put_text(m, "--exec", 6); put_text(m, "$(id)", 5); raw(bad, m);
    raw(bad, msg_for(200, 1));
    if (send(DOOR, "", 0, 0) || send(DOOR, "no page", 7, 0) < 0) return 3;
    fill(px, 100, 0, 0xff, 0);
    fww_picture(good, 1, W, H, 20, 30, 10, 10, 0, 0, 0, px, 400);
    CHECK("the process and the other page go on", becomes(25, 35, 0xff00) && processes() == 1);
    CHECK("nobody pressed anything: nothing is copied", !X(XID, XGetSelectionOwner, d, X(Atom, XInternAtom, d, "CLIPBOARD", 0)));
    uint32_t huge = 1 << 30;
    CHECK("a message of a gigabyte ends the connection", send(bad, &huge, 4, 0) == 4 && cut_off(bad));
    CHECK("the other page's stays", !await(good, OUT_CLOSE, 300));

    say(good, msg_for(IN_RAISE, 1));
    usleep(200000);
    press(30, 1); press(30, 0);
    CHECK("a key", await(good, OUT_KEY, 2000));
    m = msg_for(IN_COPY, 1); put_text(m, "copied", 6); say(good, m);
    CHECK("no clipboard for a page that asks", pasted(good, 1) == 0);
    paste_keys();
    await(good, OUT_KEY, 2000); usleep(100000);
    CHECK("the clipboard when a person pastes", pasted(good, 1) == 6);
    CHECK("only once", pasted(good, 1) == 0);

    pid_t page = fork();
    if (!page) _exit(sandboxed_page());
    CHECK("the window of a page in the sandbox", becomes(700, 450, 0x445566));
    usleep(200000);
    press(30, 1); press(30, 0);
    int code = -1;
    waitpid(page, &code, 0);
    printf("     it ended with %d\n", code >> 8);
    CHECK("it has one connection and no other", !code);
    struct { pid_t of; char text[60]; } told = { 0 };
    CHECK("the browser hears which file a person chose, and for which page", fwb_windows_told((uint8_t *)&told, sizeof told) == 18 && told.of == page && !memcmp(told.text, "/etc/hostname\n", 14));

    static uint8_t large[1280 * 720 * 4];
    int slow = bad_page();
    for (int i = 0; i < 200000; i++) { m = msg_for(IN_PASTE, 1); Queue q = { 0 }; push(&q, m); if (!send_queued(&q, slow)) break; empty(&q); } // reads no answers
    open_at(good, 2, 0, 0, 1280, 720);
    await(good, OUT_OPENED, 2000);
    double spent = 0;
    for (int i = 0; i < 60; i++) { fill(large, 1280 * 720, i, i, i); double a = ms(); fww_picture(good, 2, 1280, 720, 0, 0, 1280, 720, 0, 0, 0, large, sizeof large); spent += ms() - a; usleep(8000); }
    CHECK("60 pictures", becomes(1000, 600, 0x3b3b3b));
    printf("     %.2f ms of the page for each of 1280x720\n", spent / 60);

    shutdown(DOOR, SHUT_RDWR);
    usleep(100000);
    CHECK("one process, also after a page shut the door", processes() == 1);
    if (system("kill -9 $(ps -eo pid,comm | awk '$2==\"browser-windows\"{print $1}')")) {}
    Msg *a = await(good, OUT_CLOSE, 2000), *b = await(good, OUT_CLOSE, 2000);
    CHECK("without the process every window counts as closed", a && b);
    open_at(good, 3, 0, 0, 10, 10);
    CHECK("and none opens", await(good, OUT_FAILED, 2000));
    CHECK("and nothing more wakes the page", fww_next(good) < 0 && !poll(&(struct pollfd){ fww_descriptor(good), POLLIN, 0 }, 1, 100));
    fww_close(good);
    printf(failed ? "%d failed\n" : "all passed\n", failed);
    return failed != 0;
}
