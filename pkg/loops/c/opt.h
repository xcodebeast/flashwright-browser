/* Flashwright: functions and loops that ran a lot, compiled as a whole: each read and check once as long as nothing changed it, and numbers without tags. machine.c's code of the same
 * function stays and goes on wherever something isn't as expected: then the frame gets all values, and it's a jump.
 *
 * A function that keeps running out of fuel is watched for a while by quick.c, which notes what its instructions work on. Notes are only guesses: the code checks them. */
#pragma once
#include "machine.h"
/* What each operand and result of an instruction was: bits of SEEN_*. KIND: what was indexed, 1 for an array, 2 + its kind for a typed array, 255 for several. HEAD: of the loop that starts there, counted from 1: `Opt.heads` has what each register was.
 * SEEN: 1, and FAILED once a check for it did, HARD when that wasn't all: then it's done as the template code does it, and OUTSIDE when that leaves, too: then wherever that goes. TARGET: the cell of the function that a call calls, or 1 for several; then A and C are its first two arguments. */
typedef struct { uint8_t a, b, c, r, kind, seen; uint16_t head; uint32_t target; } Note;
enum { SEEN_INT = 1, SEEN_DOUBLE = 2, SEEN_NUMBER = 3, SEEN_BOOL = 4, SEEN_OBJECT = 8, SEEN_STRING = 16, SEEN_NULL = 32, SEEN_OTHER = 64, SEEN_EMPTY = 128 };
enum { FAILED = 2, HARD = 4, OUTSIDE = 8, UNITS = 6, KIND_ARRAY = 1, KIND_TYPED = 2, KIND_SEVERAL = 255 };
/* LEFT: how often its code may still leave before it's made anew. WHY: the instruction where it did so last, and WHAT: the register that was something else than at the start of the loop, or NIL. AT: the one where it's entered, whose template code starts with a jump here and was BYTES. PLACES: pairs of an
 * instruction and the offset from CODE where it goes on there. */
typedef struct { int32_t left; u32 why, what, at, places_n, since; u64 code; u32 *places; uint8_t bytes[8], size; } Unit;
/* CODE and POS: the template code. LEFT: instructions that are still watched, for code from AT on. STARTS: how often the function began meanwhile. NEAR: checks stay in loops. WANT: an instruction that code left for because it was never seen: it's watched up to MORE times as long until it is. */
typedef struct Opt {
    u64 code; u32 *pos; Note *notes; uint8_t *heads; u32 words, regs, from, begin, ticks, tries, left, at, starts, heads_n, last; u64 last_frame; Unit units[UNITS]; Unit *unit; u32 n, want, every; uint8_t off, near, more;
} Opt;
/* The function of frame `f` has used up its fuel at `ip`. */
void opt_tick(u64 *q, const Frame *f, const u32 *ip, const u64 *S);
/* Notes the instruction at `ip` of a function that is watched, which has no machine code meanwhile. 1: that's over. */
void opt_note(u64 *q, const Frame *f, const u64 *S, const u32 *ip);
void opt_free(Opt *o);
/* In quick.c, which has makes.h: what built-in function the cell `fn` is, as `native` there counts them, and what strings have whose characters are bytes at a place of their own. */
u32 opt_native(const u64 *q, u32 fn);
extern const u32 opt_text_flags;
void opt_now(u64 *q, const Frame *f, const u32 *ip);
static inline const uint8_t *opt_template(const Opt *o, u32 pc) { return (const uint8_t *)(uintptr_t)(o->code + o->pos[pc - o->from]); }
/* Fuel that runs out this often makes a function worth it. fwlp_opt(0), for tests: each is, at once, after a short look. */
extern const int8_t opt_whole[]; /* Registers for values, up to -1. None when there is no optimizer for this processor. */
extern u32 opt_heat;
/* For tests: every n-th check that the compiler writes fails. */
extern u32 opt_fail;
