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
