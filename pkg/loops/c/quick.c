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
#include "opt.h"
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
    Entry *mine; const u32 *pos; int32_t heat = (int32_t)q[Q_HEAT]; const u64 *const marks = opt_whole[0] >= 0 ? NULL : (const u64 *)q[Q_MARKS];
#define KNOWN(n) do { mine = (n) < q[Q_ENTRIES_N] ? (Entry *)q[Q_ENTRIES] + (n) : NULL; pos = mine ? mine->pos : NULL; } while (0)
#define ALL_OF_THEM(X) \
    X(O_MOV, MOV) X(O_LOAD, LOAD) X(2, ADD) X(3, SUB) X(4, MUL) X(5, DIV) X(6, MOD) X(8, SHL) X(9, SAR) X(10, SHR) X(11, AND) X(12, OR) X(13, XOR) X(14, EQ) X(15, NE) X(16, SEQ) X(17, SNE) \
    X(18, LT) X(19, LE) X(20, GT) X(21, GE) X(O_UN, UN) X(O_JMP, JMP) X(O_JF, JF) X(O_JT, JT) X(O_JNULL, JNULL) X(O_JDEF, JDEF) X(O_JEMPTY, JEMPTY) X(O_GET, GET) X(O_PUT, PUT) \
    X(O_INDEX, INDEX) X(O_SETINDEX, SETINDEX) X(O_CALL, CALL) X(O_BARE_CALL, BARE_CALL) X(O_INVOKE, INVOKE) X(O_RET, RET) X(O_ARG, ARG) X(O_LEAVE, LEAVE) X(O_TO_KEY, TO_KEY) \
    X(O_AS_NUM, AS_NUM) X(O_UPDATE, UPDATE) X(O_CLEAR, CLEAR) X(O_TOP, TOP) X(O_SET_TOP, SET_TOP) X(O_SCOPED, SCOPED) X(O_SET_SCOPED, SET_SCOPED) X(O_COERCIBLE, COERCIBLE) X(O_CHECK, CHECK) \
    X(O_LOOP_LT, LOOP_LT) X(O_STEP_LOCAL, STEP_LOCAL) X(O_JFCMP, JFCMP) X(O_NEW, NEW) X(O_ENV, MAKE) X(O_OBJECT, MAKE) X(O_RECORD, MAKE) X(O_ARRAY, MAKE) X(O_APPEND, MAKE) X(O_CLOSURE, MAKE) \
    X(O_NEXT, NEXT_OF) X(O_PAUSE, PAUSE) X(O_ITER, MAKE) X(O_CLOSE_ITER, MAKE) X(O_RESUME, RESUME) X(O_REENV, MAKE) X(O_FOR_KEYS, MAKE) X(O_TRY, MAKE) X(O_FINALLY, MAKE) X(O_END_TRY, MAKE) X(O_TO_TEXT, MAKE) \
    X(O_ENUM_NEXT, ENUM) X(O_INSTANCEOF, INSTANCEOF) X(O_IN, MAKE) X(O_DEFINE, MAKE) X(O_COPY, MAKE) X(O_INIT_INSTANCE, MAKE) X(O_REST, MAKE) X(O_SPREAD, MAKE) X(O_CALL_LIST, CALL_LIST) \
    X(O_TO_ARGS, MAKE) X(O_EXIT, EXIT)
#define BOTH(op, name) [op] = &&n_##name, [op | 128] = &&w_##name,
#define ONCE(op, name) [op] = &&mn_##name, [op | 128] = &&mw_##name,
    static const void *const go[256] = { [0 ... 255] = &&out, ALL_OF_THEM(BOTH) [O_RARE | 128] = &&w_RARE };
    /* For the instruction that machine code left at, which goes on behind it. */
    static const void *const once[256] = { [0 ... 255] = &&out, ALL_OF_THEM(ONCE) [O_RARE | 128] = &&w_RARE };
#define FETCH do { ins = *ip; goto *go[ins & 255]; } while (0)
#define NEXT FETCH
#define GO(to) do { ip = code + (to); NEXT; } while (0)
#define END goto out
/* A jump back of a loop that has code of its own. */
#define MARKED(at) (UNLIKELY(marks != NULL) && marked(marks, (u32)((at) - code)))
/* A loop's next turn. */
#define BACK(to) do { fuel--; ip = code + (to); if (pos) goto machine; if (UNLIKELY(--heat < 0)) goto hot; NEXT; } while (0)
#define FUNC(n) ((const Func *)(q[Q_FUNCS] + (n) * q[Q_FUNC_BYTES]))
/* `v` goes to the caller. */
#define RETURN do { \
    if (f->flags == FRAME_TEST) v = holds(H, v) ? TRUEV : FALSEV; else if (f->flags) { if (f->flags != FRAME_CONSTRUCT) { if (f->flags & (FRAME_STEP | FRAME_NEXT)) goto ended; END; } if (!IS_OBJ(v)) { if (v != UNDEFINED || (v = S[2]) == EMPTY) END; } } \
    if (q[Q_FRAMES_N] - 1 <= q[Q_ENTRY] || f[-1].realm != q[Q_REALM]) END; \
    if (!in_unit(q, FUNC(f[-1].func)->unit)) END; \
    stack[f->dst] = v; q[Q_TOP] = f->window == NIL ? f->base : f->window; f--; q[Q_FRAMES_N]--; \
    S = stack + f->base; sites = (const Site *)q[Q_SITES] + f->first_site; ip = code + f->pc; KNOWN(f->func); if (pos) goto machine; FETCH; \
} while (0)
    /* What a call needs; then `call`. */
    u32 args, argc, to, param, under = NIL, how = 0; u64 fn, on;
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
#undef L
#undef A
#undef B
#undef C
#undef SIZE
#undef NEXT
#define NEXT goto machine
#define L(name) mn_##name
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
#define L(name) mw_##name
#define A ip[1]
#define B ip[2]
#define C ip[3]
#define SIZE 4
#include "quick_ops.h"
#undef SIZE
#undef NEXT
#define NEXT do { if (pos) goto machine; FETCH; } while (0)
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
    is = g->quick; if (!(is & F_READY) || !in_unit(q, g->unit) || fuel <= 1) END;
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
    *f = (Frame){window, (u32)(W - stack) + 2, (u32)q[Q_HANDLERS], g->start + copied, top, n, dst, argc, how, (u32)q[Q_REALM], UNDEFINED, 0, g->first_site}; how = 0;
    sites = (const Site *)q[Q_SITES] + g->first_site; ip = code + g->start + copied;
    mine = machine_entry(q, n); pos = NULL; if (UNLIKELY(!mine)) NEXT;
    if (mine->pos) { pos = mine->pos; goto machine; }
    if ((mine->heat += HEAT_CALL) < machine_heat || mine->heat >= NO_CODE) NEXT;
    goto make;
}
leave: /* `v` is what the function returns, from inside of `try`. */
    if ((place = divert(q, S, v, TRUEV, 0, 0, f->handler)) == NIL) RETURN;
    ip = code + place; if (pos) goto machine; FETCH;
leap: /* On at `args`, with `argc` handlers left and `v` for the scope there. `to` - 1 is the register of the `finally` that this comes from, unless it's 0. */
    if ((place = divert(q, S, v, NULLV, args, argc, f->handler + argc)) == NIL) { place = args; if (to) S[0] = S[to + 3]; S[1] = v; }
    ip = code + place; if (pos) goto machine; FETCH;
outside: { /* A built-in function that isn't here, called with `new` unless `v` is undefined: everything is ready for it, so quick_loop.blood calls it and comes back behind the
            * call, and nobody looks it up twice. */
    u32 which = native_kind(q, fn); if (fuel <= 1 || which == NATIVE_CALL || which == NATIVE_APPLY) END;
    if (fn == ((const u64 *)q[Q_INTRINSICS])[I_GENERATOR_NEXT] && v == UNDEFINED) { if (!IS_OBJ(on)) END; if (argc) v = S[param ? param - 1 : args + 2]; to += (u32)(S - stack); args = 0; how = FRAME_NEXT; goto generate; }
    u64 *W = S + args; W[0] = fn; W[1] = on; if (param) W[2] = S[param - 1];
    fuel--; ip += place; f->pc = (u32)(ip - code);
    q[Q_OUTSIDE] = fn; q[Q_ARGS] = (u64)(W - stack) + 2; q[Q_ARGC] = argc; q[Q_TO] = (u64)(S - stack) + to; q[Q_TARGET] = v; END;
}
access: { /* `fn` is the getter of `on`, for register `to`, or the setter, which gets `v`. A getter's `v` is EMPTY. Its window goes to the top of the stack, where nobody needs what a setter gives. */
    u32 n = v != EMPTY, top = (u32)q[Q_TOP], is; u64 *W = stack + top; const Func *g; if (fuel <= 1) END;
    if (CLASS(H[(u32)fn]) == C_FUNCTION && (g = FUNC((u32)H[(u32)fn + 2]), is = g->quick, is & F_READY) && in_unit(q, g->unit) && q[Q_FRAMES_N] < q[Q_FRAMES_MAX] && top + n + 2 + g->regs <= q[Q_ROOM]) {
        under = top; args = (u32)(W - S); if (n) { W[2] = v; to = args; } argc = n; param = 0; q[Q_TOP] = top + n + 2; goto call;
    }
    /* quick_loop.blood calls it, like the one at `outside`. */
    fuel--; ip += place; f->pc = (u32)(ip - code); q[Q_OUTSIDE] = fn; q[Q_ARGS] = on; q[Q_ARGC] = v; q[Q_TO] = n ? NIL : (u64)(S - stack) + to; q[Q_TARGET] = EMPTY; END;
}
/* Generators: step_frame, save_frame and give_step of generator.blood. A generator is STATE, DATA, COUNT, PC, INPUT, MODE and ASYNC, and DATA lists its
 * registers and what its open `try` need. */
resume: { /* NEXT with the register `args`, for register `to`. */
    u64 keeps = S[args], it; if (!IS_OBJ(keeps) || H[(u32)keeps + 4] != ((const u64 *)q[Q_INTRINSICS])[I_GENERATOR_NEXT] || H[(u32)keeps + 5] == TRUEV || !IS_OBJ(it = H[(u32)keeps + 3])) END;
    on = it; v = UNDEFINED; args += (u32)(S - stack); to += (u32)(S - stack); how = FRAME_STEP;
}
generate: { /* `on` goes on with `v`, for the register `to` of the stack. With FRAME_STEP the one at `args` is told whether that is the end, with FRAME_NEXT there's an object that says it. */
    u32 kind = how; u64 it = on; how = 0; if (CLASS(H[(u32)it]) != C_GENERATOR) END;
    u64 *g = H + (u32)it + 2; if ((g[0] != G_START && g[0] != G_YIELD) || g[6] != FALSEV) END;
    const u64 *list = H + (u32)g[1] + 1; u32 live = (u32)(g[2] >> 16), n = (u32)g[2] & 65535, base = (u32)q[Q_TOP], func = (u32)H[(u32)list[3] + 2]; const Func *made = FUNC(func); Handler *open = (Handler *)q[Q_HANDLERS_AT] + q[Q_HANDLERS];
    if (!in_unit(q, made->unit) || q[Q_FRAMES_N] >= q[Q_FRAMES_MAX] || base + made->regs > q[Q_ROOM] || q[Q_HANDLERS] + n > q[Q_HANDLERS_MAX]) END;
    if (kind == FRAME_STEP) H[(u32)stack[args] + 5] = TRUEV;
    fuel--; f->pc = (u32)(ip - code) + place;
    S = stack + base; for (u32 i = 0; i < live; i++) S[i] = list[i];
    for (u32 i = live; i < made->regs; i++) S[i] = UNDEFINED;
    list += live; for (u32 i = 0; i < n; i++, list += 3) open[i] = (Handler){(u32)q[Q_FRAMES_N], (u32)list[0], list[2], base + (u32)(list[1] >> 1), list[1] & 1};
    if (g[0] != G_START) { S[(u32)g[4]] = v; S[(u32)g[5]] = UNDEFINED; }
    f++; q[Q_FRAMES_N]++; q[Q_TOP] = base + made->regs; g[0] = G_RUNNING;
    *f = (Frame){NIL, base, (u32)q[Q_HANDLERS], (u32)g[3], base, func, to, 0, FRAME_RESUMED | kind, (u32)q[Q_REALM], it, args, made->first_site};
    q[Q_HANDLERS] += n; sites = (const Site *)q[Q_SITES] + made->first_site; ip = code + f->pc; KNOWN(func); if (pos) goto machine; FETCH;
}
pause: { /* `v` is the next value, `to` and `args` are the registers for what comes back and how, and `argc` of them are alive. */
    u64 *g = H + (u32)f->new_target + 2; u32 n = (u32)q[Q_HANDLERS] - f->handler, all = argc + 3 * n, list = (u32)g[1], old = (u32)(g[2] >> 16) + 3 * ((u32)g[2] & 65535), room = (u32)H[list];
    if (room < all || q[Q_FRAMES_N] - 1 <= q[Q_ENTRY] || f[-1].realm != q[Q_REALM] || !in_unit(q, FUNC(f[-1].func)->unit)) END;
    if (f->flags & FRAME_NEXT) { if ((v = step_result(q, v, FALSEV)) == EMPTY) END; } else H[(u32)stack[f->caller_realm] + 5] = FALSEV;
    u64 *at = H + list + 1; for (u32 i = 0; i < argc; i++) at[i] = S[i];
    const Handler *open = (const Handler *)q[Q_HANDLERS_AT] + f->handler; at += argc; for (u32 i = 0; i < n; i++, at += 3) { at[0] = open[i].pc; at[1] = (u64)(open[i].dst - f->base) * 2 + (open[i].cleanup != 0); at[2] = open[i].env; }
    for (u32 i = all; i < old && i < room; i++) *at++ = EMPTY;
    g[0] = G_YIELD; g[2] = (u64)argc << 16 | n; g[3] = (u64)(ip - code) + place; g[4] = to; g[5] = args; q[Q_HANDLERS] = f->handler; goto given;
}
ended: /* The generator has returned. */
    if (q[Q_FRAMES_N] - 1 <= q[Q_ENTRY] || f[-1].realm != q[Q_REALM] || !in_unit(q, FUNC(f[-1].func)->unit)) END;
    if (!(f->flags & FRAME_NEXT)) v = EMPTY; else if ((v = step_result(q, v, TRUEV)) == EMPTY) END;
    { u64 *g = H + (u32)f->new_target + 2; g[0] = G_DONE; g[1] = UNDEFINED; }
given:
    stack[f->dst] = v; q[Q_TOP] = f->base; f--; q[Q_FRAMES_N]--; S = stack + f->base; sites = (const Site *)q[Q_SITES] + f->first_site; ip = code + f->pc; KNOWN(f->func); if (pos) goto machine; FETCH;
test: { /* `fn` on `on` with `v`, as at `access`, for whether register `to` gets true. */
    u32 top = (u32)q[Q_TOP], is; const Func *g = FUNC((u32)H[(u32)fn + 2]); is = g->quick;
    if (!(is & F_READY) || !in_unit(q, g->unit) || fuel <= 1 || q[Q_FRAMES_N] >= q[Q_FRAMES_MAX] || top + 3 + g->regs > q[Q_ROOM]) END;
    under = top; stack[top + 2] = v; args = top - (u32)(S - stack); argc = 1; param = 0; q[Q_TOP] = top + 3; how = FRAME_TEST; goto call;
}
listed: { /* `fn` on `on` with the arguments that `v` lists. They go to the top of the stack, and then nothing in `call` may end this any more. */
    const u64 *from = NULL; u32 n, top = (u32)q[Q_TOP], is; u64 *W = stack + top; const Func *g;
    if (!IS_OBJ(fn) || CLASS(H[(u32)fn]) != C_FUNCTION || (n = spread(q, v, &from)) == NIL) END;
    g = FUNC((u32)H[(u32)fn + 2]); is = g->quick;
    if (!(is & F_READY) || !in_unit(q, g->unit) || fuel <= 1 || q[Q_FRAMES_N] >= q[Q_FRAMES_MAX] || top + n + 2 + g->regs > q[Q_ROOM] || !(is & (F_ARROW | F_STRICT) || IS_OBJ(on) || NULLISH(on))) END;
    for (u32 i = 0; i < n; i++) W[2 + i] = from[i];
    under = top; args = (u32)(W - S); argc = n; param = 0; q[Q_TOP] = top + n + 2; goto call;
}
construct: { /* `fn` as the constructor of a `new` of `on`; otherwise like a call. */
#define BACK_OUT do { if (under != NIL) { q[Q_TOP] = under; under = NIL; } END; } while (0)
    if (!IS_OBJ(fn)) BACK_OUT;
    if (CLASS(H[(u32)fn]) != C_FUNCTION) { if (CLASS(H[(u32)fn]) != C_NATIVE || under != NIL || fn != on || (ins & 127) != O_NEW) BACK_OUT; on = S[args + 1]; param = 0; v = fn; goto outside; }
    u32 n = (u32)H[(u32)fn + 2], is; const Func *g = FUNC(n); is = g->quick; if (!(is & (F_CTOR | F_DERIVED)) || !in_unit(q, g->unit) || fuel <= 1) BACK_OUT;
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
    if (mine->pos) { pos = mine->pos; goto machine; }
    if ((mine->heat += HEAT_CALL) < machine_heat || mine->heat >= NO_CODE) NEXT;
}
make: /* The function has run enough. */
    if (!machine_make(q, f->func)) { mine->heat = NO_CODE; NEXT; }
    pos = mine->pos;
machine: /* On from `ip` in machine code, and after it here with an instruction that isn't for it. */
    if (UNLIKELY(!opt_heat)) opt_now(q, f, ip);
    if (UNLIKELY(!mine->code)) goto watched;
    q[Q_HERE] = mine->code + pos[(u32)(ip - code) - mine->pc]; q[Q_BASE] = (u64)S; q[Q_FRAME] = (u64)f; q[Q_FUEL] = (u64)(int64_t)fuel;
    q[Q_LAST_FRAME] = (u64)((Frame *)q[Q_FRAMES] + q[Q_FRAMES_MAX] - 1); q[Q_FIRST_FRAME] = (u64)((Frame *)q[Q_FRAMES] + q[Q_ENTRY]);
    machine_run(q);
    ip = code + q[Q_PC]; S = (u64 *)q[Q_BASE]; f = (Frame *)q[Q_FRAME]; fuel = (int32_t)q[Q_FUEL]; q[Q_FRAMES_N] = (u64)(f - (Frame *)q[Q_FRAMES]) + 1; if (fuel <= 1) opt_tick(q, f, ip, S);
    sites = (const Site *)q[Q_SITES] + f->first_site; KNOWN(f->func); ins = *ip; goto *(pos ? once : go)[ins & 255];
watched: /* Each instruction here, as opt.h wants to know what it works on. */
    opt_note(q, f, S, ip); KNOWN(f->func); ins = *ip; goto *(pos ? once : go)[ins & 255];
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
u32 opt_native(const u64 *q, u32 fn) { return native_kind(q, fn); }
const u32 opt_text_flags = (u32)((HF_ROPE | HF_WIDE) >> 32);
uint64_t fwlp_quick_at(void) { return (uint64_t)(uintptr_t)fwlp_quick; }
