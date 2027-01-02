/* loops SEEDS FIRST: random programs, compiled and interpreted. Both have to leave the same frame, memory and exit. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "loops.h"
static uint64_t seed; static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)((seed * 0x2545f4914f6cdd1dull) >> 32) % n; }
static double d_(uint64_t x) { double d; memcpy(&d, &x, 8); return d; }
static uint64_t u_(double d) { uint64_t x; memcpy(&x, &d, 8); return x; }
enum { INTS = 24, DBLS = 20, BOXES = 4, CONSTS = 8, ARRAYS = 9, INT_C = INTS, DBL = INTS + CONSTS, DBL_C = DBL + DBLS, BOX_ = DBL_C + CONSTS, ARR = BOX_ + BOXES, SLOTS = ARR + ARRAYS * 2, ELEMENTS = 16, BYTES = ELEMENTS * 8 };
static const uint8_t kinds[ARRAYS + 1] = {INT8, UINT8, CLAMPED, INT16, UINT16, INT32, FLOAT32, FLOAT64, BOXED};
static bool rel_i(int k, int32_t a, int32_t b) { return k == LT ? a < b : k == LE ? a <= b : k == GT ? a > b : k == GE ? a >= b : k == EQ ? a == b : a != b; }
static bool rel_d(int k, double a, double b) { return k == LT ? a < b : k == LE ? a <= b : k == GT ? a > b : k == GE ? a >= b : k == EQ ? a == b : k == NE ? a != b : a < b || a > b; }
static int32_t to_int(double x) { if (!isfinite(x)) return 0; double m = fmod(trunc(x), 4294967296.0); if (m < 0) m += 4294967296.0; return (int32_t)(uint32_t)m; }
static uint64_t boxed(double x) { if (x != x) return 0x7ff8000000000000ull; if (x >= -2147483648.0 && x <= 2147483647.0 && u_((double)(int32_t)x) == u_(x)) return 0xfff9000000000000ull | (uint32_t)(int32_t)x; return u_(x); }
static uint32_t interpret(const Ins *p, uint64_t *f) {
    uint32_t turns = (uint32_t)f[SLOTS];
#define I(s) ((int32_t)(uint32_t)f[s])
#define D(s) d_(f[s])
#define SI(v) (f[i.d] = (uint32_t)(v))
#define SD(v) (f[i.d] = u_(v))
#define NARROW(v) { int64_t r_ = (v); if (r_ != (int32_t)r_) return i.x; SI((int32_t)r_); }
    for (int k = 0;; k++) {
        Ins i = p[k];
        switch (i.op) {
            case MOV_I: case MOV_D: f[i.d] = f[i.a]; break;
            case I2D: SD((double)I(i.a)); break; case U2D: SD((double)(uint32_t)f[i.a]); break; case D2I: SI(to_int(D(i.a))); break;
            case D2I_X: { double a = D(i.a); if (!(a >= -2147483648.0 && a <= 2147483647.0 && a == trunc(a))) return i.x; SI((int32_t)a); break; }
            case BOX_I: f[i.d] = 0xfff9000000000000ull | (uint32_t)f[i.a]; break; case BOX_B: f[i.d] = 0xfffa000000000002ull | (uint32_t)f[i.a]; break; case BOX_D: f[i.d] = boxed(D(i.a)); break;
            case UNBOX_I: if (f[i.a] >> 48 != 0xfff9) return i.x; SI(f[i.a]); break;
            case UNBOX_D: if (f[i.a] >> 48 > 0xfff9) return i.x; if (f[i.a] >> 48 == 0xfff9) SD((double)I(i.a)); else f[i.d] = f[i.a]; break;
            case ADD_I: NARROW((int64_t)I(i.a) + I(i.b)) break; case SUB_I: NARROW((int64_t)I(i.a) - I(i.b)) break;
            case MUL_I: { int64_t n = (int64_t)I(i.a) * I(i.b); if (!n && (I(i.a) | I(i.b)) < 0) return i.x; NARROW(n) break; }
            case MOD_I: { int32_t a = I(i.a), b = I(i.b); if (b == 0 || b == -1) return i.x; int32_t r = a % b; if (!r && a < 0) return i.x; SI(r); break; }
            case NEG_I: if (!(f[i.a] & 0x7fffffff)) return i.x; SI(-I(i.a)); break; case NONNEG: if (I(i.a) < 0) return i.x; break;
            case AND_I: SI(f[i.a] & f[i.b]); break; case OR_I: SI(f[i.a] | f[i.b]); break; case XOR_I: SI(f[i.a] ^ f[i.b]); break;
            case SHL_I: SI((uint32_t)f[i.a] << (f[i.b] & 31)); break; case SAR_I: SI(I(i.a) >> (f[i.b] & 31)); break; case SHR_I: SI((uint32_t)f[i.a] >> (f[i.b] & 31)); break;
            case IMUL_I: SI((uint32_t)f[i.a] * (uint32_t)f[i.b]); break; case NOT_I: SI(~(uint32_t)f[i.a]); break;
            case ADD_D: SD(D(i.a) + D(i.b)); break; case SUB_D: SD(D(i.a) - D(i.b)); break; case MUL_D: SD(D(i.a) * D(i.b)); break; case DIV_D: SD(D(i.a) / D(i.b)); break;
            case MIN_D: case MAX_D: case MOD_D: SD(fwlp_help(i.op, D(i.a), D(i.b))); break; case ROUND_D: SD(fwlp_help(i.op, D(i.a), 0)); break;
            case NEG_D: SD(-D(i.a)); break; case ABS_D: SD(fabs(D(i.a))); break; case SQRT_D: SD(sqrt(D(i.a))); break;
            case FLOOR_D: SD(floor(D(i.a))); break; case CEIL_D: SD(ceil(D(i.a))); break; case TRUNC_D: SD(trunc(D(i.a))); break;
            case JMP: k = (int)i.x - 1; break;
            case J_I: if (rel_i(i.kind & 7, I(i.a), I(i.b)) != !!(i.kind & 8)) k = (int)i.x - 1; break;
            case J_D: if (rel_d(i.kind & 7, D(i.a), D(i.b)) != !!(i.kind & 8)) k = (int)i.x - 1; break;
            case SET_I: SI(rel_i(i.kind, I(i.a), I(i.b))); break; case SET_D: SI(rel_d(i.kind, D(i.a), D(i.b))); break;
            case LOAD: case STORE: {
                uint32_t x = (uint32_t)f[i.b]; if (x >= (uint32_t)f[i.a + 1]) return i.x;
                uint8_t *m = (uint8_t *)(uintptr_t)f[i.a];
#define EL(T) (((T *)(void *)m)[x])
                if (i.op == LOAD) switch (i.kind) {
                    case INT8: SI(EL(int8_t)); break; case UINT8: case CLAMPED: SI(EL(uint8_t)); break; case INT16: SI(EL(int16_t)); break; case UINT16: SI(EL(uint16_t)); break; case INT32: SI(EL(int32_t)); break;
                    case FLOAT32: SD(EL(float)); break; default: f[i.d] = EL(uint64_t);
                } else switch (i.kind) {
                    case INT8: case UINT8: EL(uint8_t) = (uint8_t)f[i.d]; break; case CLAMPED: EL(uint8_t) = (uint8_t)(I(i.d) < 0 ? 0 : I(i.d) > 255 ? 255 : I(i.d)); break;
                    case CLAMPED_D: { double v = D(i.d); EL(uint8_t) = (uint8_t)(!(v > 0) ? 0 : v > 255 ? 255 : nearbyint(v)); break; }
                    case INT16: case UINT16: EL(uint16_t) = (uint16_t)f[i.d]; break; case INT32: EL(uint32_t) = (uint32_t)f[i.d]; break; case FLOAT32: EL(float) = (float)D(i.d); break;
                    case BOXED: if (EL(uint64_t) == 0xfffa000000000004ull) return i.x; /* fall through */ default: EL(uint64_t) = f[i.d];
                }
                break;
            }
            case TURN: if (!--turns) { f[SLOTS] = 0; return (uint32_t)i.a; } k = (int)i.x - 1; break;
            case EXIT: f[SLOTS] = turns; return i.x;
        }
    }
}
static uint32_t some_int(void) { static const uint32_t v[] = {0, 1, 2, 3, 7, 8, 31, 127, 128, 255, 256, 65535, 0x7fffffff, 0x80000000, 0xffffffff, 0xfffffffe, 0xffffff80, 1000}; return rnd(4) ? v[rnd(18)] : rnd(~0u); }
static double some_double(void) { static const double v[] = {0, -0., 1, -1, .5, -.5, 1.5, 2.5, 254.5, 255, 256, 1e-300, 3e9, -3e9, 1e18, 1e19, 1e300, INFINITY, -INFINITY, NAN, .49999999999999994, 4503599627370497.5, 2147483648., -2147483648.}; return rnd(3) ? v[rnd(24)] : ((double)rnd(~0u) - 2e9) / (double)(1 + rnd(1000)); }
static Ins pick(int at, int n) { /* Something that falls through or jumps forwards. */
    int i = (int)rnd(INTS), d = DBL + (int)rnd(DBLS), box = BOX_ + (int)rnd(BOXES), a = (int)rnd(INTS + CONSTS), b = (int)rnd(INTS + CONSTS), x = DBL + (int)rnd(DBLS + CONSTS), y = DBL + (int)rnd(DBLS + CONSTS);
    uint32_t e = (uint32_t)at + 1, to = (uint32_t)at + 1 + rnd((uint32_t)(n - at < 6 ? n - at : 6));
#define R(...) return (Ins){__VA_ARGS__}
    switch (rnd(24)) {
        case 0: if (rnd(2)) R(MOV_I, 0, i, a, 0, 0); R(MOV_D, 0, d, x, 0, 0);
        case 1: R(rnd(2) ? I2D : U2D, 0, d, a, 0, 0);
        case 2: R(D2I, 0, i, x, 0, 0);
        case 3: if (rnd(4)) R(BOX_D, 0, box, x, 0, 0); R(D2I_X, 0, i, x, 0, e);
        case 4: R(BOX_I, 0, box, a, 0, 0);
        case 5: if (rnd(2)) R(UNBOX_D, 0, d, box, 0, e); R(UNBOX_I, 0, i, box, 0, e);
        case 6: case 7: R((uint8_t)(ADD_I + rnd(2)), 0, i, a, b, e);
        case 8: R((uint8_t)(MUL_I + rnd(3)), 0, i, a, b, e);
        case 9: if (rnd(3)) R(NOT_I, 0, i, a, 0, 0); R(NONNEG, 0, 0, a, 0, e);
        case 10: case 11: case 12: R((uint8_t)(AND_I + rnd(7)), 0, i, a, b, 0);
        case 13: case 14: case 15: R((uint8_t)(ADD_D + rnd(4)), 0, d, x, y, 0);
        case 16: R((uint8_t)(MIN_D + rnd(3)), 0, d, x, y, 0);
        case 17: R((uint8_t)(NEG_D + rnd(7)), 0, d, x, 0, 0);
        case 18: if (rnd(2)) R(J_I, (uint8_t)(rnd(6) | rnd(2) << 3), 0, a, b, to); R(J_D, (uint8_t)(rnd(7) | rnd(2) << 3), 0, x, y, to);
        case 19: if (rnd(2)) R(SET_I, (uint8_t)rnd(6), i, a, b, 0); R(SET_D, (uint8_t)rnd(7), i, x, y, 0);
        default: {
            uint32_t k = rnd(ARRAYS); int m = ARR + (int)k * 2, v = kinds[k] == BOXED ? box : kinds[k] >= FLOAT32 ? d : i, in = rnd(3) ? 0 : a;
            if (rnd(2)) R(LOAD, kinds[k], v, m, in, e);
            if (kinds[k] == CLAMPED && rnd(2)) R(STORE, CLAMPED_D, x, m, in, e);
            R(STORE, kinds[k], kinds[k] == BOXED ? box : kinds[k] >= FLOAT32 ? x : a, m, in, e);
        }
    }
}
int main(int argc, char **argv) {
    int seeds = argc > 1 ? atoi(argv[1]) : 2000, first = argc > 2 ? atoi(argv[2]) : 0, bad = 0, done = 0; uint64_t job[JOB_WORDS] = {0}, one[2 + 5] = {0};
    /* A loop that only leaves, to know whether this processor has any. */
    { uint32_t leaves[] = {0, 1, EXIT, 0, 0, 0, 0}; job[JOB_PROGRAM] = (uint64_t)(uintptr_t)leaves; job[JOB_PROGRAM_N] = 7; job[JOB_FRAME] = (uint64_t)(uintptr_t)one; job[JOB_FRAME_N] = 1; fwlp_job(job); if (!job[JOB_SESSION]) { puts("not for this processor"); return 0; } }
    for (int r = first; r < first + seeds && bad < 5; r++) {
        seed = 0x9e3779b97f4a7c15ull * (uint64_t)(r + 1); for (int k = 0; k < 8; k++) rnd(2);
        int n = 4 + (int)rnd(60); Ins p[80]; int loop = (int)rnd((uint32_t)n / 2), inner = -1;
        for (int k = 0; k < n; k++) p[k] = pick(k, n);
        for (int k = 0; k < 3; k++) { int at = (int)rnd((uint32_t)n); p[at] = (Ins){AND_I, 0, 0, (int)rnd(INTS), INT_C, 0}; } /* An index that is mostly inside. */
        if (rnd(2) && n - loop > 8) { inner = loop + 3 + (int)rnd((uint32_t)(n - loop - 6)); p[inner] = (Ins){TURN, 0, 0, 90, 0, (uint32_t)(inner - (int)rnd(3))}; }
        p[n] = (Ins){TURN, 0, 0, 91, 0, (uint32_t)loop};
        uint64_t frame[2][SLOTS + 1] = {{0}}; _Alignas(8) static uint8_t mem[2][ARRAYS][BYTES];
        uint32_t words[2 + SLOTS * 3 + 80 * 5], *w = words; *w++ = SLOTS; *w++ = (uint32_t)n + 1;
        for (int k = 0; k < SLOTS; k++) {
            bool real = k >= DBL && k < BOX_, fixed = (k >= INT_C && k < DBL) || (k >= DBL_C && k < BOX_);
            uint64_t v = real ? u_(some_double()) : k == INT_C ? ELEMENTS - 1 : k < DBL ? some_int() : k < ARR ? boxed(some_double()) : ELEMENTS;
            frame[0][k] = frame[1][k] = v; *w++ = (uint32_t)(real | fixed << 1); *w++ = (uint32_t)v; *w++ = (uint32_t)(v >> 32);
        }
        for (int k = 0; k < ARRAYS; k++) for (int e = 0; e < ELEMENTS; e++) { uint64_t v = kinds[k] == BOXED ? rnd(20) ? boxed(some_double()) : 0xfffa000000000004ull : kinds[k] == FLOAT64 ? u_(some_double()) : (uint64_t)rnd(~0u) << 32 | rnd(~0u); for (int c = 0; c < 2; c++) memcpy(mem[c][k] + e * 8, &v, 8); }
        for (int c = 0; c < 2; c++) for (int k = 0; k < ARRAYS; k++) frame[c][ARR + k * 2] = (uint64_t)(uintptr_t)mem[c][k];
        frame[0][SLOTS] = frame[1][SLOTS] = 1 + rnd(50);
        for (int k = 0; k <= n; k++) { *w++ = p[k].op | (uint32_t)p[k].kind << 8; *w++ = (uint32_t)p[k].d; *w++ = (uint32_t)p[k].a; *w++ = (uint32_t)p[k].b; *w++ = p[k].x; }
        job[JOB_PROGRAM] = (uint64_t)(uintptr_t)words; job[JOB_PROGRAM_N] = (uint64_t)(w - words); job[JOB_FRAME] = (uint64_t)(uintptr_t)frame[1]; job[JOB_FRAME_N] = SLOTS + 1;
        uint32_t got = (uint32_t)fwlp_job(job); if (!job[JOB_CODE]) { printf("%d: refused\n", r); bad++; continue; }
        uint32_t want = interpret(p, frame[0]); done++;
        for (int k = 0; k < ARRAYS; k++) frame[1][ARR + k * 2] = frame[0][ARR + k * 2];
        int wrong = got != want ? -2 : 0; for (int k = 0; k < SLOTS && !wrong; k++) if (frame[0][k] != frame[1][k] && !(k >= DBL && k < BOX_ && d_(frame[0][k]) != d_(frame[0][k]) && d_(frame[1][k]) != d_(frame[1][k]))) wrong = k + 1;
        if (!wrong && memcmp(mem[0], mem[1], sizeof mem[0])) { /* NaNs may differ in their sign. */
            for (int k = 0; k < ARRAYS && !wrong; k++) for (int e = 0; e < BYTES && !wrong; e++) if (mem[0][k][e] != mem[1][k][e]) { double a, b; float g, h; memcpy(&a, mem[0][k] + e / 8 * 8, 8); memcpy(&b, mem[1][k] + e / 8 * 8, 8); memcpy(&g, mem[0][k] + e / 4 * 4, 4); memcpy(&h, mem[1][k] + e / 4 * 4, 4); if (kinds[k] == FLOAT64 ? a == a || b == b : kinds[k] == FLOAT32 ? g == g || h == h : true) wrong = 1000 + k; }
        }
        if (wrong) {
            bad++; printf("%d: exit %u instead of %u, slot %d", r, got, want, wrong - 1); if (wrong > 0 && wrong < 1000) printf(" %llx instead of %llx", (unsigned long long)frame[1][wrong - 1], (unsigned long long)frame[0][wrong - 1]); puts("");
            for (int k = 0; k <= n; k++) printf("  %d: op %d kind %d d %d a %d b %d x %u\n", k, p[k].op, p[k].kind, p[k].d, p[k].a, p[k].b, p[k].x);
        }
    }
    job[JOB_FRAME_N] = 0; fwlp_job(job); printf("%d programs, %d wrong\n", done, bad); return bad != 0;
}
