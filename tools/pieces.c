/* Flashwright: machine code for functions that run often, in pieces: one for each usual instruction and kind of operands. tools/pieces.py compiles this file for x64
 * and arm64 and writes the code down in pkg/loops/c/pieces_x64.h and pieces_a64.h. machine.c copies them one after the other and fills in the operands. So a processor's
 * instructions are written by a compiler, and what the pieces do is what quick.c does, with the same values.h.
 *
 * A piece ends with a jump: to the next one (`next`), to where its instruction jumps (`target`), or out (`leave`), which puts the machine aside and has quick.c go on
 * with that very instruction. Everything a script can see is in its frame all the time, so a function can be entered and left before any instruction. */
/* `%` of doubles is a function, which `arith` can't call here. */
#define MOD(l, r) EMPTY
#define SLOW static inline __attribute__((always_inline, unused))
#include "quick.h"
#include "values.h"

/* What the machine keeps in registers. X, Y and Z are for shared pieces. */
#define STATE u64 *S, u64 *H, u64 *q, const char *sites, Frame *f, int64_t fuel, u64 X, u64 Y, u64 Z
#define KEEP S, H, q, sites, f, fuel
#define KIND __attribute__((preserve_none))
#define PIECE(name) KIND void p_##name(STATE); KIND void p_##name(STATE)
typedef KIND void (*Code)(STATE);
/* Where a piece goes on. The linker in tools/pieces.py knows these names. */
KIND void next(STATE); KIND void target(STATE); KIND void other(STATE); KIND void leave(STATE); KIND void do_call(STATE); KIND void do_tail(STATE); KIND void do_new(STATE); KIND void do_ret(STATE);
/* Their last three mean nothing to most, and the compiler may leave anything there: tools/pieces.py tells it so with -no-enable-noundef-analysis. */
#define JUMP(to) do { u64 any_; __attribute__((musttail)) return to(KEEP, any_, any_, any_); } while (0)
#define WITH(to, x, y, z) __attribute__((musttail)) return to(KEEP, x, y, z)
#define STEP JUMP(next)
#define GO JUMP(target)
#define END JUMP(leave)
/* Operands. `a`, `b` and `c` are registers, as bytes from S; `n` and `m` are numbers; `hi` and `lo` are a constant's halves. */
extern char hole_a[], hole_b[], hole_c[], hole_n[], hole_m[], hole_hi[], hole_lo[];
#define HOLE(h) ((uintptr_t)hole_##h)
#define NUM(h) ((u32)HOLE(h))
#define R(h) (*(u64 *)((char *)S + HOLE(h)))
#define CONST ((u64)NUM(hi) << 32 | NUM(lo))
#define SITE ((const Site *)(sites + HOLE(n)))

/* Functions that a piece can't do without, called by the C compiler's rules, those of Linux on every x64 system. */
#ifdef __x86_64__
#define HELPER __attribute__((sysv_abi))
#else
#define HELPER
#endif
typedef HELPER u64 (*Help)(u64 *q, u64 a, u64 b, u64 c);
#define HELP(which, a, b, c) ((Help)q[which])(q, (u64)(a), (u64)(b), (u64)(c))

/* From C: `HERE` is the code to run. Returns what left it, and then PC, BASE, FRAME and FUEL say where it is. */
HELPER void p_enter(u64 *q) { ((Code)q[Q_HERE])((u64 *)q[Q_BASE], (u64 *)q[Q_HEAP], q, (const char *)q[Q_SITES] + (u64)((Frame *)q[Q_FRAME])->first_site * sizeof(Site), (Frame *)q[Q_FRAME], (int32_t)q[Q_FUEL], 0, 0, 0); }
PIECE(leave) { q[Q_PC] = X; q[Q_BASE] = (u64)S; q[Q_FRAME] = (u64)f; q[Q_FUEL] = (u64)fuel; }
/* One for each instruction that may have to leave, out of the way. */
PIECE(leave_at) { WITH(leave, NUM(n), Y, Z); }
PIECE(jump) { GO; }

/* The right operand: a register, an integer, a double, or any other constant. */
#define REGISTER R(c)
#define INTEGER INTV(NUM(n))
#define DOUBLE ({ u64 d_ = CONST; if (IS_INT(d_) || !IS_NUM(d_)) __builtin_unreachable(); d_; })
#define BINARY(name, k, kind, right) PIECE(name##_##kind) { u64 x = R(b), y = right; u64 v = arith(k, x, y); if (UNLIKELY(v == EMPTY)) END; R(a) = v; STEP; }
#define ADD(kind, right) PIECE(add_##kind) { u64 x = R(b), y = right; u64 v = arith(0, x, y); if (UNLIKELY(v == EMPTY) && (v = HELP(Q_SAME, 0, x, y)) == EMPTY) END; R(a) = v; STEP; }
ADD(r, REGISTER) ADD(i, INTEGER) ADD(d, DOUBLE) ADD(k, CONST)
#define BINARIES(name, k) BINARY(name, k, r, REGISTER) BINARY(name, k, i, INTEGER) BINARY(name, k, d, DOUBLE)
BINARIES(sub, 1) BINARIES(mul, 2) BINARIES(div, 3) BINARIES(shl, 6) BINARIES(sar, 7) BINARIES(shr, 8) BINARIES(and, 9) BINARIES(or, 10) BINARIES(xor, 11)
#define REMAINDER(kind, right) PIECE(mod_##kind) { u64 x = R(b), y = right; u64 v = arith(4, x, y); if (UNLIKELY(v == EMPTY)) { if (!IS_NUM(x) || !IS_NUM(y)) END; v = HELP(Q_MOD, x, y, 0); } R(a) = v; STEP; }
REMAINDER(r, REGISTER) REMAINDER(i, INTEGER) REMAINDER(d, DOUBLE)
/* Comparing. Two numbers are done here, the rest of `==` to `!==` by a function. */
INLINE u64 compare(const u64 *H, u64 *q, u32 k, u64 x, u64 y) { (void)H; u64 v = arith(k, x, y); return LIKELY(v != EMPTY) || (IS_NUM(x) && IS_NUM(y)) ? v : HELP(Q_SAME, k, x, y); }
#define COMPARE(name, k, kind, right) PIECE(name##_##kind) { u64 v = compare(H, q, k, R(b), right); if (UNLIKELY(v == EMPTY)) END; R(a) = v; STEP; } \
    PIECE(j##name##_##kind) { u64 v = compare(H, q, k, R(a), right); if (UNLIKELY(v == EMPTY)) END; if (v == FALSEV) GO; STEP; }
#define COMPARES(name, k) COMPARE(name, k, r, REGISTER) COMPARE(name, k, i, INTEGER) COMPARE(name, k, d, DOUBLE)
COMPARES(eq, 12) COMPARES(ne, 13) COMPARES(seq, 14) COMPARES(sne, 15) COMPARES(lt, 16) COMPARES(le, 17) COMPARES(gt, 18) COMPARES(ge, 19)
COMPARE(eq, 12, k, CONST) COMPARE(ne, 13, k, CONST) COMPARE(seq, 14, k, CONST) COMPARE(sne, 15, k, CONST)
INLINE int missing(const u64 *H, u64 x) { return NULLISH(x) || (IS_OBJ(x) && CLASS(H[(u32)x]) == C_HOST_ALL); }
PIECE(jeq_null) { if (!missing(H, R(a))) GO; STEP; }
PIECE(jne_null) { if (missing(H, R(a))) GO; STEP; }
PIECE(jseq_null) { if (R(a) != NULLV) GO; STEP; }
PIECE(jsne_null) { if (R(a) == NULLV) GO; STEP; }

PIECE(mov) { R(a) = R(b); STEP; }
PIECE(load) { R(a) = CONST; STEP; }
PIECE(load_int) { R(a) = INTEGER; STEP; }
PIECE(arg) { R(a) = NUM(n) < f->argc ? ((u64 *)q[Q_STACK])[f->args + NUM(n)] : UNDEFINED; STEP; }
PIECE(neg) { u64 x = R(b); if (IS_INT(x) && (u32)x & 0x7FFFFFFF) R(a) = INTV(-(int32_t)x); else if (IS_NUM(x)) { double d = num(x); u64 v; COPY(v, d); v ^= 1ull << 63; __asm__("" : "+r"(v)); COPY(d, v); R(a) = numv(d); } else END; STEP; }
PIECE(plus) { u64 x = R(b); if (!IS_NUM(x)) END; R(a) = x; STEP; }
PIECE(not) { R(a) = BOOLV(!holds(H, R(b))); STEP; }
PIECE(flip) { u32 i; u64 x = R(b); if (!IS_NUM(x) || !bits_of(x, &i)) END; R(a) = INTV(~i); STEP; }
PIECE(void) { R(a) = UNDEFINED; STEP; }
PIECE(more) { int32_t n; u64 v = R(b); if (!IS_INT(v) || __builtin_add_overflow((int32_t)v, 1, &n)) END; R(a) = INTV(n); STEP; }
PIECE(less) { int32_t n; u64 v = R(b); if (!IS_INT(v) || __builtin_sub_overflow((int32_t)v, 1, &n)) END; R(a) = INTV(n); STEP; }
PIECE(to_key) { u64 v = R(b); if (!is_key(H, v)) END; R(a) = v; STEP; }
PIECE(clear) { R(a) = UNDEFINED; STEP; }
PIECE(clear_empty) { R(a) = EMPTY; STEP; }
/* Out of scopes that closures keep, unless something has to be cleaned up first. */
PIECE(exit) { if ((u32)q[Q_HANDLERS] > f->handler + NUM(m)) END; S[1] = R(a); GO; }
PIECE(check) { if (R(a) == EMPTY) END; STEP; }
PIECE(coercible) { if (NULLISH(R(a))) END; STEP; }

/* Jumps, and the same backwards, where a loop pays for its turns. */
#define BRANCH(name, test) PIECE(name) { u64 v = R(a); if (test) GO; STEP; } PIECE(name##_back) { u64 v = R(a); if (test) { if (fuel <= 1) END; fuel--; GO; } STEP; }
BRANCH(jf, !holds(H, v)) BRANCH(jt, holds(H, v)) BRANCH(jnull, NULLISH(v)) BRANCH(jdef, v != UNDEFINED) BRANCH(jempty, v == EMPTY)
PIECE(jump_back) { if (fuel <= 1) END; fuel--; GO; }
#define COUNTING(name, right, limit, by, test) PIECE(name) { u64 v = R(a), r = right; if (fuel <= 1 || !IS_INT(v) || (int32_t)v == limit || !IS_INT(r)) END; int32_t n = (int32_t)v + by; R(a) = INTV(n); fuel--; if (LIKELY(n test (int32_t)r)) GO; STEP; }
COUNTING(loop_lt_r, REGISTER, INT32_MAX, 1, <) COUNTING(loop_lt_i, INTEGER, INT32_MAX, 1, <) COUNTING(loop_gt_r, REGISTER, INT32_MIN, -1, >) COUNTING(loop_gt_i, INTEGER, INT32_MIN, -1, >)
PIECE(switch) { WITH(((Code)HELP(Q_SWITCH, R(a), NUM(n), f)), 0, 0, 0); }

/* Variables of scopes: `b` levels out, at `n` bytes of the scope's cell. */
#define WORD_AT(e) (*(u64 *)((char *)(H + (e)) + HOLE(n)))
#define OUT1 e = (u32)H[e + 2];
#define OUT2 OUT1 OUT1
#define OUT3 OUT2 OUT1
#define OUTM for (u32 i = NUM(m); i; i--) OUT1
#define SCOPED(name, way) PIECE(get_##name) { u32 e = (u32)S[1]; way u64 v = WORD_AT(e); if (UNLIKELY(v == EMPTY)) END; R(a) = v; STEP; } \
    PIECE(set_##name) { u32 e = (u32)S[1]; way if (WORD_AT(e) == EMPTY) END; WORD_AT(e) = R(a); STEP; } PIECE(init_##name) { u32 e = (u32)S[1]; way WORD_AT(e) = R(a); STEP; }
SCOPED(scope0, ) SCOPED(scope1, OUT1) SCOPED(scope2, OUT2) SCOPED(scope3, OUT3) SCOPED(scope, OUTM)
/* The variables behind the first ENV_INLINE of a scope, which are in a list. A bundle's whole program is in such a scope. */
#define FAR_AT(e) (*(u64 *)((char *)(H + (u32)(H[(e) + 1] >> 32)) + HOLE(n)))
#define FAR(name, way) PIECE(get_##name) { u32 e = (u32)S[1]; way u64 v = FAR_AT(e); if (UNLIKELY(v == EMPTY)) END; R(a) = v; STEP; } \
    PIECE(set_##name) { u32 e = (u32)S[1]; way u64 *at = &FAR_AT(e); if (*at == EMPTY) END; *at = R(a); STEP; } PIECE(init_##name) { u32 e = (u32)S[1]; way FAR_AT(e) = R(a); STEP; }
FAR(far0, ) FAR(far1, OUT1) FAR(far2, OUT2) FAR(far3, OUT3) FAR(far, OUTM)
#define LOOP_ENV(name, way) PIECE(loop_##name) { u64 v = R(a); if (UNLIKELY(fuel <= 1 || !IS_INT(v) || (int32_t)v == INT32_MAX)) STEP; u32 e = (u32)S[1]; way u64 r = WORD_AT(e); if (UNLIKELY(!IS_INT(r))) STEP; \
    int32_t n = (int32_t)v + 1; R(a) = INTV(n); R(b) = r; fuel--; if (LIKELY(n < (int32_t)r)) GO; JUMP(other); }
LOOP_ENV(scope0, ) LOOP_ENV(scope1, OUT1) LOOP_ENV(scope2, OUT2) LOOP_ENV(scope, OUTM)
PIECE(out) { R(a) = H[(u32)R(a) + 2]; STEP; }
/* Top-level names, in the script's scope or the global object. */
INLINE u32 top_fast(const u64 *H, u64 *q, const u64 *S, int read) {
    const NameIC *n = (const NameIC *)(q[Q_NAMES] + NUM(n)); u32 e = (u32)q[Q_LEXICAL], shape;
    if (LIKELY(q[Q_NAMES] && !NUM(m) && (shape = n->scope) && (u32)H[e] == shape && (read ? !n->accessor : n->writable) && !n->module)) {
        if (n->owner) { e = (u32)q[Q_GLOBAL]; shape = n->owner; }
        const Shape *s = (const Shape *)q[Q_SHAPES] + shape;
        if (LIKELY((u32)H[e] == shape && n->slot < s->inline_slots)) return e + 2 + s->hidden + n->slot;
    }
    return (u32)HELP(Q_TOP_PLACE, S, NUM(n), NUM(m) | (u32)read << 31);
}
PIECE(top) { u64 v; u32 p = top_fast(H, q, S, 1); if (UNLIKELY(!p || (v = H[p]) == EMPTY)) END; R(a) = v; STEP; }
PIECE(set_top) { u32 p = top_fast(H, q, S, 0); if (UNLIKELY(!p || H[p] == EMPTY)) END; H[p] = R(a); STEP; }

/* Properties and elements. */
PIECE(get) { const Site *s = SITE; u64 o = R(b), v; if (LIKELY(IS_OBJ(o) && s->shapes[0] == (u32)H[(u32)o] && s->inline_offset)) { R(a) = H[(u32)o + s->inline_offset]; STEP; } if ((v = HELP(Q_READ, s, o, 0)) == EMPTY) END; R(a) = v; STEP; }
PIECE(put) {
    const Site *s = SITE; u64 o = R(b); if (UNLIKELY(!IS_OBJ(o))) END;
    if (LIKELY(s->shapes[0] == (u32)H[(u32)o] && s->inline_offset && !(s->watched & 16))) { H[(u32)o + s->inline_offset] = R(a); STEP; }
    u64 p = HELP(Q_WRITE, s, o, 0); if (!p) END; H[p] = R(a); STEP;
}
PIECE(index) {
    u64 i = R(c), o = R(b), v; u32 list;
    if (LIKELY(IS_INT(i) && IS_OBJ(o) && CLASS(H[(u32)o]) == C_ARRAY && (list = (u32)H[(u32)o + 1], (u32)i < (u32)H[list]) && (v = H[list + 1 + (u32)i]) != EMPTY)) { R(a) = v; STEP; }
    if ((v = HELP(Q_INDEX, o, i, 0)) == EMPTY) END; R(a) = v; STEP;
}
PIECE(set_index) {
    u64 i = R(c), o = R(b); u32 list;
    if (LIKELY(IS_INT(i) && IS_OBJ(o) && CLASS(H[(u32)o]) == C_ARRAY && (list = (u32)H[(u32)o + 1], (u32)i < (u32)H[list]) && H[list + 1 + (u32)i] != EMPTY && !(H[(u32)o] & HF_FROZEN))) { H[list + 1 + (u32)i] = R(a); STEP; }
    if (!HELP(Q_SET_INDEX, o, i, R(a))) END; STEP;
}
/* New objects and the rest of makes.h. */
PIECE(make) { u64 v = HELP(Q_EXTRA, S, NUM(n), f); if (UNLIKELY(v == EMPTY)) END; R(a) = v; STEP; }
PIECE(next) { u64 v = HELP(Q_EXTRA, S, NUM(n), f); if (UNLIKELY(v == EMPTY)) END; R(a) = v == NOTHING ? EMPTY : v; STEP; }

/* Calls. X: the window of the call in bytes from S, and above that how many arguments; Y: the register for the value in bytes, 1 more when the instruction has 4 words,
 * and above that the place of the instruction. The function and its receiver are in the window. That is only for the call, so a piece that leaves may have written there. */
#define CALL(to, args) WITH(to, (u64)NUM(m) << 32 | (u32)(args), (u64)NUM(n) << 32 | (u32)HOLE(a), 0)
#define CALLS(name, to) \
    PIECE(call##name) { CALL(to, HOLE(b)); } \
    PIECE(bare##name) { *(u64 *)((char *)S + HOLE(b) + 8) = UNDEFINED; CALL(to, HOLE(b)); } \
    PIECE(invoke##name) { \
        const Site *s = (const Site *)(sites + HOLE(c)); u64 o = R(b), v; \
        if (LIKELY(IS_OBJ(o) && s->shapes[0] == (u32)H[(u32)o] && s->inline_offset)) v = H[(u32)o + s->inline_offset]; else if ((v = HELP(Q_READ, s, o, 0)) == EMPTY) END; \
        u64 *W = S + s->scratch; W[0] = v; W[1] = o; if (NUM(m)) W[2] = S[s->parameter - 1]; CALL(to, s->scratch * 8); \
    }
CALLS(, do_call) CALLS(_tail, do_tail)
PIECE(new) { CALL(do_new, HOLE(b)); }
#define ENTRY(n) ((const Entry *)q[Q_ENTRIES] + (n))
/* What both kinds need to know. */
#define CALLEE \
    u64 *W = (u64 *)((char *)S + (u32)X), fn = W[0], on = W[1]; u32 argc = (u32)(X >> 32), n; const Entry *e; \
    if (UNLIKELY(!IS_OBJ(fn))) WITH(leave, Y >> 32, 0, 0); \
    if (UNLIKELY(CLASS(H[(u32)fn]) != C_FUNCTION)) { \
        u64 v = HELP(Q_NATIVE, W, argc, 0); if (v == EMPTY) WITH(leave, Y >> 32, 0, 0); \
        *(u64 *)((char *)S + (u32)(Y & 0xFFFFFFF8)) = v; e = ENTRY(f->func); WITH(((Code)(e->code + e->pos[(u32)(Y >> 32) + (Y & 1 ? 4 : 1) - e->pc])), 0, 0, 0); \
    } \
    if (UNLIKELY((n = (u32)H[(u32)fn + 2]) >= q[Q_ENTRIES_N])) WITH(leave, Y >> 32, 0, 0); \
    e = ENTRY(n); u32 is = e->flags; \
    if (UNLIKELY(!e->code || !(is & F_READY) || e->unit != (u32)q[Q_UNIT] || fuel <= 1)) WITH(leave, Y >> 32, 0, 0); \
    if (is & F_ARROW) on = is & F_MODULE ? UNDEFINED : BITS(T_OBJECT) | q[Q_GLOBAL]; \
    else if (!(is & F_STRICT) && !IS_OBJ(on)) { if (!NULLISH(on)) WITH(leave, Y >> 32, 0, 0); on = BITS(T_OBJECT) | q[Q_GLOBAL]; } \
    u64 *stack = (u64 *)q[Q_STACK]; u32 copied = is & 255; if (copied > argc) copied = argc;
#define BEGIN(window_, top, dst_, how, target) \
    S = stack + (top); S[0] = UNDEFINED; S[1] = H[(u32)fn + 3]; S[2] = on; S[3] = fn; S[4] = target; for (u32 i = 0; i < copied; i++) S[5 + i] = W[2 + i]; \
    q[Q_TOP] = (top) + e->regs; *f = (Frame){window_, (u32)(W - stack) + 2, (u32)q[Q_HANDLERS], e->pc + copied, top, n, dst_, argc, how, (u32)q[Q_REALM], target, (how) ? (u32)q[Q_REALM] : 0, e->first_site}; \
    sites = (const char *)q[Q_SITES] + (u64)e->first_site * sizeof(Site); WITH(((Code)(e->code + e->pos[copied])), 0, 0, 0)
PIECE(do_call) {
    CALLEE u32 top = (u32)q[Q_TOP]; if (UNLIKELY(top + e->regs > q[Q_ROOM] || (u64)f >= q[Q_LAST_FRAME])) WITH(leave, Y >> 32, 0, 0);
    fuel--; f->pc = (u32)(Y >> 32) + (Y & 1 ? 4 : 1); f++; u32 dst = (u32)(S - stack) + ((u32)Y >> 3); BEGIN(NIL, top, dst, 0, UNDEFINED);
}
PIECE(do_new) {
    u64 *W = (u64 *)((char *)S + (u32)X), fn = W[0], on; u32 argc = (u32)(X >> 32), n; const Entry *e;
    if (UNLIKELY(!IS_OBJ(fn) || CLASS(H[(u32)fn]) != C_FUNCTION || (n = (u32)H[(u32)fn + 2]) >= q[Q_ENTRIES_N])) WITH(leave, Y >> 32, 0, 0);
    e = ENTRY(n); u32 is = e->flags, top = (u32)q[Q_TOP];
    if (UNLIKELY(!e->code || e->unit != (u32)q[Q_UNIT] || fuel <= 1 || top + e->regs > q[Q_ROOM] || (u64)f >= q[Q_LAST_FRAME] || (on = HELP(Q_INSTANCE, fn, is, 0)) == EMPTY)) WITH(leave, Y >> 32, 0, 0);
    u64 *stack = (u64 *)q[Q_STACK]; u32 copied = is & 255; if (copied > argc) copied = argc;
    fuel--; f->pc = (u32)(Y >> 32) + (Y & 1 ? 4 : 1); f++; u32 dst = (u32)(S - stack) + ((u32)Y >> 3); BEGIN(NIL, top, dst, FRAME_CONSTRUCT, fn);
}
/* The value of this call is what its caller returns, so its frame takes the caller's place. */
PIECE(do_tail) {
    if (UNLIKELY(f->flags || f->handler != (u32)q[Q_HANDLERS])) WITH(do_call, X, Y, 0);
    CALLEE u32 window = f->window == NIL ? f->base : f->window, top = window + argc + 2; if (UNLIKELY(top + e->regs > q[Q_ROOM])) WITH(leave, Y >> 32, 0, 0);
    fuel--; u64 *t = stack + window; for (u32 i = 0; i < argc + 2; i++) t[i] = W[i]; W = t; u32 dst = f->dst; BEGIN(window, top, dst, 0, UNDEFINED);
}
PIECE(ret) { WITH(do_ret, R(a), NUM(n), 0); }
PIECE(do_ret) {
    const Entry *e;
    if (UNLIKELY(f->flags)) { if (f->flags != FRAME_CONSTRUCT) WITH(leave, Y, 0, 0); if (!IS_OBJ(X)) { if (X != UNDEFINED || S[2] == EMPTY) WITH(leave, Y, 0, 0); X = S[2]; } }
    if (UNLIKELY((u64)f <= q[Q_FIRST_FRAME] || f->handler != (u32)q[Q_HANDLERS] || f[-1].realm != (u32)q[Q_REALM] || f[-1].func >= q[Q_ENTRIES_N])) WITH(leave, Y, 0, 0);
    e = ENTRY(f[-1].func); if (UNLIKELY(!e->code || e->unit != (u32)q[Q_UNIT])) WITH(leave, Y, 0, 0);
    u64 *stack = (u64 *)q[Q_STACK]; stack[f->dst] = X; q[Q_TOP] = f->window == NIL ? f->base : f->window; f--;
    S = stack + f->base; sites = (const char *)q[Q_SITES] + (u64)f->first_site * sizeof(Site); WITH(((Code)(e->code + e->pos[f->pc - e->pc])), 0, 0, 0);
}
