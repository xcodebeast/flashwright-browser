/* Flashwright: memory for machine code. The shaders of pkg/webgl/c use it too. */
#pragma once
#include <stddef.h>
#include <stdint.h>
/* On every x64 system the code keeps to one convention, that of x64.h, and so do the functions it calls. */
#ifdef _WIN32
#define CODE_CALL __attribute__((sysv_abi))
#else
#define CODE_CALL
#endif
/* Memory with a copy of `n` bytes of machine code that may run. NULL when that isn't allowed. */
uint8_t *code_new(const uint8_t *from, size_t n, size_t *size);
void code_free(uint8_t *p, size_t size);
/* Memory for code that comes bit by bit, which costs nothing before it's used, and a piece of it at `at`. Nobody may run any of it meanwhile, nor ever again once code_write has said 0. */
uint8_t *code_space(size_t n, size_t *size);
int code_write(uint8_t *p, size_t size, size_t at, const uint8_t *from, size_t n);
