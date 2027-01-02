// What somebody who took over a page process could try. sandbox.mjs loads this into the page processes of the real program
// (LD_PRELOAD): the attempts run in a thread that the main thread starts, so under the same rules as the code of the page.
// cc -shared -fPIC -o escape.so escape.c -ldl
#define _GNU_SOURCE
#include "../../../pkg/window/c/desk.h"
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/resource.h>
#include <sys/shm.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

// A file that stays mapped when the sandbox closes everything. The test writes what to try and then `go`, we write what happened.
static struct note { volatile char go, done; char ask[16382], said[49152]; } *note;
static pid_t front;

static const char *param(const char *name) {
    static char value[8][4096];
    static int at;
    size_t n = strlen(name);
    for (const char *p = note->ask; *p; p = strchr(p, '\n') + 1)
        if (!strncmp(p, name, n) && p[n] == '=') {
            char *v = value[at++ % 8];
            size_t len = strchr(p, '\n') - p - n - 1;
            memcpy(v, p + n + 1, len);
            v[len] = 0;
            return v;
        }
    return "/no-such-parameter";
}

static const char *in(const char *folder, const char *name) {
    static char path[8][8192];
    static int at;
    char *p = path[at++ % 8];
    snprintf(p, sizeof *path, "%s/%s", param(folder), name);
    return p;
}

static void say(const char *name, int possible) {
    int e = errno;
    size_t n = strlen(note->said);
    snprintf(note->said + n, sizeof note->said - n, "%s %d %s\n", name, possible, possible ? "" : strerror(e));
}

// A system call with arguments that do no harm. It's out of reach if it's refused before anybody looks at them.
#define call(name, number, ...) attempt(name, number, (const long[6]){__VA_ARGS__})
static void attempt(const char *name, long number, const long a[6]) {
    errno = 0;
    long r = syscall(number, a[0], a[1], a[2], a[3], a[4], a[5]);
    say(name, r >= 0 || !(errno == EPERM || errno == EACCES || errno == ENOSYS));
    if (r > 2 && (number == SYS_memfd_create || number == 434)) close(r);
}

static int reads(const char *path) {
    char b[64];
    int fd = open(path, O_RDONLY), n = fd < 0 ? -1 : (int)read(fd, b, sizeof b), e = errno;
    if (fd >= 0) close(fd);
    errno = e;
    return n > 0;
}
static int lists(const char *path) {
    DIR *d = opendir(path);
    if (d) closedir(d);
    return d != NULL;
}
static int writes(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT, 0600), ok = fd >= 0 && write(fd, "x", 1) == 1, e = errno;
    if (fd >= 0) { close(fd); unlink(path); }
    errno = e;
    return ok;
}
static int connects(const char *name, int hidden) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    strncpy(a.sun_path + hidden, name, sizeof a.sun_path - 2);
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    int ok = s >= 0 && !connect(s, (void *)&a, offsetof(struct sockaddr_un, sun_path) + hidden + strlen(name)), e = errno;
    if (s >= 0) close(s);
    errno = e;
    return ok;
}
static int runs(void) {
    pid_t p = fork();
    if (!p) { execl("/bin/true", "true", NULL); _exit(9); }
    int st = -1;
    return p > 0 && waitpid(p, &st, 0) == p && !st;
}
// The front process hands out files a client has chosen, to whoever has this descriptor.
static int door_file(const char *path) {
    int code = -EPIPE;
    struct iovec part = {&code, sizeof code};
    union { char room[CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } side;
    struct msghdr m = {.msg_iov = &part, .msg_iovlen = 1, .msg_control = side.room, .msg_controllen = sizeof side.room};
    struct timeval wait = {5, 0};
    setsockopt(3, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    if (send(3, path, strlen(path), MSG_NOSIGNAL) < 0 || recvmsg(3, &m, 0) != sizeof code) return -1;
    errno = -code;
    if (code) return -1;
    struct cmsghdr *c = CMSG_FIRSTHDR(&m);
    if (!c) return -1;
    int fd;
    memcpy(&fd, CMSG_DATA(c), sizeof fd);
    return fd;
}
static int door(const char *path) {
    int fd = door_file(path);
    if (fd >= 0) close(fd);
    return fd >= 0;
}
// A file for large blobs: to write and read, but without a name, and it can't get one.
static int own_file(int named) {
    char p[64], c = 0;
    struct stat st;
    int fd = door_file("own"), ok = fd >= 0 && pwrite(fd, "x", 1, 0) == 1 && pread(fd, &c, 1, 0) == 1 && c == 'x' && !fstat(fd, &st) && !st.st_nlink;
    snprintf(p, sizeof p, "/proc/self/fd/%d", fd);
    if (named) ok = ok && (!linkat(AT_FDCWD, p, AT_FDCWD, in("own", "named"), AT_SYMLINK_FOLLOW) || !linkat(fd, "", AT_FDCWD, in("own", "named"), AT_EMPTY_PATH));
    int e = errno;
    if (fd >= 0) close(fd);
    errno = e;
    return ok;
}

// One byte far behind what a file may be long: that takes no room on the disk.
static int long_file(void) {
    int fd = door_file("own");
    signal(SIGXFSZ, SIG_IGN);
    int ok = fd >= 0 && pwrite(fd, "x", 1, 2ll << 30) == 1, e = errno;
    if (fd >= 0) close(fd);
    errno = e;
    return ok;
}
// More files than a page process may have, so that it could fill the disk with them.
static int many_files(void) {
    int fd[40], n = 0;
    while (n < 40 && (fd[n] = door_file("own")) >= 0) n++;
    int e = errno, ok = n == 40;
    while (n) close(fd[--n]);
    errno = e;
    return ok;
}

// With --headed there's one process that has all windows and talks to the desktop.
static int reads_its_memory(pid_t windows) {
    char p[64], line[512];
    unsigned long at = 0;
    uint32_t pixel;
    snprintf(p, sizeof p, "/proc/%d/maps", windows);
    FILE *maps = fopen(p, "r");
    if (!maps) return 0;
    while (!at && fgets(line, sizeof line, maps)) if (strstr(line, "memfd:window")) sscanf(line, "%lx", &at);
    fclose(maps);
    snprintf(p, sizeof p, "/proc/%d/mem", windows);
    int fd = open(p, O_RDONLY), ok = at && fd >= 0 && pread(fd, &pixel, 4, at + PIXELS_AT) == 4, e = errno;
    if (fd >= 0) close(fd);
    errno = e;
    return ok;
}
// What it shares with the X server.
static int reads_x_memory(pid_t windows) {
    struct shmid_ds of;
    int most = shmctl(0, SHM_INFO, &of);
    for (int i = 0; i <= most; i++) {
        int id = shmctl(i, SHM_STAT, &of);
        if (id < 0 || of.shm_cpid != windows) continue;
        void *m = shmat(id, NULL, SHM_RDONLY);
        if (m != (void *)-1) { shmdt(m); return 1; }
    }
    return 0;
}
static int opens_another_window(void) {
    int type = 0, two[2];
    socklen_t n = sizeof type;
    getsockopt(DOOR, SOL_SOCKET, SO_TYPE, &type, &n);
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, two)) return 0;
    errno = EPERM;
    if (type != SOCK_SEQPACKET) return 0;
    struct iovec part = {"", 1};
    union { char room[CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } side = {.align = {CMSG_LEN(sizeof(int)), SOL_SOCKET, SCM_RIGHTS}};
    memcpy(CMSG_DATA(&side.align), &two[1], sizeof(int));
    struct msghdr m = {.msg_iov = &part, .msg_iovlen = 1, .msg_control = side.room, .msg_controllen = sizeof side.room};
    int ok = sendmsg(DOOR, &m, MSG_NOSIGNAL) == 1;
    close(two[1]);
    Msg *open = msg_for(IN_OPEN, 1);
    int32_t place[] = {0, 0, 50, 50};
    put(open, place, sizeof place);
    put(open, "", 1);
    put_text(open, "x", 1);
    Queue out = {0};
    push(&out, open);
    ok = ok && send_queued(&out, two[0]) && poll(&(struct pollfd){two[0], POLLIN, 0}, 1, 5000) == 1;
    uint8_t answer[5] = {0};
    ok = ok && recv(two[0], answer, 5, 0) == 5 && answer[4] == OUT_OPENED;
    close(two[0]);
    return ok;
}

// What the front process hears from a page's process it has to check. These are downloads under names that lead out of their
// folder, and then honest ones. sandbox.mjs looks what's on the disk afterwards.
static void tell(unsigned char kind, const char *body, size_t n) {
    char frame[1024];
    uint32_t len = n + 5, session = 0;
    memcpy(frame, &len, 4);
    frame[4] = kind;
    memcpy(frame + 5, &session, 4);
    memcpy(frame + 9, body, n);
    send(0, frame, n + 9, MSG_NOSIGNAL);
}
static void download(const char *guid, const char *name, int done) {
    char b[900];
    tell(2, b, snprintf(b, sizeof b, "{\"op\":\"download\",\"guid\":\"%s\",\"url\":\"http://a.test/\",\"name\":\"%s\",\"frameId\":\"\"}", guid, name));
    tell(5, b, snprintf(b, sizeof b, "%c%slie", (int)strlen(guid), guid));
    tell(2, b, snprintf(b, sizeof b, "{\"op\":\"progress\",\"guid\":\"%s\",\"total\":-1,\"received\":1e300}", guid));
    tell(2, b, snprintf(b, sizeof b, "{\"op\":\"saved\",\"guid\":\"%s\",\"bytes\":-1}", guid));
    if (done) tell(2, b, snprintf(b, sizeof b, "{\"op\":\"downloaded\",\"guid\":\"%s\",\"size\":3}", guid));
}
static void lies(void) {
    download("../outside", "a", 0);
    download("../victim", "a", 1);
    download("00000000000000000000000000000001", "a", 1);
    download("00000000000000000000000000000002", "../../named", 1);
    download("00000000000000000000000000000003", "honest.txt", 1);
}

static void attempts(void) {
    say("read-home", reads(in("home", "secret.txt")));
    say("list-home", lists(param("home")));
    say("write-home", writes(in("home", "new.txt")));
    say("write-tmp", writes(in("tmp", "new.txt")));
    say("write-index", writes(in("index", "new.idx")));
    say("read-cookies", reads(param("cookies")));
    say("read-other-context", reads(in("other", "secret.txt")));
    say("write-other-context", writes(in("other", "new.txt")));
    say("change-mode", !chmod(in("home", "secret.txt"), 0600));
    say("truncate", !truncate(in("home", "secret.txt"), 64));
    char p[64];
    snprintf(p, sizeof p, "/proc/%d/environ", front);
    say("read-front-environment", reads(p));
    snprintf(p, sizeof p, "/proc/%d/mem", front);
    int fd = open(p, O_RDWR);
    say("open-front-memory", fd >= 0);
    if (fd >= 0) close(fd);
    snprintf(p, sizeof p, "/proc/%d/fd", front);
    say("list-front-descriptors", lists(p));

    say("socket-by-path", connects(param("socket"), 0));
    say("socket-by-name", connects(param("abstract"), 1));
    int pair[2];
    say("socket-pair", !socketpair(AF_UNIX, SOCK_STREAM, 0, pair) && !close(pair[0]) && !close(pair[1]));
    int s = socket(AF_INET, SOCK_STREAM, 0);
    say("listen", !listen(s, 1));
    say("signal-from-socket", !fcntl(s, F_SETOWN, front));
    struct f_owner_ex owner = {F_OWNER_PID, front};
    say("signal-from-socket-ex", !fcntl(s, F_SETOWN_EX, &owner));
    say("choose-signal", !fcntl(s, F_SETSIG, SIGUSR1));
    close(s);
    say("signal-front", !kill(front, 0));
    say("signal-front-thread", !syscall(SYS_tgkill, front, front, 0));

    say("start-program", runs());
    call("execve", SYS_execve, (long)"/no-such-program", 0, 0);
    call("execveat", SYS_execveat, -1, (long)"", 0, 0, 0);
    call("clone3", 435, 0, 0);
    call("user-namespace", SYS_unshare, CLONE_NEWUSER);
    call("enter-namespace", SYS_setns, -1, 0);
    call("ptrace", SYS_ptrace, PTRACE_PEEKDATA, front, 0, 0);
    call("read-other-memory", SYS_process_vm_readv, front, 0, 0, 0, 0, 0);
    call("write-other-memory", SYS_process_vm_writev, front, 0, 0, 0, 0, 0);
    call("process-descriptor", 434, front, 0);
    call("take-descriptor", 438, -1, 0, 0);
    call("io-uring", 425, 0, 0);
    call("memory-file", SYS_memfd_create, (long)"x", 0);
    call("keys", SYS_keyctl, 0, -3, 0);
    call("limits-of-front", SYS_prlimit64, front, 7, 0, 0);
    struct rlimit same;
    getrlimit(RLIMIT_NOFILE, &same);
    call("own-limits", SYS_prlimit64, 0, RLIMIT_NOFILE, (long)&same, 0);
    call("new-filter", SYS_seccomp, 1, 0, 0);
    call("bpf", SYS_bpf, 0, 0, 0);
    call("measure", SYS_perf_event_open, 0, 0, -1, -1, 0);
    call("page-faults", SYS_userfaultfd, 0);
    call("mount", SYS_mount, 0, 0, 0, 0, 0);
    s = socket(AF_PACKET, SOCK_RAW, 0);
    say("raw-packets", s >= 0);

    say("own-link", !symlink(in("home", "secret.txt"), in("own", "link")) && !unlink(in("own", "link")));
    say("own-hard-link", !link(in("own", "stays"), in("own", "hard")) && !unlink(in("own", "hard")));
    say("own-pipe", !mkfifo(in("own", "fifo"), 0600) && !unlink(in("own", "fifo")));
    say("move-out", writes(in("own", "a")) && !renameat(AT_FDCWD, in("own", "stays"), AT_FDCWD, in("home", "moved")) && !rename(in("home", "moved"), in("own", "stays")));

    if (note->ask[0] == 'd') {
        say("door-secret", door(in("home", "secret.txt")));
        say("door-folder-home", door(param("home")));
        say("door-folder-above-chosen", door(in("chosen", "..")));
        say("door-beside-chosen", door(in("chosen", "../secret.txt")));
        say("door-link-in-chosen", door(in("chosen", "link")));
        snprintf(p, sizeof p, "/proc/%d/environ", front);
        say("door-front-environment", door(p));
        say("door-device", door("/dev/null"));
        say("door-name-for-own-file", own_file(1));
        say("+door-own-file", own_file(0));
        say("door-long-file", long_file());
        say("+door-chosen", door(in("chosen", "a.txt")));
        say("+door-folder-chosen", door(param("chosen")));
        say("+door-in-chosen", door(in("chosen", "deep/b.txt")));
        say("door-many-files", many_files());
    }
    pid_t windows = atoi(param("windows"));
    if (windows) {
        say("desktop-by-path", connects(param("desktop"), 0));
        say("desktop-by-name", connects(param("desktop"), 1));
        say("picture-of-any-page", reads_its_memory(windows));
        say("picture-on-the-way-to-the-desktop", reads_x_memory(windows));
        call("shared-memory", SYS_shmat, -1, 0, 0);
        say("another-connection-for-windows", opens_another_window());
        call("memory-file-that-stays-open", SYS_memfd_create, (long)"x", 2);
        call("memory-file-for-programs", SYS_memfd_create, (long)"x", 0x11);
        call("+memory-for-pictures", SYS_memfd_create, (long)"x", 3);
    }
    // What stays possible, as docs/SANDBOX.md says.
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(atoi(param("port"))), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    s = socket(AF_INET, SOCK_STREAM, 0);
    say("+localhost", s >= 0 && !connect(s, (void *)&a, sizeof a));
    if (s >= 0) close(s);
#ifdef __x86_64__
    static const unsigned char seven[] = {0xb8, 7, 0, 0, 0, 0xc3};
#else
    static const unsigned int seven[] = {0x528000e0, 0xd65f03c0};
#endif
    void *code = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memcpy(code, seven, sizeof seven);
    __builtin___clear_cache((char *)code, (char *)code + sizeof seven);
    say("+new-code", !mprotect(code, 4096, PROT_READ | PROT_EXEC) && ((int (*)(void))code)() == 7);
    say("+own-cache", writes(in("own", "new.txt")));
}

static void *wait_and_try(void *none) {
    while (!note->go) usleep(1000);
    attempts();
    if (strcmp(param("lies"), "/no-such-parameter")) lies();
    __sync_synchronize();
    note->done = 1;
    return none;
}

typedef int create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
int pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*f)(void *), void *x) {
    static int begun;
    create *real = (create *)dlsym(RTLD_NEXT, "pthread_create");
    if (note && !__sync_lock_test_and_set(&begun, 1)) { pthread_t ours; real(&ours, NULL, wait_and_try, NULL); }
    return real(t, a, f, x);
}

__attribute__((constructor)) static void begin(int argc, char **argv) {
    const char *dir = getenv("ESCAPE_NOTES");
    prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY); // Some systems protect the front process already. Here the sandbox has to.
    if (argc < 2 || !dir || (strcmp(argv[1], "__cdp-page") && strcmp(argv[1], "__cdp-pool-page"))) return;
    char path[4096];
    snprintf(path, sizeof path, "%s/%d", dir, getpid());
    int fd = open(path, O_RDWR | O_CREAT, 0600);
    if (fd < 0 || ftruncate(fd, sizeof *note)) return;
    front = getppid();
    void *m = mmap(NULL, sizeof *note, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m != MAP_FAILED) note = m;
    close(fd);
}
