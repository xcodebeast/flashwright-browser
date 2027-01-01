/* Flashwright: the usual instructions of a script when what they work on is as usual: numbers, variables, properties at known places, elements of arrays, calls
 * of plain functions. `dispatch` in pkg/engine/js/interpreter.blood does all the rest, can do all of this as well, and says what is right. An instruction that
 * isn't as usual ends this loop before it has changed anything.
 *
 * Nothing here can move memory: new objects only take room that is there already (makes.h), and it never compiles or calls out. So every address stays in a
 * register, and each instruction jumps straight to the next one's code. There are no checks of bounds: registers and places come from the compiler and the inline caches. Tests and a page whose coverage
 * is recorded run in `dispatch` alone, which checks every access. */
#include <stddef.h>
#include "machine.h"
#include "makes.h"
#include "loops.h"
#ifdef __clang__
/* The table of jumps first says `out` for everything. */
#pragma clang diagnostic ignored "-Winitializer-overrides"
#endif

uint64_t fwlp_quick(uint64_t *q, uint64_t words) {
    if (words == 1) { machine_free((Machine *)q[0]); return 0; }
    if (words == JOB_WORDS) return fwlp_job(q);
    u64 *const H = (u64 *)q[Q_HEAP], *const stack = (u64 *)q[Q_STACK]; const u32 *const code = (const u32 *)q[Q_CODE]; const u64 *const K = (const u64 *)q[Q_CONSTS];
    Frame *f = (Frame *)q[Q_FRAMES] + q[Q_FRAMES_N] - 1; const u32 *ip = code + q[Q_PC]; u64 *S = stack + f->base; const Site *sites = (const Site *)q[Q_SITES] + f->first_site;
    int32_t fuel = (int32_t)q[Q_FUEL]; const u32 epoch = (u32)q[Q_EPOCH]; u32 ins, place; u64 v;
    /* Machine code of the function that runs, or NULL, and how many turns are left until somebody looks whether it should have some. */
    Entry *mine; const u32 *pos; int32_t heat = (int32_t)q[Q_HEAT]; const u64 *const marks = (const u64 *)q[Q_MARKS];
#define KNOWN(n) do { mine = (n) < q[Q_ENTRIES_N] ? (Entry *)q[Q_ENTRIES] + (n) : NULL; pos = mine && mine->code ? mine->pos : NULL; } while (0)
    static const void *const go[256] = { [0 ... 255] = &&out,
#define BOTH(op, name) [op] = &&n_##name, [op | 128] = &&w_##name
        BOTH(O_MOV, MOV), BOTH(O_LOAD, LOAD), BOTH(2, ADD), BOTH(3, SUB), BOTH(4, MUL), BOTH(5, DIV), BOTH(6, MOD), BOTH(8, SHL), BOTH(9, SAR), BOTH(10, SHR), BOTH(11, AND), BOTH(12, OR), BOTH(13, XOR),
        BOTH(14, EQ), BOTH(15, NE), BOTH(16, SEQ), BOTH(17, SNE), BOTH(18, LT), BOTH(19, LE), BOTH(20, GT), BOTH(21, GE), BOTH(O_UN, UN), BOTH(O_JMP, JMP), BOTH(O_JF, JF), BOTH(O_JT, JT), BOTH(O_JNULL, JNULL),
        BOTH(O_JDEF, JDEF), BOTH(O_JEMPTY, JEMPTY), BOTH(O_GET, GET), BOTH(O_PUT, PUT), BOTH(O_INDEX, INDEX), BOTH(O_SETINDEX, SETINDEX), BOTH(O_CALL, CALL), BOTH(O_BARE_CALL, BARE_CALL), BOTH(O_INVOKE, INVOKE),
        BOTH(O_RET, RET), BOTH(O_ARG, ARG), BOTH(O_LEAVE, LEAVE), BOTH(O_TO_KEY, TO_KEY), BOTH(O_AS_NUM, AS_NUM), BOTH(O_UPDATE, UPDATE), BOTH(O_CLEAR, CLEAR), BOTH(O_TOP, TOP), BOTH(O_SET_TOP, SET_TOP),
        BOTH(O_SCOPED, SCOPED), BOTH(O_SET_SCOPED, SET_SCOPED), BOTH(O_COERCIBLE, COERCIBLE), BOTH(O_LOOP_LT, LOOP_LT), BOTH(O_STEP_LOCAL, STEP_LOCAL), BOTH(O_JFCMP, JFCMP), BOTH(O_NEW, NEW),
        BOTH(O_ENV, MAKE), BOTH(O_OBJECT, MAKE), BOTH(O_RECORD, MAKE), BOTH(O_ARRAY, MAKE), BOTH(O_APPEND, MAKE), BOTH(O_CLOSURE, MAKE), BOTH(O_NEXT, MAKE), BOTH(O_ITER, MAKE), BOTH(O_CLOSE_ITER, MAKE), BOTH(O_RESUME, MAKE), BOTH(O_REENV, MAKE), BOTH(O_FOR_KEYS, MAKE),
        BOTH(O_TRY, MAKE), BOTH(O_FINALLY, MAKE), BOTH(O_END_TRY, MAKE), BOTH(O_TO_TEXT, MAKE), BOTH(O_ENUM_NEXT, ENUM), BOTH(O_INSTANCEOF, MAKE), BOTH(O_IN, MAKE), BOTH(O_DEFINE, MAKE), BOTH(O_COPY, MAKE), BOTH(O_INIT_INSTANCE, MAKE), BOTH(O_REST, MAKE), BOTH(O_SPREAD, MAKE), BOTH(O_CALL_LIST, CALL_LIST), BOTH(O_TO_ARGS, MAKE), BOTH(O_EXIT, EXIT), [O_RARE | 128] = &&w_RARE };
#define NEXT do { ins = *ip; goto *go[ins & 255]; } while (0)
#define GO(to) do { ip = code + (to); NEXT; } while (0)
#define END goto out
/* A jump back of a loop that has code of its own. */
#define MARKED(at) (UNLIKELY(marks != NULL) && marked(marks, (u32)((at) - code)))
/* A loop's next turn. */
#define BACK(to) do { fuel--; ip = code + (to); if (pos) goto machine; if (UNLIKELY(--heat < 0)) goto hot; NEXT; } while (0)
#define FUNC(n) ((const Func *)(q[Q_FUNCS] + (n) * q[Q_FUNC_BYTES]))
    /* What a call needs; then `call`. */
    u32 args, argc, to, param, under = NIL; u64 fn, on;
    q[Q_LOOP] = machine_heat ? 0 : 2;
    if (UNLIKELY(q[Q_FRESH])) { if (q[Q_FRESH] <= q[Q_ENTRIES_N]) machine_drop(q, (u32)q[Q_FRESH] - 1); q[Q_FRESH] = 0; }
    KNOWN(f->func); if (pos) goto machine;
    if (UNLIKELY((heat -= 4) < 0)) goto hot;
    NEXT;
#define L(name) n_##name
#define A (ins >> 8 & 255)
#define B (ins >> 16 & 255)
#define C (ins >> 24)
#define SIZE 1
#include "quick_ops.h"
#undef L
#undef A
#undef B
#undef C
#undef SIZE
#define L(name) w_##name
#define A ip[1]
#define B ip[2]
#define C ip[3]
#define SIZE 4
#include "quick_ops.h"
#undef SIZE
w_RARE:
    switch (ins >> 8 & 255) {
        case O_LOOP_ENV: {
            u32 c = C, e, slot = c >> 24; v = S[A];
            if (fuel > 1 && IS_INT(v) && (int32_t)v != INT32_MAX) {
                e = (u32)S[1]; for (u32 i = c >> 16 & 255; i; i--) e = (u32)H[e + 2];
                u64 limit = H[env_slot(H, e, slot)];
                if (IS_INT(limit)) { int32_t n = (int32_t)v + 1; S[A] = INTV(n); S[c >> 8 & 255] = limit; if (n < (int32_t)limit) BACK(B + 5); fuel--; GO(code[B + 3]); }
            }
            ip += 4; NEXT;
        }
        case O_LOOP_GT: {
            u32 c = C; u64 r; v = S[A]; if (MARKED(ip) && fuel > 1) goto loop;
            if (fuel <= 1 || !IS_INT(v) || (int32_t)v == INT32_MIN || (c < 128 ? c : c >= 0x80000000u ? c & 0x7FFFFFFF : NIL) == A) END;
            r = c < 128 ? S[c] : c < RHS_CONST ? INTV(c - 128) : c < 0x80000000u ? K[c & ~RHS_CONST] : S[c & 0x7FFFFFFF];
            if (!IS_INT(r)) END;
            int32_t n = (int32_t)v - 1; S[A] = INTV(n); if (n > (int32_t)r) BACK(B); fuel--; ip += 4; NEXT;
        }
        case O_SUPER_CALL: {
            /* Like `apply` above: its arguments go to the top of the stack. `construct` takes them back if it can't. */
            u64 self = S[B], *W = stack + q[Q_TOP]; const u64 *from = NULL; u32 n, parent; on = S[B + 1];
            if (!IS_OBJ(self) || CLASS(H[(u32)self]) != C_FUNCTION || !IS_OBJ(on) || CLASS(H[(u32)on]) != C_FUNCTION || !(parent = SHAPES[(u32)H[(u32)self]].proto) || (n = spread(q, S[C], &from)) == NIL || q[Q_TOP] + n + 2 > q[Q_ROOM]) END;
            for (u32 i = 0; i < n; i++) W[2 + i] = from[i];
            under = (u32)q[Q_TOP]; args = (u32)(W - S); argc = n; to = A; fn = OBJ(parent); place = 4; W[0] = fn; W[1] = UNDEFINED; q[Q_TOP] += n + 2; goto construct;
        }
        case O_BIND_THIS: if (!(FUNC(f->func)->quick & F_OWN_THIS) || S[2] != EMPTY) END; S[2] = S[A]; ip += 4; NEXT;
        case O_SWITCH: {
            GO(switch_place(code, K, H, ip, S[A]));
        }
    }
    END;
call: { /* `fn` on `on`, with its window at register `args` and `argc` arguments, the only one in register `param` - 1 unless that's 0. Its value goes to register `to` of
           * this frame. `ip` is still at the call, and `place` says how long that is. */
    if (!IS_OBJ(fn)) END;
    if (UNLIKELY(CLASS(H[(u32)fn]) != C_FUNCTION)) {
        if (CLASS(H[(u32)fn]) != C_NATIVE) END;
        /* `f.call(on, ...)`: its window is that of `f`, one place further. */
        if (argc && !param && native_kind(q, fn) == NATIVE_CALL) { fn = on; on = S[++args + 1]; argc--; goto call; }
        if (argc && argc <= 2 && !param && native_kind(q, fn) == NATIVE_APPLY) { v = argc == 2 ? S[args + 3] : UNDEFINED; fn = on; on = S[args + 2]; goto listed; }
        if ((v = native(q, fn, on, param ? S + param - 1 : S + args + 2, argc)) == EMPTY) { v = UNDEFINED; goto outside; }
        S[to] = v; ip += place; NEXT;
    }
    u32 n = (u32)H[(u32)fn + 2], is; const Func *g = FUNC(n); u64 self = on;
    is = g->quick; if (!(is & F_READY) || g->unit != q[Q_UNIT] || fuel <= 1) END;
    if (is & F_ARROW) self = is & F_MODULE ? UNDEFINED : BITS(T_OBJECT) | q[Q_GLOBAL];
    else if (!(is & F_STRICT) && !IS_OBJ(on)) { if (!NULLISH(on)) END; self = BITS(T_OBJECT) | q[Q_GLOBAL]; }
    u32 window = NIL, top = (u32)q[Q_TOP], dst = (u32)(S - stack) + to; u64 *W = S + args;
    if (q[Q_FRAMES_N] >= q[Q_FRAMES_MAX]) END;
    if (under != NIL) ;
    else if (FUNC(f->func)->quick & F_STRICT && !f->flags && f->handler == q[Q_HANDLERS] && tail(code, ip + place, to)) {
        window = f->window == NIL ? f->base : f->window; top = window + argc + 2; dst = f->dst;
    }
    if (top + g->regs > q[Q_ROOM]) END;
    W[0] = fn; W[1] = on; if (param) W[2] = S[param - 1];
    fuel--;
    if (window != NIL) { u64 *t = stack + window; for (u32 i = 0; i < argc + 2; i++) t[i] = W[i]; W = t; }
    else { f->pc = (u32)(ip - code) + place; f++; q[Q_FRAMES_N]++; }
    S = stack + top; S[0] = UNDEFINED; S[1] = H[(u32)fn + 3]; S[2] = self; S[3] = fn; S[4] = UNDEFINED;
    u32 copied = is & 255; if (copied > argc) copied = argc;
    for (u32 i = 0; i < copied; i++) S[5 + i] = W[2 + i];
    q[Q_TOP] = top + g->regs;
    if (under != NIL) { window = under; under = NIL; }
    *f = (Frame){window, (u32)(W - stack) + 2, (u32)q[Q_HANDLERS], g->start + copied, top, n, dst, argc, 0, (u32)q[Q_REALM], UNDEFINED, 0, g->first_site};
    sites = (const Site *)q[Q_SITES] + g->first_site; ip = code + g->start + copied;
    mine = machine_entry(q, n); pos = NULL; if (UNLIKELY(!mine)) NEXT;
    if (mine->code) { pos = mine->pos; goto machine; }
    if ((mine->heat += HEAT_CALL) < machine_heat || mine->heat >= NO_CODE) NEXT;
    goto make;
}
outside: { /* A built-in function that isn't here, called with `new` unless `v` is undefined: everything is ready for it, so quick_loop.blood calls it and comes back behind the
            * call, and nobody looks it up twice. */
    u32 which = native_kind(q, fn); if (fuel <= 1 || which == NATIVE_CALL || which == NATIVE_APPLY) END;
    u64 *W = S + args; W[0] = fn; W[1] = on; if (param) W[2] = S[param - 1];
    fuel--; ip += place; f->pc = (u32)(ip - code);
    q[Q_OUTSIDE] = fn; q[Q_ARGS] = (u64)(W - stack) + 2; q[Q_ARGC] = argc; q[Q_TO] = (u64)(S - stack) + to; q[Q_TARGET] = v; END;
}
access: { /* `fn` is the getter of `on`, for register `to`, or the setter, which gets `v`. A getter's `v` is EMPTY. Its window goes to the top of the stack, where nobody needs what a setter gives. */
    u32 n = v != EMPTY, top = (u32)q[Q_TOP], is; u64 *W = stack + top; const Func *g; if (fuel <= 1) END;
    if (CLASS(H[(u32)fn]) == C_FUNCTION && (g = FUNC((u32)H[(u32)fn + 2]), is = g->quick, is & F_READY) && g->unit == q[Q_UNIT] && q[Q_FRAMES_N] < q[Q_FRAMES_MAX] && top + n + 2 + g->regs <= q[Q_ROOM]) {
        under = top; args = (u32)(W - S); if (n) { W[2] = v; to = args; } argc = n; param = 0; q[Q_TOP] = top + n + 2; goto call;
    }
    /* quick_loop.blood calls it, like the one at `outside`. */
    fuel--; ip += place; f->pc = (u32)(ip - code); q[Q_OUTSIDE] = fn; q[Q_ARGS] = on; q[Q_ARGC] = v; q[Q_TO] = n ? NIL : (u64)(S - stack) + to; q[Q_TARGET] = EMPTY; END;
}
listed: { /* `fn` on `on` with the arguments that `v` lists. They go to the top of the stack, and then nothing in `call` may end this any more. */
    const u64 *from = NULL; u32 n, top = (u32)q[Q_TOP], is; u64 *W = stack + top; const Func *g;
    if (!IS_OBJ(fn) || CLASS(H[(u32)fn]) != C_FUNCTION || (n = spread(q, v, &from)) == NIL) END;
    g = FUNC((u32)H[(u32)fn + 2]); is = g->quick;
    if (!(is & F_READY) || g->unit != q[Q_UNIT] || fuel <= 1 || q[Q_FRAMES_N] >= q[Q_FRAMES_MAX] || top + n + 2 + g->regs > q[Q_ROOM] || !(is & (F_ARROW | F_STRICT) || IS_OBJ(on) || NULLISH(on))) END;
    for (u32 i = 0; i < n; i++) W[2 + i] = from[i];
    under = top; args = (u32)(W - S); argc = n; param = 0; q[Q_TOP] = top + n + 2; goto call;
}
construct: { /* `fn` as the constructor of a `new` of `on`; otherwise like a call. */
#define BACK_OUT do { if (under != NIL) { q[Q_TOP] = under; under = NIL; } END; } while (0)
    if (!IS_OBJ(fn)) BACK_OUT;
    if (CLASS(H[(u32)fn]) != C_FUNCTION) { if (CLASS(H[(u32)fn]) != C_NATIVE || under != NIL || fn != on || (ins & 127) != O_NEW) BACK_OUT; on = S[args + 1]; param = 0; v = fn; goto outside; }
    u32 n = (u32)H[(u32)fn + 2], is; const Func *g = FUNC(n); is = g->quick; if (!(is & (F_CTOR | F_DERIVED)) || g->unit != q[Q_UNIT] || fuel <= 1) BACK_OUT;
    u32 top = (u32)q[Q_TOP], dst = (u32)(S - stack) + to; u64 *W = S + args;
    if (q[Q_FRAMES_N] >= q[Q_FRAMES_MAX] || top + g->regs > q[Q_ROOM] || (v = is & F_DERIVED ? EMPTY : instance(q, fn, is, on), v == EMPTY && !(is & F_DERIVED))) BACK_OUT;
    fuel--; f->pc = (u32)(ip - code) + place; f++; q[Q_FRAMES_N]++;
    S = stack + top; S[0] = UNDEFINED; S[1] = H[(u32)fn + 3]; S[2] = v; S[3] = fn; S[4] = on;
    u32 copied = is & 255; if (copied > argc) copied = argc;
    for (u32 i = 0; i < copied; i++) S[5 + i] = W[2 + i];
    q[Q_TOP] = top + g->regs;
    *f = (Frame){under, (u32)(W - stack) + 2, (u32)q[Q_HANDLERS], g->start + copied, top, n, dst, argc, FRAME_CONSTRUCT, (u32)q[Q_REALM], on, (u32)q[Q_REALM], g->first_site}; under = NIL;
    sites = (const Site *)q[Q_SITES] + g->first_site; ip = code + g->start + copied;
    mine = machine_entry(q, n); pos = NULL; if (UNLIKELY(!mine)) NEXT;
    if (mine->code) { pos = mine->pos; goto machine; }
    if ((mine->heat += HEAT_CALL) < machine_heat || mine->heat >= NO_CODE) NEXT;
}
make: /* The function has run enough. */
    if (!machine_make(q, f->func)) { mine->heat = NO_CODE; NEXT; }
    pos = mine->pos;
machine: /* On from `ip` in machine code, and after it here with an instruction that isn't for it. */
    q[Q_HERE] = mine->code + pos[(u32)(ip - code) - mine->pc]; q[Q_BASE] = (u64)S; q[Q_FRAME] = (u64)f; q[Q_FUEL] = (u64)(int64_t)fuel;
    q[Q_LAST_FRAME] = (u64)((Frame *)q[Q_FRAMES] + q[Q_FRAMES_MAX] - 1); q[Q_FIRST_FRAME] = (u64)((Frame *)q[Q_FRAMES] + q[Q_ENTRY]);
    machine_run(q);
    ip = code + q[Q_PC]; S = (u64 *)q[Q_BASE]; f = (Frame *)q[Q_FRAME]; fuel = (int32_t)q[Q_FUEL]; q[Q_FRAMES_N] = (u64)(f - (Frame *)q[Q_FRAMES]) + 1;
    sites = (const Site *)q[Q_SITES] + f->first_site; KNOWN(f->func); NEXT;
hot:
    heat = HEAT_TURNS; mine = machine_entry(q, f->func);
    if (!mine || mine->heat >= NO_CODE || (mine->heat += HEAT_TURNS) < machine_heat) NEXT;
    goto make;
loop:
    q[Q_LOOP] |= 1;
out:
    q[Q_PC] = (u64)(ip - code); q[Q_FUEL] = (u64)(int64_t)fuel; q[Q_HEAT] = (u64)(int64_t)heat;
    return 0;
}
uint64_t fwlp_quick_at(void) { return (uint64_t)(uintptr_t)fwlp_quick; }
