/* Flashwright: functions that run often, as machine code. quick.c counts, and asks for it here. */
#pragma once
#include "values.h"
typedef struct Machine Machine;
/* A function gets machine code once it has this much heat: HEAT_CALL for each call, and 1 for each turn of a loop. fwlp_heat changes it, for tests. */
extern u32 machine_heat;
enum { HEAT_CALL = 15, HEAT_TURNS = 64, NO_CODE = 0x80000000 };
/* The record of function `n`. Makes what a heap's machine code needs when it has none. NULL without memory. */
Entry *machine_entry(u64 *q, u32 n);
/* Machine code for function `n`. 0 when it can't have any. */
int machine_make(u64 *q, u32 n);
/* It has none from now on, until it has run enough again, which it nearly has. */
void machine_drop(u64 *q, u32 n);
static inline int marked(const u64 *marks, u32 pc) { return marks[pc >> 6] >> (pc & 63) & 1; }
/* Runs from the place `q[Q_HERE]`, an address of machine code, until something isn't for it. Q_PC, Q_BASE, Q_FRAME and Q_FUEL say where it is, before and after. */
void machine_run(u64 *q);
void machine_free(Machine *m);
/* For opt.h's compiler. Code of one instruction that isn't placed yet, with its jumps: `to` is an instruction, or NOWHERE. machine_goes says where else: to one of the places that all share, at machine_way. */
typedef struct { u32 at, to; uint8_t what; } Jump;
enum { NOWHERE = 0xFFFFFFFF, GOES_TARGET = 0, GOES_OTHER, GOES_OUT, GOES_SHARED, MACHINE_ROUNDS = 64 };
int machine_piece(const u64 *q, const Func *f, u32 pc, uint8_t **code, size_t *n, Jump **jumps, u32 *jumps_n);
int machine_goes(uint8_t what);
uint8_t *machine_way(u64 *q, uint8_t what);
/* Where code leaves, with the instruction in rdx. */
uint8_t machine_leave(void);
/* Where the next `n` bytes of code go, or NULL. machine_write puts them there, or changes what's there already; 0: there's no machine code any more. */
uint8_t *machine_room(u64 *q, size_t n);
int machine_write(u64 *q, uint8_t *to, const uint8_t *from, size_t n);
/* Has the jump whose way is at `at` in `code`, which will run at `there`, go to `to`. machine_jump writes one, and says how long it is. 0: that's too far. */
int machine_aim(uint8_t *code, size_t at, const uint8_t *there, const uint8_t *to);
int machine_jump(uint8_t jump[8], const uint8_t *there, const uint8_t *to);
/* How often code without calls may still fill up its fuel by itself. */
int32_t *machine_rounds(u64 *q);
/* How often code has used up its fuel. */
u32 *machine_polls(u64 *q);
struct Opt **machine_opt(u64 *q, u32 n);
