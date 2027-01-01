/* Flashwright: between jsprobe and the system, for refuse.mjs: every REFUSE-th change of memory with machine code fails. At the end it says how many did, and
 * how much such memory there was at most. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
static struct { char *at; size_t n; int runs; } known[65536];
static unsigned slots, changes, refused; static size_t now, most;
static __typeof__(mmap) *map_; static __typeof__(munmap) *unmap_; static __typeof__(mprotect) *protect_;
static void find(void) { if (!protect_) { map_ = dlsym(RTLD_NEXT, "mmap"); unmap_ = dlsym(RTLD_NEXT, "munmap"); protect_ = dlsym(RTLD_NEXT, "mprotect"); } }
/* What the system gives anew was given back, maybe as part of more than that. */
static void forget(const char *p, size_t n) { for (unsigned i = 0; i < slots; i++) if (known[i].at && p < known[i].at + known[i].n && known[i].at < p + n) { if (known[i].runs) now -= known[i].n; known[i].at = NULL; } }
void *mmap(void *at, size_t n, int prot, int flags, int fd, off_t from) {
    find(); char *p = map_(at, n, prot, flags, fd, from);
    if (p != MAP_FAILED) forget(p, n);
    if (p != MAP_FAILED && fd < 0 && prot == (PROT_READ | PROT_WRITE)) {
        unsigned i = 0; while (i < slots && known[i].at) i++;
        if (i < 65536) { known[i].at = p; known[i].n = n; known[i].runs = 0; if (i == slots) slots++; }
    }
    return p;
}
int munmap(void *at, size_t n) {
    find(); for (unsigned i = 0; i < slots; i++) if (known[i].at == at) { if (known[i].runs) now -= known[i].n; known[i].at = NULL; }
    return unmap_(at, n);
}
int mprotect(void *at, size_t n, int prot) {
    find();
    for (unsigned i = 0; i < slots; i++) if (known[i].at && (char *)at >= known[i].at && (char *)at < known[i].at + known[i].n && (prot & PROT_EXEC || known[i].runs)) {
        const char *every = getenv("REFUSE");
        if (every && ++changes % (unsigned)atoi(every) == 0) { refused++; errno = ENOMEM; return -1; }
        if (!known[i].runs) { known[i].runs = 1; now += known[i].n; if (now > most) most = now; }
        break;
    }
    return protect_(at, n, prot);
}
__attribute__((destructor)) static void say(void) { fprintf(stderr, "refused %u most %zu\n", refused, most); }
