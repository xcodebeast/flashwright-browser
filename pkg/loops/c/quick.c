/* Flashwright: the usual instructions of a script when what they work on is as usual: numbers, variables, properties at known places, elements of arrays, calls
 * of plain functions. `dispatch` in pkg/engine/js/interpreter.blood does all the rest, can do all of this as well, and says what is right. An instruction that
 * isn't as usual ends this loop before it has changed anything.
 *
 * Nothing here can move memory: it never makes an object, compiles or calls out. So every address stays in a register, and each instruction jumps straight
 * to the next one's code. There are no checks of bounds: registers and places come from the compiler and the inline caches. Tests and a page whose coverage
 * is recorded run in `dispatch` alone, which checks every access. */
#include "values.h"

/* Whether the value of a call at register `a` is returned right after it: `tail_return`. */
static int tail(const u32 *code, const u32 *ip, u32 a) {
    for (int i = 0; i < 16; i++) { u32 w = *ip, next; if ((w & 127) == O_RET) return (w & 128 ? ip[1] : w >> 8 & 255) == a; if ((w & 127) != O_JMP) return 0; next = w & 128 ? ip[2] : w >> 16 & 255; if (next <= (u32)(ip - code)) return 0; ip = code + next; }
    return 0;
}

uint64_t fwlp_quick(uint64_t *q, uint64_t words) {
    if (words == 1) return 0;
    u64 *const H = (u64 *)q[Q_HEAP], *const stack = (u64 *)q[Q_STACK]; const u32 *const code = (const u32 *)q[Q_CODE]; const u64 *const K = (const u64 *)q[Q_CONSTS];
    Frame *f = (Frame *)q[Q_FRAMES] + q[Q_FRAMES_N] - 1; const u32 *ip = code + q[Q_PC]; u64 *S = stack + f->base; const Site *sites = (const Site *)q[Q_SITES] + f->first_site;
    int32_t fuel = (int32_t)q[Q_FUEL]; const u32 epoch = (u32)q[Q_EPOCH]; u32 ins, place; u64 v;
    static const void *const go[256] = { [0 ... 255] = &&out,
#define BOTH(op, name) [op] = &&n_##name, [op | 128] = &&w_##name
        BOTH(O_MOV, MOV), BOTH(O_LOAD, LOAD), BOTH(2, ADD), BOTH(3, SUB), BOTH(4, MUL), BOTH(5, DIV), BOTH(6, MOD), BOTH(8, SHL), BOTH(9, SAR), BOTH(10, SHR), BOTH(11, AND), BOTH(12, OR), BOTH(13, XOR),
        BOTH(14, EQ), BOTH(15, NE), BOTH(16, SEQ), BOTH(17, SNE), BOTH(18, LT), BOTH(19, LE), BOTH(20, GT), BOTH(21, GE), BOTH(O_UN, UN), BOTH(O_JMP, JMP), BOTH(O_JF, JF), BOTH(O_JT, JT), BOTH(O_JNULL, JNULL),
        BOTH(O_JDEF, JDEF), BOTH(O_JEMPTY, JEMPTY), BOTH(O_GET, GET), BOTH(O_PUT, PUT), BOTH(O_INDEX, INDEX), BOTH(O_SETINDEX, SETINDEX), BOTH(O_CALL, CALL), BOTH(O_BARE_CALL, BARE_CALL), BOTH(O_INVOKE, INVOKE),
        BOTH(O_RET, RET), BOTH(O_ARG, ARG), BOTH(O_LEAVE, LEAVE), BOTH(O_TO_KEY, TO_KEY), BOTH(O_AS_NUM, AS_NUM), BOTH(O_UPDATE, UPDATE), BOTH(O_CLEAR, CLEAR), BOTH(O_TOP, TOP), BOTH(O_SET_TOP, SET_TOP),
        BOTH(O_SCOPED, SCOPED), BOTH(O_SET_SCOPED, SET_SCOPED), BOTH(O_COERCIBLE, COERCIBLE), BOTH(O_LOOP_LT, LOOP_LT), BOTH(O_STEP_LOCAL, STEP_LOCAL), BOTH(O_JFCMP, JFCMP), [O_RARE | 128] = &&w_RARE };
#define NEXT do { ins = *ip; goto *go[ins & 255]; } while (0)
#define GO(to) do { ip = code + (to); NEXT; } while (0)
#define END goto out
#define FUNC(n) ((const Func *)(q[Q_FUNCS] + (n) * q[Q_FUNC_BYTES]))
    /* What a call needs; then `call`. */
    u32 args, argc, to, param; u64 fn, on;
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
                if (IS_INT(limit)) { int32_t n = (int32_t)v + 1; S[A] = INTV(n); S[c >> 8 & 255] = limit; fuel--; if (n < (int32_t)limit) GO(B + 5); GO(code[B + 3]); }
            }
            ip += 4; NEXT;
        }
        case O_LOOP_GT: {
            u32 c = C; u64 r; v = S[A];
            if (fuel <= 1 || !IS_INT(v) || (int32_t)v == INT32_MIN || (c < 128 ? c : c >= 0x80000000u ? c & 0x7FFFFFFF : NIL) == A) END;
            r = c < 128 ? S[c] : c < RHS_CONST ? INTV(c - 128) : c < 0x80000000u ? K[c & ~RHS_CONST] : S[c & 0x7FFFFFFF];
            if (!IS_INT(r)) END;
            int32_t n = (int32_t)v - 1; S[A] = INTV(n); fuel--; if (n > (int32_t)r) GO(B); ip += 4; NEXT;
        }
        case O_SWITCH: {
            u32 c = C; const u32 *table = ip + 4; v = S[A];
            if (v < BITS(T_INT) || TAG(v) == T_BIGINT || (IS_STR(v) && !(H[(u32)v] & HF_ATOM))) { ip = table + (c + 1) * 2; NEXT; }
            u32 h = (u32)(v ^ v >> 32) * 0x9E3779B1u, i; h ^= h >> 15;
            for (i = h & c;; i = (i + 1) & c) { if (table[i * 2] == NIL) GO(B); if (K[table[i * 2]] == v) GO(table[i * 2 + 1]); }
        }
    }
    END;
call: { /* `fn` on `on`, with its window at register `args` and `argc` arguments, the only one in register `param` - 1 unless that's 0. Its value goes to register `to` of
           * this frame. `ip` is still at the call, and `place` says how long that is. */
    if (!IS_OBJ(fn) || CLASS(H[(u32)fn]) != C_FUNCTION) END;
    u32 n = (u32)H[(u32)fn + 2], is; const Func *g = FUNC(n); u64 self = on;
    is = g->quick; if (!(is & F_READY) || g->unit != q[Q_UNIT] || fuel <= 1) END;
    if (is & F_ARROW) self = is & F_MODULE ? UNDEFINED : BITS(T_OBJECT) | q[Q_GLOBAL];
    else if (!(is & F_STRICT) && !IS_OBJ(on)) { if (!NULLISH(on)) END; self = BITS(T_OBJECT) | q[Q_GLOBAL]; }
    u32 window = NIL, top = (u32)q[Q_TOP], dst = (u32)(S - stack) + to; u64 *W = S + args;
    if (q[Q_FRAMES_N] >= q[Q_FRAMES_MAX]) END;
    if (FUNC(f->func)->quick & F_STRICT && !f->flags && f->handler == q[Q_HANDLERS] && tail(code, ip + place, to)) {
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
    *f = (Frame){window, (u32)(W - stack) + 2, (u32)q[Q_HANDLERS], g->start + copied, top, n, dst, argc, 0, (u32)q[Q_REALM], UNDEFINED, 0, g->first_site};
    sites = (const Site *)q[Q_SITES] + g->first_site; GO(g->start + copied);
}
out:
    q[Q_PC] = (u64)(ip - code); q[Q_FUEL] = (u64)(int64_t)fuel;
    return 0;
}
uint64_t fwlp_quick_at(void) { return (uint64_t)(uintptr_t)fwlp_quick; }
