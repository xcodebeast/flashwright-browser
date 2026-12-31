#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "fwgl.h"
static uint32_t seed = 1; static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed % n; }
static float asf(uint32_t x) { float f; memcpy(&f, &x, 4); return f; } static uint32_t asu(float f) { uint32_t x; memcpy(&x, &f, 4); return x; }
static float truth(bool b) { return b; }
static float scalar(uint32_t op, float x, float y) {
    uint32_t p = asu(x), q = asu(y); int32_t i = (int32_t)p, j = (int32_t)q;
    switch (op) {
        case MOV: return x; case ADD: return x + y; case SUB: return x - y; case MUL: return x * y; case DIV: return x / y; case MIN: return y < x ? y : x; case MAX: return x < y ? y : x;
        case ABS: return fabsf(x); case SQRT: return sqrtf(x); case LT: return truth(x < y); case LE: return truth(x <= y); case EQ: return truth(x == y); case NE: return truth(x != y);
        case FLOOR: return floorf(x); case CEIL: return ceilf(x); case ROUND: return roundf(x); case ROUNDEVEN: return rintf(x); case TRUNC: return truncf(x);
        case SIN: return sinf(x); case COS: return cosf(x); case TAN: return tanf(x); case ASIN: return asinf(x); case ACOS: return acosf(x); case ATAN: return atanf(x); case ATAN2: return atan2f(x, y);
        case SINH: return sinhf(x); case COSH: return coshf(x); case TANH: return tanhf(x); case ASINH: return asinhf(x); case ACOSH: return acoshf(x); case ATANH: return atanhf(x);
        case POW: return powf(x, y); case EXP: return expf(x); case EXP2: return exp2f(x); case LOG: return logf(x); case LOG2: return log2f(x);
        case IADD: return asf(p + q); case ISUB: return asf(p - q); case IMUL: return asf(p * q); case IDIV: return asf(!j ? ~0u : j == -1 ? 0 - p : (uint32_t)(i / j)); case UDIV: return asf(!q ? ~0u : p / q);
        case IMOD: return asf(!j || j == -1 ? 0 : (uint32_t)(i % j)); case UMOD: return asf(!q ? 0 : p % q); case IMIN: return i < j ? x : y; case IMAX: return i > j ? x : y; case UMIN: return p < q ? x : y; case UMAX: return p > q ? x : y;
        case IABS: return asf(i < 0 ? 0 - p : p); case ISIGN: return asf(i < 0 ? ~0u : i > 0); case ILT: return truth(i < j); case ILE: return truth(i <= j); case ULT: return truth(p < q); case ULE: return truth(p <= q);
        case IEQ: return truth(p == q); case INE: return truth(p != q); case AND: return asf(p & q); case OR: return asf(p | q); case XOR: return asf(p ^ q); case SHL: return asf(p << (q & 31)); case SHR: return asf((uint32_t)(i >> (q & 31))); case USHR: return asf(p >> (q & 31));
        case FTOI: return asf(x >= -2147483648.f && x < 2147483648.f ? (uint32_t)(int32_t)x : 0x80000000u); case FTOU: return asf(x >= 0 && x < 4294967296.f ? (uint32_t)x : x < 0 && x >= -2147483648.f ? (uint32_t)(int32_t)x : 0x80000000u);
        case ITOF: return (float)i; case UTOF: return (float)p; case UNHALF: return half_to_float(p & 65535); default: return 0;
    }
}
typedef struct { float l[8]; } R;
static bool none(R a) { for (int k = 0; k < 8; k++) if (a.l[k] != 0) return false; return true; }
static int run(R *r, const Ins *c, uint32_t n, const Steps *st) {
    uint32_t pc = 0; int turns = 0;
    while (pc < n) {
        Ins i = c[pc++]; R a = r[i.a], b = i.op == FILL ? a : r[i.b], v = {{0}};
        switch (i.op) {
            case MAD: for (int k = 0; k < 8; k++) { float x = a.l[k] * b.l[k]; __asm__("" : "+m"(x)); v.l[k] = x + r[i.c].l[k]; } break;
            case SEL: for (int k = 0; k < 8; k++) v.l[k] = a.l[k] != 0 ? b.l[k] : r[i.c].l[k]; break;
            case DX: for (int k = 0; k < 8; k++) v.l[k] = a.l[(k & ~1) + 1] - a.l[k & ~1]; break;
            case DY: for (int k = 0; k < 8; k++) v.l[k] = a.l[k | 2] - a.l[k & ~2]; break;
            case REPEAT: if (!none(a)) { if (++turns > 65535) return STUCK; pc = i.dst; } continue;
            case SKIP: if (none(a)) pc = i.dst; continue;
            case STOP: { bool all = true; for (int k = 0; k < 8; k++) all &= a.l[k] != 0; if (all) return GONE; continue; }
            case FILL: for (uint32_t k = 0; k < i.b; k++) r[i.dst + k] = a; continue;
            case LOAD: for (int k = 0; k < 8; k++) { uint32_t x = asu(b.l[k]); if (x > st[i.c].count - 1) x = st[i.c].count - 1; v.l[k] = r[i.a + x * st[i.c].stride].l[k]; } break;
            case STORE: for (int k = 0; k < 8; k++) { uint32_t x = asu(a.l[k]); if (r[st[i.c].mask].l[k] != 0 && x < st[i.c].count) r[i.dst + x * st[i.c].stride].l[k] = b.l[k]; } continue;
            default: for (int k = 0; k < 8; k++) v.l[k] = scalar(i.op, a.l[k], b.l[k]);
        }
        r[i.dst] = v;
    }
    return RAN;
}
static Ins code[4000]; static uint32_t nc; enum { IN0 = 21, NIN = 8, K0 = 30, NK = 20, V0 = 50, NV = 40, B0 = 90, NB = 12, ARR = 102, NARR = 12, KARR = 114, NR = 126 };
static bool exact;
static uint32_t any(void) { uint32_t k = rnd(10); return k < 1 ? rnd(2) : k < 3 ? IN0 + rnd(NIN) : k < 5 ? K0 + rnd(NK) : k < 6 ? B0 + rnd(NB) : V0 + rnd(NV); }
static uint32_t flag(void) { return rnd(12) ? B0 + rnd(NB) : rnd(2); }
static void put(uint32_t op, uint32_t d, uint32_t a, uint32_t b, uint32_t c) { code[nc++] = (Ins){op, d, a, b, c}; }
static void block(int n, int depth) {
    static const uint8_t ops[] = {MOV, ADD, SUB, MUL, DIV, MIN, MAX, ABS, SQRT, FLOOR, CEIL, ROUNDEVEN, TRUNC, IADD, ISUB, IMUL, IDIV, UDIV, IMOD, UMOD, IMIN, IMAX, UMIN, UMAX, IABS, ISIGN, AND, OR, XOR, SHL, SHR, USHR, FTOI, FTOU, ITOF, UTOF, UNHALF, DX, DY};
    static const uint8_t cmp[] = {LT, LE, EQ, NE, ILT, ILE, ULT, ULE, IEQ, INE};
    for (int k = 0; k < n && nc < 3000; k++) {
        uint32_t w = rnd(40), v = V0 + rnd(NV - 1);
        if (w < 18) { uint32_t op = ops[rnd(sizeof ops)], a = any(), b_ = any(); bool ta = a < 2 || (a >= B0 && a < B0 + NB), tb = b_ < 2 || (b_ >= B0 && b_ < B0 + NB); if (op == MUL && ta != tb) { put(UTOF, v, ta ? b_ : a, 0, 0); if (ta) b_ = v; else a = v; } put(op, v, a, b_, 0); }
        else if (w < 23) put(cmp[rnd(sizeof cmp)], rnd(5) ? B0 + rnd(NB) : v, any(), any(), 0);
        else if (w < 26) put((uint8_t[]){MUL, MAX, MIN}[rnd(3)], B0 + rnd(NB), flag(), flag(), 0);
        else if (w < 27) put(SUB, B0 + rnd(NB), 1, flag(), 0);
        else if (w < 28) put(rnd(2) ? EQ : NE, B0 + rnd(NB), flag(), rnd(2) ? 0 : flag(), 0);
        else if (w < 31) put(SEL, v, flag(), any(), any());
        else if (w < 32) put(SEL, B0 + rnd(NB), flag(), flag(), flag());
        else if (w < 34 && exact) put(MAD, v, any(), any(), any());
        else if (w < 35) put(FILL, V0 + rnd(NV - 5), rnd(2), 1 + rnd(4), 0);
        else if (w < 36) put(LOAD, v, rnd(2) ? ARR + rnd(3) : KARR + rnd(3), any(), 0);
        else if (w < 37) put(STORE, ARR + rnd(3), any(), any(), 0);
        else if (w < 39 && depth < 3) { uint32_t at = nc; put(SKIP, 0, flag(), 0, 0); block(1 + (int)rnd(6), depth + 1); code[at].dst = nc; }
        else if (depth < 2) { /* for (i = 0; i < limit; i++), with a counter of its own */
            uint32_t i = V0 + NV - 1; if (depth) continue;
            put(MOV, i, 0, 0, 0); put(MOV, B0, 1, 0, 0); uint32_t top = nc; block(1 + (int)rnd(8), 2); put(ADD, i, i, 1, 0); put(LT, B0, i, K0, 0); put(REPEAT, top, B0, 0, 0);
        } else if (!rnd(6)) { put(MAX, 10, 10, flag(), 0); put(STOP, 0, 10, 0, 0); }
    }
}
static uint32_t inputs[NIN + 1], outputs[NV + NB + NARR + 1]; static R r[NR], before[NR]; static Steps st = {4, 3, 1}; static int no; static vf *frame;
static bool check(int t, bool vertex, bool dump) { /* true when wrong */
        memcpy(r, before, sizeof r);
        static uint32_t seeds[NR]; for (int k = 0; k < NR; k++) seeds[k] = asu(before[k].l[0]);
        Source s = {.seed = seeds, .vertex = vertex, .code = code, .ncode = nc, .nregs = NR, .steps = &st, .nsteps = 1, .inputs = inputs, .ninputs = NIN + 1, .outputs = outputs, .noutputs = (uint32_t)no};
        Stage *g = stage_new(&s); if (!g) { return true; }
        vf *consts = aligned_new(32, 32 * (K_FIXED + g->nconsts)); for (uint32_t k = 0; k < g->nconsts; k++) consts[K_FIXED + k] = g->consts[k].given ? (vf)viset((int)g->consts[k].v) : vset(before[g->consts[k].v].l[0]);
        consts[K_LANES] = (vf)(vi){0, 1, 2, 3, 4, 5, 6, 7}; static const int o[4][4] = {{1, 1, 3, 3}, {0, 0, 2, 2}, {2, 3, 2, 3}, {0, 1, 0, 1}}; for (int q = 0; q < 4; q++) { vi v; for (int l = 0; l < 8; l++) { v[l] = o[q][l & 3]; } consts[K_DX1 + q] = (vf)v; consts[K_DX1B + q] = (vf)(v * 0x04040404 + 0x03020100); }
        for (uint32_t k = 0; k < g->frame; k++) frame[k] = vset(NAN);
        for (int k = 0; k < NR; k++) if (g->home[k] >= 0) { vf v; memcpy(&v, &before[k], 32); frame[g->home[k]] = v; }
        Thread th = {0}; int want = run(r, code, nc, &st), got = g->main(frame, consts, &th); bool bad = want != got;
        for (int k = 0; want == RAN && !bad && k < no; k++) for (int l = 0; l < 8; l++) { float x = r[outputs[k]].l[l], y = frame[g->home[outputs[k]]][l]; if (asu(x) != asu(y) && x != y && !(x != x && y != y)) { if (dump && !bad) printf("case %d (%s, %u instructions) register %u lane %d: %g (%x), not %g (%x)\n", t, vertex ? "vertex" : "fragment", nc, outputs[k], l, y, asu(y), x, asu(x)); bad = true; break; } }
        if (dump && want != got) printf("case %d: returned %d, not %d\n", t, got, want);
        if (bad && dump) for (uint32_t k = 0; k < nc; k++) { static const char *nm[] = {"MOV","ADD","SUB","MUL","DIV","MIN","MAX","ABS","SQRT","SEL","LT","LE","EQ","NE","FLOOR","CEIL","ROUND","ROUNDEVEN","TRUNC","SIN","COS","TAN","ASIN","ACOS","ATAN","ATAN2","SINH","COSH","TANH","ASINH","ACOSH","ATANH","POW","EXP","EXP2","LOG","LOG2","IADD","ISUB","IMUL","IDIV","UDIV","IMOD","UMOD","IMIN","IMAX","UMIN","UMAX","IABS","ISIGN","ILT","ILE","ULT","ULE","IEQ","INE","AND","OR","XOR","SHL","SHR","USHR","FTOI","FTOU","ITOF","UTOF","HALF","UNHALF","MAD","DX","DY","REPEAT","SKIP","STOP","FILL","LOAD","STORE"}; printf("%3u %-6s %3u = %3u %3u %3u\n", k, nm[code[k].op], code[k].dst, code[k].a, code[k].b, code[k].c); }
        stage_free(g); aligned_free(consts); return bad;
}
int main(int argc, char **argv) {
    int cases = argc > 1 ? atoi(argv[1]) : 3000, wrong = 0, ran = 0; frame = aligned_new(32, 32 * 4096);
    int from = argc > 2 ? atoi(argv[2]) : 0; for (int t = from; t < from + cases && wrong < 5; t++) {
        seed = 77777u * (uint32_t)(t + 1); nc = 0; bool vertex = t & 1; exact = vertex;
        for (int k = 0; k < NR; k++) { uint32_t w = rnd(6); float x = k == 0 ? 0 : k == 1 ? 1 : w < 3 ? (float)((int)rnd(2000) - 1000) * .013f : w < 4 ? asf(rnd(20)) : w < 5 ? asf(rnd(0xffffffffu)) : rnd(2) ? 0.f : 1.f; if (k == K0) x = (float)(1 + rnd(5)); if (x != x) x = 2; for (int l = 0; l < 8; l++) r[k].l[l] = x; }
        for (int l = 0; l < 8; l++) r[10].l[l] = 0;
        for (int k = 0; k < NIN; k++) for (int l = 0; l < 8; l++) r[IN0 + k].l[l] = k & 1 ? asf(rnd(9)) : (float)((int)rnd(4000) - 2000) * .01f;
        for (int k = B0; k < B0 + NB; k++) { float x = truth(rnd(2)); for (int l = 0; l < 8; l++) r[k].l[l] = x; }
        memcpy(before, r, sizeof r); block(5 + (int)rnd(60), 0); if (nc == 0) continue; no = 0;
        for (uint32_t k = 0; k < NIN; k++) inputs[k] = IN0 + k; inputs[NIN] = 10;
        for (uint32_t k = V0; k < V0 + NV; k++) if (rnd(2)) outputs[no++] = k; for (uint32_t k = B0; k < B0 + NB; k++) if (rnd(3) == 0) outputs[no++] = k; for (uint32_t k = ARR; k < ARR + NARR; k++) outputs[no++] = k;
        bool bad = check(t, vertex, false); ran++;
        if (bad) for (bool again = true; again;) { again = false; for (uint32_t k = nc; k-- > 0;) { static Ins old[4000]; uint32_t n = nc; memcpy(old, code, sizeof old); memmove(code + k, code + k + 1, (nc - k - 1) * sizeof *code); nc--;
            bool ok = true; for (uint32_t i = 0; i < nc; i++) { if (code[i].op == SKIP || code[i].op == REPEAT) { if (code[i].dst > k) code[i].dst--; if (code[i].op == SKIP ? code[i].dst <= i : code[i].dst > i) ok = false; } }
            if (ok && nc && check(t, vertex, false)) again = true; else { memcpy(code, old, sizeof old); nc = n; } } }
        if (bad) check(t, vertex, true);
        wrong += bad;
    }
    /* Functions against the C library. */
    static const struct { int op; float lo, hi; const char *n; } fs[] = {{SIN, -300, 300, "sin"}, {SIN, -90000, 90000, "sin far"}, {COS, -300, 300, "cos"}, {TAN, -1.5f, 1.5f, "tan"}, {ASIN, -1, 1, "asin"}, {ACOS, -1, 1, "acos"}, {ATAN, -20, 20, "atan"}, {SINH, -9, 9, "sinh"}, {COSH, -9, 9, "cosh"}, {TANH, -5, 5, "tanh"}, {ASINH, -50, 50, "asinh"}, {ACOSH, 1, 50, "acosh"}, {ATANH, -.99f, .99f, "atanh"}, {EXP, -80, 80, "exp"}, {EXP2, -120, 120, "exp2"}, {LOG, 1e-6f, 1000, "log"}, {LOG2, 1e-6f, 1000, "log2"}, {POW, 0, 30, "pow"}, {ATAN2, -9, 9, "atan2"}};
    for (size_t k = 0; k < sizeof fs / sizeof *fs; k++) { double worst = 0, abs_ = 0; float at = 0; vf area[AREA]; for (int n = 0; n < 40000; n++) { for (int l = 0; l < 8; l++) { area[0][l] = fs[k].lo + (fs[k].hi - fs[k].lo) * (float)rnd(1 << 24) / 16777216.f; area[1][l] = (float)rnd(1 << 20) / 65536.f - 8; } math_call((uint32_t)fs[k].op)(area, NULL, NULL); for (int l = 0; l < 8; l++) { double w = scalar((uint32_t)fs[k].op, area[0][l], area[1][l]), e = fabs(area[RESULT][l] - w), u = e / fmax(fabs(w) * 5.96e-8, 1e-12); if (!(e == e)) u = 1e30; if (u > worst) { worst = u; at = area[0][l]; } if (e > abs_) abs_ = e; } } printf("%s %.1f half ulp at %g, abs %.2g; ", fs[k].n, worst, at, abs_); }
    printf("\n%d programs, %d wrong\n", ran, wrong); return wrong != 0;
}
#include "end.h"
