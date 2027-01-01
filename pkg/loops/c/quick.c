/* Flashwright: the usual instructions of a script when what they work on is as usual: numbers, variables, properties at known places, elements of arrays, calls
 * of plain functions. `dispatch` in pkg/engine/js/interpreter.blood does all the rest, can do all of this as well, and says what is right. An instruction that
 * isn't as usual ends this loop before it has changed anything.
 *
 * Nothing here can move memory: it never makes an object, compiles or calls out. So every address stays in a register, and each instruction jumps straight
 * to the next one's code. There are no checks of bounds: registers and places come from the compiler and the inline caches. Tests and a page whose coverage
 * is recorded run in `dispatch` alone, which checks every access. */
#include <math.h>
#include <stddef.h>
#include <string.h>
#include "quick.h"
typedef uint64_t u64; typedef uint32_t u32;
#define TAG(v) ((v) >> 48)
enum { T_INT = 0xFFF9, T_SPECIAL, T_OBJECT, T_STRING, T_SYMBOL, T_BIGINT };
#define BITS(t) ((u64)(t) << 48)
#define UNDEFINED BITS(T_SPECIAL)
#define NULLV (UNDEFINED | 1)
#define FALSEV (UNDEFINED | 2)
#define TRUEV (UNDEFINED | 3)
#define EMPTY (UNDEFINED | 4)
#define NANV 0x7FF8000000000000ull
#define BOOLV(b) ((b) ? TRUEV : FALSEV)
#define INTV(i) (BITS(T_INT) | (u32)(i))
#define IS_INT(v) (TAG(v) == T_INT)
#define IS_NUM(v) ((v) < BITS(T_SPECIAL))
#define IS_OBJ(v) (TAG(v) == T_OBJECT)
#define IS_STR(v) (TAG(v) == T_STRING)
#define NULLISH(v) (((v) | 1) == NULLV)
#define CLASS(h) ((uint8_t)((h) >> 32))
#define NIL 0xFFFFFFFFu
enum { C_OBJECT = 16, C_ARRAY = 17, C_FUNCTION = 18, C_HOST_ALL = 46 };
#define HF_ATOM 0x040000000000ull
#define HF_WATCHED 0x010000000000ull
#define HF_LAZY 0x020000000000ull
#define HF_FROZEN 0x080000000000ull
#define RHS_CONST 0x40000000u
#define OF_STRING 0xFFFFFFFEu
#define ACCESS_SLOT 0x80000000u
#define OVERFLOW_OFFSET 0x80000000u
enum { ENV_INLINE = 121, ENV_FIRST = 5 };
enum { O_MOV = 0, O_LOAD = 1, O_BIN = 2, O_UN = 24, O_JMP, O_JF, O_JT, O_JNULL, O_JDEF, O_GET, O_PUT, O_INDEX, O_SETINDEX, O_CALL = 41, O_RET = 43, O_ARG = 45, O_LEAVE = 48, O_TO_KEY = 61,
    O_AS_NUM = 66, O_UPDATE, O_CLEAR = 74, O_TOP, O_JEMPTY = 77, O_SCOPED = 82, O_SET_SCOPED, O_SET_TOP = 85, O_COERCIBLE = 112, O_INVOKE = 114, O_BARE_CALL, O_LOOP_LT = 117, O_STEP_LOCAL,
    O_RARE = 126, O_JFCMP, O_SWITCH = 133, O_LOOP_GT, O_LOOP_ENV };
#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define INLINE static inline __attribute__((always_inline))

INLINE double num(u64 v) { double d; if (IS_INT(v)) return (int32_t)v; memcpy(&d, &v, 8); return d; }
/* A double's whole part, or anything when it doesn't fit. */
INLINE int32_t whole(double d) {
#if defined(__x86_64__)
    return __builtin_ia32_cvttsd2si((__attribute__((vector_size(16))) double){d, 0});
#else
    return d >= -2147483648.0 && d <= 2147483647.0 ? (int32_t)d : 0;
#endif
}
/* `Value.num` and `Value.double`. */
INLINE u64 numv(double d) { int32_t i = whole(d); u64 b, c; double e = i; memcpy(&b, &d, 8); memcpy(&c, &e, 8); if (b == c) return INTV(i); return d != d ? NANV : b; }
INLINE u64 dblv(double d) { u64 b; memcpy(&b, &d, 8); return d != d ? NANV : b; }
INLINE u64 uintv(u32 n) { return n <= 0x7FFFFFFFu ? INTV(n) : dblv(n); }
/* ToInt32 of a number; false when it's too large for the short way. */
INLINE int bits_of(u64 v, u32 *to) { if (LIKELY(IS_INT(v))) { *to = (u32)v; return 1; } double d = num(v); if (!(d > -9e18 && d < 9e18)) return 0; *to = (u32)(int64_t)d; return 1; }
INLINE int holds(const u64 *H, u64 v) {
    if (v == TRUEV) return 1;
    if (v == FALSEV) return 0;
    if (IS_INT(v)) return (int32_t)v != 0;
    if (IS_NUM(v)) return num(v) != 0 && v != NANV;
    if (v < BITS(T_OBJECT)) return 0;
    if (IS_OBJ(v)) return CLASS(H[(u32)v]) != C_HOST_ALL;
    if (IS_STR(v) || TAG(v) == T_BIGINT) return (u32)H[(u32)v] != 0;
    return 1;
}
/* `==` to `!==` (12 to 15) of values that aren't both numbers. EMPTY: not here. */
INLINE u64 same(const u64 *H, u32 k, u64 x, u64 y) {
    int yes = !(k & 1);
    if (x == y) return IS_NUM(x) ? EMPTY : BOOLV(yes);
    if (IS_STR(x) && IS_STR(y)) { u64 a = H[(u32)x], b = H[(u32)y]; return (u32)a != (u32)b || a & b & HF_ATOM ? BOOLV(!yes) : EMPTY; }
    if (TAG(x) == T_BIGINT || TAG(y) == T_BIGINT) return EMPTY;
    if (k >= 14) return BOOLV(!yes);
    if (NULLISH(x) && NULLISH(y)) return BOOLV(yes);
    return IS_OBJ(x) && IS_OBJ(y) ? BOOLV(!yes) : EMPTY;
}
/* `numeric` and `binary` for two numbers. EMPTY: not here. */
INLINE u64 arith(u32 k, u64 x, u64 y) {
    if (LIKELY(IS_INT(x) && IS_INT(y))) {
        int32_t l = (int32_t)x, r = (int32_t)y, z;
        switch (k) {
            case 0: return LIKELY(!__builtin_add_overflow(l, r, &z)) ? INTV(z) : dblv((double)l + r);
            case 1: return LIKELY(!__builtin_sub_overflow(l, r, &z)) ? INTV(z) : dblv((double)l - r);
            case 2: if (UNLIKELY(__builtin_mul_overflow(l, r, &z))) return dblv((double)((int64_t)l * r)); return UNLIKELY(z == 0 && (l | r) < 0) ? dblv(-0.0) : INTV(z);
            case 3: return numv((double)l / r);
            case 4: if (r == 0) return NANV; z = (int32_t)((int64_t)l % r); return l < 0 && z == 0 ? dblv(-0.0) : INTV(z);
            case 12: case 14: return BOOLV(l == r);
            case 13: case 15: return BOOLV(l != r);
            case 16: return BOOLV(l < r);
            case 17: return BOOLV(l <= r);
            case 18: return BOOLV(l > r);
            case 19: return BOOLV(l >= r);
        }
    }
    if (k >= 6 && k <= 11) {
        u32 l, r; if (!IS_NUM(x) || !IS_NUM(y) || !bits_of(x, &l) || !bits_of(y, &r)) return EMPTY;
        switch (k) { case 6: return INTV(l << (r & 31)); case 7: return INTV((int32_t)l >> (r & 31)); case 8: return uintv(l >> (r & 31)); case 9: return INTV(l & r); case 10: return INTV(l | r); default: return INTV(l ^ r); }
    }
    if (!IS_NUM(x) || !IS_NUM(y)) return EMPTY;
    double l = num(x), r = num(y);
    switch (k) {
        case 0: return numv(l + r); case 1: return numv(l - r); case 2: return numv(l * r); case 3: return numv(l / r); case 4: return numv(fmod(l, r));
        case 12: case 14: return BOOLV(l == r); case 13: case 15: return BOOLV(l != r);
        case 16: return BOOLV(l < r); case 17: return BOOLV(l <= r); case 18: return BOOLV(l > r); case 19: return BOOLV(l >= r);
    }
    return EMPTY;
}
/* Where a site finds its property in `v`, or 0: `cached_slot`. */
static __attribute__((noinline)) u32 read_more(const u64 *H, const Site *s, u64 v, u32 epoch, u64 length) {
    if (!IS_OBJ(v)) return IS_STR(v) && s->inherited == OF_STRING && s->epoch == epoch ? s->holder : 0;
    u32 o = (u32)v, shape = (u32)H[o];
    if (s->key == length && CLASS(H[o]) == C_ARRAY) return o + 2;
    if (s->inherited == shape && s->epoch == epoch && s->holder) return s->slot >= ACCESS_SLOT ? 0 : s->holder;
    for (int i = 0; i < 4; i++) if (s->shapes[i] == shape) {
        u32 off = s->slots[i];
        if (s->watched >> i & 1) return s->epoch == epoch ? off : 0;
        return off & OVERFLOW_OFFSET ? (u32)(H[o + 1] >> 32) + (off & ~OVERFLOW_OFFSET) : o + off;
    }
    return 0;
}
INLINE u32 read_place(const u64 *H, const Site *s, u64 v, u32 epoch, u64 length) {
    if (LIKELY(IS_OBJ(v) && s->shapes[0] == (u32)H[(u32)v] && s->inline_offset)) return (u32)v + s->inline_offset;
    return read_more(H, s, v, epoch, length);
}
/* Where to write it. A new property gets its shape here, as nothing can go wrong after that. */
static __attribute__((noinline)) u32 write_more(u64 *H, const Site *s, u64 v, u32 epoch, const Shape *shapes) {
    u32 o = (u32)v, shape = (u32)H[o];
    if (s->inherited == shape && s->epoch == epoch) {
        if (s->holder) { if (s->slot >= ACCESS_SLOT) return 0; }
        else if (!(H[o] & (HF_WATCHED | HF_LAZY))) { H[o] = (H[o] & 0xFFFFFFFF00000000ull) | s->slot; return o + 2 + shapes[shape].count; }
    }
    for (int i = 0; i < 4; i++) if (s->shapes[i] == shape) {
        u32 off = s->slots[i];
        return s->watched >> i & 17 ? 0 : off & OVERFLOW_OFFSET ? (u32)(H[o + 1] >> 32) + (off & ~OVERFLOW_OFFSET) : o + off;
    }
    return 0;
}
INLINE u32 env_slot(const u64 *H, u32 e, u32 c) { return LIKELY(c < ENV_INLINE) ? e + ENV_FIRST + c : (u32)(H[e + 1] >> 32) + 1 + c - ENV_INLINE; }
/* Where a top-level name is, or 0: `top_slot`. */
static __attribute__((noinline)) u32 top_place(const u64 *H, const u64 *S, const u64 *q, u32 b, u32 c, int read) {
    if (!q[Q_NAMES]) return 0;
    const NameIC *n = (const NameIC *)q[Q_NAMES] + b; u32 e = (u32)q[Q_LEXICAL], shape = n->scope;
    if (!shape || (read ? n->accessor : !n->writable)) return 0;
    if (c & 127) { e = (u32)S[1]; for (u32 i = c & 127; --i;) e = (u32)H[e + 2]; }
    if ((u32)H[e] != shape) return 0;
    if (n->owner) { e = n->module ? n->module : (u32)q[Q_GLOBAL]; shape = n->owner; if ((u32)H[e] != shape) return 0; }
    const Shape *s = (const Shape *)q[Q_SHAPES] + shape;
    return n->slot < s->inline_slots ? e + 2 + s->hidden + n->slot : (u32)(H[e + 1] >> 32) + 1 + n->slot - s->inline_slots;
}
/* Whether the value of a call at register `a` is returned right after it: `tail_return`. */
static int tail(const u32 *code, const u32 *ip, u32 a) {
    for (int i = 0; i < 16; i++) { u32 w = *ip, next; if ((w & 127) == O_RET) return (w & 128 ? ip[1] : w >> 8 & 255) == a; if ((w & 127) != O_JMP) return 0; next = w & 128 ? ip[2] : w >> 16 & 255; if (next <= (u32)(ip - code)) return 0; ip = code + next; }
    return 0;
}

uint64_t fwlp_quick(uint64_t *q, uint64_t words) {
    (void)words;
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
