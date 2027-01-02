/* Flashwright: joins the pieces of pieces.c to the machine code of whole functions. */
#include <stdlib.h>
#include <string.h>
#include "code.h"
#include "machine.h"
#include "makes.h"
#include "opt.h"
u32 machine_heat = 600;
void fwlp_heat(uint32_t n) { machine_heat = n; }
/* How much memory a heap's machine code may take. Functions that don't fit stay in quick.c's loop. */
static u32 machine_most = 16 << 20;
void fwlp_most(uint32_t bytes) { machine_most = bytes; }
#include "pieces.h"
#if defined(__x86_64__)
#include "pieces_x64.h"
#define HAVE_PIECES 1
#elif defined(__aarch64__)
#include "pieces_a64.h"
#define HAVE_PIECES 1
#else
#define HAVE_PIECES 0
#endif
#if HAVE_PIECES
#ifdef __x86_64__
#define HELPER __attribute__((sysv_abi))
#else
#define HELPER
#endif
#define NONE NOWHERE
/* `off`: memory can't be made to run, or not any more. */
/* All of a heap's machine code is in one place, so that it can jump anywhere in it: `at`, with what all functions share at `ways`. Nothing of it costs memory before it's written.
 * `rounds`: how often code without calls may still fill up its fuel by itself. `polls`: how often any code used up its fuel. */
struct Machine { uint8_t *at; size_t size, used; u32 ways[W_ALL]; u32 entries_n, opts_n; int off; int32_t rounds; u32 polls; Entry *entries; Opt **opts; HELPER void (*enter)(u64 *q); };
typedef struct { uint8_t *p; size_t n, room; Jump *jumps; u32 jn, jroom; u32 from, v[W_next], target, other, pc; int failed; } Draft;

HELPER static u64 read_help(u64 *q, u64 s, u64 o, u64 c) {
    (void)c; const Site *site = (const Site *)s; const u64 *H = (const u64 *)q[Q_HEAP]; u32 p = read_more(H, site, o, (u32)q[Q_EPOCH], q[Q_LENGTH]);
    u64 v = p ? H[p] : read_named(q, site, o); return v == EMPTY && !p ? typed_length(q, site, o) : v;
}
HELPER static u64 write_help(u64 *q, u64 s, u64 o, u64 c) { (void)c; u32 p = write_more((u64 *)q[Q_HEAP], (const Site *)s, o, (u32)q[Q_EPOCH], (const Shape *)q[Q_SHAPES]); return p || (p = write_new(q, (const Site *)s, o)) ? p : write_named(q, (const Site *)s, o); }
HELPER static u64 top_help(u64 *q, u64 S, u64 at, u64 c) { return top_place((const u64 *)q[Q_HEAP], (const u64 *)S, q, (u32)(at / sizeof(NameIC)), (u32)c & 0x7FFFFFFF, c >> 31 & 1); }
HELPER static u64 index_help(u64 *q, u64 o, u64 i, u64 c) { (void)c; return index_more(q, o, i); }
HELPER static u64 set_index_help(u64 *q, u64 o, u64 i, u64 x) { return (u64)set_index_more(q, o, i, x); }
HELPER static u64 native_help(u64 *q, u64 window, u64 argc, u64 c) { const u64 *W = (const u64 *)window; (void)c; return CLASS(((const u64 *)q[Q_HEAP])[(u32)W[0]]) == C_NATIVE ? native(q, W[0], W[1], W + 2, (u32)argc) : EMPTY; }
HELPER static u64 instance_help(u64 *q, u64 fn, u64 is, u64 c) { (void)c; return instance(q, fn, (u32)is, fn); }
HELPER static u64 extra_help(u64 *q, u64 S, u64 pc, u64 f) { const u32 *ip = (const u32 *)q[Q_CODE] + pc; u32 i = *ip; return i & 128 ? makes(q, (u64 *)S, (const Frame *)f, i & 127, ip[1], ip[2], ip[3]) : makes(q, (u64 *)S, (const Frame *)f, i & 127, i >> 8 & 255, i >> 16 & 255, i >> 24); }
HELPER static u64 same_help(u64 *q, u64 k, u64 x, u64 y) { return other(q, (const u64 *)q[Q_HEAP], (u32)k, x, y); }
HELPER static u64 mod_help(u64 *q, u64 x, u64 y, u64 c) { (void)q; (void)c; return MOD(num(x), num(y)); }
HELPER static u64 switch_help(u64 *q, u64 v, u64 pc, u64 f) {
    const u32 *code = (const u32 *)q[Q_CODE]; const Entry *e = (const Entry *)q[Q_ENTRIES] + ((const Frame *)f)->func;
    return e->code + e->pos[switch_place(code, (const u64 *)q[Q_CONSTS], (const u64 *)q[Q_HEAP], code + pc, v) - e->pc];
}

static void put32(uint8_t *p, u32 v) { memcpy(p, &v, 4); }
static u32 get32(const uint8_t *p) { u32 v; memcpy(&v, p, 4); return v; }
/* The jump at `at` goes to `to`. */
static void aim(uint8_t *code, size_t at, size_t to) {
#ifdef __x86_64__
    put32(code + at, (u32)(to - at - 4));
#else
    put32(code + at, (get32(code + at) & 0xFC000000) | ((u32)((int64_t)(to - at) >> 2) & 0x3FFFFFF));
#endif
}
static void later(Draft *d, u32 at, uint8_t what, u32 to) {
    if (d->jn == d->jroom) { u32 room = d->jroom ? d->jroom * 2 : 128; Jump *j = realloc(d->jumps, room * sizeof *j); if (!j) { d->failed = 1; return; } d->jumps = j; d->jroom = room; }
    d->jumps[d->jn++] = (Jump){at, to, what};
}
static void piece(Draft *d, int which) {
    const Piece *p = pieces + which;
    if (d->n + p->size > d->room) { size_t room = (d->n + p->size) * 2 + 4096; uint8_t *b = realloc(d->p, room); if (!b) { d->failed = 1; return; } d->p = b; d->room = room; }
    uint8_t *to = d->p + d->n; memcpy(to, piece_code + p->at, p->size);
    for (u32 i = 0; i < p->n; i++) {
        const Hole *h = piece_holes + p->holes + i; u32 v = h->what < W_next ? d->v[h->what] + (u32)h->plus : 0;
        switch (h->how) {
            case H_SIGNED: if (v > INT32_MAX) d->failed = 1; /* fall through */
            case H_WORD: put32(to + h->at, v); break;
            case H_LOW: put32(to + h->at, get32(to + h->at) | (v & 0xFFFF) << 5); break;
            case H_HIGH: put32(to + h->at, get32(to + h->at) | (v >> 16) << 5); break;
            case H_JUMP: {
                u32 at = (u32)d->n + h->at;
                if (h->what == W_next) aim(d->p, at, d->n + p->size); else later(d, at, h->what, h->what == W_target ? d->target : h->what == W_other ? d->other : d->pc);
            }
        }
    }
    d->n += p->size;
}

static u32 words(const u32 *ip) { u32 w = *ip; return !(w & 128) ? 1 : (w & 127) == O_RARE && (w >> 8 & 255) == O_SWITCH ? 4 + (ip[3] + 1) * 2 : 4; }
/* Leaving at instruction `pc`. */
static void leaving(Draft *d, u32 pc) { d->v[W_n] = pc; d->pc = NONE; }
#define V(name, value) d->v[W_##name] = (u32)(value)
/* The right operand. Which kind of piece it takes: 0 register, 1 integer, 2 double, 3 another constant. */
static int right(Draft *d, const u64 *K, u32 c) {
    u64 k; if (c < 128 || c >= 0x80000000u) { V(c, (c & 0x7FFFFFFF) * 8); return 0; }
    if (c < RHS_CONST) k = INTV(c - 128); else k = K[c & ~RHS_CONST];
    V(hi, k >> 32); V(lo, k); V(n, k); return IS_INT(k) ? 1 : IS_NUM(k) ? 2 : 3;
}
static int instruction(Draft *d, const u64 *q, const u32 *code, const u64 *K, u32 pc, int strict) {
    const u32 *ip = code + pc; u32 ins = *ip, op = ins & 127, a, b, c, size = ins & 128 ? 4 : 1, k; int back, r;
    if (size == 4) { a = ip[1]; b = ip[2]; c = ip[3]; } else { a = ins >> 8 & 255; b = ins >> 16 & 255; c = ins >> 24; }
    d->pc = pc; V(a, a * 8); V(b, b * 8); V(c, c * 8); V(n, 0); V(m, 0); back = b <= pc; d->target = b;
    static const uint8_t binary[] = {P_add_r, P_sub_r, P_mul_r, P_div_r, P_mod_r, 0, P_shl_r, P_sar_r, P_shr_r, P_and_r, P_or_r, P_xor_r};
    static const uint8_t compares[] = {P_eq_r, P_ne_r, P_seq_r, P_sne_r, P_lt_r, P_le_r, P_gt_r, P_ge_r};
    /* quick.c knows what to do with these. */
    if (opt_whole[0] < 0 && q[Q_MARKS] && marked((const u64 *)q[Q_MARKS], pc)) return 0;
#define JUMPS(name) piece(d, back ? P_##name##_back : P_##name); return 1
    switch (op) {
        case O_MOV: if (a != b) piece(d, P_mov); return 1;
        case O_LOAD: { u64 v = K[b | c << 8]; V(hi, v >> 32); V(lo, v); V(n, v); piece(d, IS_INT(v) ? P_load_int : P_load); return 1; }
        case 2: case 3: case 4: case 5: case 6: case 8: case 9: case 10: case 11: case 12: case 13: r = right(d, K, c); if (r == 3 && op != 2) return 0; piece(d, binary[op - 2] + r); return 1;
        case 14: case 15: case 16: case 17: case 18: case 19: case 20: case 21:
            k = op - 14; r = right(d, K, c); if (r == 3) { if (k > 3) return 0; piece(d, P_eq_k + 2 * (int)k); return 1; } piece(d, compares[k] + 2 * r); return 1;
        case O_JFCMP:
            k = (ins >> 24) - 12; if (k > 7) return 0;
            if (c == NIL) { if (k > 3) return 0; piece(d, P_jeq_null + (int)k); return 1; }
            r = right(d, K, c); if (r == 3) { if (k > 3) return 0; piece(d, P_jeq_k + 2 * (int)k); return 1; } piece(d, compares[k] + 2 * r + 1); return 1;
        case O_UN: switch (c) { case 0: piece(d, P_neg); return 1; case 1: piece(d, P_plus); return 1; case 2: piece(d, P_not); return 1; case 3: piece(d, P_flip); return 1; case 4: V(n, pc); piece(d, P_make); return 1; case 5: piece(d, P_void); return 1; } return 0;
        case O_JMP: JUMPS(jump);
        case O_JF: JUMPS(jf);
        case O_JT: JUMPS(jt);
        case O_JNULL: JUMPS(jnull);
        case O_JDEF: JUMPS(jdef);
        case O_JEMPTY: JUMPS(jempty);
        case O_GET: V(n, c * sizeof(Site)); piece(d, P_get); return 1;
        case O_PUT: V(n, c * sizeof(Site)); piece(d, P_put); return 1;
        case O_INDEX: piece(d, P_index); return 1;
        case O_SETINDEX: piece(d, P_set_index); return 1;
        case O_SCOPED: case O_SET_SCOPED: {
            u32 up = op == O_SCOPED ? b : b >> 1, far = c >= ENV_INLINE;
            V(n, (far ? 1 + c - ENV_INLINE : ENV_FIRST + c) * 8); V(m, up); piece(d, (far ? P_get_far0 : P_get_scope0) + 3 * (int)(up < 4 ? up : 4) + (op == O_SCOPED ? 0 : b & 1 ? 2 : 1)); return 1;
        }
        case O_TOP: case O_SET_TOP: V(n, b * sizeof(NameIC)); V(m, c); piece(d, op == O_TOP ? P_top : P_set_top); return 1;
        case O_ARG: V(n, b); piece(d, P_arg); return 1;
        case O_CALL: case O_BARE_CALL: case O_INVOKE: {
            int ends = strict && tail(code, ip + size, a);
            V(n, pc); V(m, c); V(a, a * 8 | (size == 4)); if (op == O_INVOKE) { V(c, c * sizeof(Site)); V(m, ((const Site *)(q[Q_SITES]) + d->from + c)->parameter != 0); }
            piece(d, (op == O_CALL ? P_call : op == O_BARE_CALL ? P_bare : P_invoke) + (ends ? P_call_tail - P_call : 0)); return 1;
        }
        case O_EXIT: if (back) return 0; V(m, c); piece(d, P_exit); return 1;
        case O_NEW: V(n, pc); V(m, c); V(a, a * 8 | (size == 4)); piece(d, P_new); return 1;
        case O_ENV: case O_OBJECT: case O_RECORD: case O_ARRAY: case O_APPEND: case O_CLOSURE: case O_ITER: case O_CLOSE_ITER: case O_RESUME: case O_REENV: case O_FOR_KEYS: case O_TRY: case O_FINALLY: case O_END_TRY: case O_TO_TEXT: case O_ENUM_NEXT: case O_INSTANCEOF: case O_IN: case O_DEFINE: case O_COPY: case O_INIT_INSTANCE: case O_REST: case O_SPREAD: case O_TO_ARGS: V(n, pc); piece(d, P_make); return 1;
        case O_NEXT: V(n, pc); piece(d, P_next); return 1;
        case O_RET: V(n, pc); piece(d, P_ret); return 1;
        case O_LOOP_LT: if ((c < 128 ? c : c >= 0x80000000u ? c & 0x7FFFFFFF : NIL) == a) return 0; r = right(d, K, c); if (r > 1) return 0; piece(d, P_loop_lt_r + r); return 1;
        case O_STEP_LOCAL: V(b, a * 8); piece(d, c == 0 ? P_more : P_less); return 1;
        case O_UPDATE: piece(d, c == 0 ? P_more : P_less); return 1;
        case O_AS_NUM: piece(d, P_plus); return 1;
        case O_TO_KEY: piece(d, P_to_key); return 1;
        case O_LEAVE: piece(d, P_out); return 1;
        case O_CLEAR: if (b > 16) return 0; for (u32 i = 0; i < b; i++) { V(a, (a + i) * 8); piece(d, c == 0 ? P_clear : P_clear_empty); } return 1;
        case O_COERCIBLE: piece(d, P_coercible); return 1;
        case O_CHECK: piece(d, P_check); return 1;
        case O_RARE: switch (ins >> 8 & 255) {
            case O_SWITCH: V(n, pc); piece(d, P_switch); return 1;
            case O_LOOP_GT: if ((c < 128 ? c : c >= 0x80000000u ? c & 0x7FFFFFFF : NIL) == a) return 0; r = right(d, K, c); if (r > 1) return 0; piece(d, P_loop_gt_r + r); return 1;
            case O_LOOP_ENV: {
                u32 slot = c >> 24, up = c >> 16 & 255; if (slot >= ENV_INLINE) return 0;
                V(b, (c >> 8 & 255) * 8); V(n, (ENV_FIRST + slot) * 8); V(m, up); d->target = b + 5; d->other = code[b + 3]; piece(d, P_loop_scope0 + (int)(up < 3 ? up : 3)); return 1;
            }
        }
    }
    return 0;
}

/* Where the next `n` bytes of machine code go, or NULL. */
static uint8_t *room_for(Machine *m, size_t n) {
    if (!m->at) {
        /* What all functions share comes first. */
        Draft d = {0}; static const uint8_t shared[][2] = {{P_leave, W_leave}, {P_do_call, W_do_call}, {P_do_tail, W_do_tail}, {P_do_new, W_do_new}, {P_do_ret, W_do_ret}};
        for (u32 i = 0; i < sizeof shared / sizeof *shared; i++) { m->ways[shared[i][1]] = (u32)d.n; piece(&d, shared[i][0]); }
        u32 enter = (u32)d.n; piece(&d, P_enter);
        for (u32 i = 0; i < d.jn; i++) aim(d.p, d.jumps[i].at, m->ways[d.jumps[i].what]);
        m->at = d.failed || d.n > machine_most ? NULL : code_space(machine_most, &m->size);
        if (m->at && code_write(m->at, m->size, 0, d.p, d.n)) { m->used = (d.n + 15) & ~(size_t)15; m->enter = (HELPER void (*)(u64 *))(uintptr_t)(m->at + enter); } else { code_free(m->at, m->size); m->at = NULL; m->off = 1; }
        free(d.p); free(d.jumps);
    }
    return m->at && m->used + n <= m->size ? m->at + m->used : NULL;
}

/* No machine code for this heap from now on. Whoever calls this isn't in any, and nobody else knows where it was: machine code looks a function up at each call and return. */
static void give_up(Machine *m) {
    for (u32 i = 0; i < m->entries_n; i++) { free(m->entries[i].pos); m->entries[i] = (Entry){.heat = NO_CODE}; }
    for (u32 i = 0; i < m->opts_n; i++) { opt_free(m->opts[i]); m->opts[i] = NULL; }
    code_free(m->at, m->size); m->at = NULL; m->enter = NULL; m->off = 1;
}
/* Puts code where room_for said. 0 when that isn't possible, and then there's no other machine code either. */
static int place_code(Machine *m, const uint8_t *p, size_t n) { if (!code_write(m->at, m->size, m->used, p, n)) { give_up(m); return 0; } m->used += (n + 15) & ~(size_t)15; return 1; }
int machine_make(u64 *q, u32 n) {
    Machine *m = (Machine *)q[Q_MACHINE]; const Func *f = (const Func *)(q[Q_FUNCS] + n * q[Q_FUNC_BYTES]); const u32 *code = (const u32 *)q[Q_CODE]; u32 end = f->scalar ? f->scalar : f->end;
    if (!m || m->off || f->start == NIL || end <= f->start || end > q[Q_CODE_N]) return 0;
    u32 from = f->start, n_words = end - from, *pos = malloc(n_words * sizeof *pos); if (!pos) return 0;
    memset(pos, 0xFF, n_words * sizeof *pos);
    Draft d = {.from = f->first_site};
    for (u32 pc = from; pc < end && !d.failed; pc += words(code + pc)) {
        pos[pc - from] = (u32)d.n;
        if (!instruction(&d, q, code, (const u64 *)q[Q_CONSTS], pc, f->quick & F_STRICT)) { leaving(&d, pc); piece(&d, P_leave_at); }
    }
    /* Where an instruction leaves, once for each. */
    for (u32 i = 0, jumps = d.jn, pc = NONE, at = 0; i < jumps && !d.failed; i++) {
        if (d.jumps[i].what != W_leave || d.jumps[i].to == NONE) continue;
        if (d.jumps[i].to != pc) { pc = d.jumps[i].to; at = (u32)d.n; leaving(&d, pc); piece(&d, P_leave_at); if (d.failed) break; }
        aim(d.p, d.jumps[i].at, at); d.jumps[i].what = W_ALL;
    }
    uint8_t *to = d.failed ? NULL : room_for(m, d.n); int ok = to != NULL;
    for (u32 i = 0; i < d.jn && ok; i++) {
        Jump j = d.jumps[i]; if (j.what == W_ALL) continue;
        if (j.what != W_target && j.what != W_other) { aim(d.p, j.at, (size_t)m->ways[j.what] - m->used); continue; }
        if (j.to < from || j.to >= end || pos[j.to - from] == NONE) ok = 0; else aim(d.p, j.at, pos[j.to - from]);
    }
    if (ok && (ok = place_code(m, d.p, d.n))) { 
#ifdef OPT_SAY
        void said_where(u32 func, u32 entry, const uint8_t *to, size_t n); said_where(n, ~0u, to, d.n);
#endif
        Entry *e = (Entry *)q[Q_ENTRIES] + n; *e = (Entry){(u64)to, pos, f->regs, f->first_site, from, f->quick, f->unit, 0}; } else free(pos);
    free(d.p); free(d.jumps); return ok;
}

void machine_drop(u64 *q, u32 n) { Entry *e = (Entry *)q[Q_ENTRIES] + n; Machine *m = (Machine *)q[Q_MACHINE]; if (!e->pos) return; free(e->pos); *e = (Entry){.heat = machine_heat}; if (n < m->opts_n) { opt_free(m->opts[n]); m->opts[n] = NULL; } }
int machine_piece(const u64 *q, const Func *f, u32 pc, uint8_t **code, size_t *n, Jump **jumps, u32 *jumps_n) {
    Draft d = {.from = f->first_site}; if (!instruction(&d, q, (const u32 *)q[Q_CODE], (const u64 *)q[Q_CONSTS], pc, f->quick & F_STRICT)) { leaving(&d, pc); piece(&d, P_leave_at); }
    if (d.failed) { free(d.p); free(d.jumps); return 0; }
    *code = d.p; *n = d.n; *jumps = d.jumps; *jumps_n = d.jn; return 1;
}
uint8_t *machine_room(u64 *q, size_t n) { Machine *m = (Machine *)q[Q_MACHINE]; return m->off ? NULL : room_for(m, n); }
int machine_write(u64 *q, uint8_t *to, const uint8_t *from, size_t n) {
    Machine *m = (Machine *)q[Q_MACHINE]; if (to == m->at + m->used) return place_code(m, from, n);
    if (code_write(m->at, m->size, (size_t)(to - m->at), from, n)) return 1;
    give_up(m); return 0;
}
int machine_aim(uint8_t *code, size_t at, const uint8_t *there, const uint8_t *to) { int64_t d = to - (there + at); if (d > 1 << 26 || d < -(1 << 26)) return 0; aim(code, at, at + (size_t)d); return 1; }
int machine_jump(uint8_t jump[8], const uint8_t *there, const uint8_t *to) {
#ifdef __x86_64__
    jump[0] = 0xE9; return machine_aim(jump, 1, there, to) ? 5 : 0;
#else
    put32(jump, 0x14000000); return machine_aim(jump, 0, there, to) ? 4 : 0;
#endif
}
uint8_t *machine_way(u64 *q, uint8_t what) { const Machine *m = (const Machine *)q[Q_MACHINE]; return m->at + m->ways[what]; }
int machine_goes(uint8_t what) { return what == W_target ? GOES_TARGET : what == W_other ? GOES_OTHER : what == W_leave ? GOES_OUT : GOES_SHARED; }
uint8_t machine_leave(void) { return W_leave; }
int32_t *machine_rounds(u64 *q) { return &((Machine *)q[Q_MACHINE])->rounds; }
u32 *machine_polls(u64 *q) { return &((Machine *)q[Q_MACHINE])->polls; }
Opt **machine_opt(u64 *q, u32 n) {
    Machine *m = (Machine *)q[Q_MACHINE]; if (!m) return NULL;
    if (n >= m->opts_n) { u32 room = n * 2 + 64; Opt **o = realloc(m->opts, room * sizeof *o); if (!o) return NULL; memset(o + m->opts_n, 0, (room - m->opts_n) * sizeof *o); m->opts = o; m->opts_n = room; }
    return m->opts + n;
}
Entry *machine_entry(u64 *q, u32 n) {
    if (n < q[Q_ENTRIES_N]) return (Entry *)q[Q_ENTRIES] + n;
    Machine *m = (Machine *)q[Q_MACHINE];
    if (!m) {
        m = calloc(1, sizeof *m); if (!m) return NULL;
        q[Q_MACHINE] = (u64)m; q[Q_READ] = (u64)read_help; q[Q_WRITE] = (u64)write_help; q[Q_TOP_PLACE] = (u64)top_help; q[Q_INDEX] = (u64)index_help; q[Q_SET_INDEX] = (u64)set_index_help;
        q[Q_NATIVE] = (u64)native_help; q[Q_INSTANCE] = (u64)instance_help; q[Q_EXTRA] = (u64)extra_help;
        q[Q_SAME] = (u64)same_help; q[Q_SWITCH] = (u64)switch_help; q[Q_MOD] = (u64)mod_help;
    }
    u32 room = n * 2 + 64; Entry *e = realloc(m->entries, room * sizeof *e); if (!e) return NULL;
    memset(e + m->entries_n, 0, (room - m->entries_n) * sizeof *e); m->entries = e; m->entries_n = room; q[Q_ENTRIES] = (u64)e; q[Q_ENTRIES_N] = room; return e + n;
}
void machine_run(u64 *q) { Machine *m = (Machine *)q[Q_MACHINE]; m->rounds = MACHINE_ROUNDS; m->enter(q); m->polls += (u32)(MACHINE_ROUNDS - m->rounds); }
void machine_free(Machine *m) {
    for (u32 i = 0; i < m->entries_n; i++) free(m->entries[i].pos);
    for (u32 i = 0; i < m->opts_n; i++) opt_free(m->opts[i]);
    code_free(m->at, m->size); free(m->entries); free(m->opts); free(m);
}
#else
Entry *machine_entry(u64 *q, u32 n) { (void)q; (void)n; return NULL; }
int machine_make(u64 *q, u32 n) { (void)q; (void)n; return 0; }
void machine_drop(u64 *q, u32 n) { (void)q; (void)n; }
void machine_run(u64 *q) { (void)q; }
void machine_free(Machine *m) { (void)m; }
#endif
