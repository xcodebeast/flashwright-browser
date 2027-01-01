// Flashwright: what the page pool and the DevTools server need of Windows and `std.sys` doesn't offer. See ../windows.blood.
// Page processes started with an inherited socket, their end, their memory, and Chromium's --remote-debugging-pipe.
// Results below zero are errors in the numbers of Blood's std.os (EAGAIN 11, EIO 5, ECONNRESET 108).
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <psapi.h>
#include <timeapi.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { AGAIN = 11, IO = 5, RESET = 108, NOMEM = 12, NOENT = 2 };
// The exit code of a process that `fwb_kill` ended.
#define KILLED 0xE0000009u

// Every socket here is non-blocking for good: a poller waits on the same ones. Waiting is up to the caller.
static int waits(SOCKET s, short events) {
    WSAPOLLFD p = {s, events, 0};
    return WSAPoll(&p, 1, -1) == SOCKET_ERROR ? -RESET : 0;
}

static int64_t receive(SOCKET s, uint8_t *into, size_t n, int wait) {
    for (;;) {
        int got = recv(s, (char *)into, n > 1 << 30 ? 1 << 30 : (int)n, 0);
        if (got >= 0) return got;
        if (WSAGetLastError() != WSAEWOULDBLOCK) return -RESET;
        if (!wait) return -AGAIN;
        if (waits(s, POLLRDNORM)) return -RESET;
    }
}

static int64_t transmit(SOCKET s, const uint8_t *from, size_t n, int wait) {
    for (;;) {
        int put = send(s, (const char *)from, n > 1 << 30 ? 1 << 30 : (int)n, 0);
        if (put >= 0) return put;
        if (WSAGetLastError() != WSAEWOULDBLOCK) return -RESET;
        if (!wait) return -AGAIN;
        if (waits(s, POLLWRNORM)) return -RESET;
    }
}

// The calls of `Sys` on descriptors. Descriptor 0 of a page process is the socket it was started with.
// pkg/app/windows.blood knows which socket or slot of std's table a descriptor is.
extern uint64_t fwb_socket(int32_t fd);
extern int32_t fwb_release(int32_t fd);
static int32_t wire = -1;
int32_t fwb_wire(void) { return wire; }
// Here page processes get only the handles they're given.
void fwb_keep(int32_t fd) { (void)fd; }
void fwb_set_wire(int32_t fd) { wire = fd; }
static SOCKET behind(int32_t fd) { return (SOCKET)fwb_socket(fd ? fd : wire); }
static int64_t result(int64_t n) {
    if (n >= 0) return n;
    errno = (int)-n;
    return -1;
}
enum { DONTWAIT = 0x80 }; // MSG_DONTWAIT of worker.blood
int64_t fwb_recv(int32_t fd, uint8_t *into, size_t n, int32_t flags) { return result(receive(behind(fd), into, n, !(flags & DONTWAIT))); }
int64_t fwb_send(int32_t fd, const uint8_t *from, size_t n, int32_t flags) { return result(transmit(behind(fd), from, n, !(flags & DONTWAIT))); }
int64_t fwb_read(int32_t fd, uint8_t *into, size_t n) { return fwb_recv(fd, into, n, 0); }
int64_t fwb_write(int32_t fd, const uint8_t *from, size_t n) { return fwb_send(fd, from, n, 0); }
int32_t fwb_shutdown(int32_t fd, int32_t how) { return shutdown(behind(fd), how) ? -1 : 0; }
int32_t fwb_close(int32_t fd) { return fwb_release(fd ? fd : wire); }
int32_t fwb_page_size(void) { return 4096; }
// Windows writes no core files, and the pool watches the memory of its processes.
int32_t fwb_limit(int32_t what, const void *limit) { return 0; }
void fwb_close_socket(uint64_t s) { closesocket((SOCKET)s); }

static int start_sockets(void) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    BOOL pending = FALSE;
    if (!InitOnceBeginInitialize(&once, 0, &pending, NULL)) return -IO;
    if (!pending) return 0;
    WSADATA data;
    int bad = WSAStartup(MAKEWORD(2, 2), &data);
    InitOnceComplete(&once, bad ? INIT_ONCE_INIT_FAILED : 0, NULL);
    return bad ? -IO : 0;
}

static SOCKET new_socket(void) {
    return WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
}

// Two connected sockets. Windows has no socketpair, so this goes over loopback, and only our own connection is accepted.
int32_t fwb_pair(uint64_t pair[2]) {
    if (start_sockets()) return -IO;
    SOCKET listener = new_socket(), a = new_socket(), b = INVALID_SOCKET;
    struct sockaddr_in at = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)}, mine, peer;
    int size = sizeof at, on = 1;
    BOOL only = TRUE;
    if (listener == INVALID_SOCKET || a == INVALID_SOCKET) goto bad;
    setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (char *)&only, sizeof only);
    if (bind(listener, (struct sockaddr *)&at, sizeof at) || getsockname(listener, (struct sockaddr *)&at, &size) || listen(listener, 8)) goto bad;
    if (connect(a, (struct sockaddr *)&at, sizeof at)) goto bad;
    size = sizeof mine;
    if (getsockname(a, (struct sockaddr *)&mine, &size)) goto bad;
    for (int tries = 0; tries < 16; tries++) {
        size = sizeof peer;
        b = accept(listener, (struct sockaddr *)&peer, &size);
        if (b == INVALID_SOCKET) goto bad;
        if (peer.sin_port == mine.sin_port && peer.sin_addr.s_addr == mine.sin_addr.s_addr) break;
        closesocket(b);
        b = INVALID_SOCKET;
    }
    if (b == INVALID_SOCKET) goto bad;
    closesocket(listener);
    SetHandleInformation((HANDLE)b, HANDLE_FLAG_INHERIT, 0);
    u_long nonblocking = 1;
    setsockopt(a, IPPROTO_TCP, TCP_NODELAY, (char *)&on, sizeof on);
    setsockopt(b, IPPROTO_TCP, TCP_NODELAY, (char *)&on, sizeof on);
    ioctlsocket(a, FIONBIO, &nonblocking);
    ioctlsocket(b, FIONBIO, &nonblocking);
    pair[0] = a;
    pair[1] = b;
    return 0;
bad:
    if (listener != INVALID_SOCKET) closesocket(listener);
    if (a != INVALID_SOCKET) closesocket(a);
    return -IO;
}

// Looks names up for the network thread (pkg/netio/windows_names.blood), each on a thread of its own, because getaddrinfo makes
// its caller wait. A question is 8 bytes that come back with the answer, the length of the name in 2, and the name.
// An answer is the 8 bytes, the length of the rest in 2, and each address behind a byte with its length.
struct resolver { SOCKET line; SRWLOCK sending; LONG users; };
struct question { struct resolver *of; uint8_t id[8]; char name[256]; };

static void leave(struct resolver *r) {
    if (InterlockedDecrement(&r->users)) return;
    closesocket(r->line);
    free(r);
}

static int all(SOCKET s, uint8_t *into, size_t n) {
    for (size_t at = 0; at < n;) {
        int64_t got = receive(s, into + at, n - at, 1);
        if (got <= 0) return 0;
        at += (size_t)got;
    }
    return 1;
}

static DWORD WINAPI answers(void *given) {
    struct question *q = given;
    struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *list = NULL;
    uint8_t out[10 + 17 * 64];
    size_t n = 10;
    if (getaddrinfo(q->name, NULL, &hints, &list)) list = NULL;
    for (struct addrinfo *a = list; a && n + 17 <= sizeof out; a = a->ai_next) {
        int v4 = a->ai_family == AF_INET;
        if (!v4 && a->ai_family != AF_INET6) continue;
        out[n] = v4 ? 4 : 16;
        if (v4) memcpy(out + n + 1, &((struct sockaddr_in *)a->ai_addr)->sin_addr, 4);
        else memcpy(out + n + 1, &((struct sockaddr_in6 *)a->ai_addr)->sin6_addr, 16);
        n += 1 + out[n];
    }
    if (list) freeaddrinfo(list);
    memcpy(out, q->id, 8);
    out[8] = (uint8_t)((n - 10) >> 8);
    out[9] = (uint8_t)(n - 10);
    AcquireSRWLockExclusive(&q->of->sending);
    for (size_t at = 0; at < n;) {
        int64_t put = transmit(q->of->line, out + at, n - at, 1);
        if (put < 0) break;
        at += (size_t)put;
    }
    ReleaseSRWLockExclusive(&q->of->sending);
    leave(q->of);
    free(q);
    return 0;
}

static DWORD WINAPI questions(void *given) {
    struct resolver *r = given;
    uint8_t head[10];
    while (all(r->line, head, sizeof head)) {
        size_t n = head[8] << 8 | head[9];
        struct question *q = calloc(1, sizeof *q);
        if (!q || n >= sizeof q->name || !all(r->line, (uint8_t *)q->name, n)) { free(q); break; }
        memcpy(q->id, head, 8);
        q->of = r;
        InterlockedIncrement(&r->users);
        HANDLE thread = CreateThread(NULL, 262144, answers, q, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        // Without a thread of its own the others wait for it.
        if (thread) CloseHandle(thread); else answers(q);
    }
    leave(r);
    return 0;
}

// The other end of the line to a new resolver, which ends when that is closed.
uint64_t fwb_resolver(void) {
    uint64_t pair[2];
    struct resolver *r = calloc(1, sizeof *r);
    if (!r) return INVALID_SOCKET;
    if (fwb_pair(pair)) { free(r); return INVALID_SOCKET; }
    r->line = pair[1];
    r->users = 1;
    HANDLE thread = CreateThread(NULL, 262144, questions, r, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (thread) { CloseHandle(thread); return pair[0]; }
    closesocket(pair[0]);
    leave(r);
    return INVALID_SOCKET;
}

// The socket a page process was started with.
uint64_t fwb_inherited(void) {
    if (start_sockets()) return INVALID_SOCKET;
    SOCKET s = (SOCKET)GetStdHandle(STD_INPUT_HANDLE);
    int type = 0, size = sizeof type;
    if (!s || getsockopt(s, SOL_SOCKET, SO_TYPE, (char *)&type, &size) || type != SOCK_STREAM) return INVALID_SOCKET;
    SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
    // Without this, timers of a few milliseconds take up to 16.
    timeBeginPeriod(1);
    return s;
}

// Processes we started and haven't waited for yet.
typedef struct { DWORD pid; HANDLE handle; } Child;
static SRWLOCK lock = SRWLOCK_INIT;
static Child *children;
static size_t count, room;

static HANDLE child(DWORD pid) {
    HANDLE h = NULL;
    AcquireSRWLockShared(&lock);
    for (size_t i = 0; i < count; i++) if (children[i].pid == pid) h = children[i].handle;
    ReleaseSRWLockShared(&lock);
    return h;
}

// Ends every page process when this one ends, however it ends.
static HANDLE job(void) {
    static HANDLE made;
    AcquireSRWLockExclusive(&lock);
    if (!made) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {0};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        made = CreateJobObjectW(NULL, NULL);
        if (made && !SetInformationJobObject(made, JobObjectExtendedLimitInformation, &limit, sizeof limit)) { CloseHandle(made); made = NULL; }
    }
    HANDLE j = made;
    ReleaseSRWLockExclusive(&lock);
    return j;
}

typedef struct { wchar_t *p; size_t n, cap; int bad; } Text;
static void put(Text *t, wchar_t c) {
    if (t->n == t->cap) {
        size_t cap = t->cap ? t->cap * 2 : 1024;
        wchar_t *p = realloc(t->p, cap * sizeof *p);
        if (!p) { t->bad = 1; return; }
        t->p = p;
        t->cap = cap;
    }
    t->p[t->n++] = c;
}
// Strings come from Blood one after another, each with its zero byte.
static const char *next(const char *s) { return s + strlen(s) + 1; }
static wchar_t *wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = n > 0 ? malloc(n * sizeof *w) : NULL;
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
static void put_all(Text *t, const char *s) {
    wchar_t *w = wide(s);
    if (!w) { t->bad = 1; return; }
    for (wchar_t *c = w; *c; c++) put(t, *c);
    free(w);
}
// Quoted so that the C runtime reads the same argument back.
static void put_argument(Text *t, const char *s) {
    wchar_t *w = wide(s);
    if (!w) { t->bad = 1; return; }
    size_t slashes = 0;
    put(t, L'"');
    for (wchar_t *c = w; *c; c++) {
        if (*c == L'\\') { slashes++; put(t, *c); continue; }
        if (*c == L'"') for (slashes++; slashes; slashes--) put(t, L'\\');
        slashes = 0;
        put(t, *c);
    }
    for (; slashes; slashes--) put(t, L'\\');
    put(t, L'"');
    free(w);
}

// Starts the program that `args` begins with, with `theirs` as its standard input. The result is its process number.
int32_t fwb_spawn(const char *args, size_t nargs, const char *vars, size_t nvars, uint64_t theirs) {
    HANDLE group = job(), started = NULL;
    if (!group) return -IO;
    Text line = {0}, env = {0};
    wchar_t *file = wide(args), root[MAX_PATH];
    int32_t result = -IO;
    int rooted = 0;
    for (const char *a = args; a < args + nargs; a = next(a)) { if (a != args) put(&line, L' '); put_argument(&line, a); }
    put(&line, 0);
    for (const char *v = vars; v < vars + nvars; v = next(v)) {
        if (!*v) continue;
        if (!_strnicmp(v, "SystemRoot=", 11)) rooted = 1;
        put_all(&env, v);
        put(&env, 0);
    }
    // Sockets don't work without it.
    if (!rooted && GetWindowsDirectoryW(root, MAX_PATH)) {
        put_all(&env, "SystemRoot=");
        for (wchar_t *c = root; *c; c++) put(&env, *c);
        put(&env, 0);
    }
    put(&env, 0);

    SECURITY_ATTRIBUTES inherit = {sizeof inherit, NULL, TRUE};
    HANDLE nowhere = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, NULL);
    HANDLE given[2] = {(HANDLE)theirs, nowhere};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(NULL, 2, 0, &size);
    LPPROC_THREAD_ATTRIBUTE_LIST list = malloc(size);
    PROCESS_INFORMATION made = {0};
    if (!file || line.bad || env.bad || !list) { result = -NOMEM; goto done; }
    if (nowhere == INVALID_HANDLE_VALUE || !InitializeProcThreadAttributeList(list, 2, 0, &size)) goto done;
    STARTUPINFOEXW start = {0};
    start.StartupInfo.cb = sizeof start;
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = given[0];
    start.StartupInfo.hStdOutput = start.StartupInfo.hStdError = nowhere;
    start.lpAttributeList = list;
    if (UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, given, sizeof given, NULL, NULL)
        && UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &group, sizeof group, NULL, NULL)
        && SetHandleInformation(given[0], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) {
        if (CreateProcessW(file, line.p, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, env.p, NULL, &start.StartupInfo, &made)) {
            started = made.hProcess;
            CloseHandle(made.hThread);
        } else if (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND) result = -NOENT;
        SetHandleInformation(given[0], HANDLE_FLAG_INHERIT, 0);
    }
    DeleteProcThreadAttributeList(list);
    if (started) {
        AcquireSRWLockExclusive(&lock);
        if (count == room) {
            size_t more = room ? room * 2 : 16;
            Child *p = realloc(children, more * sizeof *p);
            if (p) { children = p; room = more; }
        }
        if (count < room) { children[count++] = (Child){made.dwProcessId, started}; result = (int32_t)made.dwProcessId; }
        ReleaseSRWLockExclusive(&lock);
        if (result < 0) { TerminateProcess(started, KILLED); CloseHandle(started); }
    }
done:
    if (nowhere != INVALID_HANDLE_VALUE) CloseHandle(nowhere);
    free(list); free(line.p); free(env.p); free(file);
    return result;
}

int32_t fwb_kill(int32_t pid, int32_t signal) {
    HANDLE h = child((DWORD)pid);
    return h && TerminateProcess(h, KILLED) ? 0 : -1;
}

// waitpid: `status` gets the form that has on Unix, with a signal for an exception. 0 while the process runs.
int32_t fwb_wait(int32_t pid, int32_t *status, int32_t nohang) {
    HANDLE h = child((DWORD)pid);
    if (!h) return (int32_t)result(-ECHILD);
    if (WaitForSingleObject(h, nohang ? 0 : INFINITE) == WAIT_TIMEOUT) return 0;
    DWORD code = 0;
    GetExitCodeProcess(h, &code);
    switch (code) {
        case KILLED: *status = 9; break;
        case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_STACK_OVERFLOW: *status = 11; break;
        case EXCEPTION_ILLEGAL_INSTRUCTION: *status = 4; break;
        case EXCEPTION_INT_DIVIDE_BY_ZERO: *status = 8; break;
        default: *status = code >= 0xC0000000u ? 6 : (int32_t)(code & 255) << 8;
    }
    AcquireSRWLockExclusive(&lock);
    for (size_t i = 0; i < count; i++) if (children[i].handle == h) { children[i] = children[--count]; CloseHandle(h); break; }
    ReleaseSRWLockExclusive(&lock);
    return pid;
}

uint64_t fwb_resident(int32_t pid) {
    HANDLE own = NULL, h = (DWORD)pid == GetCurrentProcessId() ? GetCurrentProcess() : child((DWORD)pid);
    if (!h) h = own = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    PROCESS_MEMORY_COUNTERS m = {.cb = sizeof m};
    uint64_t bytes = h && K32GetProcessMemoryInfo(h, &m, sizeof m) ? m.WorkingSetSize : 0;
    if (own) CloseHandle(own);
    return bytes;
}

static int by_value(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

// The open files and sockets of this process, sorted. -1 when they can't be listed or are more than `n`.
int64_t fwb_files(uint64_t *into, size_t n) {
    typedef struct { HANDLE value; ULONG_PTR handles, pointers; ULONG access, type, attributes, reserved; } Entry;
    typedef struct { ULONG_PTR n, reserved; Entry at[]; } Snapshot;
    typedef LONG (WINAPI *Query)(HANDLE, int, PVOID, ULONG, PULONG);
    Query query = (Query)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess");
    ULONG size = 65536, need = 0;
    Snapshot *all = NULL;
    LONG status = -1;
    for (int tries = 0; query && tries < 6; tries++, size *= 2) {
        free(all);
        all = malloc(size);
        if (!all) return -1;
        status = query(GetCurrentProcess(), 51 /* ProcessHandleInformation */, all, size, &need);
        if (status != (LONG)0xC0000004) break; // STATUS_INFO_LENGTH_MISMATCH
    }
    int64_t found = -1;
    if (status >= 0) {
        found = 0;
        for (ULONG_PTR i = 0; i < all->n && found >= 0; i++) {
            DWORD kind = GetFileType(all->at[i].value);
            if (kind != FILE_TYPE_DISK && kind != FILE_TYPE_PIPE) continue;
            if ((size_t)found == n) found = -1;
            else into[found++] = (uint64_t)(ULONG_PTR)all->at[i].value;
        }
    }
    free(all);
    if (found > 0) qsort(into, (size_t)found, sizeof *into, by_value);
    return found;
}

// --remote-debugging-pipe: the client leaves two handles where the C runtime of Windows looks for descriptors 3 and 4.
// A poller can't wait for a pipe, so two threads carry its bytes to and from a socket.
static HANDLE from_client, to_client, writer;
static SOCKET carrier = INVALID_SOCKET;

static HANDLE left_at(int fd) {
    STARTUPINFOW info;
    GetStartupInfoW(&info);
    const uint8_t *p = info.lpReserved2;
    int32_t n = 0;
    if (!p || info.cbReserved2 < 4) return NULL;
    memcpy(&n, p, 4);
    if (fd >= n || info.cbReserved2 < 4 + (size_t)n * (1 + sizeof(HANDLE)) || !(p[4 + fd] & 1)) return NULL;
    HANDLE h;
    memcpy(&h, p + 4 + n + fd * sizeof h, sizeof h);
    return h == INVALID_HANDLE_VALUE ? NULL : h;
}

// The client chooses whether its handles are overlapped. With an event both kinds work.
static BOOL carry(HANDLE h, void *data, DWORD n, DWORD *done, HANDLE event, int out) {
    OVERLAPPED o = {.hEvent = event};
    BOOL ok = out ? WriteFile(h, data, n, NULL, &o) : ReadFile(h, data, n, NULL, &o);
    if (!ok && GetLastError() != ERROR_IO_PENDING) return FALSE;
    return GetOverlappedResult(h, &o, done, TRUE);
}

static DWORD WINAPI reads(void *unused) {
    static uint8_t data[65536];
    HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
    DWORD n = 0;
    while (carry(from_client, data, sizeof data, &n, event, 0)) {
        for (DWORD at = 0; at < n;) {
            int64_t put = transmit(carrier, data + at, n - at, 1);
            if (put < 0) return 0;
            at += (DWORD)put;
        }
    }
    shutdown(carrier, SD_SEND);
    return 0;
}

static DWORD WINAPI writes(void *unused) {
    static uint8_t data[65536];
    HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
    int64_t got;
    while ((got = receive(carrier, data, sizeof data, 1)) > 0) {
        for (DWORD at = 0, n = 0; at < got; at += n) if (!carry(to_client, data + at, (DWORD)got - at, &n, event, 1)) return 0;
    }
    return 0;
}

// The socket that stands for both descriptors of the pipe.
uint64_t fwb_pipe(void) {
    uint64_t pair[2];
    from_client = left_at(3);
    to_client = left_at(4);
    if (!from_client || !to_client || fwb_pair(pair)) return INVALID_SOCKET;
    SetHandleInformation(from_client, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(to_client, HANDLE_FLAG_INHERIT, 0);
    carrier = pair[1];
    HANDLE reader = CreateThread(NULL, 65536, reads, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    writer = CreateThread(NULL, 65536, writes, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (reader) CloseHandle(reader);
    return reader && writer ? pair[0] : INVALID_SOCKET;
}

// Once our end is shut: until the client has everything, or doesn't read.
void fwb_pipe_end(void) { if (writer) WaitForSingleObject(writer, 2000); }
