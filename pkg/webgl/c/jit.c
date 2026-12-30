/* Flashwright: turns the instructions of vm.blood into machine code for eight lanes.
 *
 * Values live in registers from their first to their last use (linear scan); those used least per instruction give theirs up and stay in the
 * frame. What a draw doesn't change is in a block of constants beside it, which all threads share. Truth is 0 or 1 in vm.blood; here a value
 * that only ever holds truth is a mask instead, so that comparisons, && and ?: are one instruction each. */
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#ifdef __APPLE__
#include <libkern/OSCacheControl.h>
#include <pthread.h>
#endif
#include "fwgl.h"

enum {
    L_MOV, L_ADD, L_SUB, L_MUL, L_DIV, L_MIN, L_MAX, L_AND, L_ANDN, L_OR, L_XOR, L_IADD, L_ISUB, L_IMUL, L_IMIN, L_IMAX, L_UMIN, L_UMAX,
    L_SHL, L_SAR, L_SHR, L_IEQ, L_IGT, L_LT, L_LE, L_EQ, L_NE, L_SHUF, /* of two */
    L_SQRT, L_FLOOR, L_CEIL, L_TRUNC, L_NEAR, L_TOI, L_TOF, L_IABS, L_NOT, /* of one */
    L_FMA, L_SEL, /* of three */
    L_JNONE, L_LOOP, L_STOP, L_ARG, L_CALL, L_RES, L_GATHER, L_SCATTER, L_STORE
};
typedef struct { uint8_t op; int32_t d, a, b, c; uint32_t imm; const void *fn, *with; } L;
enum { TEMP, CONSTANT, HOME };
enum { REGS = 13, MOST_CODE = 200000, MOST_FRAME = 1 << 17 };
typedef struct {
    const Source *s; Stage *out;
    L *l; int nl, cl;
    uint8_t *kind; int32_t *slot, *reg, *start, *end; float *weight; int nv, cv;
    int32_t *val; uint8_t *truth; /* By register. */
    int frame;
    Constant *consts; int nconsts, cconsts;
    int32_t *const_at; /* By register, or -1. */
    bool pre, failed;
    int32_t (*order)[2]; int norder; /* Values that need a place, by their start. */
    int save; /* Slots where registers wait for the end of a call. */
} J;

#define GROW(p, n, cap) do { if ((n) >= (cap)) { (cap) = (cap) ? (cap) * 2 : 256; (p) = realloc((p), (size_t)(cap) * sizeof *(p)); if (!(p)) abort(); } } while (0)
static void *zeroed(size_t n, size_t size) { void *p = calloc(n ? n : 1, size); if (!p) abort(); return p; }

static int value(J *j, int kind, int slot) {
    if (j->nv >= j->cv) {
        int c = j->cv ? j->cv * 2 : 1024; j->cv = c;
        j->kind = realloc(j->kind, (size_t)c); j->slot = realloc(j->slot, (size_t)c * 4);
        if (!j->kind || !j->slot) abort();
    }
    j->kind[j->nv] = (uint8_t)kind; j->slot[j->nv] = slot; return j->nv++;
}
static void put(J *j, L l) { GROW(j->l, j->nl, j->cl); if (j->nl > MOST_CODE) { j->failed = true; j->nl = 0; } j->l[j->nl++] = l; }
static int op3(J *j, int op, int a, int b, int c) { int d = value(j, TEMP, -1); put(j, (L){.op = (uint8_t)op, .d = d, .a = a, .b = b, .c = c}); return d; }
static int op2(J *j, int op, int a, int b) { return op3(j, op, a, b, -1); }
static int op1(J *j, int op, int a) { return op3(j, op, a, -1, -1); }
static int bits(J *j, uint32_t x) {
    int i = 0; while (i < j->nconsts && !(j->consts[i].given && j->consts[i].v == x)) i++;
    if (i == j->nconsts) { GROW(j->consts, j->nconsts, j->cconsts); j->consts[j->nconsts++] = (Constant){true, x}; }
    return value(j, CONSTANT, K_FIXED + i);
}
static int fixed(J *j, int k) { return value(j, CONSTANT, k); }
static int constant_of(J *j, uint32_t r) {
    if (j->const_at[r] < 0) { GROW(j->consts, j->nconsts, j->cconsts); j->const_at[r] = K_FIXED + j->nconsts; j->consts[j->nconsts++] = (Constant){false, r}; }
    return j->const_at[r];
}
static int reg_value(J *j, uint32_t r) {
    if (j->val[r] < 0) j->val[r] = value(j, CONSTANT, constant_of(j, r));
    return j->val[r];
}
#define ONE 0x3f800000u
static int f(J *j, uint32_t r) { /* As vm.blood has it. */
    if (r == 0) return bits(j, 0);
    if (r == 1) return bits(j, ONE);
    int v = reg_value(j, r); return j->truth[r] ? op2(j, L_AND, v, bits(j, ONE)) : v;
}
static int m(J *j, uint32_t r) { /* As a mask. */
    if (r == 0) return bits(j, 0);
    if (r == 1) return bits(j, ~0u);
    int v = reg_value(j, r); return j->truth[r] ? v : op2(j, L_NE, v, bits(j, 0));
}

static bool jumps(uint32_t op) { return op == REPEAT || op == SKIP || op == STOP; }
static bool plain(uint32_t op) { return !jumps(op) && op != FILL && op != LOAD && op != STORE && op != SAMPLE && op != SIZE; }
static bool truthy(J *j, uint32_t r) { return r < 2 || j->truth[r]; }
static bool makes_truth(J *j, const Ins *i) {
    switch (i->op) {
        case LT: case LE: case EQ: case NE: case ILT: case ILE: case ULT: case ULE: case IEQ: case INE: return true;
        case MOV: case FILL: return truthy(j, i->a);
        case MUL: case MIN: case MAX: return truthy(j, i->a) && truthy(j, i->b);
        case SUB: return i->a == 1 && truthy(j, i->b);
        case SEL: return truthy(j, i->b) && truthy(j, i->c);
        default: return false;
    }
}
static void find_truth(J *j, const uint8_t *written, const uint8_t *ranged) {
    const Source *s = j->s; uint32_t n = s->nregs;
    for (uint32_t r = 2; r < n; r++) j->truth[r] = written[r] && !ranged[r] && (s->seed[r] == 0 || s->seed[r] == ONE);
    for (uint32_t i = 0; i < s->ninputs; i++) j->truth[s->inputs[i]] = 0;
    for (uint32_t i = 0; i < s->noutputs; i++) j->truth[s->outputs[i]] = 0;
    for (uint32_t k = 0; k < s->per_draw; k++) j->truth[s->code[k].dst] = 0;
    if (!s->vertex) j->truth[10] = 1; /* Which lanes are discarded. */
    for (bool again = true; again;) {
        again = false;
        for (uint32_t k = s->per_draw; k < s->ncode; k++) {
            const Ins *i = &s->code[k]; if (jumps(i->op) || i->op == STORE) continue;
            uint32_t to = i->op == FILL ? i->b : i->op == SAMPLE ? 4 : i->op == SIZE ? 3 : 1; bool yes = makes_truth(j, i);
            for (uint32_t r = i->dst; !yes && r < i->dst + to; r++) if (j->truth[r] && (r != 10 || s->vertex)) { j->truth[r] = 0; again = true; }
        }
    }
}

static void lower(J *j, const Ins *i) {
    int d = plain(i->op) || i->op == LOAD ? j->val[i->dst] : -1, r = -1; bool t = d >= 0 && j->truth[i->dst], fuse = !j->s->vertex;
#define F(x) f(j, i->x)
#define M(x) m(j, i->x)
#define TWO(name, x, y) do { int p_ = x, q_ = y; r = op2(j, name, p_, q_); } while (0)
    switch (i->op) {
        case MOV: r = t ? M(a) : F(a); break;
        case FILL: for (uint32_t k = 0; k < i->b; k++) { uint32_t to = i->dst + k; put(j, (L){.op = L_MOV, .d = j->val[to], .a = j->truth[to] ? M(a) : F(a), .b = -1, .c = -1}); } return;
        case ADD: TWO(L_ADD, F(a), F(b)); break;
        case SUB: if (t) r = op1(j, L_NOT, M(b)); else TWO(L_SUB, F(a), F(b)); break;
        case MUL: if (t) TWO(L_AND, M(a), M(b));
            else if (i->a > 1 && truthy(j, i->a) && !truthy(j, i->b)) TWO(L_AND, M(a), F(b)); /* A value or 0. */
            else if (i->b > 1 && truthy(j, i->b) && !truthy(j, i->a)) TWO(L_AND, M(b), F(a));
            else TWO(L_MUL, F(a), F(b));
            break;
        case DIV: TWO(L_DIV, F(a), F(b)); break;
        case MIN: if (t) TWO(L_AND, M(a), M(b)); else TWO(L_MIN, F(b), F(a)); break;
        case MAX: if (t) TWO(L_OR, M(a), M(b)); else TWO(L_MAX, F(b), F(a)); break;
        case ABS: TWO(L_AND, F(a), bits(j, 0x7fffffff)); break;
        case SQRT: r = op1(j, L_SQRT, F(a)); break;
        case SEL: {
            if (i->a == 0 || i->a == 1) { uint32_t from = i->a ? i->b : i->c; r = t ? m(j, from) : f(j, from); break; }
            int c = M(a);
            if (i->c == 0) TWO(L_AND, c, t ? M(b) : F(b)); else if (i->b == 0) TWO(L_ANDN, c, t ? M(c) : F(c));
            else { int x = t ? M(b) : F(b), y = t ? M(c) : F(c); r = op3(j, L_SEL, c, x, y); }
            break;
        }
        case LT: TWO(L_LT, F(a), F(b)); break;
        case LE: TWO(L_LE, F(a), F(b)); break;
        case EQ: if (truthy(j, i->a) && truthy(j, i->b)) { if (i->b == 0) r = op1(j, L_NOT, M(a)); else if (i->a == 0) r = op1(j, L_NOT, M(b)); else { int x = M(a), y = M(b); r = op1(j, L_NOT, op2(j, L_XOR, x, y)); } } else TWO(L_EQ, F(a), F(b)); break;
        case NE: if (truthy(j, i->a) && truthy(j, i->b)) TWO(L_XOR, M(a), M(b)); else TWO(L_NE, F(a), F(b)); break;
        case FLOOR: r = op1(j, L_FLOOR, F(a)); break;
        case CEIL: r = op1(j, L_CEIL, F(a)); break;
        case TRUNC: r = op1(j, L_TRUNC, F(a)); break;
        case ROUNDEVEN: r = op1(j, L_NEAR, F(a)); break;
        case ROUND: { int x = F(a), sign = op2(j, L_AND, x, bits(j, 0x80000000u)), half = op2(j, L_OR, sign, bits(j, 0x3effffffu)); r = op1(j, L_TRUNC, op2(j, L_ADD, x, half)); break; }
        case IADD: TWO(L_IADD, F(a), F(b)); break;
        case ISUB: TWO(L_ISUB, F(a), F(b)); break;
        case IMUL: TWO(L_IMUL, F(a), F(b)); break;
        case IMIN: TWO(L_IMIN, F(a), F(b)); break;
        case IMAX: TWO(L_IMAX, F(a), F(b)); break;
        case UMIN: TWO(L_UMIN, F(a), F(b)); break;
        case UMAX: TWO(L_UMAX, F(a), F(b)); break;
        case IABS: r = op1(j, L_IABS, F(a)); break;
        case ISIGN: TWO(L_IMAX, F(a), bits(j, ~0u)); TWO(L_IMIN, r, bits(j, 1)); break;
        case ILT: TWO(L_IGT, F(b), F(a)); break;
        case ILE: TWO(L_IGT, F(a), F(b)); r = op1(j, L_NOT, r); break;
        case ULT: { int x = F(a), y = F(b); r = op1(j, L_NOT, op2(j, L_IEQ, op2(j, L_UMAX, x, y), x)); break; }
        case ULE: { int x = F(a), y = F(b); r = op2(j, L_IEQ, op2(j, L_UMAX, x, y), y); break; }
        case IEQ: TWO(L_IEQ, F(a), F(b)); break;
        case INE: TWO(L_IEQ, F(a), F(b)); r = op1(j, L_NOT, r); break;
        case AND: TWO(L_AND, F(a), F(b)); break;
        case OR: TWO(L_OR, F(a), F(b)); break;
        case XOR: TWO(L_XOR, F(a), F(b)); break;
        case SHL: { int x = F(a); r = op2(j, L_SHL, x, op2(j, L_AND, F(b), bits(j, 31))); break; }
        case SHR: { int x = F(a); r = op2(j, L_SAR, x, op2(j, L_AND, F(b), bits(j, 31))); break; }
        case USHR: { int x = F(a); r = op2(j, L_SHR, x, op2(j, L_AND, F(b), bits(j, 31))); break; }
        case FTOI: r = i->a > 1 && truthy(j, i->a) ? op2(j, L_AND, M(a), bits(j, 1)) : op1(j, L_TOI, F(a)); break;
        case ITOF: r = op1(j, L_TOF, F(a)); break;
        case UTOF: { /* The two halves, each exact. */
            int x = F(a), high = op1(j, L_TOF, op2(j, L_SHR, x, bits(j, 16))), low = op1(j, L_TOF, op2(j, L_AND, x, bits(j, 65535)));
            r = op3(j, L_FMA, high, bits(j, 0x47800000), low); break;
        }
        case MAD: if (fuse) { int x = F(a), y = F(b), z = F(c); r = op3(j, L_FMA, x, y, z); } else { int x = op2(j, L_MUL, F(a), F(b)); r = op2(j, L_ADD, x, F(c)); } break;
#if defined(__aarch64__)
        case DX: { int x = F(a); r = op2(j, L_SUB, op2(j, L_SHUF, x, fixed(j, K_DX1B)), op2(j, L_SHUF, x, fixed(j, K_DX0B))); break; }
        case DY: { int x = F(a); r = op2(j, L_SUB, op2(j, L_SHUF, x, fixed(j, K_DY1B)), op2(j, L_SHUF, x, fixed(j, K_DY0B))); break; }
#else
        case DX: { int x = F(a); r = op2(j, L_SUB, op2(j, L_SHUF, x, fixed(j, K_DX1)), op2(j, L_SHUF, x, fixed(j, K_DX0))); break; }
        case DY: { int x = F(a); r = op2(j, L_SUB, op2(j, L_SHUF, x, fixed(j, K_DY1)), op2(j, L_SHUF, x, fixed(j, K_DY0))); break; }
#endif
        case LOAD: {
            const Steps *p = &j->s->steps[i->c]; int from = reg_value(j, i->a);
            int k = op2(j, L_UMIN, F(b), bits(j, p->count - 1)); k = op2(j, L_IMUL, k, bits(j, p->stride * 8)); k = op2(j, L_IADD, k, fixed(j, K_LANES));
            r = op2(j, L_GATHER, from, k); break;
        }
        case STORE: {
            const Steps *p = &j->s->steps[i->c]; int index = F(a), v = F(b), mask = m(j, p->mask);
            put(j, (L){.op = L_ARG, .d = -1, .a = index, .b = -1, .c = -1, .imm = 0}); put(j, (L){.op = L_ARG, .d = -1, .a = v, .b = -1, .c = -1, .imm = 1});
            put(j, (L){.op = L_ARG, .d = -1, .a = mask, .b = -1, .c = -1, .imm = 2});
            put(j, (L){.op = L_SCATTER, .d = -1, .a = -1, .b = -1, .c = -1, .imm = (uint32_t)j->slot[j->val[i->dst]], .with = p}); return;
        }
        case SAMPLE: case SIZE: {
            const Look *k = &j->out->looks[i->c]; const Look *q = &j->s->looks[i->c]; uint32_t at[12]; uint32_t need = 1u << 11 | 1u << 3; int parts = i->op == SAMPLE ? 4 : 3;
            for (uint32_t c = 0; c < 3; c++) { at[c] = q->at + c; at[5 + c] = q->dx + c; at[8 + c] = q->dy + c; }
            at[3] = q->lod; at[4] = q->compare; at[11] = q->unit;
            if (i->op == SAMPLE) { need |= q->slot || q->how == 3 ? 7 : 3; if (q->shadow) need |= 1 << 4; if (q->how == 2) need |= q->slot ? 077u << 5 : 033u << 5; } else if (q->slot < 2) parts = 2;
            for (uint32_t c = 0; c < 12; c++) if (need >> c & 1) put(j, (L){.op = L_ARG, .d = -1, .a = f(j, at[c]), .b = -1, .c = -1, .imm = c});
            put(j, (L){.op = L_CALL, .d = -1, .a = -1, .b = -1, .c = -1, .fn = i->op == SAMPLE ? (const void *)sample_call : (const void *)size_call, .with = k});
            for (int c = 0; c < parts; c++) put(j, (L){.op = L_RES, .d = j->val[i->dst + (uint32_t)c], .a = -1, .b = -1, .c = -1, .imm = (uint32_t)(RESULT + c)});
            return;
        }
        case STOP: put(j, (L){.op = L_STOP, .d = -1, .a = M(a), .b = -1, .c = -1}); return;
        case SKIP: case REPEAT: put(j, (L){.op = i->op == SKIP ? L_JNONE : L_LOOP, .d = -1, .a = M(a), .b = -1, .c = -1, .imm = i->dst}); return;
        default: {
            void (*fn)(vf *, const void *, Thread *) = math_call(i->op); if (!fn) { j->failed = true; return; }
            put(j, (L){.op = L_ARG, .d = -1, .a = F(a), .b = -1, .c = -1, .imm = 0});
            if (i->op == ATAN2 || i->op == POW || (i->op >= IDIV && i->op <= UMOD) || i->op == HALF) put(j, (L){.op = L_ARG, .d = -1, .a = F(b), .b = -1, .c = -1, .imm = 1});
            put(j, (L){.op = L_CALL, .d = -1, .a = -1, .b = -1, .c = -1, .fn = (const void *)fn});
            put(j, (L){.op = L_RES, .d = d, .a = -1, .b = -1, .c = -1, .imm = RESULT}); return;
        }
    }
    if (!t && ((i->op >= LT && i->op <= NE) || (i->op >= ILT && i->op <= INE))) r = op2(j, L_AND, r, bits(j, ONE));
    /* The last instruction can write its place at once. */
    if (j->nl && j->l[j->nl - 1].d == r && j->kind[r] == TEMP && r == j->nv - 1) j->l[j->nl - 1].d = d;
    else put(j, (L){.op = L_MOV, .d = d, .a = r, .b = -1, .c = -1});
}

/* -- places ---------------------------------------------------------------------------------------------- */

typedef struct { int from, to; } Span; /* Instructions that may be left out or done again: after a jump forward, or in a loop. */
static int by_length(const void *a, const void *b) { const Span *x = a, *y = b; return (y->to - y->from) - (x->to - x->from); }
static int by_start(const void *a, const void *b) { const int32_t *x = a, *y = b; return x[0] < y[0] ? -1 : x[0] > y[0]; }

static void places(J *j) {
    int n = j->nl, nv = j->nv, ns = 0, cs = 0; Span *spans = NULL; int32_t *in = zeroed((size_t)n, 4);
    j->start = zeroed((size_t)nv, 4); j->end = zeroed((size_t)nv, 4); j->reg = zeroed((size_t)nv, 4); j->weight = zeroed((size_t)nv, 4);
    for (int k = 0; k < n; k++) {
        L *l = &j->l[k]; if (l->op != L_JNONE && l->op != L_LOOP) continue;
        GROW(spans, ns, cs); spans[ns++] = l->op == L_LOOP ? (Span){(int)l->imm, k} : (Span){k + 1, (int)l->imm - 1};
    }
    if (ns) qsort(spans, (size_t)ns, sizeof *spans, by_length);
    for (int k = 0; k < n; k++) in[k] = -1;
    for (int i = 0; i < ns; i++) for (int k = spans[i].from; k <= spans[i].to; k++) in[k] = i;
    uint8_t *depth = zeroed((size_t)n, 1);
    for (int i = 0; i < ns; i++) if (j->l[spans[i].to].op == L_LOOP && (int)j->l[spans[i].to].imm == spans[i].from) for (int k = spans[i].from; k <= spans[i].to; k++) if (depth[k] < 4) depth[k]++;
    int32_t *first = zeroed((size_t)nv, 4); /* The first instruction, plus 1; negative when it reads. */
    static const float turns[5] = {1, 8, 64, 512, 4096};
    for (int k = 0; k < n; k++) {
        L *l = &j->l[k]; int use[3] = {l->a, l->b, l->c};
        for (int u = 0; u < 3; u++) if (use[u] >= 0 && j->kind[use[u]] == TEMP) { int v = use[u]; if (!first[v]) first[v] = -(k + 1); j->end[v] = 2 * k; j->weight[v] += turns[depth[k]]; }
        if (l->d >= 0 && j->kind[l->d] == TEMP) { int v = l->d; if (!first[v]) first[v] = k + 1; if (j->end[v] < 2 * k + 1) j->end[v] = 2 * k + 1; j->weight[v] += turns[depth[k]]; }
    }
    for (int v = 0; v < nv; v++) {
        if (j->kind[v] != TEMP || !first[v]) { j->end[v] = -1; continue; }
        int k = first[v] - 1; bool whole = first[v] > 0 && (in[k] < 0 || j->end[v] <= 2 * spans[in[k]].to + 1);
        j->start[v] = whole ? 2 * k + 1 : -1; /* The others may be read where nothing was written: they have a value from the start. */
    }
    for (bool again = true; again;) {
        again = false;
        for (int i = 0; i < ns; i++) {
            int top = 2 * spans[i].from, end = 2 * spans[i].to + 1; if (j->l[spans[i].to].op != L_LOOP || (int)j->l[spans[i].to].imm != spans[i].from) continue;
            for (int v = 0; v < nv; v++) if (j->start[v] < top && j->end[v] >= top && j->end[v] < end) { j->end[v] = end; again = true; }
        }
    }
    int32_t (*order)[2] = zeroed((size_t)nv, 8); int no = 0;
    for (int v = 0; v < nv; v++) { j->reg[v] = -1; if (j->kind[v] == TEMP && j->end[v] >= 0) { order[no][0] = j->start[v]; order[no++][1] = v; } }
    qsort(order, (size_t)no, 8, by_start);
    int holds[REGS]; for (int r = 0; r < REGS; r++) holds[r] = -1;
    int32_t *hint = zeroed((size_t)nv, 4);
    for (int k = 0; k < n; k++) if (j->l[k].d >= 0 && j->l[k].a >= 0) hint[j->l[k].d] = j->l[k].a + 1;
    for (int o = 0; o < no; o++) {
        int v = order[o][1], got = -1, least = -1; float low = 0;
        for (int r = 0; r < REGS; r++) if (holds[r] >= 0 && j->end[holds[r]] <= j->start[v]) holds[r] = -1;
        if (hint[v] && j->kind[hint[v] - 1] == TEMP && j->reg[hint[v] - 1] >= 0 && holds[j->reg[hint[v] - 1]] < 0) got = j->reg[hint[v] - 1];
        for (int r = 0; got < 0 && r < REGS; r++) if (holds[r] < 0) got = r;
        if (got < 0) {
#define WORTH(x) (j->weight[x] / (float)(j->end[x] - j->start[x] + 4))
            for (int r = 0; r < REGS; r++) if (least < 0 || WORTH(holds[r]) < low) { least = r; low = WORTH(holds[r]); }
            if (low < WORTH(v)) { j->reg[holds[least]] = -1; got = least; }
        }
        if (got >= 0) { j->reg[v] = got; holds[got] = v; }
    }
    /* Places in the frame for the rest, used again when their value is dead. */
    int32_t *free_slots = NULL; int na = 0, ca = 0, nf = 0, cf = 0, (*active)[2] = NULL;
    for (int o = 0; o < no; o++) {
        int v = order[o][1]; if (j->reg[v] >= 0) continue;
        for (int i = 0; i < na;) if (active[i][0] <= j->start[v]) { GROW(free_slots, nf, cf); free_slots[nf++] = active[i][1]; active[i][0] = active[na - 1][0]; active[i][1] = active[na - 1][1]; na--; } else i++;
        j->slot[v] = nf ? free_slots[--nf] : j->frame++;
        GROW(active, na, ca); active[na][0] = j->end[v]; active[na++][1] = j->slot[v];
    }
    j->save = j->frame; j->frame += REGS;
    j->order = order; j->norder = no;
    free(spans); free(in); free(depth); free(first); free(hint); free(free_slots); free(active);
}

/* -- machine code ---------------------------------------------------------------------------------------- */

typedef struct { uint8_t *p; size_t n, cap; } Bytes;
static void byte(Bytes *b, uint32_t x) { GROW(b->p, b->n, b->cap); b->p[b->n++] = (uint8_t)x; }
static void word(Bytes *b, uint32_t x) { for (int k = 0; k < 4; k++) byte(b, x >> (8 * k)); }
typedef struct { bool mem, shared; int at; } Place; /* A register, or a slot of the frame or of the constants. */
static Place place(J *j, int v) {
    if (j->kind[v] == CONSTANT) return (Place){true, true, j->slot[v]};
    if (j->kind[v] == HOME || j->reg[v] < 0) return (Place){true, j->pre && j->kind[v] == HOME, j->slot[v]};
    return (Place){false, false, j->reg[v]};
}
/* The value of a register before the first instruction: what came in, or as the compiler of shaders left it. */
static Place entry_of(J *j, uint32_t r, const uint8_t *input) {
    if (input[r]) return (Place){true, false, j->out->home[r]};
    return (Place){true, true, constant_of(j, r)};
}
/* Registers that hold something after instruction `k`; `next` and `holds` keep the state between calls. */
static int alive(J *j, int k, int *next, int *holds) {
    int set = 0;
    while (*next < j->norder && j->order[*next][0] < 2 * k) { int v = j->order[(*next)++][1]; if (j->reg[v] >= 0) holds[j->reg[v]] = v; }
    for (int r = 0; r < REGS; r++) if (holds[r] >= 0 && j->end[holds[r]] > 2 * k) set |= 1 << r;
    return set;
}
static void scatter_call(vf *area, const void *with, Thread *t) {
    const Steps *p = with; vf *to = t->scatter; vu at = (vu)area[0]; vi mask = (vi)area[2];
    for (int k = 0; k < 8; k++) if (mask[k] && at[k] < p->count) to[at[k] * p->stride][k] = area[1][k];
}
#if defined(__x86_64__)
#include "x64.h"
#else
#include "a64.h"
#endif

static bool finish(Bytes *b, Stage *s) {
    size_t page = (size_t)sysconf(_SC_PAGESIZE), len = (b->n + page - 1) / page * page;
#ifdef __APPLE__
    void *p = mmap(NULL, len, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, -1, 0);
    if (p == MAP_FAILED) return false;
    pthread_jit_write_protect_np(0); memcpy(p, b->p, b->n); pthread_jit_write_protect_np(1); sys_icache_invalidate(p, b->n);
#else
    void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return false;
    memcpy(p, b->p, b->n);
    if (mprotect(p, len, PROT_READ | PROT_EXEC)) { munmap(p, len); return false; }
    __builtin___clear_cache((char *)p, (char *)p + b->n);
#endif
    s->mem = p; s->mem_len = len;
#ifdef FWGL_PERF
    char name[64]; snprintf(name, sizeof name, "/tmp/perf-%d.map", getpid()); FILE *o = fopen(name, "a");
    if (o) { fprintf(o, "%lx %zx shader_%s_%llx\n", (unsigned long)p, b->n, s->vertex ? "v" : "f", (unsigned long long)s->hash); fclose(o); }
#endif
    return true;
}

static void j_free(J *j) {
    free(j->l); free(j->kind); free(j->slot); free(j->reg); free(j->start); free(j->end); free(j->weight); free(j->order); j->order = NULL;
    j->l = NULL; j->kind = NULL; j->slot = NULL; j->reg = j->start = j->end = NULL; j->weight = NULL; j->nl = j->cl = j->nv = j->cv = 0;
}
typedef struct { uint32_t from, to; bool frame; } Range;
static int range_order(const void *a, const void *b) { const Range *x = a, *y = b; return x->from < y->from ? -1 : x->from > y->from; }

Stage *stage_new(const Source *s) {
    uint32_t n = s->nregs; J j = {.s = s}; Stage *o = zeroed(1, sizeof *o); j.out = o; o->vertex = s->vertex;
    uint8_t *written = zeroed(n, 1), *ranged = zeroed(n, 1), *input = zeroed(n, 1), *output = zeroed(n, 1); Range *ranges = NULL; int nr = 0, cr = 0; Bytes b = {0};
    j.val = zeroed(n, 4); j.truth = zeroed(n, 1); j.const_at = zeroed(n, 4); o->home = zeroed(n, 4); o->nregs = n; uint32_t *map = zeroed(s->ncode + 1, 4);
    for (uint32_t r = 0; r < n; r++) j.val[r] = j.const_at[r] = o->home[r] = -1;
    o->looks = zeroed(s->nlooks, sizeof(Look)); if (s->nlooks) memcpy(o->looks, s->looks, s->nlooks * sizeof(Look)); o->nlooks = s->nlooks;
    o->steps = zeroed(s->nsteps, sizeof(Steps)); if (s->nsteps) memcpy(o->steps, s->steps, s->nsteps * sizeof(Steps));
    bool bad = n < 21;
    for (uint32_t k = 0; !bad && k < s->ncode; k++) { /* Nothing below looks outside. */
        const Ins *i = &s->code[k]; uint32_t to = i->op == FILL ? i->b : i->op == SAMPLE ? 4 : i->op == SIZE ? 3 : 1;
        if (i->op > SIZE || i->a >= n || (i->op != FILL && i->b >= n)) { bad = true; break; }
        if (i->op == SKIP || i->op == REPEAT) { bad |= i->op == SKIP ? i->dst > s->ncode || i->dst <= k : i->dst > k || i->dst < s->per_draw; continue; }
        if (i->op == STOP) continue;
        if (i->op == LOAD || i->op == STORE) {
            if (i->c >= s->nsteps) { bad = true; break; }
            const Steps *p = &s->steps[i->c]; uint64_t from = i->op == LOAD ? i->a : i->dst, last = from + (uint64_t)(p->count - 1) * p->stride;
            if (!p->count || last >= n || p->mask >= n) { bad = true; break; }
            GROW(ranges, nr, cr); ranges[nr++] = (Range){(uint32_t)from, (uint32_t)last + 1, false};
            if (i->op == STORE) { memset(written + from, 1, (size_t)(last + 1 - from)); continue; }
        } else if (i->op == SAMPLE || i->op == SIZE) {
            if (i->c >= s->nlooks) { bad = true; break; }
            const Look *q = &s->looks[i->c]; bad |= q->unit >= n || q->at + 2 >= n || q->compare >= n || q->lod >= n || q->dx + 2 >= n || q->dy + 2 >= n || q->slot > 3;
            if (i->op == SIZE && q->slot < 2) to = 2;
        } else if ((i->op == SEL || i->op == MAD) && i->c >= n) { bad = true; break; }
        if ((uint64_t)i->dst + to > n || i->dst < 2) { bad = true; break; }
        if (k >= s->per_draw) memset(written + i->dst, 1, to);
        if (i->op == STOP || (!s->vertex && i->dst <= 10 && i->dst + to > 10)) o->kills = true;
        if (!s->vertex && i->dst <= 17 && i->dst + to > 17) o->sets_depth = true;
    }
    if (bad) goto fail;
    for (uint32_t i = 0; i < s->ninputs; i++) input[s->inputs[i]] = 1;
    for (uint32_t i = 0; i < s->noutputs; i++) output[s->outputs[i]] = 1;
    j.frame = AREA;
    if (nr) { /* Arrays stay together. */
        qsort(ranges, (size_t)nr, sizeof *ranges, range_order); int m_ = 0;
        for (int i = 1; i < nr; i++) if (ranges[i].from < ranges[m_].to) { if (ranges[i].to > ranges[m_].to) ranges[m_].to = ranges[i].to; } else ranges[++m_] = ranges[i];
        nr = m_ + 1;
        for (int i = 0; i < nr; i++) {
            for (uint32_t r = ranges[i].from; r < ranges[i].to; r++) { ranged[r] = 1; if (written[r] || input[r] || output[r]) ranges[i].frame = true; }
            for (uint32_t r = ranges[i].from; r < ranges[i].to; r++) if (ranges[i].frame) o->home[r] = j.frame++; else constant_of(&j, r);
        }
    }
    for (uint32_t r = 0; r < n; r++) if ((input[r] || output[r]) && o->home[r] < 0) o->home[r] = j.frame++;
    if (j.frame > MOST_FRAME) goto fail;
    find_truth(&j, written, ranged);
    size_t entries[2] = {0, 0};
    for (int pass = 0; pass < 2; pass++) { /* The whole program, then what comes before it. */
        j.pre = pass == 1; if (j.pre && !s->per_draw) break;
        for (uint32_t r = 0; r < n; r++) j.val[r] = -1;
        if (!j.pre) {
            for (uint32_t r = 2; r < n; r++) {
                if (ranged[r] && o->home[r] >= 0) { j.val[r] = value(&j, HOME, o->home[r]); if (!written[r] && !input[r]) put(&j, (L){.op = L_MOV, .d = j.val[r], .a = value(&j, CONSTANT, constant_of(&j, r)), .b = -1, .c = -1}); }
                else if (written[r]) j.val[r] = value(&j, TEMP, -1);
                else if (input[r]) j.val[r] = value(&j, HOME, o->home[r]);
            }
        } else for (uint32_t k = 0; k < s->per_draw; k++) j.val[s->code[k].dst] = value(&j, HOME, constant_of(&j, s->code[k].dst));
        int head = j.nl; uint32_t from = j.pre ? 0 : s->per_draw, to = j.pre ? s->per_draw : s->ncode;
        for (uint32_t k = from; k < to; k++) { map[k] = (uint32_t)j.nl; lower(&j, &s->code[k]); if (j.failed) goto fail; }
        map[to] = (uint32_t)j.nl;
        for (int k = head; k < j.nl; k++) if (j.l[k].op == L_JNONE || j.l[k].op == L_LOOP) j.l[k].imm = map[j.l[k].imm];
        if (!j.pre) for (uint32_t i = 0; i < s->noutputs; i++) { uint32_t r = s->outputs[i]; if (!ranged[r] && (written[r] || !input[r])) put(&j, (L){.op = L_STORE, .d = -1, .a = reg_value(&j, r), .b = -1, .c = -1, .imm = (uint32_t)o->home[r]}); }
        places(&j);
        entries[pass] = b.n;
        if (!emit(&j, &b, input)) goto fail;
        j_free(&j);
    }
    if (j.frame > MOST_FRAME || !finish(&b, o)) goto fail;
    o->main = (Code)(void *)(o->mem + entries[0]); if (s->per_draw) o->pre = (Code)(void *)(o->mem + entries[1]);
    o->consts = j.consts; o->nconsts = (uint32_t)j.nconsts; o->frame = (uint32_t)j.frame; j.consts = NULL;
    goto done;
fail:
    stage_free(o); o = NULL;
done:
    j_free(&j); free(j.val); free(j.truth); free(j.const_at); free(j.consts); free(written); free(ranged); free(input); free(output); free(ranges); free(map); free(b.p);
    return o;
}
void stage_free(Stage *s) {
    if (s->mem) munmap(s->mem, s->mem_len);
    free(s->key); free(s->consts); free(s->home); free(s->looks); free(s->steps); free(s);
}
#include "end.h"
