// Flashwright: the calls of `Sys` that Windows has no equal of go by names of our own. Here they are the system's; see windows.c.
#include <fcntl.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

int64_t fwb_read(int32_t fd, void *into, size_t n) { return read(fd, into, n); }
int64_t fwb_recv(int32_t fd, void *into, size_t n, int32_t flags) { return recv(fd, into, n, flags); }
int64_t fwb_write(int32_t fd, const void *from, size_t n) { return write(fd, from, n); }
int64_t fwb_send(int32_t fd, const void *from, size_t n, int32_t flags) { return send(fd, from, n, flags); }
int32_t fwb_shutdown(int32_t fd, int32_t how) { return shutdown(fd, how); }
int32_t fwb_close(int32_t fd) { return close(fd); }
int32_t fwb_page_size(void) { return getpagesize(); }
int32_t fwb_limit(int32_t what, const struct rlimit *limit) { return setrlimit(what, limit); }
int32_t fwb_kill(int32_t pid, int32_t signal) { return kill(pid, signal); }
int32_t fwb_wait(int32_t pid, int32_t *status, int32_t options) { return waitpid(pid, status, options); }
int32_t fwb_wire(void) { return 0; }
// Programs we start don't get this one.
void fwb_keep(int32_t fd) { fcntl(fd, F_SETFD, FD_CLOEXEC); }
