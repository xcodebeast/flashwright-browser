/* Flashwright: memory for compiled shaders and loops. It's never writable and executable at once for the thread that runs it. */
#include <string.h>
#include "code.h"

#ifdef _WIN32
#include <windows.h>
uint8_t *code_new(const uint8_t *from, size_t n, size_t *size) {
    DWORD before; uint8_t *p = VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p) return NULL;
    memcpy(p, from, n);
    if (!VirtualProtect(p, n, PAGE_EXECUTE_READ, &before)) { VirtualFree(p, 0, MEM_RELEASE); return NULL; }
    FlushInstructionCache(GetCurrentProcess(), p, n);
    *size = n; return p;
}
void code_free(uint8_t *p, size_t size) { (void)size; if (p) VirtualFree(p, 0, MEM_RELEASE); }
#else
#include <sys/mman.h>
#include <unistd.h>
#ifdef __APPLE__
#include <libkern/OSCacheControl.h>
#include <pthread.h>
#endif
uint8_t *code_new(const uint8_t *from, size_t n, size_t *size) {
    size_t page = (size_t)sysconf(_SC_PAGESIZE), len = (n + page - 1) / page * page;
#ifdef __APPLE__
    void *p = mmap(NULL, len, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, -1, 0);
    if (p == MAP_FAILED) return NULL;
    pthread_jit_write_protect_np(0); memcpy(p, from, n); pthread_jit_write_protect_np(1); sys_icache_invalidate(p, n);
#else
    void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return NULL;
    memcpy(p, from, n);
    if (mprotect(p, len, PROT_READ | PROT_EXEC)) { munmap(p, len); return NULL; }
    __builtin___clear_cache((char *)p, (char *)p + n);
#endif
    *size = len; return p;
}
void code_free(uint8_t *p, size_t size) { if (p) munmap(p, size); }
#endif
