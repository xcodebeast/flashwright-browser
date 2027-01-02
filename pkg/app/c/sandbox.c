// Flashwright: takes away from a page process what it doesn't need, before its first thread, and hands it the files a client has
// chosen: docs/SANDBOX.md. Linux only: Landlock for files, signals and local sockets, seccomp for system calls.
#ifdef __linux__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>

// The headers of glibc 2.28 don't know these. They have the same numbers on both processors.
#define NR_close_range 436
#define NR_clone3 435
#define NR_faccessat2 439
#define NR_epoll_pwait2 441
#define NR_landlock_create_ruleset 444
#define NR_landlock_add_rule 445
#define NR_landlock_restrict_self 446
#ifdef __x86_64__
#define NR_rseq 334
#define THIS_ARCH AUDIT_ARCH_X86_64
#else
#define NR_rseq 293
#define THIS_ARCH AUDIT_ARCH_AARCH64
#endif

// WINDOWS: what pkg/window/c/desk.h calls its door.
enum { DOOR = 3, WINDOWS = 200, NO_DOOR = -1000000 };
static int inside, windows;
static pthread_mutex_t one_asks = PTHREAD_MUTEX_INITIALIZER;

// Files for large blobs: a page process has so many at most, and nothing that it writes gets longer than that. An honest one stays
// below: OWN_MOST in pkg/netio/disk.blood and STORE_MOST in pkg/engine/web/blob_disk.blood together are 1.25 GB.
enum { OWN_FILES = 32 };
#define LONGEST (3ull << 29)
static uint8_t given[65536]; // In the front process, by the number of the door.
static int idle[OWN_FILES], idles; // In the page process: empty again, for the next blob.

// Rights of Landlock, by the version that brought them.
enum {
    FS_EXECUTE = 1 << 0, FS_WRITE_FILE = 1 << 1, FS_READ_FILE = 1 << 2, FS_READ_DIR = 1 << 3, FS_REMOVE_DIR = 1 << 4, FS_REMOVE_FILE = 1 << 5,
    FS_MAKE_DIR = 1 << 7, FS_MAKE_REG = 1 << 8, FS_ALL_1 = (1 << 13) - 1,
    FS_REFER_2 = 1 << 13, FS_TRUNCATE_3 = 1 << 14, FS_IOCTL_DEV_5 = 1 << 15, FS_RESOLVE_UNIX_9 = 1 << 16,
    SCOPE_ABSTRACT_SOCKETS_6 = 1, SCOPE_SIGNALS_6 = 2,
};
struct ruleset { uint64_t fs, net, scoped; };
struct path_rule { uint64_t allowed; int32_t fd; } __attribute__((packed));

static int landlock_version(void) { return syscall(NR_landlock_create_ruleset, NULL, 0, 1); }

// 0, or what is missing: 1 Landlock, 2 seccomp.
int32_t fwb_sandbox_missing(void) {
    uint32_t refuse = SECCOMP_RET_ERRNO;
    if (landlock_version() < 1) return 1;
    return syscall(SYS_seccomp, SECCOMP_GET_ACTION_AVAIL, 0, &refuse) ? 2 : 0;
}

static void allow(int rules, const char *path, uint64_t what) {
    struct stat st;
    int fd = open(path, O_PATH | O_CLOEXEC);
    if (fd < 0) return; // It isn't there, which a page may as well find out by itself.
    if (!fstat(fd, &st)) {
        if (!S_ISDIR(st.st_mode)) what &= FS_WRITE_FILE | FS_READ_FILE | FS_TRUNCATE_3;
        struct path_rule rule = {what, fd};
        syscall(NR_landlock_add_rule, rules, 1, &rule, 0);
    }
    close(fd);
}

// `places`: strings one after another, each beginning with r (read) or w (write too), or just W: the page may have windows.
static int files(const char *places, size_t size) {
    int version = landlock_version();
    if (version < 1) return -ENOSYS;
    struct ruleset all = {.fs = FS_ALL_1};
    if (version >= 2) all.fs |= FS_REFER_2;
    if (version >= 3) all.fs |= FS_TRUNCATE_3;
    if (version >= 5) all.fs |= FS_IOCTL_DEV_5;
    if (version >= 6) all.scoped = SCOPE_ABSTRACT_SOCKETS_6 | SCOPE_SIGNALS_6;
    if (version >= 9) all.fs |= FS_RESOLVE_UNIX_9;
    int rules = syscall(NR_landlock_create_ruleset, &all, sizeof all, 0);
    if (rules < 0) return -errno;
    const uint64_t reading = FS_READ_FILE | FS_READ_DIR;
    const uint64_t writing = reading | FS_WRITE_FILE | FS_REMOVE_FILE | FS_REMOVE_DIR | FS_MAKE_DIR | FS_MAKE_REG | (all.fs & FS_TRUNCATE_3);
    for (const char *p = places; p < places + size; p += strlen(p) + 1) if (*p == 'r' || *p == 'w') allow(rules, p + 1, *p == 'w' ? writing : reading);
    int bad = syscall(NR_landlock_restrict_self, rules, 0) ? -errno : 0;
    close(rules);
    return bad;
}

// All that a page process calls, with whatever arguments. The rest gets EPERM, and so shows as an error instead of a crash.
static const uint16_t calls[] = {
    SYS_read, SYS_write, SYS_readv, SYS_writev, SYS_pread64, SYS_pwrite64, SYS_lseek, SYS_close, SYS_dup, SYS_pipe2, SYS_openat, SYS_fstat, SYS_getdents64,
    SYS_readlinkat, SYS_statx, SYS_faccessat, NR_faccessat2, SYS_getcwd, SYS_flock, SYS_ftruncate, SYS_fsync, SYS_fdatasync, SYS_renameat, SYS_renameat2,
    SYS_unlinkat, SYS_mkdirat, SYS_ppoll, SYS_pselect6, SYS_epoll_create1, SYS_epoll_ctl, SYS_epoll_pwait, NR_epoll_pwait2, SYS_eventfd2,
    SYS_mmap, SYS_munmap, SYS_mprotect, SYS_mremap, SYS_madvise, SYS_brk, SYS_membarrier,
    SYS_bind, SYS_connect, SYS_sendto, SYS_recvfrom, SYS_sendmsg, SYS_recvmsg, SYS_sendmmsg, SYS_recvmmsg, SYS_getsockname, SYS_getpeername, SYS_getsockopt,
    SYS_setsockopt, SYS_shutdown,
    SYS_futex, SYS_set_robust_list, NR_rseq, SYS_set_tid_address, SYS_sched_yield, SYS_sched_getaffinity, SYS_sched_getparam, SYS_sched_getscheduler,
    SYS_clock_gettime, SYS_clock_getres, SYS_clock_nanosleep, SYS_nanosleep, SYS_gettimeofday, SYS_restart_syscall,
    SYS_rt_sigaction, SYS_rt_sigprocmask, SYS_rt_sigreturn, SYS_sigaltstack, SYS_exit, SYS_exit_group,
    SYS_getpid, SYS_gettid, SYS_getuid, SYS_geteuid, SYS_getgid, SYS_getegid, SYS_uname, SYS_sysinfo, SYS_getrusage, SYS_getrandom,
#ifdef __x86_64__
    SYS_newfstatat, SYS_stat, SYS_lstat, SYS_open, SYS_access, SYS_readlink, SYS_rename, SYS_unlink, SYS_mkdir, SYS_rmdir, SYS_poll, SYS_epoll_wait, SYS_arch_prctl,
#else
    SYS_newfstatat,
#endif
};

#define ARGUMENT(n) BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[n])) // Its lower half: both processors store that first.
#define UPPER(n) BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[n]) + 4)
#define IS(value, yes, no) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, value, yes, no)
#define YES BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
#define NO(code) BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (code))

static int system_calls(void) {
    const struct sock_filter first[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)), IS(THIS_ARCH, 1, 0), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
#ifdef __x86_64__
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL), // The x32 numbers.
#endif
    };
    const struct sock_filter last[] = {
        // IPv4, IPv6 and the list of interfaces (netlink with protocol 0). No local sockets: Docker and D-Bus listen there.
        IS(SYS_socket, 0, 8), ARGUMENT(0), IS(AF_INET, 4, 0), IS(AF_INET6, 3, 0), IS(AF_NETLINK, 0, 3), ARGUMENT(2), IS(0, 0, 1), YES, NO(EACCES),
        // Threads, but no processes. What clone3 is asked for can't be looked at, and without it the C library uses clone.
        IS(NR_clone3, 0, 1), NO(ENOSYS),
        IS(SYS_clone, 0, 4), ARGUMENT(0), BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, 0x10000 /* CLONE_THREAD */, 0, 1), YES, NO(EPERM),
        // Names of threads and of memory.
        IS(SYS_prctl, 0, 5), ARGUMENT(0), IS(PR_SET_NAME, 1, 0), IS(0x53564d41 /* PR_SET_VMA */, 0, 1), YES, NO(EPERM),
        // How much there is to read, whether to wait, whether it's a terminal, and what interfaces are.
        IS(SYS_ioctl, 0, 8), ARGUMENT(0 + 1), IS(0x541B, 4, 0), IS(0x5421, 3, 0), IS(0x5401, 2, 0), BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x8910, 0, 2), BPF_JUMP(BPF_JMP | BPF_JGT | BPF_K, 0x8942, 1, 0), YES, NO(EPERM),
        // Everything but whom a descriptor sends signals to, which could be any process of the user.
        IS(SYS_fcntl, 0, 6), ARGUMENT(1), IS(8 /* F_SETOWN */, 3, 0), IS(10 /* F_SETSIG */, 2, 0), IS(15 /* F_SETOWN_EX */, 1, 0), YES, NO(EPERM),
        // Memory for the pictures of windows: closed when a program starts, and sealable. No other kind.
        IS(SYS_memfd_create, 0, 4), ARGUMENT(1), IS(windows ? 3 : 0xffffffff, 0, 1), YES, NO(EPERM),
        // The process itself only, and its limits only to read: root could raise them again.
        IS(SYS_prlimit64, 0, 8), ARGUMENT(0), IS(0, 0, 5), ARGUMENT(2), IS(0, 0, 3), UPPER(2), IS(0, 0, 1), YES, NO(EPERM),
        IS(SYS_tgkill, 0, 4), ARGUMENT(0), IS(getpid(), 0, 1), YES, NO(EPERM),
        NO(EPERM),
    };
    enum { FIRST = sizeof first / sizeof *first, CALLS = sizeof calls / sizeof *calls, LAST = sizeof last / sizeof *last };
    struct sock_filter all[FIRST + 2 * CALLS + LAST];
    memcpy(all, first, sizeof first);
    for (size_t i = 0; i < CALLS; i++) {
        all[FIRST + 2 * i] = (struct sock_filter)IS(calls[i], 0, 1);
        all[FIRST + 2 * i + 1] = (struct sock_filter)YES;
    }
    memcpy(all + FIRST + 2 * CALLS, last, sizeof last);
    struct sock_fprog program = {sizeof all / sizeof *all, all};
    return syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program) ? -errno : 0;
}

static bool give(int to, const void *what, size_t size, int file, int how) {
    struct iovec part = {(void *)what, size};
    union { char room[CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } side = {0};
    struct msghdr m = {.msg_iov = &part, .msg_iovlen = 1};
    if (file >= 0) {
        m.msg_control = side.room;
        m.msg_controllen = sizeof side.room;
        struct cmsghdr *c = CMSG_FIRSTHDR(&m);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &file, sizeof file);
    }
    return sendmsg(to, &m, how | MSG_NOSIGNAL) == (ssize_t)size;
}

// The way to the process with the windows is for all pages. This one gets a connection of its own in its place, and no second. The s
// says that it's in the sandbox.
static void own_windows(void) {
    int two[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, two) || !give(WINDOWS, "s", 1, two[1], 0)) close(WINDOWS);
    else dup2(two[0], WINDOWS);
}

// Whoever writes more gets an error, not the signal.
static bool short_files(void) {
    struct rlimit now;
    if (getrlimit(RLIMIT_FSIZE, &now)) return false;
    if (now.rlim_max > LONGEST) now.rlim_max = LONGEST;
    if (now.rlim_cur > now.rlim_max) now.rlim_cur = now.rlim_max;
    return !setrlimit(RLIMIT_FSIZE, &now) && signal(SIGXFSZ, SIG_IGN) != SIG_ERR;
}

static void shut(unsigned from, unsigned to) {
    if (syscall(NR_close_range, from, to, 0)) for (unsigned fd = from; fd <= to && fd < 65536; fd++) close(fd);
}

// 0 when all of it is in place. A page process that gets anything else has to end.
int32_t fwb_sandbox(const char *places, size_t size) {
    // Landlock is for the thread that asks and those it starts, so there may be no other yet.
    int threads = 0;
    DIR *tasks = opendir("/proc/self/task");
    if (!tasks) return -ENOENT;
    for (struct dirent *e; (e = readdir(tasks));) threads += e->d_name[0] != '.';
    closedir(tasks);
    if (threads != 1) return -EBUSY;
    for (const char *p = places; p < places + size; p += strlen(p) + 1) if (!strcmp(p, "W")) windows = 1;
    if (windows) own_windows();
    // Whatever else was open where we were started: the wire, the null device twice, the door and the windows are ours.
    shut(DOOR + 1, windows ? WINDOWS - 1 : ~0U);
    if (windows) shut(WINDOWS + 1, ~0U);
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || !short_files()) return -errno;
    int bad = files(places, size);
    if (!bad) bad = system_calls();
    inside = !bad;
    return bad;
}

// The door: a page process sends a path, and gets the file or the number of an error.

// Neither end is a number that a page process has for something else.
int32_t fwb_door(int32_t pair[2]) {
    int made[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, made)) return -errno;
    for (int i = 0; i < 2; i++) { pair[i] = fcntl(made[i], F_DUPFD_CLOEXEC, 16); close(made[i]); }
    if (pair[0] >= 0 && pair[1] >= 0) { for (int i = 0; i < 2; i++) if (pair[i] < 65536) given[pair[i]] = 0; return 0; }
    for (int i = 0; i < 2; i++) if (pair[i] >= 0) close(pair[i]);
    return -EMFILE;
}

// The length of the next path, 0 when nobody asks any more, or an error.
int64_t fwb_door_next(int32_t door, uint8_t *into, size_t room) {
    ssize_t n = recv(door, into, room, MSG_DONTWAIT);
    return n < 0 ? -errno : n;
}

// Opens what a client has allowed. Only files and folders: the memory of this process and devices are files of a kind, too.
int32_t fwb_door_open(const char *path, size_t size) {
    char name[4097];
    struct stat st;
    if (!size || size > 4096 || memchr(path, 0, size)) return -EINVAL;
    memcpy(name, path, size);
    name[size] = 0;
    // Opening a device can already do something, so first look what it is.
    int found = open(name, O_PATH | O_CLOEXEC);
    if (found < 0) return -errno;
    int fd = -1, bad = EACCES;
    if (!fstat(found, &st) && (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode))) {
        snprintf(name, sizeof name, "/proc/self/fd/%d", found);
        fd = open(name, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY);
        bad = errno;
    }
    close(found);
    return fd < 0 ? -bad : fd;
}

// A disk with at least 2 GB free, and as much as the `others` could still take. Files in tmpfs and ramfs are in memory, which is what they are to be kept out of.
static bool roomy(int folder, int others) {
    struct statfs s;
    return !fstatfs(folder, &s) && (uint32_t)s.f_type != 0x01021994 && (uint32_t)s.f_type != 0x858458f6 && (uint64_t)s.f_bavail * s.f_bsize >= (2ull << 30) + others * LONGEST;
}

// A file to write and read for what's too large for memory. It never has a name, so the system frees it as soon as nobody has it open,
// whatever ends us. /var/tmp is the place for large ones; /tmp is often memory, and so last. `door`: whose it is, or -1 for our own.
int32_t fwb_own_file(int32_t door) {
    if (door >= 65536) return -ENFILE;
    int others = door < 0 ? 0 : given[door];
    if (others >= OWN_FILES) return -ENFILE;
    char cache[4096] = "", name[40];
    const char *set = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    if (set && *set) snprintf(cache, sizeof cache, "%s", set);
    else if (home && *home) snprintf(cache, sizeof cache, "%s/.cache", home);
    const char *places[] = {getenv("TMPDIR"), "/var/tmp", cache, "/tmp"};
    for (size_t i = 0; i < sizeof places / sizeof *places; i++) {
        if (!places[i] || !*places[i]) continue;
        int folder = open(places[i], O_RDONLY | O_DIRECTORY | O_CLOEXEC), fd = -1;
        if (folder < 0) continue;
        if (roomy(folder, others)) {
            fd = openat(folder, ".", O_TMPFILE | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
            uint64_t some;
            // Not every file system can do that. There it has a name for a moment.
            if (fd < 0 && syscall(SYS_getrandom, &some, sizeof some, 0) == sizeof some) {
                snprintf(name, sizeof name, "blood-%016llx", (unsigned long long)some);
                fd = openat(folder, name, O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
                if (fd >= 0) unlinkat(folder, name, 0);
            }
        }
        close(folder);
        if (fd >= 0) { if (door >= 0) given[door]++; return fd; }
    }
    return -ENOSPC;
}

// Where the file really is, all links followed: its length, or 0.
int64_t fwb_door_place(int32_t fd, uint8_t *into, size_t room) {
    char link[40];
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    ssize_t n = readlink(link, (char *)into, room);
    return n <= 0 || (size_t)n == room ? 0 : n;
}

// Gives away `file`, or says why not when it's a negative error.
void fwb_door_give(int32_t door, int32_t file) {
    int32_t code = file < 0 ? file : 0;
    give(door, &code, sizeof code, file, MSG_DONTWAIT);
    if (file >= 0) close(file);
}

// What the process with the windows says: the number of a page's process, and the files that a person chose there, one on each line.
// Its length, 0 when that process is gone, or an error.
int64_t fwb_windows_told(uint8_t *into, size_t room) {
    ssize_t n = recv(WINDOWS, into, room, MSG_DONTWAIT);
    return n < 0 ? -errno : n;
}

static int32_t ask(const char *path, size_t size) {
    int32_t code = -EPIPE;
    struct iovec part = {&code, sizeof code};
    union { char room[CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } side;
    struct msghdr m = {.msg_iov = &part, .msg_iovlen = 1, .msg_control = side.room, .msg_controllen = sizeof side.room};
    ssize_t n;
    if (!size || size > 4096) return -ENAMETOOLONG;
    while ((n = send(DOOR, path, size, MSG_NOSIGNAL)) < 0 && errno == EINTR) {}
    if (n < 0) return -errno;
    while ((n = recvmsg(DOOR, &m, MSG_CMSG_CLOEXEC)) < 0 && errno == EINTR) {}
    if (n != sizeof code) return -EPIPE;
    struct cmsghdr *c = CMSG_FIRSTHDR(&m);
    if (code || !c || c->cmsg_type != SCM_RIGHTS) return code ? code : -EPIPE;
    memcpy(&code, CMSG_DATA(c), sizeof code);
    return code;
}

// In the page process: the file, or an error.
int32_t fwb_door_ask(const char *path, size_t size) {
    if (!inside) return NO_DOOR;
    pthread_mutex_lock(&one_asks);
    int32_t file = ask(path, size);
    pthread_mutex_unlock(&one_asks);
    return file;
}

// The front process counts what it gives and can't see what was closed. So files go round: nobody needs `fd` any more, and it takes
// no room from here on. 0 if it's to be closed.
int32_t fwb_own_back(int32_t fd) {
    if (!inside || ftruncate(fd, 0)) return 0;
    pthread_mutex_lock(&one_asks);
    int kept = idles < OWN_FILES;
    if (kept) idle[idles++] = fd;
    pthread_mutex_unlock(&one_asks);
    return kept;
}
int32_t fwb_own_again(void) {
    pthread_mutex_lock(&one_asks);
    int fd = idles ? idle[--idles] : -1;
    pthread_mutex_unlock(&one_asks);
    return fd;
}
int32_t fwb_own_idle(int32_t fd) {
    int found = 0;
    pthread_mutex_lock(&one_asks);
    for (int i = 0; i < idles; i++) found |= idle[i] == fd;
    pthread_mutex_unlock(&one_asks);
    return found;
}

// The names in a folder that came through the door, each with a zero byte behind it: their length, as much as there is room for.
int64_t fwb_door_names(int32_t fd, char *into, size_t room) {
    int own = fcntl(fd, F_DUPFD_CLOEXEC, DOOR + 1);
    DIR *folder = own < 0 ? NULL : fdopendir(own);
    size_t at = 0;
    if (!folder) { if (own >= 0) close(own); return -EACCES; }
    for (struct dirent *e; (e = readdir(folder));) {
        size_t n = strlen(e->d_name) + 1;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (at + n > room) break;
        memcpy(into + at, e->d_name, n);
        at += n;
    }
    closedir(folder);
    return at;
}
#else
typedef int fwb_no_sandbox_here;
#endif
