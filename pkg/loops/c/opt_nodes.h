/* Flashwright: what opt.c makes of a function, and the code of it that loops.c writes: values that are set once (Node) by the instructions of loops.h and some more. */
#pragma once
#include <stdbool.h>
#include "loops.h"
#include "opt.h"
/* What a value is: a boxed one, an int32, a double, a truth value as 0 or 1, the cell of an object, or some other number of 64 bits. */
enum { NONE, BOXV, INTS, DBLS, BOOLS, CELL, WORD };
enum {
    N_CONST = OPS, N_WHOLE, /* like D2I_X, and not for -0 */ N_PHI, N_REG, /* x: the register of the frame */ N_KEEP, /* a goes to register x */ N_BOX, N_CELL, /* exit unless a is an object */ N_TRUTH, /* exit unless a is true or false */
    N_NOT, N_EXACT, /* exit if a is k, or isn't */ N_PLAIN, /* exit if a is a number, a string or the like */ N_SOME, /* exit if it's undefined or null */ N_ARGUMENT, /* number x */ N_TEXT, /* the cell of a string */ N_SHAPE, N_CLASS, N_FLAGS, /* exit if the cell a hasn't shape x, or class x, or has one of the flags x */ N_EPOCH,
    N_LOAD, N_LOW, N_HIGH, /* the word x after cell a, or half of it */ N_STORE, /* c goes there */ N_BOUND, /* exit unless a < b, both unsigned */ N_LIST, /* where the elements of the list a are */
    N_VIEW, /* where those of the typed array a are, of kind x & 15, plus 16 to write there */ N_COUNT, /* and how many */ N_LESS, N_MORE, /* the smaller or larger of two whole numbers */ N_CODE_AT, /* the character at b of the string a, which has none of the flags x */ N_SAME, /* a == b, of 64 bits, or k */ N_HOLDS, N_NULLISH,
    N_GROW, /* cell a gets the shape k, and c as its word x */ N_PICK, N_PLACE, /* the property of cell a in one of the `kind` ways from x on, or c goes there */
    N_J, N_J_SAME, N_J_HOLDS, N_J_NULLISH, /* ends of blocks: kind & 8 for the other way round */ N_TURN, N_LEAVE, /* on in the template code */ N_PIECE, /* this instruction as the template code does it */ N_NATIVE, /* a built-in function with the window x and k arguments */ N_CALL, /* a call, which comes back at k */ N_ALL
};
/* A, B, C: nodes, or -1. DEP: a check that has to come first. VER: of what memory it has read. */
typedef struct {
    uint8_t op, t, kind, known_as, whole; /* A double: the whole number is less than 2^whole, or 0. */ bool dead, far; /* FAR: in front of a loop. */
    int32_t a, b, c, dep, block, state; uint32_t x, gen, ver; u64 k; int32_t from, to, next, hint; int32_t reg, spill;
} Node;
typedef struct { int32_t r, node; } Kept;
typedef struct { u32 pc, at, n, what; bool counts; } Exit; /* WHAT: as in Unit. */
/* What is known of a register: its value, or -1 for the frame's, whether that is up to date, and what it can be. */
typedef struct { int32_t v; uint8_t clean, known; } Reg;
typedef struct {
    u32 pc, end, key; int32_t to, fall, term; int32_t *from; int from_n, from_cap; int32_t dom, loop; bool head, out, turn, enter; int32_t *list; int n, cap; Reg *regs; uint32_t *mem; uint32_t gen; int32_t phis, of, state_of; int32_t start, stop;
} Block;
typedef struct { int32_t head, pre, last, up; bool calls; u64 writes, regs[4]; } Loop;
/* Where a property is in cells of SHAPE. OFF: words from the cell, or from its list behind with OVERFLOW_OFFSET, or with FIXED the place itself. */
typedef struct { u32 shape, off; bool fixed; } Way;
/* Parts of memory that change apart from each other: words of cells by their place, words of lists behind cells, elements, bytes of typed arrays, shapes and flags, and where lists are and how long. ANY: a word at a fixed place. */
enum { M_WORD = 0, M_FAR = 24, M_ELEMENT = 32, M_BYTES, M_SHAPE, M_LISTS, M_ANY, M_STACK, M_KINDS, M_NEVER = 63 };
typedef struct { u32 op, a, b, c, size, to, other; bool ends; } Step;
typedef struct {
    u64 *q; const Func *f; Opt *o; const u32 *code; const u64 *K, *H; const Site *sites; u32 from, end, n_words, regs, pc, entry; int w; u64 *live; bool all, failed;
    Node *nodes; int n, cap; Block *blocks; int bn, bcap; Loop *loops; int ln, lcap; Exit *exits; int en, ecap; Kept *kept; int kn, kcap; int32_t *phi; int pn, pcap;
    Reg *r; uint32_t mem[64], gen, next; int32_t at, state, grown, grown_by; uint32_t grown_shape, grown_ver, grown_gen; int32_t table[1024];
    struct { int o, v, block; u32 off, ver, gen; } last[M_KINDS + 1]; /* What was written last to each part of memory. */
    Way *ways; int wn, wcap; float *weight; int32_t *spilled; int spills, spill_cap, *clobbers, clobbers_n, clobbers_cap; u32 used[2]; bool calling; /* Mostly calls: the registers of the template code stay as they are. */
} Made;
/* Code that isn't placed yet. OUTER: its jumps to other code. PLACES: where it goes on at an instruction with everything in the frame. */
typedef struct { u32 at; const uint8_t *to; } Outer;
typedef struct { u32 pc, at; } Resume;
typedef struct { uint8_t *p; size_t n; Outer *outer; int on, ocap; Resume *places; int places_n, pcap; u32 start; bool failed; } Made_code;
/* As opt_whole, for code that is `calling`, and for doubles. */
extern const int8_t opt_calling[];
extern const int8_t opt_real[];
/* Those that a C function leaves alone. */
extern const u32 opt_kept;
Made_code opt_emit(Made *m);
/* The instruction behind the one at `pc`, or 0 if nothing goes on there. */
u32 opt_after(const Made *m, u32 pc);
#define PUSH(list, n, cap) (((n) == (cap) ? (cap = (cap) ? (cap) * 2 : 64, list = realloc(list, (size_t)(cap) * sizeof *(list)), (void)((list) || (abort(), 0))) : (void)0), (list) + (n)++)
#define REGISTER_OF(c) ((c) < 128 ? (c) : (c) >= 0x80000000u ? (c) & 0x7FFFFFFF : NIL)

