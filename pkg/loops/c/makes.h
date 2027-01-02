/* Flashwright: what takes more than a few steps and is usual all the same: new objects, arrays, functions and scopes, `new`, built-in functions that only calculate,
 * elements that aren't there yet, and loops over arrays. quick.c and the machine code of pieces.c call these, and they do what pkg/engine/js does, or nothing.
 *
 * Objects come from the room that `Runtime.alloc` has open. When that's full, or anything else isn't as usual, the answer is that it's not for here. So nothing
 * is collected meanwhile, and no script runs. */
#pragma once
#include <string.h>
#include "values.h"
#define ALSO static __attribute__((noinline, unused))
/* `Prop`, `Transition` and the start of `PropTable`; a list is its address and its length, and Q_BUFFER_BYTES long. */
typedef struct { u64 key; u32 slot, flags; } Prop;
typedef struct { u32 from, to; u64 key; u32 flags; } Transition;
typedef struct { u32 frame, pc; u64 env; u32 dst; uint8_t cleanup; } Handler;
_Static_assert(sizeof(Prop) == 16 && sizeof(Transition) == 24 && sizeof(Handler) == 24, "layouts");
enum { PF_WRITABLE = 1, PF_ENUMERABLE = 2, PF_ACCESSOR = 8, SF_DICT = 1, SF_NO_EXTEND = 2, SF_INDEXES = 4, C_NATIVE = 19, C_STATE = 41, K_LIST = 1, CHARS = 4, STATE_ARRAY_ITERATOR = 1, STATE_MAP_ITERATOR = 3, STATE_SET_ITERATOR, I_MAP_NEXT = 74, I_GENERATOR_NEXT = 77, C_GENERATOR = 40, G_START = 1, G_RUNNING, G_YIELD, G_DONE = 5, SMALL_LISTS = 33 };
enum { C_HOST = 43, C_MAP = 31, C_SET, C_PROXY = 39, PLAIN = 7, NATIVE_CALL = 14, NATIVE_HAS_INSTANCE, NATIVE_TYPED_LENGTH, NATIVE_MAP_GET = 19, NATIVE_MAP_SET, NATIVE_MAP_HAS, NATIVE_SET_HAS, NATIVE_SET_ADD, NATIVE_APPLY, NATIVE_MAP_DELETE, NATIVE_SET_DELETE, NATIVE_SLICE, NATIVE_SUBSTRING, NATIVE_INDEX_OF, NATIVE_INCLUDES, NATIVE_STARTS_WITH,
    NATIVE_ENDS_WITH, NATIVE_LOWER, NATIVE_UPPER, NATIVE_TRIM, NATIVE_POP, NATIVE_FIND, NATIVE_HAS, NATIVE_AT, NATIVE_CLZ32, NATIVE_NOT_A_NUMBER, NATIVE_FINITE, NATIVE_CODE_POINT_AT, NATIVE_LAST_INDEX_OF, NATIVE_IS, NATIVE_OWN, NATIVE_KEYS, NATIVE_VALUES, C_ARGUMENTS = 27, C_PLAIN_ARGUMENTS, HIDDEN = 5, I_ARRAY_VALUES = 66, I_ARRAY_ITERATOR = 20 };
enum { I_GLOBAL, I_OBJECT, I_FUNCTION, I_ARRAY, I_STRING = 13, I_NUMBER };
#define NAME_KEY (BITS(T_STRING) | 518)
#define CALLER_KEY (BITS(T_STRING) | 576)
#define ARGUMENTS_KEY (BITS(T_STRING) | 578)
#define RETURN_KEY (BITS(T_STRING) | 544)
#define VALUE_KEY (BITS(T_STRING) | 538)
#define DONE_KEY (BITS(T_STRING) | 540)
#define ITERATOR_KEY (BITS(T_SYMBOL) | 748)
#define HF_WIDE 0x010000000000ull
#define HF_ROPE 0x020000000000ull
#define HF_PROTO 0x040000000000ull
#define HF_SEALED 0x100000000000ull
#define HF_NO_EXTEND 0x200000000000ull
#define HF_FIXED_LENGTH 0x400000000000ull
#define HEAP ((u64 *)q[Q_HEAP])
#define SHAPES ((const Shape *)q[Q_SHAPES])
#define HEAD(kind, low, words) ((u64)(low) | (u64)(kind) << 32 | (u64)(words) << 48)
#define OBJ(o) (BITS(T_OBJECT) | (o))

INLINE const u64 *table_of(const u64 *q, u32 shape) { return (const u64 *)(q[Q_TABLES] + SHAPES[shape].table * q[Q_TABLE_BYTES]); }
INLINE const Prop *props_of(const u64 *q, u32 shape) { return (const Prop *)table_of(q, shape)[0]; }
/* `find_prop`, or NIL. */
ALSO u32 find_prop(const u64 *q, u32 shape, u64 key) {
    u32 count = SHAPES[shape].count; if (!count) return NIL;
    const u64 *t = table_of(q, shape); const Prop *props = (const Prop *)t[0];
    if (count <= 8) { for (u32 i = 0; i < count; i++) if (props[i].key == key) return i; return NIL; }
    const u64 *list = (const u64 *)((const char *)t + q[Q_BUFFER_BYTES]); const u32 *index = (const u32 *)list[0]; u64 mask = list[1] - 1;
    for (u64 i = ((key ^ key >> 41) * 0x9E3779B97F4A7C15ull >> 32) & mask;; i = (i + 1) & mask) { u32 e = index[i]; if (!e) return NIL; if (e <= count && props[e - 1].key == key) return e - 1; }
}
INLINE u32 slot_at(const u64 *q, u32 o, u32 shape, u32 slot) { const Shape *s = SHAPES + shape; return slot < s->inline_slots ? o + 2 + s->hidden + slot : (u32)(HEAP[o + 1] >> 32) + 1 + slot - s->inline_slots; }
#define TRANSITION(from, key, flags) ((from) * 0x9E3779B97F4A7C15ull ^ (key) * 0xC2B2AE3D27D4EB4Full ^ (flags) * 0x165667B19E3779F9ull)
/* `root_shape` of an object whose prototype is at `proto`, or 0. */
INLINE u32 root_shape(const u64 *q, u32 proto, u32 cls, u32 hidden, u32 slots) {
    u32 words = (2 + hidden + (slots < 120 ? slots : 120) + 1) & 0xFFFE, id = words << 16 | hidden << 8 | cls, from = proto | 0x80000000u; const Transition *t = (const Transition *)q[Q_TRANSITIONS]; u64 mask = q[Q_TRANSITIONS_N] - 1;
    for (u64 i = TRANSITION(from, 0ull, id) >> 29 & mask;; i = (i + 1) & mask) { if (!t[i].to) return 0; if (t[i].from == from && !t[i].key && t[i].flags == id) return t[i].to; }
}
enum { OPENED_AT_ONCE = 131072 }; /* As in heap.blood. */
/* As `alloc_slow` without the rare cases: what was given back with just this size, or else the newest run that is free, when it's enough. 0: not here,
 * also after each megabyte, so that heap.blood looks whether a collection is due. */
SLOW u32 more_room(u64 *q, u32 n) {
    u64 *H = HEAP, *young = (u64 *)q[Q_YOUNG], i = q[Q_RUNS_N], from = q[Q_BUMP], left = q[Q_BUMP_END] - from, run; u32 *lists = (u32 *)q[Q_FREE], at, len;
    if (n >= 1024 || q[Q_OPENED] >= OPENED_AT_ONCE || (young && q[Q_YOUNG_N] >= q[Q_YOUNG_MAX])) return 0;
    if (n / 2 < SMALL_LISTS && (at = lists[n / 2])) { lists[n / 2] = (u32)H[at + 1]; q[Q_HANDED] += len = n; q[Q_OPENED] += n; }
    else {
        if (!i || left / 2 >= SMALL_LISTS || (len = (u32)((run = ((const u64 *)q[Q_RUNS])[i - 1]) >> 32)) < n) return 0;
        if (left) { H[from] = left; H[from + 1] = lists[left / 2]; lists[left / 2] = (u32)from; }
        at = (u32)run;
        if (len >= OPENED_AT_ONCE * 2) { u32 rest = at + OPENED_AT_ONCE; H[rest] = len -= OPENED_AT_ONCE; H[rest + 1] = 0; ((u64 *)q[Q_RUNS])[i - 1] = rest | (u64)len << 32; len = OPENED_AT_ONCE; } else q[Q_RUNS_N] = i - 1;
        q[Q_OPENED] += len; q[Q_HANDED] += from - q[Q_FROM]; q[Q_FROM] = at; q[Q_BUMP] = at + n; q[Q_BUMP_END] = at + len;
    }
    if (young) young[q[Q_YOUNG_N]++] = (u64)at << 32 | (at + len);
    return at;
}
/* `n` words, or 0. What is made and then not used is garbage like any other: the room may be from somewhere else than before, so it can't be given back. */
INLINE u32 room(u64 *q, u32 n) { u64 at = q[Q_BUMP]; if (UNLIKELY(q[Q_BUMP_END] - at < n)) return more_room(q, n); q[Q_BUMP] = at + n; return (u32)at; }
INLINE u32 new_cell(u64 *q, u32 shape) {
    const Shape *s = SHAPES + shape; u32 n = s->words, o = room(q, n); u64 *c = HEAP + o; if (UNLIKELY(!o)) return 0;
    c[0] = HEAD(s->cls, shape, n); c[1] = 0; for (u32 i = 2; i < n; i += 2) c[i] = c[i + 1] = UNDEFINED; return o;
}
INLINE u32 new_list(u64 *q, u32 cap) { u32 n = cap | 1, at = room(q, n + 1); u64 *c = HEAP + at; if (UNLIKELY(!at)) return 0; c[0] = n | (u64)K_LIST << 32; for (u32 i = 1; i <= n; i++) c[i] = EMPTY; return at; }
/* A list with what `list` has and room for `cap`, or 0. */
INLINE u32 longer(u64 *q, u32 list, u32 cap) { u32 at = cap > 4096 ? 0 : new_list(q, cap), n = (u32)HEAP[list]; if (at && list) memcpy(HEAP + at + 1, HEAP + list + 1, n * 8ull); return at; }
/* An array of length `n` with room for that, or 0. */
INLINE u32 new_array(u64 *q, u32 n) {
    u32 shape = root_shape(q, (u32)((const u64 *)q[Q_INTRINSICS])[I_ARRAY], C_ARRAY, 1, 0), o, list; if (!shape || n > 0x1000 || !(o = new_cell(q, shape))) return 0;
    HEAP[o + 2] = INTV(n); if (n) { if (!(list = new_list(q, n))) return 0; HEAP[o + 1] = list; } return o;
}
/* Where a property goes that `o` doesn't have yet and that has no room in its own cell, when `s` knows the shape it gives. 0: not here. */
ALSO u32 write_new(u64 *q, const Site *s, u64 v) {
    u64 *H = HEAP; u32 o = (u32)v, shape = (u32)H[o], n = SHAPES[shape].count, list = (u32)(H[o + 1] >> 32), i;
    if (s->inherited != shape || s->epoch != (u32)q[Q_EPOCH] || s->holder || n < SHAPES[shape].inline_slots || H[o] & (HF_WATCHED | HF_LAZY)) return 0;
    i = n - SHAPES[shape].inline_slots; if (i >= (u32)H[list]) { if (!(list = longer(q, list, i ? i * 2 : 3))) return 0; H[o + 1] = (u32)H[o + 1] | (u64)list << 32; }
    H[o] = (H[o] & 0xFFFFFFFF00000000ull) | s->slot; return list + 1 + i;
}
/* The shape after `shape` with one more property, or 0 when nothing has gone there yet: `find_transition`. */
INLINE u32 step(const u64 *q, u32 shape, u64 key, u32 flags) {
    const Transition *t = (const Transition *)q[Q_TRANSITIONS]; u64 mask = q[Q_TRANSITIONS_N] - 1;
    for (u64 i = TRANSITION(shape, key, flags) >> 29 & mask;; i = (i + 1) & mask) if (!t[i].to || (t[i].from == shape && t[i].key == key && t[i].flags == flags)) return t[i].to;
}
/* Where the plain property `key` goes that `o` doesn't have yet, if another object went from its shape to one with that. 0: not here. */
ALSO u32 grown(u64 *q, u32 o, u64 key) {
    u64 *H = HEAP; u32 shape = (u32)H[o], n = SHAPES[shape].count, list = (u32)(H[o + 1] >> 32), to, slots;
    if (H[o] & (HF_WATCHED | HF_LAZY | HF_NO_EXTEND | HF_PROTO) || SHAPES[shape].flags & SF_NO_EXTEND || !(to = step(q, shape, key, PLAIN))) return 0;
    slots = SHAPES[to].inline_slots;
    if (n >= slots && n - slots >= (u32)H[list]) { if (!(list = longer(q, list, n > slots ? (n - slots) * 2 : 3))) return 0; H[o + 1] = (u32)H[o + 1] | (u64)list << 32; }
    H[o] = (H[o] & 0xFFFFFFFF00000000ull) | to; return slot_at(q, o, to, n);
}
/* Strings. Text is Latin-1 or UTF-16 and lies in two long lists; a rope is two strings that aren't put together yet. New text goes to the end of `latin`, as far as
 * there is room. */
#define LATIN ((uint8_t *)q[Q_LATIN])
typedef struct { const uint8_t *at; u32 n, from; } Text; /* `from`: where in `latin`, or NIL. */
INLINE u64 string_cell(u64 *q, u32 from, u32 n) { u32 at = room(q, 2); if (!at) return EMPTY; HEAP[at] = HEAD(2, n, 2); HEAP[at + 1] = from; return BITS(T_STRING) | at; }
/* The text of a flat Latin-1 string or a whole number, which goes to `own`. */
INLINE int text_of(const u64 *q, u64 v, char *own, Text *to) {
    if (IS_STR(v)) { u64 h = HEAP[(u32)v]; if (h & (HF_WIDE | HF_ROPE)) return 0; u32 from = (u32)HEAP[(u32)v + 1]; *to = (Text){LATIN + from, (u32)h, from}; return 1; }
    if (!IS_INT(v)) return 0;
    char *p = own + 12; u32 n = (int32_t)v < 0 ? 0u - (u32)v : (u32)v; do *--p = (char)('0' + n % 10); while (n /= 10); if ((int32_t)v < 0) *--p = '-';
    *to = (Text){(const uint8_t *)p, (u32)(own + 12 - p), NIL}; return 1;
}
/* `concat`, of strings and whole numbers, at least one of which is a string. EMPTY: not here. */
ALSO u64 join(u64 *q, u64 x, u64 y) {
    char own[12]; Text a, b; u64 n = q[Q_LATIN_N], room_ = q[Q_LATIN_MAX] - n;
    if (IS_STR(x) && IS_STR(y)) { if (!(u32)HEAP[(u32)x]) return y; if (!(u32)HEAP[(u32)y]) return x; } else if (!IS_STR(x) && !IS_STR(y)) return EMPTY;
    if (!text_of(q, x, own, &a) || !text_of(q, y, own, &b)) { a = b = (Text){0, 0, NIL}; goto rope; }
    if (a.from != NIL && (u64)a.from + a.n == n && a.n + b.n < 1u << 28) { if (b.n > room_) return EMPTY; u64 v = string_cell(q, a.from, a.n + b.n); if (v == EMPTY) return v; memmove(LATIN + n, b.at, b.n); q[Q_LATIN_N] = n + b.n; return v; }
    if (a.n + b.n <= 256) { if (a.n + b.n > room_) return EMPTY; u64 v = string_cell(q, (u32)n, a.n + b.n); if (v == EMPTY) return v; memmove(LATIN + n, a.at, a.n); memmove(LATIN + n + a.n, b.at, b.n); q[Q_LATIN_N] = n + a.n + b.n; return v; }
rope:
    if (!IS_STR(x) || !IS_STR(y)) return EMPTY;
    u64 h = HEAP[(u32)x], k = HEAP[(u32)y]; if (((h | k) & (HF_ROPE | HF_WIDE)) == HF_WIDE || (u64)(u32)h + (u32)k >= 1u << 24) return EMPTY;
    u32 at = room(q, 2); if (!at) return EMPTY; HEAP[at] = HEAD(2, (u32)h + (u32)k, 2) | HF_ROPE | ((h | k) & HF_WIDE); HEAP[at + 1] = (u32)x | (u64)(u32)y << 32; return BITS(T_STRING) | at;
}
/* `==` to `!==` of two strings by their text. EMPTY: a rope. */
ALSO u64 same_text(const u64 *q, u32 k, u64 x, u64 y) {
    u64 a = HEAP[(u32)x], b = HEAP[(u32)y]; u32 n = (u32)a, i = (u32)HEAP[(u32)x + 1], j = (u32)HEAP[(u32)y + 1]; int yes = n == (u32)b; if ((a | b) & HF_ROPE) return EMPTY;
    const uint16_t *W = (const uint16_t *)q[Q_WIDE]; if (!yes) goto done;
    if (!((a | b) & HF_WIDE)) yes = !memcmp(LATIN + i, LATIN + j, n); else if (a & b & HF_WIDE) yes = !memcmp(W + i, W + j, n * 2ull);
    else { if (a & HF_WIDE) { u32 t = i; i = j; j = t; } for (u32 l = 0; l < n && yes; l++) yes = LATIN[i + l] == W[j + l]; }
done: return BOOLV(yes == !(k & 1));
}
/* `<` to `>=` of two strings. EMPTY: a rope. */
ALSO u64 order(const u64 *q, u32 k, u64 x, u64 y) {
    u64 a = HEAP[(u32)x], b = HEAP[(u32)y]; u32 n = (u32)a < (u32)b ? (u32)a : (u32)b, i = (u32)HEAP[(u32)x + 1], j = (u32)HEAP[(u32)y + 1], l = 0; int64_t d = 0; if ((a | b) & HF_ROPE) return EMPTY;
#define UNIT(h, at) ((h) & HF_WIDE ? ((const uint16_t *)q[Q_WIDE])[at] : LATIN[at])
    while (l < n && !(d = (int64_t)UNIT(a, i + l) - UNIT(b, j + l))) l++;
#undef UNIT
    if (!d) d = (int64_t)(u32)a - (u32)b;
    return BOOLV(k == 16 ? d < 0 : k == 17 ? d <= 0 : k == 18 ? d > 0 : d >= 0);
}
/* What `arith` leaves: adding strings, and comparing what aren't two numbers. */
ALSO u64 other(u64 *q, const u64 *H, u32 k, u64 x, u64 y) {
    if (k == 0) return join(q, x, y);
    if (k >= 16 && IS_STR(x) && IS_STR(y)) return order(q, k, x, y);
    if (k < 12 || k > 15 || (IS_NUM(x) && IS_NUM(y))) return EMPTY;
    u64 v = same(H, k, x, y); return v == EMPTY && IS_STR(x) && IS_STR(y) ? same_text(q, k, x, y) : v;
}
/* `typeof`. EMPTY: a proxy. */
ALSO u64 type_of(const u64 *q, u64 v) {
    u32 name = 672; if (IS_NUM(v)) name = 670; else if (IS_OBJ(v)) { u32 c = CLASS(HEAP[(u32)v]); if (c == 39) return EMPTY; name = c == C_HOST_ALL ? 658 : c >= C_FUNCTION && c <= 20 ? 668 : 666; }
    else if (v == UNDEFINED) name = 658; else if (v == NULLV) name = 666; else if (v == TRUEV || v == FALSEV) name = 674; else if (TAG(v) == T_SYMBOL) name = 676; else if (TAG(v) == T_BIGINT) name = 678; else if (!IS_STR(v)) return EMPTY;
    return BITS(T_STRING) | name;
}
/* Whether an atom can't be the index of an element. */
INLINE int named(const u64 *q, u64 key) { u64 h = HEAP[(u32)key]; return (u32)h && !(h & HF_WIDE) && (uint8_t)(LATIN[(u32)HEAP[(u32)key + 1]] - '0') > 9; }
/* Whether an element that the object at `o` lacks may come from a prototype: `inherits_elements`. Some prototype of every page's window has indexes, so the flag alone says nothing. */
ALSO int chain_has_indexes(const u64 *q, u32 o) {
    const u64 *H = HEAP;
    for (u32 at = SHAPES[(u32)H[o]].proto; at; at = SHAPES[(u32)H[at]].proto) {
        u32 cls = CLASS(H[at]), list = (u32)H[at + 1]; if (cls < C_OBJECT || (cls > C_FUNCTION && cls != C_HOST) || SHAPES[(u32)H[at]].flags & SF_INDEXES) return 1;
        for (u32 i = 0, n = list ? (u32)H[list] : 0; i < n; i++) if (H[list + 1 + i] != EMPTY) return 1;
    }
    return 0;
}
INLINE int inherits_elements(const u64 *q, u32 o) { return q[Q_INDEX_PROTOS] && chain_has_indexes(q, o); }
/* Element `i` of array `o`, which isn't there yet: a hole, or the next one. */
/* With room for `n` from there on, which count already if `i` is the next one. */
ALSO int append(u64 *q, u32 o, u32 i, u64 v, u32 n) {
    u64 *H = HEAP; u64 h = H[o], len = H[o + 2]; u32 list = (u32)H[o + 1], cap = (u32)H[list];
    if (h & (HF_FROZEN | HF_SEALED | HF_NO_EXTEND | HF_FIXED_LENGTH | HF_PROTO) || SHAPES[(u32)h].flags & (SF_INDEXES | SF_NO_EXTEND) || !IS_INT(len) || i > (u32)len || i >= 0x7FFFFFFF - n || inherits_elements(q, o)) return 0;
    if (UNLIKELY(i + n > cap)) { u32 more = i < 4 ? 4 : cap + cap / 2 + 1; if (!(list = longer(q, list, more >= i + n ? more : i + n))) return 0; H[o + 1] = (H[o + 1] & 0xFFFFFFFF00000000ull) | list; }
    if (i == (u32)len) H[o + 2] = INTV(i + n);
    H[list + 1 + i] = v; return 1;
}
/* Whether `key`, which isn't an index, is a property like any other of an object of this kind. */
INLINE int ordinary(const u64 *q, u32 cls, u64 h, u64 key) {
    if (cls < C_OBJECT || (cls > 38 && cls != 40 && cls != 43) || cls == C_TYPED) return 0;
    return !((cls == C_ARRAY || cls == 24 || h & HF_LAZY) && (key == q[Q_LENGTH] || (h & HF_LAZY && (key == NAME_KEY || key == q[Q_PROTOTYPE]))));
}
/* Whether such objects get new properties here: the usual ones, functions, and those of the page. */
INLINE int grows(u32 cls) { return cls == C_OBJECT || cls == C_FUNCTION || cls == C_HOST; }
/* `fill_site` for a property that `o` has itself. */
INLINE void fill(const u64 *q, const Site *site, u32 shape, const Prop *x) {
    Site *s = (Site *)site; const Shape *k = SHAPES + shape; u32 i = s->next & 3;
    s->watched = (uint8_t)((s->watched & ~(17u << i)) | (x->flags & PF_WRITABLE ? 0 : 16u << i)); s->shapes[i] = shape;
    s->slots[i] = x->slot < k->inline_slots ? 2u + k->hidden + x->slot : OVERFLOW_OFFSET | (x->slot - k->inline_slots + 1); if (!i) s->inline_offset = x->slot < k->inline_slots ? s->slots[0] : 0;
    s->next = (uint8_t)((i + 1) & 3);
}
/* The property of `v` that `s` is for, which it doesn't know there. Where it's inherited, `fill_site` remembers that as long as it has room for more. EMPTY: not here. */
ALSO u64 read_named(u64 *q, const Site *s, u64 v) {
    const u64 *H = HEAP; u64 key = s->key; u32 at = (u32)v; if (TAG(key) != T_STRING || !named(q, key)) return EMPTY;
    if (IS_STR(v)) { if (key == q[Q_LENGTH]) return uintv((u32)H[at]); if (!s->shapes[3]) return EMPTY; at = (u32)((const u64 *)q[Q_INTRINSICS])[I_STRING]; } else if (IS_NUM(v)) at = (u32)((const u64 *)q[Q_INTRINSICS])[I_NUMBER]; else if (!IS_OBJ(v)) return EMPTY;
    for (int n = 0; n < 12; n++) {
        u64 h = H[at]; u32 shape = (u32)h, p; if (!ordinary(q, CLASS(h), h, key)) return EMPTY;
        if ((p = find_prop(q, shape, key)) != NIL) {
            const Prop *x = props_of(q, shape) + p; if (x->flags & PF_ACCESSOR) return EMPTY;
            if (at == (u32)v && IS_OBJ(v) && !(SHAPES[shape].flags & SF_DICT)) fill(q, s, shape, x); else if (!s->shapes[3] && !IS_NUM(v)) return EMPTY;
            return H[slot_at(q, at, shape, x->slot)];
        }
        if (!(at = SHAPES[shape].proto)) return UNDEFINED;
    }
    return EMPTY;
}
/* The getter (`which` 1) or setter (2) of the property of object `v` that `s` is for. 0: not here. */
ALSO u64 accessor(const u64 *q, const Site *s, u64 v, u32 which) {
    const u64 *H = HEAP; u64 key = s->key, h, fn; u32 at = (u32)v, shape = (u32)H[at], pair = 0, p;
    if (s->slot == ACCESS_SLOT && s->inherited == shape && s->epoch == (u32)q[Q_EPOCH]) pair = (u32)H[s->holder];
    else if (TAG(key) != T_STRING || !named(q, key) || key == CALLER_KEY || key == ARGUMENTS_KEY) return 0;
    for (int n = 0; !pair; n++) {
        h = H[at]; shape = (u32)h; if (n > 12 || !ordinary(q, CLASS(h), h, key)) return 0;
        if ((p = find_prop(q, shape, key)) != NIL) { const Prop *x = props_of(q, shape) + p; if (!(x->flags & PF_ACCESSOR)) return 0; pair = (u32)H[slot_at(q, at, shape, x->slot)]; }
        else if (!(at = SHAPES[shape].proto)) return 0;
    }
    fn = H[pair + which]; return IS_OBJ(fn) ? fn : 0;
}
/* Where to write it, of an object where `s` doesn't know it. 0: not here. A new property that `s` could still remember is for `dispatch`, which remembers
 * none that the prototypes have, too. */
ALSO u32 write_named(u64 *q, const Site *s, u64 v) {
    const u64 *H = HEAP; u64 key = s->key, h = H[(u32)v]; u32 o = (u32)v, shape = (u32)h, p; if (TAG(key) != T_STRING || !named(q, key) || !ordinary(q, CLASS(h), h, key)) return 0;
    if ((p = find_prop(q, shape, key)) != NIL) { const Prop *x = props_of(q, shape) + p; if ((x->flags & (PF_ACCESSOR | PF_WRITABLE)) != PF_WRITABLE) return 0; if (!(SHAPES[shape].flags & SF_DICT)) fill(q, s, shape, x); else if (!s->shapes[3]) return 0; return slot_at(q, o, shape, x->slot); }
    if (!grows(CLASS(h))) return 0;
    int kept = s->inherited && s->inherited != shape;
    for (u32 up = SHAPES[shape].proto, n = 0; up; up = SHAPES[(u32)H[up]].proto) {
        u64 k = H[up]; if (++n > 12 || !ordinary(q, CLASS(k), k, key)) return 0;
        if ((p = find_prop(q, (u32)k, key)) != NIL) { if ((props_of(q, (u32)k)[p].flags & (PF_ACCESSOR | PF_WRITABLE)) != PF_WRITABLE) return 0; kept = 1; break; }
    }
    return kept ? grown(q, o, key) : 0;
}
/* The rest of `index_fast`. */
ALSO u64 index_more(u64 *q, u64 o, u64 key) {
    const u64 *H = HEAP; u32 at = (u32)o, i = (u32)key;
    if (IS_INT(key)) {
        if ((int32_t)i < 0) return EMPTY;
        if (IS_STR(o)) {
            u64 h = H[at]; if (i >= (u32)h || h & HF_ROPE) return EMPTY;
            u32 from = (u32)H[at + 1], u = h & HF_WIDE ? ((const uint16_t *)q[Q_WIDE])[from + i] : ((const uint8_t *)q[Q_LATIN])[from + i]; return u < 256 ? BITS(T_STRING) | (CHARS + u * 2) : EMPTY;
        }
        if (!IS_OBJ(o)) return EMPTY;
        u32 cls = CLASS(H[at]), list = (u32)H[at + 1];
        if (cls == C_TYPED) return typed_get(q, H, at, i);
        if (cls == C_ARGUMENTS) { u32 map = (u32)H[at + 3]; if (i < (u32)H[map] && H[map + 1 + i] != EMPTY) return EMPTY; }
        else if (cls != C_ARRAY && cls != C_OBJECT && cls != C_PLAIN_ARGUMENTS) return EMPTY;
        if (i < (u32)H[list] && H[list + 1 + i] != EMPTY) return H[list + 1 + i];
        if (cls != C_ARRAY && cls != C_OBJECT) return EMPTY;
        if (SHAPES[(u32)H[at]].flags & SF_INDEXES) { u32 shape = (u32)H[at], p = find_prop(q, shape, INTV(i)); if (p != NIL) { const Prop *x = props_of(q, shape) + p; return x->flags & PF_ACCESSOR ? EMPTY : H[slot_at(q, at, shape, x->slot)]; } }
        return inherits_elements(q, at) ? EMPTY : UNDEFINED;
    }
    if (!IS_OBJ(o) || !IS_STR(key) || !(H[i] & HF_ATOM) || key == CALLER_KEY || key == ARGUMENTS_KEY) return EMPTY;
    for (int n = 0; n < 8; n++) {
        if (!ordinary(q, CLASS(H[at]), H[at], key)) return EMPTY;
        u32 shape = (u32)H[at], p = find_prop(q, shape, key);
        if (p != NIL) { const Prop *x = props_of(q, shape) + p; return x->flags & PF_ACCESSOR ? EMPTY : H[slot_at(q, at, shape, x->slot)]; }
        if (!(at = SHAPES[shape].proto)) return UNDEFINED;
    }
    return EMPTY;
}
/* The rest of `set_index_fast`. */
ALSO int set_index_more(u64 *q, u64 o, u64 key, u64 v) {
    u64 *H = HEAP; u32 at = (u32)o; if (!IS_OBJ(o)) return 0;
    if (IS_INT(key)) { if ((int32_t)key < 0) return 0; u32 cls = CLASS(H[at]); return cls == C_TYPED ? typed_set(q, H, at, (u32)key, v) : cls == C_ARRAY && append(q, at, (u32)key, v, 1); }
    if (!IS_STR(key) || !(H[(u32)key] & HF_ATOM) || !ordinary(q, CLASS(H[at]), H[at], key)) return 0;
    u32 shape = (u32)H[at], p = find_prop(q, shape, key);
    if (p == NIL) {
        if (!named(q, key) || !grows(CLASS(H[at]))) return 0;
        for (u32 up = SHAPES[shape].proto, n = 0; up; up = SHAPES[(u32)H[up]].proto) if (++n > 12 || !ordinary(q, CLASS(H[up]), H[up], key) || find_prop(q, (u32)H[up], key) != NIL) return 0;
        if (!(p = grown(q, at, key))) return 0;
        H[p] = v; return 1;
    }
    const Prop *x = props_of(q, shape) + p; if ((x->flags & (PF_ACCESSOR | PF_WRITABLE)) != PF_WRITABLE) return 0;
    H[slot_at(q, at, shape, x->slot)] = v; return 1;
}
/* Which of quick.blood's functions the native `fn` is, or 0. */
INLINE u32 native_kind(const u64 *q, u64 fn) { u64 raw = HEAP[(u32)fn + 2], m = raw & 4095, id = raw >> 12 & 65535; const uint8_t *known = (const uint8_t *)q[Q_NATIVES]; return !known || m >= 32 || id >= 128 ? 0 : known[m << 7 | id]; }
/* The length of the typed array `v`, when that is what `s` asks for and the built-in getter would answer. EMPTY: not here, and also when `s` has nothing for
 * now: `dispatch` remembers the getter there, and hot_loop.blood asks for that. */
ALSO u64 typed_length(const u64 *q, const Site *s, u64 v) {
    static const uint8_t shifts[12] = {0, 0, 0, 1, 1, 2, 2, 3, 3, 1, 2, 3}; const u64 *H = HEAP, key = q[Q_LENGTH]; u32 o = (u32)v, shape = (u32)H[o], kind, pair = 0, p, at; u64 fn;
    if (s->key != key || !IS_OBJ(v) || CLASS(H[o]) != C_TYPED || s->slot != ACCESS_SLOT || s->epoch != (u32)q[Q_EPOCH]) return EMPTY;
    if (s->inherited == shape) pair = (u32)H[s->holder];
    else if (find_prop(q, shape, key) != NIL) return EMPTY;
    for (at = SHAPES[shape].proto; !pair; at = SHAPES[shape].proto) {
        if (!at || CLASS(H[at]) != C_OBJECT) return EMPTY;
        shape = (u32)H[at]; if ((p = find_prop(q, shape, key)) == NIL) continue;
        const Prop *x = props_of(q, shape) + p; if (!(x->flags & PF_ACCESSOR)) return EMPTY; pair = (u32)H[slot_at(q, at, shape, x->slot)];
    }
    fn = H[pair + 1]; if (!IS_OBJ(fn) || CLASS(H[(u32)fn]) != C_NATIVE || native_kind(q, fn) != NATIVE_TYPED_LENGTH || element(q, H, o, 0, &kind) == (uint8_t *)1) return EMPTY;
    return INTV((u32)H[o + 4] >> shifts[H[o + 5] & 15]);
}
/* Maps and sets: lib_table.blood has how they lie. EMPTY: not here. */
INLINE u32 mix(u32 x) { x = (x ^ x >> 16) * 0x7FEB352D; x = (x ^ x >> 15) * 0x846CA68B; return x ^ x >> 16; }
ALSO u64 collection(u64 *q, u32 which, u64 on, u64 k, u64 v) {
    u64 *H = HEAP; if (!IS_OBJ(on) || CLASS(H[(u32)on]) != (which < NATIVE_SET_HAS || which == NATIVE_MAP_DELETE ? C_MAP : C_SET) || TAG(k) == T_BIGINT) return EMPTY;
    u64 *t = H + (u32)on + 2; u32 list = (u32)t[0], n = (u32)t[1], hash, h = 0, p = 0;
    if (!IS_INT(k) && IS_NUM(k)) k = num(k) == 0 ? INTV(0) : numv(num(k));
    if (IS_INT(k)) hash = mix((u32)k);
    else if (IS_STR(k)) {
        u64 s = H[(u32)k], at = H[(u32)k + 1]; if (s & HF_ROPE) return EMPTY;
        if (!(hash = (u32)(at >> 32))) {
            hash = 0x811C9DC5; if (s & HF_WIDE) for (u32 i = 0; i < (u32)s; i++) hash = (hash ^ ((const uint16_t *)q[Q_WIDE])[(u32)at + i]) * 0x01000193; else for (u32 i = 0; i < (u32)s; i++) hash = (hash ^ LATIN[(u32)at + i]) * 0x01000193;
            hash ^= hash >> 15; if (!hash) hash = 1; H[(u32)k + 1] = (u32)at | (u64)hash << 32;
        }
        hash = mix(hash);
    } else hash = mix((u32)k ^ (u32)(k >> 32));
    if (n) for (h = hash & (n - 1); (p = (u32)H[list + 1 + h]); h = (h + 1) & (n - 1)) { u64 x = H[list + p]; if (x == k || (IS_STR(x) && IS_STR(k) && same_text(q, 14, x, k) == TRUEV)) break; }
    switch (which) {
        case NATIVE_MAP_HAS: case NATIVE_SET_HAS: return BOOLV(p);
        case NATIVE_MAP_GET: return p ? H[list + p + 1] : UNDEFINED;
        case NATIVE_MAP_DELETE: case NATIVE_SET_DELETE: if (!p) return FALSEV; H[list + p] = H[list + p + 1] = EMPTY; t[3]--; return TRUEV;
        case NATIVE_SET_ADD: v = k;
    }
    if (p) { H[list + p + 1] = v; return on; }
    u32 len = (u32)t[2]; if (len == n / 2 || t[4] == 0xFFFFFFFFFFFFull) return EMPTY;
    p = n + 1 + 3 * len; H[list + 1 + h] = p; H[list + p] = k; H[list + p + 1] = v; H[list + p + 2] = t[4];
    t[2]++; t[3]++; t[4]++; return on;
}
/* `v` leaves the function with `mode` TRUEV, or the block with NULLV, for the instruction at `b`, past the handlers above `to`. The `finally` that comes first, which does
 * this again at its end (RESUME), or NIL. As in `dispatch`. */
INLINE u32 divert(u64 *q, u64 *S, u64 v, u64 mode, u32 b, u32 c, u64 to) {
    while (q[Q_HANDLERS] > to) {
        const Handler *h = (const Handler *)q[Q_HANDLERS_AT] + --q[Q_HANDLERS]; if (!h->cleanup) continue;
        u64 *t = (u64 *)q[Q_STACK] + h->dst; t[0] = v; t[1] = mode; t[2] = b; t[3] = c; t[4] = S[0]; S[1] = h->env; return h->pc;
    }
    return NIL;
}
/* `x instanceof f` and `x in f`, when no script has a say in it. EMPTY: not here. */
/* NOTHING: `own` is the function that says it. */
ALSO u64 relation(const u64 *q, u32 op, u64 x, u64 f, u64 *own) {
    const u64 *H = HEAP; if (!IS_OBJ(f)) return EMPTY;
    if (op == O_IN) {
        if (IS_INT(x) && CLASS(H[(u32)f]) == C_ARRAY) { u32 list = (u32)H[(u32)f + 1]; return (int32_t)x >= 0 && (u32)x < (u32)H[list] && H[list + 1 + (u32)x] != EMPTY ? TRUEV : EMPTY; }
        if (!IS_STR(x) || !(H[(u32)x] & HF_ATOM) || !named(q, x)) return EMPTY;
        for (u32 o = (u32)f, n = 0; o; o = SHAPES[(u32)H[o]].proto) { if (++n > 8 || CLASS(H[o]) != C_OBJECT || H[o] & HF_LAZY) return EMPTY; if (find_prop(q, (u32)H[o], x) != NIL) return TRUEV; }
        return FALSEV;
    }
    if (CLASS(H[(u32)f]) != C_FUNCTION && CLASS(H[(u32)f]) != C_NATIVE) return EMPTY;
    u32 p = NIL, shape, o, n = 0;
    for (o = (u32)f; o; o = SHAPES[shape].proto) { u32 c = CLASS(H[o]); if (++n > 8 || (c != C_FUNCTION && c != C_NATIVE && c != C_OBJECT)) return EMPTY; if ((p = find_prop(q, shape = (u32)H[o], BITS(T_SYMBOL) | 752)) != NIL) break; }
    if (!o) return EMPTY;
    const Prop *s = props_of(q, shape) + p; if (s->flags & PF_ACCESSOR) return EMPTY;
    u64 test = H[slot_at(q, o, shape, s->slot)]; if (!IS_OBJ(test)) return EMPTY;
    if (CLASS(H[(u32)test]) == C_FUNCTION) { *own = test; return NOTHING; }
    if (CLASS(H[(u32)test]) != C_NATIVE || native_kind(q, test) != NATIVE_HAS_INSTANCE) return EMPTY;
    if (!IS_OBJ(x)) return FALSEV;
    shape = (u32)H[(u32)f]; if (H[(u32)f] & HF_LAZY || (p = find_prop(q, shape, q[Q_PROTOTYPE])) == NIL) return EMPTY;
    s = props_of(q, shape) + p; if (s->flags & PF_ACCESSOR) return EMPTY;
    u64 proto = H[slot_at(q, (u32)f, shape, s->slot)]; if (!IS_OBJ(proto)) return EMPTY;
    for (o = (u32)x;;) { if (CLASS(H[o]) == C_PROXY) return EMPTY; if (!(o = SHAPES[(u32)H[o]].proto)) return FALSEV; if (o == (u32)proto) return TRUEV; }
}
/* `{ [key]: v }` and `{ ...from }` for the object at `o`. 0: not here, though some properties may be there already: once more does no harm. */
INLINE int define(u64 *q, u32 o, u64 key, u64 v) {
    u64 *H = HEAP; u32 shape = (u32)H[o], p = find_prop(q, shape, key), at;
    if (p == NIL) { if (!(at = grown(q, o, key))) return 0; } else { const Prop *x = props_of(q, shape) + p; if (x->flags != PLAIN) return 0; at = slot_at(q, o, shape, x->slot); }
    H[at] = v; return 1;
}
ALSO int copy(u64 *q, u64 to, u64 from) {
    const u64 *H = HEAP; if (NULLISH(from)) return 1; if (!IS_OBJ(from) || from == to || CLASS(H[(u32)to]) != C_OBJECT || CLASS(H[(u32)from]) != C_OBJECT) return 0;
    u32 o = (u32)from, shape = (u32)H[o], n = SHAPES[shape].count; if (H[o] & HF_LAZY || SHAPES[shape].flags & SF_INDEXES || (u32)H[o + 1]) return 0;
    if (!n) return 1;
    const Prop *p = props_of(q, shape); for (u32 i = 0; i < n; i++) if (p[i].key && p[i].flags & PF_ENUMERABLE && (p[i].flags & PF_ACCESSOR || TAG(p[i].key) != T_STRING)) return 0;
    for (u32 i = 0; i < n; i++) if (p[i].key && p[i].flags & PF_ENUMERABLE && !define(q, (u32)to, p[i].key, H[slot_at(q, o, shape, p[i].slot)])) return 0;
    return 1;
}
/* Part of a flat string: `substring`. */
INLINE u64 part(u64 *q, u64 s, u32 from, u32 to) {
    const u64 *H = HEAP; u64 h = H[(u32)s]; u32 at = (u32)H[(u32)s + 1] + from, n = to - from, o; if (to <= from) return BITS(T_STRING) | 2; if (n == (u32)h) return s;
    if (n == 1) { u32 u = h & HF_WIDE ? ((const uint16_t *)q[Q_WIDE])[at] : LATIN[at]; return u < 256 ? BITS(T_STRING) | (CHARS + u * 2) : EMPTY; }
    if (!(o = room(q, 2))) return EMPTY;
    HEAP[o] = HEAD(2, n, 2) | (h & HF_WIDE); HEAP[o + 1] = at; return BITS(T_STRING) | o;
}
/* Built-in functions of strings. */
ALSO u64 of_text(u64 *q, u32 which, u64 on, u64 x, u64 y) {
    const u64 *H = HEAP; if (!IS_STR(on)) return EMPTY; u64 h = H[(u32)on]; int64_t n = (u32)h, a, b; if (h & HF_ROPE) return EMPTY;
    if (which == NATIVE_SLICE || which == NATIVE_SUBSTRING) {
        if (!(IS_INT(x) || x == UNDEFINED) || !(IS_INT(y) || y == UNDEFINED)) return EMPTY;
        a = IS_INT(x) ? (int32_t)x : 0; b = IS_INT(y) ? (int32_t)y : n;
        if (which == NATIVE_SLICE) { if (a < 0) a += n; if (b < 0) b += n; }
        a = a < 0 ? 0 : a > n ? n : a; b = b < 0 ? 0 : b > n ? n : b; if (which == NATIVE_SUBSTRING && a > b) { int64_t t = a; a = b; b = t; }
        return part(q, on, (u32)a, (u32)b);
    }
    if (h & HF_WIDE) return EMPTY;
    const uint8_t *t = LATIN + (u32)H[(u32)on + 1];
    if (which >= NATIVE_LOWER && which <= NATIVE_TRIM) {
        if (which == NATIVE_TRIM) {
#define BLANK(c) ((c) == 32 || ((c) >= 9 && (c) <= 13) || (c) == 160)
            a = 0; b = n; while (a < b && BLANK(t[a])) a++; while (b > a && BLANK(t[b - 1])) b--; return part(q, on, (u32)a, (u32)b);
        }
        uint8_t from = which == NATIVE_LOWER ? 'A' : 'a'; int change = 0; for (a = 0; a < n; a++) { if (t[a] > 127) return EMPTY; change |= (uint8_t)(t[a] - from) < 26; }
        if (!change) return on;
        if (n == 1) return BITS(T_STRING) | (CHARS + (*t ^ 32u) * 2);
        u64 to = q[Q_LATIN_N], v; if ((u64)n > q[Q_LATIN_MAX] - to || (v = string_cell(q, (u32)to, (u32)n)) == EMPTY) return EMPTY;
        for (a = 0; a < n; a++) LATIN[to + a] = (uint8_t)(t[a] - from) < 26 ? t[a] ^ 32 : t[a];
        q[Q_LATIN_N] = to + n; return v;
    }
    if (!IS_STR(x) || H[(u32)x] & (HF_ROPE | HF_WIDE) || !(IS_INT(y) || (y == UNDEFINED))) return EMPTY;
    const uint8_t *w = LATIN + (u32)H[(u32)x + 1]; int64_t m = (u32)H[(u32)x]; a = IS_INT(y) ? (int32_t)y : 0; a = a < 0 ? 0 : a > n ? n : a;
    /* A pattern that nearly fits everywhere would take its length times the text's, with nobody asking whether that has to end. find.blood and string.blood know a shorter way.
     * Starting again costs something as well, where a short pattern's first letter is nearly everywhere. */
    if (which == NATIVE_LAST_INDEX_OF) { if (m >= 32 && n - m >= 64) return EMPTY; b = IS_INT(y) && a < n - m ? a : n - m; while (b >= 0 && memcmp(t + b, w, m)) b--; return INTV(b < 0 ? -1 : b); }
    if (which == NATIVE_ENDS_WITH) { b = IS_INT(y) ? a : n; return BOOLV(m <= b && !memcmp(t + b - m, w, m)); }
    if (which == NATIVE_STARTS_WITH) return BOOLV(m <= n - a && !memcmp(t + a, w, m));
    if (!m) b = a;
    else {
        /* Only so far: find.blood takes longer to begin, and is faster then. */
        int64_t from = a, spent = 0, last = n - m + 1, end = last > from + 1024 ? from + 1024 : last;
        for (b = -1;; a++) { const uint8_t *c = a < end ? memchr(t + a, *w, end - a) : NULL; if (!c) { if (end < last) return EMPTY; break; } a = c - t; if (!memcmp(c, w, m)) { b = a; break; } if ((spent += m + 16) > (a - from) * 8 + 8192) return EMPTY; } }
    return which == NATIVE_INDEX_OF ? INTV(b) : BOOLV(b >= 0);
}
/* Built-in functions of arrays. */
ALSO u64 of_array(u64 *q, u32 which, u64 on, u64 x, u32 argc) {
    u64 *H = HEAP, v, r; if (!IS_OBJ(on) || CLASS(H[(u32)on]) != C_ARRAY || !IS_INT(H[(u32)on + 2])) return EMPTY;
    u32 o = (u32)on, n = (u32)H[o + 2], list = (u32)H[o + 1]; if (n > (u32)H[list]) return EMPTY;
    if (which == NATIVE_POP) {
        if (H[o] & (HF_FROZEN | HF_SEALED | HF_FIXED_LENGTH | HF_PROTO)) return EMPTY;
        if (!n) return UNDEFINED;
        if ((v = H[list + n]) == EMPTY) return EMPTY;
        H[list + n] = EMPTY; H[o + 2] = INTV(n - 1); return v;
    }
    if (argc != 1) return EMPTY;
    if (which == NATIVE_AT) { if (!IS_INT(x)) return EMPTY; int64_t i = (int32_t)x; if (i < 0) i += n; return i < 0 || i >= n ? UNDEFINED : H[list + 1 + i]; }
    if (x == NANV || TAG(x) == T_BIGINT) return EMPTY;
    u64 spent = 0; /* Long texts of the same length: array.blood looks at the clock between them. */
    for (u32 i = 0; i < n; i++) {
        v = H[list + 1 + i]; if (v == EMPTY) return EMPTY;
        if (v != x) { if (IS_NUM(x) ? !IS_NUM(v) || num(v) != num(x) : !IS_STR(x) || !IS_STR(v)) continue; if (IS_STR(x)) { if ((u32)H[(u32)v] == (u32)H[(u32)x] && (spent += (u32)H[(u32)x]) > 1 << 22) return EMPTY; if ((r = same_text(q, 14, v, x)) == EMPTY) return EMPTY; if (r != TRUEV) continue; } }
        return which == NATIVE_FIND ? INTV(i) : TRUEV;
    }
    return which == NATIVE_FIND ? INTV(-1) : FALSEV;
}
/* `Object.is`, other than for the same bits. EMPTY: not here. */
ALSO u64 same_value(const u64 *q, u64 x, u64 y) {
    if (IS_NUM(x) && IS_NUM(y)) { double d = num(x), e = num(y); return BOOLV((d == e && !signbit(d) == !signbit(e)) || (d != d && e != e)); }
    if (IS_STR(x) && IS_STR(y)) return same_text(q, 14, x, y);
    return TAG(x) == T_BIGINT ? EMPTY : FALSEV;
}
/* `Object.keys` and `Object.values` of an object like most. EMPTY: not here. */
ALSO u64 listing(u64 *q, u64 v, int values) {
    u64 *H = HEAP; u32 from = (u32)v, shape, n = 0, o, list; if (!IS_OBJ(v) || CLASS(H[from]) != C_OBJECT || H[from] & HF_LAZY || (u32)H[from + 1] || SHAPES[shape = (u32)H[from]].flags & SF_INDEXES) return EMPTY;
    u32 count = SHAPES[shape].count; const Prop *p = count ? props_of(q, shape) : NULL;
#define LISTED(i) (TAG(p[i].key) == T_STRING && p[i].flags & PF_ENUMERABLE)
    for (u32 i = 0; i < count; i++) if (LISTED(i)) { if (values && p[i].flags & PF_ACCESSOR) return EMPTY; n++; }
    if (!(o = new_array(q, n))) return EMPTY;
    list = (u32)H[o + 1] + 1; for (u32 i = 0; i < count; i++) if (LISTED(i)) H[list++] = values ? H[slot_at(q, from, shape, p[i].slot)] : p[i].key;
#undef LISTED
    return OBJ(o);
}
/* `collection_next` for the iterator `it` with its original `next`, without what it does at the end. NOTHING: that's here. EMPTY: not for here. */
ALSO u64 next_entry(u64 *q, u64 it, u64 next) {
    u64 *H = HEAP, *t = H + (u32)it, on, serial, kind, data; u32 i, n, o, p; if (CLASS(t[0]) != C_STATE || (kind = t[2] - STATE_MAP_ITERATOR) > 1 || next != ((const u64 *)q[Q_INTRINSICS])[I_MAP_NEXT + kind]) return EMPTY;
    if (!IS_OBJ(on = t[3]) || CLASS(H[(u32)on]) != (kind ? C_SET : C_MAP)) return EMPTY;
    const u64 *m = H + (u32)on + 2; data = (u32)m[0] + (u32)m[1] + 1; n = (u32)m[2]; i = (u32)t[4]; serial = t[5];
    if (i > n || (i && H[data + i * 3ull - 1] >= serial)) { u32 hi = n; i = 0; while (hi > i) { u32 mid = (hi + i) / 2; if (H[data + mid * 3ull + 2] < serial) i = mid + 1; else hi = mid; } }
    for (; i < n; i++) {
        if (H[p = (u32)data + i * 3] == EMPTY) continue;
        u64 k = H[p], v = H[p + 1];
        if (t[6] == 11) { if (!(o = new_array(q, 2))) return EMPTY; u32 list = (u32)H[o + 1] + 1; H[list] = k; H[list + 1] = v; k = OBJ(o); } else if (t[6] == 12) k = v;
        t[4] = i + 1; t[5] = H[p + 2] + 1; return k;
    }
    return NOTHING;
}
/* `iter_result`, or EMPTY when it's not for here. */
ALSO u64 step_result(u64 *q, u64 v, u64 done) {
    u32 s = root_shape(q, (u32)((const u64 *)q[Q_INTRINSICS])[I_OBJECT], C_OBJECT, 0, 4), o, at; if (!s || !(o = new_cell(q, s)) || !(at = grown(q, o, VALUE_KEY))) return EMPTY;
    HEAP[at] = v; if (!(at = grown(q, o, DONE_KEY))) return EMPTY; HEAP[at] = done; return OBJ(o);
}
/* `quick_native`: the built-in function `fn` of `on` with `argc` arguments at `args`. EMPTY: not here. */
ALSO u64 native(u64 *q, u64 fn, u64 on, const u64 *args, u32 argc) {
    const u64 *H = HEAP; u64 x = argc ? args[0] : UNDEFINED, y = argc > 1 ? args[1] : UNDEFINED; u32 which = native_kind(q, fn), l, r; double d, e;
    switch (which) {
        case 1: case 2: {
            if (!IS_STR(on) || !(IS_INT(x) || !argc)) return EMPTY;
            u64 h = H[(u32)on]; u32 i = argc ? (u32)x : 0; if (h & HF_ROPE) return EMPTY; if (i >= (u32)h) return which == 2 ? BITS(T_STRING) | 2 : NANV;
            i += (u32)H[(u32)on + 1]; u32 u = h & HF_WIDE ? ((const uint16_t *)q[Q_WIDE])[i] : ((const uint8_t *)q[Q_LATIN])[i];
            return which == 1 ? INTV(u) : u < 256 ? BITS(T_STRING) | (CHARS + u * 2) : EMPTY;
        }
        case NATIVE_CODE_POINT_AT: {
            if (!IS_STR(on) || !(IS_INT(x) || !argc)) return EMPTY;
            u64 h = H[(u32)on]; u32 i = argc ? (u32)x : 0, n = (u32)h, from = (u32)H[(u32)on + 1] + i, u, w; if (h & HF_ROPE) return EMPTY; if (i >= n) return UNDEFINED;
            if (!(h & HF_WIDE)) return INTV(LATIN[from]);
            u = ((const uint16_t *)q[Q_WIDE])[from]; w = (u & 0xFC00) == 0xD800 && i + 1 < n ? ((const uint16_t *)q[Q_WIDE])[from + 1] : 0;
            return INTV((w & 0xFC00) == 0xDC00 ? 0x10000 + ((u & 0x3FF) << 10) + (w & 0x3FF) : u);
        }
        case 3: return IS_NUM(x) && IS_NUM(y) && bits_of(x, &l) && bits_of(y, &r) ? INTV(l * r) : EMPTY;
        case 4: return IS_NUM(x) ? numv(sqrt(num(x))) : EMPTY;
        case 5: return IS_INT(x) ? x : IS_NUM(x) ? numv(floor(num(x))) : EMPTY;
        case 6: return IS_INT(x) ? x : IS_NUM(x) ? numv(ceil(num(x))) : EMPTY;
        case 7: return IS_NUM(x) ? numv(fabs(num(x))) : EMPTY;
        case 8: case 9: if (argc != 2 || !IS_NUM(x) || !IS_NUM(y)) return EMPTY; d = num(x); e = num(y); return d < e ? which == 8 ? x : y : e < d ? which == 8 ? y : x : IS_INT(x) && IS_INT(y) ? x : EMPTY;
        case 10:
            if (!argc || argc > 64 || !IS_OBJ(on) || CLASS(H[(u32)on]) != C_ARRAY || !IS_INT(H[(u32)on + 2])) return EMPTY;
            l = (u32)H[(u32)on + 2]; if (!append(q, (u32)on, l, x, argc)) return EMPTY;
            for (r = 1; r < argc; r++) HEAP[(u32)HEAP[(u32)on + 1] + 1 + l + r] = args[r];
            return INTV(l + argc);
        case 11: return !IS_OBJ(x) ? FALSEV : CLASS(H[(u32)x]) == C_ARRAY ? TRUEV : CLASS(H[(u32)x]) == C_OBJECT ? FALSEV : EMPTY;
        case 12: return !IS_OBJ(on) || !IS_STR(x) || !(H[(u32)x] & HF_ATOM) || CLASS(H[(u32)on]) != C_OBJECT || H[(u32)on] & HF_LAZY ? EMPTY : BOOLV(find_prop(q, (u32)H[(u32)on], x) != NIL);
        case NATIVE_OWN: return !IS_OBJ(x) || !IS_STR(y) || !(H[(u32)y] & HF_ATOM) || CLASS(H[(u32)x]) != C_OBJECT || H[(u32)x] & HF_LAZY ? EMPTY : BOOLV(find_prop(q, (u32)H[(u32)x], y) != NIL);
        case NATIVE_IS: return x == y ? TRUEV : same_value(q, x, y);
        /* The array belongs to the function's realm. */
        case NATIVE_KEYS: case NATIVE_VALUES: return H[(u32)fn + 2] >> 40 != q[Q_REALM] ? EMPTY : listing(q, x, which == NATIVE_VALUES);
        case 13: return argc == 1 && IS_INT(x) && ((u32)x & 0xFFFF) < 256 ? BITS(T_STRING) | (CHARS + ((u32)x & 0xFFFF) * 2) : EMPTY;
        case 17: if (IS_INT(x)) return x; if (!IS_NUM(x)) return EMPTY; d = num(x); e = floor(d); if (d - e >= 0.5) e += 1; return numv(copysign(e, d));
        case 18: return IS_INT(x) ? x : IS_NUM(x) ? numv(trunc(num(x))) : EMPTY;
        case NATIVE_MAP_GET: case NATIVE_MAP_SET: case NATIVE_MAP_HAS: case NATIVE_SET_HAS: case NATIVE_SET_ADD: case NATIVE_MAP_DELETE: case NATIVE_SET_DELETE: return collection(q, which, on, x, y);
        case NATIVE_SLICE: case NATIVE_SUBSTRING: case NATIVE_INDEX_OF: case NATIVE_INCLUDES: case NATIVE_STARTS_WITH: case NATIVE_ENDS_WITH: case NATIVE_LOWER: case NATIVE_UPPER: case NATIVE_TRIM: case NATIVE_LAST_INDEX_OF: return of_text(q, which, on, x, y);
        case NATIVE_POP: case NATIVE_FIND: case NATIVE_HAS: case NATIVE_AT: return of_array(q, which, on, x, argc);
        case NATIVE_CLZ32: return IS_NUM(x) && bits_of(x, &l) ? INTV(l ? __builtin_clz(l) : 32) : EMPTY;
        case NATIVE_NOT_A_NUMBER: return IS_NUM(x) ? BOOLV(num(x) != num(x)) : EMPTY;
        case NATIVE_FINITE: return IS_NUM(x) ? BOOLV(fabs(num(x)) < INFINITY) : EMPTY;
    }
    return EMPTY;
}
/* `arguments`, or EMPTY. */
ALSO u64 arguments(u64 *q, const u64 *S, const Frame *f) {
    const u64 *intrinsics = (const u64 *)q[Q_INTRINSICS], *given = (const u64 *)q[Q_STACK] + f->args; u64 *H = HEAP; u32 shape, o, list = 0, map, n = f->argc;
    if (!(((const Func *)(q[Q_FUNCS] + f->func * q[Q_FUNC_BYTES]))->quick & F_ARGUMENTS) || !(shape = root_shape(q, (u32)intrinsics[I_OBJECT], C_ARGUMENTS, 2, 4)) ||
        !(shape = step(q, shape, q[Q_LENGTH], HIDDEN)) || !(shape = step(q, shape, BITS(T_SYMBOL) | 748, HIDDEN)) || !(shape = step(q, shape, BITS(T_STRING) | 574, HIDDEN))) return EMPTY;
    if (!(o = new_cell(q, shape)) || (n && !(list = new_list(q, n))) || !(map = new_list(q, 0))) return EMPTY;
    H[o + 1] = list; for (u32 i = 0; i < n; i++) H[list + 1 + i] = given[i];
    H[o + 2] = S[1]; H[o + 3] = 0xFFFF000000000000ull | map; H[o + 4] = INTV(n); H[o + 5] = intrinsics[I_ARRAY_VALUES]; H[o + 6] = S[3]; return OBJ(o);
}
/* How many arguments the list of `apply` has, and where; NIL: not here. */
ALSO u32 spread(const u64 *q, u64 list, const u64 **at) {
    const u64 *H = HEAP; if (NULLISH(list)) return 0; if (!IS_OBJ(list)) return NIL;
    u32 o = (u32)list, cls = CLASS(H[o]), elems = (u32)H[o + 1]; u64 len;
    if (cls == C_ARRAY) len = H[o + 2];
    else {
        u32 shape = (u32)H[o], p, map = (u32)H[o + 3]; if (cls != C_ARGUMENTS || (p = find_prop(q, shape, q[Q_LENGTH])) == NIL || props_of(q, shape)[p].flags & PF_ACCESSOR) return NIL;
        len = H[slot_at(q, o, shape, props_of(q, shape)[p].slot)]; for (u32 i = 0; i < (u32)H[map]; i++) if (H[map + 1 + i] != EMPTY) return NIL;
    }
    if (!IS_INT(len) || (u32)len > 1000 || ((u32)len && (u32)len > (u32)H[elems])) return NIL;
    *at = H + elems + 1; for (u32 i = 0; i < (u32)len; i++) if ((*at)[i] == EMPTY) return NIL;
    return (u32)len;
}
/* Whether iterating over `list` is going through its elements: an array without properties of its own, and nobody has changed how arrays do that. */
ALSO int usual_array(const u64 *q, u64 list) {
    const u64 *H = HEAP, *intrinsics = (const u64 *)q[Q_INTRINSICS]; u32 arrays = (u32)intrinsics[I_ARRAY], steps = (u32)intrinsics[I_ARRAY_ITERATOR], p, at;
    if (!IS_OBJ(list) || CLASS(H[(u32)list]) != C_ARRAY || SHAPES[(u32)H[(u32)list]].count || SHAPES[(u32)H[(u32)list]].proto != arrays || H[arrays] & HF_LAZY || H[steps] & HF_LAZY) return 0;
    if ((p = find_prop(q, at = (u32)H[arrays], ITERATOR_KEY)) == NIL || H[slot_at(q, arrays, at, props_of(q, at)[p].slot)] != intrinsics[I_ARRAY_VALUES]) return 0;
    return (p = find_prop(q, at = (u32)H[steps], BITS(T_STRING) | 542)) != NIL && H[slot_at(q, steps, at, props_of(q, at)[p].slot)] == q[Q_ARRAY_NEXT];
}
/* `[...list]` for the array `o`, which has nothing yet. 0: not here. */
ALSO int append_all(u64 *q, u32 o, u64 list) {
    u64 *H = HEAP; const u64 *from = NULL; u32 n, to; if (H[o + 2] != INTV(0) || (u32)H[o + 1] || !usual_array(q, list)) return 0;
    if ((n = spread(q, list, &from)) == NIL) return 0;
    if (!n) return 1;
    if (!(to = new_list(q, n + 1))) return 0;
    for (u32 i = 0; i < n; i++) H[to + 1 + i] = from[i];
    H[o + 1] = (H[o + 1] & 0xFFFFFFFF00000000ull) | to; H[o + 2] = INTV(n); return 1;
}
/* The object that `fn` starts with as the constructor of a `new target`, or EMPTY. `is`: `Func.quick`. */
ALSO u64 instance(u64 *q, u64 fn, u32 is, u64 target) {
    const u64 *H = HEAP; u32 f = (u32)target, shape = (u32)H[f], p, o; if (!(is & F_CTOR) || H[f] & HF_LAZY || IS_OBJ(H[(u32)fn + 5]) || (p = find_prop(q, shape, q[Q_PROTOTYPE])) == NIL) return EMPTY;
    const Prop *x = props_of(q, shape) + p; if (x->flags & PF_ACCESSOR) return EMPTY;
    u64 proto = H[slot_at(q, f, shape, x->slot)]; if (!IS_OBJ(proto)) return EMPTY;
    u32 slots = (is >> 24) + (fn == target ? 0 : ((const Func *)(q[Q_FUNCS] + H[f + 2] * q[Q_FUNC_BYTES]))->quick >> 24), made = root_shape(q, (u32)proto, C_OBJECT, 0, slots < 4 ? 4 : slots); return made && (o = new_cell(q, made)) ? OBJ(o) : EMPTY;
}
/* Instructions of their own, with their operands: what goes to register `a`, or EMPTY. */
ALSO u64 makes(u64 *q, u64 *S, const Frame *f, u32 op, u32 a, u32 b, u32 c) {
    u64 *H = HEAP; u32 o, n;
    switch (op) {
        case O_ENV: {
            const Shape *s = SHAPES + b; n = s->count; if (n > ENV_INLINE || !(o = new_cell(q, b))) return EMPTY;
            H[o + 2] = S[a]; H[o + 4] = c & 127; if (c & 128) { const Prop *p = props_of(q, b); for (u32 i = 0; i < n; i++) if (!(p[i].flags & PF_ENUMERABLE)) H[o + ENV_FIRST + i] = EMPTY; } return OBJ(o);
        }
        case O_OBJECT: { u32 s = root_shape(q, (u32)((const u64 *)q[Q_INTRINSICS])[I_OBJECT], C_OBJECT, 0, 4); return s && (o = new_cell(q, s)) ? OBJ(o) : EMPTY; }
        case O_RECORD: n = SHAPES[b].count; if (!(o = new_cell(q, b))) return EMPTY; for (u32 i = 0; i < n; i++) H[o + 2 + i] = S[c + i]; return OBJ(o);
        case O_ARRAY: { if (!(o = new_array(q, b))) return EMPTY; u32 list = (u32)H[o + 1]; for (u32 i = 0; i < b; i++) H[list + 1 + i] = S[c + i]; return OBJ(o); }
        case O_APPEND: { u64 v = S[a], len; if (!IS_OBJ(v) || CLASS(H[(u32)v]) != C_ARRAY || !IS_INT(len = H[(u32)v + 2]) || !append(q, (u32)v, (u32)len, S[b], 1)) return EMPTY; return v; }
        case O_CLOSURE: {
            const Func *g = (const Func *)(q[Q_FUNCS] + b * q[Q_FUNC_BYTES]); u32 s; if (!g->made || !(s = root_shape(q, (u32)((const u64 *)q[Q_INTRINSICS])[I_FUNCTION], C_FUNCTION, 6, 0)) || !(o = new_cell(q, s))) return EMPTY;
            H[o] |= HF_LAZY; H[o + 2] = b; H[o + 3] = S[1]; H[o + 6] = BITS(T_STRING) | g->made; return OBJ(o);
        }
        case O_INSTANCEOF: case O_IN: { u64 own, r = c < 128 ? relation(q, op, S[b], S[c], &own) : EMPTY; return r == NOTHING ? EMPTY : r; }
        case O_DEFINE: { u64 k = S[b]; return CLASS(H[(u32)S[a]]) == C_OBJECT && IS_STR(k) && H[(u32)k] & HF_ATOM && named(q, k) && define(q, (u32)S[a], k, S[c]) ? S[a] : EMPTY; }
        case O_TO_ARGS: return arguments(q, S, f);
        case O_INIT_INSTANCE: { u64 fn = S[b]; return IS_OBJ(fn) && CLASS(H[(u32)fn]) == C_FUNCTION && !IS_OBJ(H[(u32)fn + 5]) ? S[a] : EMPTY; }
        case O_REST: { u32 from = f->argc > b ? b : f->argc; if (!(o = new_array(q, f->argc - from))) return EMPTY; if (f->argc > from) memcpy(H + (u32)H[o + 1] + 1, (const u64 *)q[Q_STACK] + f->args + from, (f->argc - from) * 8ull); return OBJ(o); }
        case O_SPREAD: return append_all(q, (u32)S[a], S[b]) ? S[a] : EMPTY;
        case O_COPY: return copy(q, S[a], S[b]) ? S[a] : EMPTY;
        case O_UN: return c == 4 ? type_of(q, S[b]) : EMPTY;
        case O_TO_TEXT: { char own[12]; Text t; u64 v = S[b]; if (IS_STR(v)) return v; if (!text_of(q, v, own, &t) || t.n > q[Q_LATIN_MAX] - q[Q_LATIN_N]) return EMPTY; if (t.n == 1) return BITS(T_STRING) | (CHARS + *t.at * 2);
            if ((v = string_cell(q, (u32)q[Q_LATIN_N], t.n)) != EMPTY) { memcpy(LATIN + q[Q_LATIN_N], t.at, t.n); q[Q_LATIN_N] += t.n; } return v; }
        case O_ENUM_NEXT: { /* The next key of `for (key in object)`, as long as the object keeps its shape. */
            u64 state = S[c], from = S[c + 1]; u32 shape = (u32)state, i = (u32)(state >> 32); if (IS_OBJ(state) || state >> 48 || !IS_OBJ(from) || i >= SHAPES[shape].count || (u32)H[(u32)from] != shape) return EMPTY;
            S[c] = state + (1ull << 32); return props_of(q, shape)[i].key;
        }
        case O_TRY: case O_FINALLY: { u64 i = q[Q_HANDLERS]; if (i >= q[Q_HANDLERS_MAX]) return EMPTY; ((Handler *)q[Q_HANDLERS_AT])[i] = (Handler){(u32)(f - (const Frame *)q[Q_FRAMES]), b, S[1], (u32)(S - (u64 *)q[Q_STACK]) + a, op == O_FINALLY}; q[Q_HANDLERS] = i + 1; return S[a] == EMPTY ? UNDEFINED : S[a]; }
        case O_END_TRY: if (q[Q_HANDLERS] > f->handler) q[Q_HANDLERS]--; return S[a] == EMPTY ? UNDEFINED : S[a];
        case O_ITER: { /* `iterate` for an array, and what NEXT needs to go on with it. */
            u64 from = S[b]; u32 own, state, it; if (!usual_array(q, from)) return EMPTY;
            if (!(own = root_shape(q, (u32)((const u64 *)q[Q_INTRINSICS])[I_ARRAY_ITERATOR], C_STATE, 4, 0)) || !(state = root_shape(q, 0, C_STATE, 4, 0))) return EMPTY;
            if (!(it = new_cell(q, own)) || !(o = new_cell(q, state))) return EMPTY;
            H[it + 2] = STATE_ARRAY_ITERATOR; H[it + 3] = from; H[it + 4] = INTV(0); H[it + 5] = 3; H[o + 2] = 0; H[o + 3] = OBJ(it); H[o + 4] = q[Q_ARRAY_NEXT]; H[o + 5] = FALSEV; return OBJ(o);
        }
        case O_CLOSE_ITER: { /* Nothing to do for an iterator that is at its end, or that has no `return`. */
            u64 state = S[a], it; if (!IS_OBJ(state) || H[(u32)state + 5] == TRUEV) return state;
            if (!IS_OBJ(it = H[(u32)state + 3]) || CLASS(H[(u32)it]) != C_STATE || (H[(u32)it + 2] != STATE_ARRAY_ITERATOR && H[(u32)it + 2] - STATE_MAP_ITERATOR > 1)) return EMPTY;
            n = 0; for (o = (u32)it; o; o = SHAPES[(u32)H[o]].proto) if (++n > 5 || (CLASS(H[o]) != C_OBJECT && o != (u32)it) || find_prop(q, (u32)H[o], RETURN_KEY) != NIL) return EMPTY;
            return state;
        }
        case O_REENV: { /* `copy_scope`: each turn of a loop has its own variables. */
            u64 env = S[1]; u32 shape = (u32)H[(u32)env]; if (SHAPES[shape].flags & SF_DICT || H[(u32)env + 1] >> 32 || !(o = new_cell(q, shape))) return EMPTY;
            memcpy(H + o + 2, H + (u32)env + 2, (SHAPES[shape].words - 2) * 8ull); return OBJ(o);
        }
        case O_FOR_KEYS: { /* `enumeration_shape`, where it has one. */
            u64 v = S[b]; if (!IS_OBJ(v) || CLASS(H[(u32)v]) != C_OBJECT || (u32)H[(u32)v + 1]) return EMPTY;
            u32 shape = (u32)H[(u32)v], up = SHAPES[shape].proto; const Prop *p; if (!shape || SHAPES[shape].flags & (SF_DICT | SF_INDEXES)) return EMPTY;
            if (up) {
                if (up != (u32)((const u64 *)q[Q_INTRINSICS])[I_OBJECT] || (u32)H[up + 1]) return EMPTY;
                n = (u32)H[up]; if (SHAPES[n].proto || SHAPES[n].count > 64) return EMPTY;
                p = props_of(q, n); for (u32 i = 0; i < SHAPES[n].count; i++) if (p[i].key && p[i].flags & PF_ENUMERABLE) return EMPTY;
            }
            p = props_of(q, shape); for (u32 i = 0; i < SHAPES[shape].count; i++) if (!(p[i].flags & PF_ENUMERABLE) || TAG(p[i].key) != T_STRING) return EMPTY;
            return shape;
        }
        case O_RESUME: if (S[a + 1] != UNDEFINED) return EMPTY; S[0] = S[a]; return S[a]; /* `finally` after nothing special. */
        case O_NEXT: { /* The next element of an array, a map or a set, for its own iterator. */
            u64 state = S[b], it, list, i, v; if (!IS_OBJ(state) || c > 1 || (c == 1 && H[(u32)state + 5] == TRUEV) || !IS_OBJ(it = H[(u32)state + 3])) return EMPTY;
            if (H[(u32)state + 4] != q[Q_ARRAY_NEXT]) { if ((v = next_entry(q, it, H[(u32)state + 4])) != NOTHING) return v; H[(u32)it + 3] = UNDEFINED; H[(u32)state + 5] = TRUEV; return c ? UNDEFINED : NOTHING; }
            u32 t = (u32)it; if (CLASS(H[t]) != C_STATE || H[t + 2] != STATE_ARRAY_ITERATOR || H[t + 5] != 3 || !IS_OBJ(list = H[t + 3]) || CLASS(H[(u32)list]) != C_ARRAY || !IS_INT(i = H[t + 4])) return EMPTY;
            if ((u32)i >= (u32)H[(u32)list + 2] && IS_INT(H[(u32)list + 2])) { H[t + 3] = UNDEFINED; H[(u32)state + 5] = TRUEV; return c ? UNDEFINED : NOTHING; }
            u32 l = (u32)H[(u32)list + 1]; if ((u32)i >= (u32)H[l] || (v = H[l + 1 + (u32)i]) == EMPTY) return EMPTY;
            H[t + 4] = INTV((u32)i + 1); return v;
        }
    }
    return EMPTY;
}
