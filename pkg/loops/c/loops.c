/* Flashwright: machine code for loops that only calculate. Slots that are used most, weighed by how deep in loops, get a register for the whole
 * run; the others stay in the frame. An instruction that can't do its work leaves the loop before it has changed anything, with the number of
 * the exit, and the interpreter goes on from there. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "opt_nodes.h"

#define INT_BITS 0xfff9000000000000ull
#define FALSE_BITS 0xfffa000000000002ull
#define HOLE_BITS 0xfffa000000000004ull
#define NAN_BITS 0x7ff8000000000000ull

typedef struct { size_t at; int32_t to; } Fix; /* `to`: an instruction, or -1 - exit. */
typedef struct { uint8_t *p; size_t n, cap; Fix *pool; int pool_n, pool_cap; } Buf;
/* Where a slot is. WIDE: nowhere, as it's the constant w. For opt_code.h, r also says places on the machine stack, constants behind the code, and words of quick.h's state. */
enum { ON_STACK = 0x10000, CONSTANT = 0x20000, STATE = 0x40000, WIDE_SLOT = 4 };
typedef struct { enum { REG, MEM, IMM, WIDE } k; int r; uint32_t v; uint64_t w; } P;
typedef struct { size_t from, back; int ins, what; } Slow; /* Out of line: a call. */
typedef struct {
    Ins *i; int n, slots; uint8_t *kind; uint32_t *value; int8_t *reg;
    Buf b; size_t *at; Fix *fix; int nf, cf; Slow *slow; int ns, cs; bool failed;
    int32_t *spill; uint64_t *wide; /* Of opt_code.h: where a slot is without a register, and those that are WIDE. */
} J;
#define GROW(p, n, cap) do { if ((n) >= (cap)) { (cap) = (cap) ? (cap) * 2 : 64; (p) = realloc((p), (size_t)(cap) * sizeof *(p)); if (!(p)) abort(); } } while (0)
static void byte(Buf *b, uint32_t x) { GROW(b->p, b->n, b->cap); b->p[b->n++] = (uint8_t)x; }
static void word(Buf *b, uint32_t x) { for (int k = 0; k < 4; k++) byte(b, x >> (8 * k)); }
static void fix(J *j, int32_t to) { GROW(j->fix, j->nf, j->cf); j->fix[j->nf++] = (Fix){j->b.n, to}; }
static P place(J *j, int s) {
    if ((j->kind[s] & 3) == 2) return (P){IMM, s, j->value[s], 0};
    if (j->kind[s] == WIDE_SLOT) return (P){WIDE, s, 0, j->wide[s]};
    return j->reg[s] >= 0 ? (P){REG, j->reg[s], 0, 0} : (P){MEM, j->spill ? j->spill[s] : s, 0, 0};
}

double CODE_CALL fwlp_help(uint32_t what, double a, double b) {
    switch (what) {
        case MOD_D: return fmod(a, b);
        case MIN_D: return a != a || b != b ? NAN : a < b || (a == b && signbit(a)) ? a : b;
        case MAX_D: return a != a || b != b ? NAN : a > b || (a == b && !signbit(a)) ? a : b;
        case ROUND_D: { double r = floor(a); if (a - r >= .5) r += 1; return copysign(r, a); }
        default: { /* The low 32 bits of a double that doesn't fit 64. */
            uint64_t x; memcpy(&x, &a, 8); int e = (int)(x >> 52 & 2047) - 1075; uint64_t m = (x & 0xfffffffffffffull) | 1ull << 52;
            uint32_t r = e < 0 || e > 31 ? 0 : (uint32_t)(m << e); if (x >> 63) r = 0u - r; return (double)r;
        }
    }
}

/* Which of d, a and b are slots: 1, 2 and 4; 8 for a + 1. */
static const uint8_t uses[OPS] = {
    [MOV_I] = 3, [MOV_D] = 3, [I2D] = 3, [U2D] = 3, [D2I] = 3, [D2I_X] = 3, [BOX_I] = 3, [BOX_B] = 3, [BOX_D] = 3, [UNBOX_D] = 3, [UNBOX_I] = 3,
    [ADD_I] = 7, [SUB_I] = 7, [MUL_I] = 7, [MOD_I] = 7, [NEG_I] = 3, [NONNEG] = 2, [AND_I] = 7, [OR_I] = 7, [XOR_I] = 7, [SHL_I] = 7, [SAR_I] = 7, [SHR_I] = 7, [IMUL_I] = 7, [NOT_I] = 3,
    [ADD_D] = 7, [SUB_D] = 7, [MUL_D] = 7, [DIV_D] = 7, [MIN_D] = 7, [MAX_D] = 7, [MOD_D] = 7, [NEG_D] = 3, [ABS_D] = 3, [SQRT_D] = 3, [FLOOR_D] = 3, [CEIL_D] = 3, [TRUNC_D] = 3, [ROUND_D] = 3,
    [J_I] = 6, [J_D] = 6, [SET_I] = 7, [SET_D] = 7, [LOAD] = 15, [STORE] = 15};

#include "tidy.h"
#if defined(__x86_64__)
#include "x64.h"
#elif defined(__aarch64__)
#include "a64.h"
#else
static const int8_t gp_regs[] = {-1}, fp_regs[] = {-1};
static void emit(J *j) { j->failed = true; }
static bool fits(void) { return false; }
#endif

static void choose(J *j) {
    float *w = calloc((size_t)j->slots + 1, sizeof *w), *deep = malloc(((size_t)j->n + 1) * sizeof *deep); if (!w || !deep) abort();
    for (int k = 0; k < j->n; k++) deep[k] = 1;
    for (int k = 0; k < j->n; k++) if (j->i[k].op == TURN) for (int t = (int)j->i[k].x; t <= k; t++) deep[t] = deep[t] < 1e9f ? deep[t] * 8 : deep[t];
    for (int k = 0; k < j->n; k++) {
        const Ins *i = &j->i[k]; int u = uses[i->op];
        if (u & 1) w[i->d] += deep[k];
        if (u & 2) w[i->a] += deep[k];
        if (u & 4) w[i->b] += deep[k];
        if (u & 8) w[i->a + 1] += deep[k];
    }
    memset(j->reg, -1, (size_t)j->slots);
    for (int real_ = 0; real_ < 2; real_++) for (const int8_t *r = real_ ? fp_regs : gp_regs; *r >= 0; r++) {
        int best = -1;
        for (int s = 0; s < j->slots; s++) if ((j->kind[s] & 1) == real_ && (j->kind[s] & 3) != 2 && j->reg[s] < 0 && w[s] > 0 && (best < 0 || w[s] > w[best])) best = s;
        if (best < 0) break;
        j->reg[best] = *r;
    }
    free(w); free(deep);
}

static bool valid(const J *j) {
    for (int k = 0; k < j->n; k++) {
        const Ins *i = &j->i[k]; if (i->op >= OPS) return false;
        int u = uses[i->op];
        if ((u & 1 && (i->d < 0 || i->d >= j->slots)) || (u & 2 && (i->a < 0 || i->a >= j->slots)) || (u & 4 && (i->b < 0 || i->b >= j->slots)) || (u & 8 && i->a + 1 >= j->slots)) return false;
        if (u & 1 && i->op != STORE && i->op != J_I && j->kind[i->d] & 2) return false;
        if ((i->op == JMP || i->op == J_I || i->op == J_D || i->op == TURN) && i->x >= (uint32_t)j->n) return false;
        if (i->op == TURN && i->x > (uint32_t)k) return false;
    }
    return j->n && (j->i[j->n - 1].op == JMP || j->i[j->n - 1].op == TURN || j->i[j->n - 1].op == EXIT);
}

typedef struct { Code *codes; uint32_t last; } Session;
static uint64_t session_open(void) { return fits() ? (uint64_t)(uintptr_t)calloc(1, sizeof(Session)) : 0; }
static void drop(Code *c) { code_free(c->mem, c->len); free(c); }
static void session_close(uint64_t session) { Session *s = (Session *)(uintptr_t)session; if (!s) return; for (Code *c = s->codes; c;) { Code *next = c->next; drop(c); c = next; } free(s); }

static Code *finish(const Buf *b) {
    size_t len; uint8_t *p = code_new(b->p, b->n, &len); if (!p) return NULL;
    Code *c = calloc(1, sizeof *c); if (!c) abort();
    c->mem = p; c->len = len; return c;
}

/* The number of the code, or 0. */
static uint32_t compile(uint64_t session, const uint32_t *w, uint64_t n) {
    Session *s = (Session *)(uintptr_t)session; if (n < 2 || w[0] > 4000 || w[1] > 20000 || n != 2 + 3ull * w[0] + 5ull * w[1]) return 0;
    J j = {.slots = (int)w[0], .n = (int)w[1]}; const uint32_t *p = w + 2;
    j.kind = malloc((size_t)j.slots + 1); j.value = malloc(((size_t)j.slots + 1) * 4); j.reg = malloc((size_t)j.slots + 1); j.i = malloc(((size_t)j.n + 1) * sizeof *j.i); j.at = calloc((size_t)j.n + 1, sizeof *j.at);
    if (!j.kind || !j.value || !j.reg || !j.i || !j.at) abort();
    for (int k = 0; k < j.slots; k++, p += 3) { j.kind[k] = (uint8_t)p[0]; j.value[k] = p[1]; }
    for (int k = 0; k < j.n; k++, p += 5) j.i[k] = (Ins){(uint8_t)p[0], (uint8_t)(p[0] >> 8), (int32_t)p[1], (int32_t)p[2], (int32_t)p[3], p[4], false};
    Code *c = NULL;
    if (valid(&j)) { tidy(&j); choose(&j); emit(&j); if (!j.failed) c = finish(&j.b); }
    free(j.kind); free(j.value); free(j.reg); free(j.i); free(j.at); free(j.fix); free(j.slow); free(j.b.p);
    if (!c) return 0;
    c->id = ++s->last; c->next = s->codes; s->codes = c;
    int kept = 1; while (c->next && kept < 64) { c = c->next; kept++; }
    while (c->next) { Code *old = c->next; c->next = old->next; drop(old); }
    return s->last;
}
/* The number of the exit; UINT32_MAX when the code is gone. */
static uint32_t run(uint64_t session, uint32_t id, uint64_t *frame) {
    Session *s = (Session *)(uintptr_t)session;
    for (Code **at = &s->codes; *at; at = &(*at)->next) if ((*at)->id == id) {
        Code *c = *at; *at = c->next; c->next = s->codes; s->codes = c;
        return ((uint32_t(CODE_CALL *)(uint64_t *))(uintptr_t)c->mem)(frame);
    }
    return UINT32_MAX;
}
uint64_t fwlp_job(uint64_t *j) {
#ifdef OPT_SAY
    return UINT32_MAX;
#endif
    if (!j[JOB_FRAME_N]) { session_close(j[JOB_SESSION]); return 0; }
    if (!j[JOB_SESSION] && !(j[JOB_SESSION] = session_open())) return UINT32_MAX;
    if (j[JOB_PROGRAM_N]) j[JOB_CODE] = compile(j[JOB_SESSION], (const uint32_t *)(uintptr_t)j[JOB_PROGRAM], j[JOB_PROGRAM_N]);
    return j[JOB_CODE] ? run(j[JOB_SESSION], (uint32_t)j[JOB_CODE], (uint64_t *)(uintptr_t)j[JOB_FRAME]) : UINT32_MAX;
}
#if defined(__x86_64__) || defined(__aarch64__)
#include "opt_code.h"
#else
const int8_t opt_whole[] = {-1}, opt_real[] = {-1};
const u32 opt_kept = 0;
Made_code opt_emit(Made *m) { (void)m; return (Made_code){.failed = true}; }
#endif
