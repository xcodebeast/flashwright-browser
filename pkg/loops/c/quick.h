/* Flashwright: the interpreter's loop for usual instructions: quick.c. pkg/engine/js/quick_loop.blood fills these words and calls it. */
#pragma once
#include <stdint.h>
/* Words of the state. In and out: PC, TOP, FUEL, FRAMES_N, BUMP, LATIN_N, HANDLERS. From Q_OWN on they are for the C side, which finds them as it left them, like MACHINE.
 * MARKS: 0, or a bit for each instruction that is a jump back of a loop that loops.c has code for. LOOP gets 1 when one of them is next, plus 2 when everything is to be compiled at once. FRESH: a function, plus 1, whose
 * marks have changed since it got machine code. */
enum { Q_STACK, Q_HEAP, Q_CODE, Q_CONSTS, Q_SITES, Q_FUNCS, Q_FUNC_BYTES, Q_FRAMES, Q_FRAMES_N, Q_FRAMES_MAX, Q_SHAPES, Q_NAMES, Q_UNIT, Q_REALM, Q_EPOCH, Q_LEXICAL, Q_GLOBAL, Q_HANDLERS,
    Q_ENTRY, Q_ROOM, Q_LENGTH, Q_PC, Q_TOP, Q_FUEL, Q_CODE_N, Q_BUFFERS, Q_BUFFER_BYTES, Q_AT, Q_MACHINE,
    Q_BUMP, Q_BUMP_END, Q_TABLES, Q_TABLE_BYTES, Q_TRANSITIONS, Q_TRANSITIONS_N, Q_INTRINSICS, Q_NATIVES, Q_LATIN, Q_WIDE, Q_INDEX_PROTOS, Q_PROTOTYPE, Q_ARRAY_NEXT, Q_LATIN_N, Q_LATIN_MAX,
    Q_HANDLERS_AT, Q_HANDLERS_MAX, Q_MARKS, Q_LOOP, Q_FRESH, Q_OUTSIDE, Q_ARGS, Q_ARGC, Q_TO, Q_TARGET, Q_TOPS, Q_TOP_BYTES, Q_FREE, Q_RUNS, Q_RUNS_N, Q_YOUNG, Q_YOUNG_N, Q_YOUNG_MAX, Q_HANDED, Q_FROM, Q_OWN, Q_WORDS = 84 };
/* `Site`, `Frame`, `Shape`, `NameIC` and the start of `Func` of pkg/engine/js, which have C's layout for this. */
typedef struct { uint64_t key; uint32_t shapes[4], slots[4]; uint8_t next, scratch, parameter, watched; uint32_t inherited, holder, slot, epoch, inline_offset; } Site;
typedef struct { uint32_t window, args, handler, pc, base, func, dst, argc, flags, realm; uint64_t new_target; uint32_t caller_realm, first_site; } Frame;
typedef struct { uint32_t proto, table, count; uint8_t cls, flags; uint16_t words; uint8_t hidden, inline_slots, marked; } Shape;
typedef struct { uint32_t scope, owner, slot, module; uint8_t writable, accessor; } NameIC;
/* `quick`: how many arguments its frame starts with (`prefix`), the bits below, and from bit 24 on `slots`. F_READY: calls of it may run here. F_CTOR: `new` of it, too. F_ARGUMENTS: its `arguments` can be made here.
 * F_DERIVED: the constructor of a derived class; F_OWN_THIS: whose `this` is nowhere else than in its register.
 * `made`: the name that its function objects have, or 0. */
typedef struct { uint32_t unit, index, start, regs, end, first_site, scalar, quick, made; } Func;
/* F_ARROW: register 2 gets the global object, or nothing in a module. */
enum { FRAME_CONSTRUCT = 2, FRAME_RESUMED = 4, FRAME_TEST = 8, FRAME_STEP = 16, FRAME_NEXT = 32, F_READY = 256, F_STRICT = 512, F_ARROW = 1024, F_MODULE = 2048, F_CTOR = 4096, F_ARGUMENTS = 8192, F_DERIVED = 16384, F_OWN_THIS = 32768 };
_Static_assert(sizeof(Site) == 64 && sizeof(Frame) == 56 && sizeof(Shape) == 20 && sizeof(NameIC) == 20, "layouts");
/* Words from Q_OWN on. HERE, FRAME, LAST_FRAME and FIRST_FRAME are addresses for the machine code of pieces.c, as Q_FRAMES_N and the like would take it a division. */
enum { Q_HERE = Q_OWN, Q_FRAME, Q_LAST_FRAME, Q_FIRST_FRAME, Q_ENTRIES, Q_ENTRIES_N, Q_BASE, Q_READ, Q_WRITE, Q_TOP_PLACE, Q_SAME, Q_SWITCH, Q_MOD, Q_HEAT, Q_EXTRA, Q_NATIVE, Q_INSTANCE, Q_INDEX, Q_SET_INDEX, Q_OPENED, Q_END };
/* OPENED is for quick_loop.blood, which knows its place. */
_Static_assert((int)Q_END <= (int)Q_WORDS && (int)Q_OPENED == 83, "the state is too short");
/* What calls and returns need to know of a function that is machine code: CODE, or 0, and where in it each instruction is, from PC on. HEAT: how much others have run. */
typedef struct { uint64_t code; uint32_t *pos; uint32_t regs, first_site, pc, flags, unit, heat; } Entry;
/* Runs the top frame, and those it calls and returns to, up to the first instruction that isn't for here. Changes nothing for that one. With a single
 * word, which was MACHINE: gives that back. With JOB_WORDS of them: fwlp_job. */
uint64_t fwlp_quick(uint64_t *state, uint64_t words);
/* How much a function has to run before it gets machine code (machine.h): 0 for at once, and then the same for loops. */
void fwlp_heat(uint32_t n);
/* The same for the code of opt.h. */
void fwlp_opt(uint32_t heat, uint32_t fail);
/* Its address, for std.mem.enter_code: the interpreter may not call C by name. */
uint64_t fwlp_quick_at(void);
