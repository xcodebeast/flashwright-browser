/* Flashwright: what the systems name differently. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#ifdef _WIN32
#include <malloc.h>
#include <pthread.h>
/* Compiled shaders and the functions they call keep to one convention, that of x64.h. */
#define SHADER_CALL __attribute__((sysv_abi))
static inline void *aligned_new(size_t align, size_t n) { return _aligned_malloc(n, align); }
static inline void aligned_free(void *p) { _aligned_free(p); }
static inline long processors(void) { return pthread_num_processors_np(); }
#else
#include <unistd.h>
#define SHADER_CALL
static inline void *aligned_new(size_t align, size_t n) { void *p; return posix_memalign(&p, align, n) ? NULL : p; }
static inline void aligned_free(void *p) { free(p); }
static inline long processors(void) { return sysconf(_SC_NPROCESSORS_ONLN); }
#endif
/* Of pkg/loops/c/code.c: memory with a copy of `n` bytes of machine code that may run. NULL when that isn't allowed. */
uint8_t *code_new(const uint8_t *from, size_t n, size_t *size);
void code_free(uint8_t *p, size_t size);
