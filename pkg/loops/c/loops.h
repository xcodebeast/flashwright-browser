/* Flashwright: the instructions of loops.c. A slot is a word of the frame, or the register that stands for it while the loop runs: a whole number
 * from 0 to 2^32 - 1 (int32 as its bits), a double, or 64 bits that are a boxed value or an address.
 *
 * Words of a program: slots, instructions; per slot 1 for a double, plus 2 when nothing writes it and the frame has its value from the start (then
 * low and high word of it, which count only for whole numbers); per instruction op | kind << 8, d, a, b, x. The frame has one more word: turns left. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "code.h"
enum {
    MOV_I, MOV_D, I2D, U2D, D2I, /* ToInt32 */ D2I_X, /* exit x unless it is whole */
    BOX_I, BOX_B, BOX_D, UNBOX_D, UNBOX_I, /* exit x unless it is one */
    ADD_I, SUB_I, MUL_I, MOD_I, NEG_I, /* exit x when the result isn't an int32 */ NONNEG, /* exit x when a is negative */
    AND_I, OR_I, XOR_I, SHL_I, SAR_I, SHR_I, IMUL_I, NOT_I,
    ADD_D, SUB_D, MUL_D, DIV_D, MIN_D, MAX_D, MOD_D, NEG_D, ABS_D, SQRT_D, FLOOR_D, CEIL_D, TRUNC_D, ROUND_D,
    JMP, J_I, J_D, /* to x; kind: relation, plus 8 to jump when it doesn't hold */ SET_I, SET_D,
    LOAD, STORE, /* a: address, a + 1: how many elements, at most 2^30; b: index; kind: element; exit x outside. STORE's value is d. */
    TURN, /* back to x, or exit a when no turns are left */ EXIT, /* x */ OPS
};
enum { LT, LE, GT, GE, EQ, NE, TRUTHY };
/* As in typed.blood. BOXED is an element of an array; CLAMPED + 16 takes a double. */
enum { INT8, UINT8, CLAMPED, INT16, UINT16, INT32, UINT32, FLOAT32 = 10, FLOAT64, BOXED, CLAMPED_D = CLAMPED + 16 };
typedef struct { uint8_t op, kind; int32_t d, a, b; uint32_t x; bool sure; /* It never takes the exit x. */ } Ins;
typedef struct Code { struct Code *next; uint32_t id; uint8_t *mem; size_t len; } Code;

/* Words of a job: the session, or 0 to get one; the number of its code, or 0; then where a program is that is to be compiled first, and how long, or 0; then
 * the frame, and how long, or 0 to close the session. Gives the exit it took, or UINT32_MAX. */
enum { JOB_SESSION, JOB_CODE, JOB_PROGRAM, JOB_PROGRAM_N, JOB_FRAME, JOB_FRAME_N, JOB_WORDS };
uint64_t fwlp_job(uint64_t *job);
double CODE_CALL fwlp_help(uint32_t what, double a, double b);
