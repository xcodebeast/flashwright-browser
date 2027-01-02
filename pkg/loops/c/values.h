/* Flashwright: what values are, and what the usual instructions do with them: for the loop of quick.c and the machine code of pieces.c. */
#pragma once
#include "quick.h"
/* pieces.c has these otherwise: a piece can call nothing. */
#ifndef MOD
#include <math.h>
#define MOD(l, r) numv(fmod(l, r))
#define SLOW static __attribute__((noinline)) __attribute__((unused))
#endif
#define COPY(to, from) __builtin_memcpy(&(to), &(from), 8)
typedef uint64_t u64; typedef uint32_t u32;
#define TAG(v) ((v) >> 48)
enum { T_INT = 0xFFF9, T_SPECIAL, T_OBJECT, T_STRING, T_SYMBOL, T_BIGINT };
#define BITS(t) ((u64)(t) << 48)
#define UNDEFINED BITS(T_SPECIAL)
#define NULLV (UNDEFINED | 1)
#define FALSEV (UNDEFINED | 2)
#define TRUEV (UNDEFINED | 3)
#define EMPTY (UNDEFINED | 4)
/* What an instruction gives that gives EMPTY: that itself says that it isn't for here. */
#define NOTHING 0xFFFFDEADDEADDEADull
#define NANV 0x7FF8000000000000ull
#define BOOLV(b) ((b) ? TRUEV : FALSEV)
#define INTV(i) (BITS(T_INT) | (u32)(i))
#define IS_INT(v) (TAG(v) == T_INT)
/* Both at once: an int is its tag and 32 bits, with nothing in between. */
#define TWO_INTS(x, y) (!((((x) ^ BITS(T_INT)) | ((y) ^ BITS(T_INT))) >> 32))
#define IS_NUM(v) ((v) < BITS(T_SPECIAL))
#define IS_OBJ(v) (TAG(v) == T_OBJECT)
#define IS_STR(v) (TAG(v) == T_STRING)
#define NULLISH(v) (((v) | 1) == NULLV)
#define CLASS(h) ((uint8_t)((h) >> 32))
#define NIL 0xFFFFFFFFu
enum { C_OBJECT = 16, C_ARRAY = 17, C_FUNCTION = 18, C_NATIVE, C_TYPED = 36, C_HOST_ALL = 46 };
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
    O_AS_NUM = 66, O_UPDATE, O_CLEAR = 74, O_TOP, O_JEMPTY = 77, O_SCOPED = 82, O_SET_SCOPED, O_SET_TOP = 85, O_COERCIBLE = 112, O_CHECK = 52, O_INVOKE = 114, O_BARE_CALL, O_LOOP_LT = 117, O_STEP_LOCAL,
    O_OBJECT = 35, O_ARRAY, O_APPEND, O_CLOSURE = 40, O_NEW = 42, O_NEXT = 57, O_PAUSE = 104, O_REENV = 64, O_FOR_KEYS = 76, O_ITER = 56, O_CLOSE_ITER = 72, O_RESUME = 80, O_ENV = 84, O_RECORD = 116, O_TRY = 54, O_END_TRY, O_TO_TEXT = 60, O_FINALLY = 79, O_EXIT = 81, O_ENUM_NEXT = 113, O_INSTANCEOF = 23, O_IN = 22, O_DEFINE = 39, O_COPY = 58, O_TO_ARGS = 68, O_REST = 46, O_SPREAD = 38, O_CALL_LIST = 69, O_RARE = 126, O_JFCMP, O_SWITCH = 133, O_LOOP_GT, O_LOOP_ENV, O_BIND_THIS, O_SUPER_CALL = 131, O_INIT_INSTANCE = 124 };
#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define INLINE static inline __attribute__((always_inline))

INLINE double num(u64 v) { double d; if (IS_INT(v)) return (int32_t)v; COPY(d, v); return d; }
/* A double's whole part, or anything when it doesn't fit: then `whole64` is one of its two ends. */
#if defined(__x86_64__)
typedef double Pair __attribute__((vector_size(16)));
INLINE int32_t whole(double d) { return __builtin_ia32_cvttsd2si((Pair){d, 0}); }
INLINE int64_t whole64(double d) { return __builtin_ia32_cvttsd2si64((Pair){d, 0}); }
#else
INLINE int32_t whole(double d) { int32_t i; __asm__("fcvtzs %w0, %d1" : "=r"(i) : "w"(d)); return i; }
INLINE int64_t whole64(double d) { int64_t i; __asm__("fcvtzs %x0, %d1" : "=r"(i) : "w"(d)); return i; }
#endif
/* `Value.num` and `Value.double`. */
INLINE u64 numv(double d) { int32_t i = whole(d); u64 b, c; double e = i; COPY(b, d); COPY(c, e); if (b == c) return INTV(i); return d != d ? NANV : b; }
INLINE u64 dblv(double d) { u64 b; COPY(b, d); return d != d ? NANV : b; }
INLINE u64 uintv(u32 n) { return n <= 0x7FFFFFFFu ? INTV(n) : dblv(n); }
/* ToInt32 of a number; false when it's too large for the short way. */
INLINE int bits_of(u64 v, u32 *to) { if (LIKELY(IS_INT(v))) { *to = (u32)v; return 1; } int64_t i = whole64(num(v)); *to = (u32)i; return i != INT64_MIN && i != INT64_MAX; }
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
    if (NULLISH(x) || NULLISH(y)) { u64 o = NULLISH(x) ? y : x; return BOOLV((NULLISH(o) || (IS_OBJ(o) && CLASS(H[(u32)o]) == C_HOST_ALL)) == yes); }
    if ((x == TRUEV || x == FALSEV) && (y == TRUEV || y == FALSEV)) return BOOLV(!yes);
    return IS_OBJ(x) && IS_OBJ(y) ? BOOLV(!yes) : EMPTY;
}
/* `numeric` and `binary` for two numbers. EMPTY: not here. */
INLINE u64 arith(u32 k, u64 x, u64 y) {
    if (LIKELY(TWO_INTS(x, y))) {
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
        case 0: return numv(l + r); case 1: return numv(l - r); case 2: return numv(l * r); case 3: return numv(l / r); case 4: return MOD(l, r);
        case 12: case 14: return BOOLV(l == r); case 13: case 15: return BOOLV(l != r);
        case 16: return BOOLV(l < r); case 17: return BOOLV(l <= r); case 18: return BOOLV(l > r); case 19: return BOOLV(l >= r);
    }
    return EMPTY;
}
/* Where a site finds its property in `v`, or 0: `cached_slot`. */
SLOW u32 read_more(const u64 *H, const Site *s, u64 v, u32 epoch, u64 length) {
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
SLOW u32 write_more(u64 *H, const Site *s, u64 v, u32 epoch, const Shape *shapes) {
    u32 o = (u32)v, shape = (u32)H[o];
    if (s->inherited == shape && s->epoch == epoch) {
        if (s->holder) { if (s->slot >= ACCESS_SLOT) return 0; }
        else if (!(H[o] & (HF_WATCHED | HF_LAZY)) && shapes[shape].count < shapes[shape].inline_slots) { H[o] = (H[o] & 0xFFFFFFFF00000000ull) | s->slot; return o + 2 + shapes[shape].count; }
    }
    for (int i = 0; i < 4; i++) if (s->shapes[i] == shape) {
        u32 off = s->slots[i];
        return s->watched >> i & 17 ? 0 : off & OVERFLOW_OFFSET ? (u32)(H[o + 1] >> 32) + (off & ~OVERFLOW_OFFSET) : o + off;
    }
    return 0;
}
INLINE int is_key(const u64 *H, u64 v) { return IS_INT(v) ? (int32_t)v >= 0 : IS_STR(v) && H[(u32)v] & HF_ATOM; }
INLINE u32 env_slot(const u64 *H, u32 e, u32 c) { return LIKELY(c < ENV_INLINE) ? e + ENV_FIRST + c : (u32)(H[e + 1] >> 32) + 1 + c - ENV_INLINE; }
/* From now on code of unit `n` runs. 0: it belongs to another realm. */
SLOW int switch_unit(u64 *q, u32 n) {
    const u64 *t = (const u64 *)(q[Q_TOPS] + n * q[Q_TOP_BYTES]); if (*(const u32 *)((const char *)t + q[Q_BUFFER_BYTES]) != (u32)q[Q_REALM]) return 0;
    q[Q_UNIT] = n; q[Q_NAMES] = t[1] ? t[0] : 0; return 1;
}
INLINE int in_unit(u64 *q, u32 n) { return LIKELY(n == (u32)q[Q_UNIT]) || switch_unit(q, n); }
/* Where a top-level name is, or 0: `top_slot`. */
SLOW u32 top_place(const u64 *H, const u64 *S, const u64 *q, u32 b, u32 c, int read) {
    if (!q[Q_NAMES]) return 0;
    const NameIC *n = (const NameIC *)q[Q_NAMES] + b; u32 e = (u32)q[Q_LEXICAL], shape = n->scope;
    if (!shape || (read ? n->accessor : !n->writable)) return 0;
    if (c & 127) { e = (u32)S[1]; for (u32 i = c & 127; --i;) e = (u32)H[e + 2]; }
    if ((u32)H[e] != shape) return 0;
    if (n->owner) { e = n->module ? n->module : (u32)q[Q_GLOBAL]; shape = n->owner; if ((u32)H[e] != shape) return 0; }
    const Shape *s = (const Shape *)q[Q_SHAPES] + shape;
    return n->slot < s->inline_slots ? e + 2 + s->hidden + n->slot : (u32)(H[e + 1] >> 32) + 1 + n->slot - s->inline_slots;
}
/* Where element `i` of the typed array at `o` is, with its kind. 0: outside. 1: not here. */
INLINE uint8_t *element(const u64 *q, const u64 *H, u32 o, u32 i, u32 *kind) {
    static const uint8_t shifts[12] = {0, 0, 0, 1, 1, 2, 2, 3, 3, 1, 2, 3};
    u32 buffer = (u32)H[o + 2]; u64 place = H[buffer + 2], off = H[o + 3], size = H[o + 4];
    if (!IS_INT(off) || !IS_INT(size) || !IS_INT(place) || (int32_t)place < 0) return (uint8_t *)1;
    const u64 *bytes = (const u64 *)(q[Q_BUFFERS] + (u64)(u32)place * q[Q_BUFFER_BYTES]);
    if ((u64)(u32)off + (u32)size > bytes[1]) return (uint8_t *)1;
    *kind = (u32)H[o + 5]; u64 at = (u64)i << shifts[*kind];
    return at >= (u32)size ? 0 : (uint8_t *)bytes[0] + (u32)off + at;
}
/* `typed_get_quick`. EMPTY: not here. */
SLOW u64 typed_get(const u64 *q, const u64 *H, u32 o, u32 i) {
    u32 kind; uint8_t *p = element(q, H, o, i, &kind); if (!p) return UNDEFINED;
    if (p == (uint8_t *)1) return EMPTY;
    int16_t s; int32_t w; float f; double d;
    switch (kind) {
        case 0: return INTV((int8_t)*p);
        case 1: case 2: return INTV(*p);
        case 3: __builtin_memcpy(&s, p, 2); return INTV(s);
        case 4: __builtin_memcpy(&s, p, 2); return INTV((uint16_t)s);
        case 5: __builtin_memcpy(&w, p, 4); return INTV(w);
        case 6: __builtin_memcpy(&w, p, 4); return uintv((u32)w);
        case 10: __builtin_memcpy(&f, p, 4); return numv(f);
        case 11: __builtin_memcpy(&d, p, 8); return numv(d);
    }
    return EMPTY;
}
/* `typed_set_quick`. 0: not here. */
SLOW int typed_set(const u64 *q, const u64 *H, u32 o, u32 i, u64 x) {
    u32 kind, raw; if (!IS_NUM(x) || H[(u32)H[o + 2] + 5] == TRUEV) return 0;
    uint8_t *p = element(q, H, o, i, &kind); if (p == (uint8_t *)1 || (kind >= 7 && kind <= 9)) return 0;
    if (!p) return 1;
    if (kind == 2) { if (!IS_INT(x)) return 0; int32_t n = (int32_t)x; *p = n < 0 ? 0 : n > 255 ? 255 : (uint8_t)n; return 1; }
    if (kind == 10) { float f = (float)num(x); __builtin_memcpy(p, &f, 4); return 1; }
    if (kind == 11) { double d = num(x); __builtin_memcpy(p, &d, 8); return 1; }
    if (!bits_of(x, &raw)) return 0;
    __builtin_memcpy(p, &raw, kind <= 1 ? 1 : kind <= 4 ? 2 : 4); return 1;
}
/* Whether the value of a call at register `a` is returned right after it: `tail_return`. */
INLINE int tail(const u32 *code, const u32 *ip, u32 a) {
    for (int i = 0; i < 16; i++) { u32 w = *ip, next; if ((w & 127) == O_RET) return (w & 128 ? ip[1] : w >> 8 & 255) == a; if ((w & 127) != O_JMP) return 0; next = w & 128 ? ip[2] : w >> 16 & 255; if (next <= (u32)(ip - code)) return 0; ip = code + next; }
    return 0;
}
/* Where the switch at `ip` goes for `v`: to the code after its table when only comparing can tell. */
INLINE u32 switch_place(const u32 *code, const u64 *K, const u64 *H, const u32 *ip, u64 v) {
    u32 c = ip[3]; const u32 *table = ip + 4;
    if (v < BITS(T_INT) || TAG(v) == T_BIGINT || (IS_STR(v) && !(H[(u32)v] & HF_ATOM))) return (u32)(table - code) + (c + 1) * 2;
    u32 h = (u32)(v ^ v >> 32) * 0x9E3779B1u, i; h ^= h >> 15;
    for (i = h & c;; i = (i + 1) & c) { if (table[i * 2] == NIL) return ip[2]; if (K[table[i * 2]] == v) return table[i * 2 + 1]; }
}
