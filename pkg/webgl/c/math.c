/* Flashwright: GLSL's functions for eight lanes, for code of jit.c. Operands are area[0] and area[1], the result goes to area[RESULT].
 * Errors are about the last bit of a float, so that patterns made with sin() look as they do elsewhere. */
#include <math.h>
#include "fwgl.h"

INL vf poly(vf x, const float *c, int n) { vf r = vset(c[0]); for (int i = 1; i < n; i++) r = vfma(r, x, vset(c[i])); return r; }
#define P(x, ...) poly(x, (const float[]){__VA_ARGS__}, sizeof((float[]){__VA_ARGS__}) / 4)

static vf by_lane(vf x, vi which, vf r, float (*f)(float)) { for (int k = 0; k < 8; k++) if (which[k]) r[k] = f(x[k]); return r; }
static vf sine(vf x, int turn) {
    vf n = vnear(x * vset(0.636619772f));
    vf r = vfma(n, vset(-1.57079637f), x); r = vfma(n, vset(4.37113883e-8f), r); r = vfma(n, vset(1.71512451e-15f), r);
    vi q = vtoi(n) + turn;
    vf z = r * r;
    vf s = vfma(P(z, 2.75573137e-6f, -1.98412698e-4f, 8.33333333e-3f, -1.66666667e-1f) * z, r, r);
    vf c = vfma(P(z, 2.48015873e-5f, -1.38888889e-3f, 4.16666667e-2f, -0.5f), z, vset(1));
    vf v = vsel((q & 1) != 0, c, s);
    v = (vf)((vi)v ^ ((q & 2) << 30));
    vi far = ~(vabs(x) < vset(100000.f));
    return __builtin_expect(vbits(far), 0) ? by_lane(x, far, v, turn ? cosf : sinf) : v;
}
static vf exp2_(vf x) {
    vf y = vmin(vmax(x, vset(-150.f)), vset(129.f)), n = vnear(y), f = y - n;
    vf p = P(f, 1.53533619e-4f, 1.33988744e-3f, 9.61843736e-3f, 5.55033253e-2f, 2.40226479e-1f, 6.93147182e-1f, 1.f);
    vi e = vtoi(n), a = e >> 1; /* In two steps, for the smallest and the largest. */
    p = p * (vf)((a + 127) << 23) * (vf)((e - a + 127) << 23);
    return vsel(x == x, p, x);
}
/* The logarithm to base 2 as a sum: `whole` and the returned rest. */
static vf log2_parts(vf x, vf *whole) {
    vi tiny = x < vset(1.17549435e-38f);
    vf y = vsel(tiny, x * vset(8388608.f), x);
    vi i = (vi)y - 0x3f3504f3; /* The mantissa from the square root of a half on. */
    vi e = i >> 23;
    vf m = (vf)(((i & 0x7fffff) + 0x3f3504f3));
    *whole = vtof(e) - (vf)(tiny & (vi)vset(23.f));
    vf t = m - vset(1), z = t * t;
    vf p = P(t, 7.0376836292e-2f, -1.1514610310e-1f, 1.1676998740e-1f, -1.2420140846e-1f, 1.4249322787e-1f, -1.6668057665e-1f, 2.0000714765e-1f, -2.4999993993e-1f, 3.3333331174e-1f);
    vf ln = vfma(p * z, t, vset(-0.5f) * z);
    return vfma(ln, vset(1.44269504f), t * vset(0.44269504f)) + t;
}
static vf log2_edges(vf x, vf r) {
    r = vsel(x == vset(INFINITY), x, r);
    r = vsel(x == vset(0), vset(-INFINITY), r);
    return vsel(x >= vset(0), r, vset(NAN));
}
static vf log2_(vf x) { vf w, r = log2_parts(x, &w); return log2_edges(x, w + r); }
static vf exp_(vf x) {
    vf y = vmin(vmax(x, vset(-104.f)), vset(89.f)), n = vnear(y * vset(1.44269504f));
    vf f = vfma(n, vset(-0.693359375f), y); f = vfma(n, vset(2.12194440e-4f), f);
    vf p = P(f, 1.98756912e-4f, 1.39304355e-3f, 8.33336077e-3f, 4.16657962e-2f, 1.66666657e-1f, 0.5f, 1.f, 1.f);
    vi e = vtoi(n), a = e >> 1;
    p = p * (vf)((a + 127) << 23) * (vf)((e - a + 127) << 23);
    return vsel(x == x, p, x);
}
static vf log_(vf x) { return log2_(x) * vset(0.693147181f); }
static vf pow_(vf x, vf y) {
    vf w, r = log2_parts(vabs(x), &w), l = w + r;
    vf a = l * y, low = vfma(l, y, -a) + (r - (l - w)) * y; /* What rounding left out. */
    vf v = exp2_(a); v = vfma(v * low, vset(0.693147181f), v);
    if (!vbits(~((x >= vset(1.17549435e-38f)) & (x < vset(INFINITY)) & (vabs(a) < vset(120.f))))) return v; /* Most calls. `y` of 0 gives 1 as well. */
    vf edge = exp2_(log2_edges(vabs(x), l) * y);
    vi odd_one = ~((vabs(x) >= vset(1.17549435e-38f)) & (vabs(x) < vset(INFINITY)) & (vabs(a) < vset(120.f)));
    v = vsel(odd_one, edge, v);
    vi whole = vfloor(y) == y, odd = whole & (vtrunc(y * vset(0.5f)) * vset(2) != y);
    vi neg = x < vset(0);
    v = (vf)((vi)v ^ (neg & odd & INT32_MIN));
    v = vsel(neg & ~whole, vset(NAN), v);
    return vsel(y == vset(0), vset(1), v);
}
static vf atan01(vf x) { /* Up to 1. */
    vf z = x * x;
    return vfma(P(z, 2.78569828e-3f, -1.58660226e-2f, 4.24722321e-2f, -7.49753043e-2f, 1.06448799e-1f, -1.42070308e-1f, 1.99934542e-1f, -3.33331466e-1f) * z, x, x);
}
static vf atan2_(vf y, vf x) {
    vf ax = vabs(x), ay = vabs(y), lo = vmin(ax, ay), hi = vmax(ax, ay);
    vf r = atan01(vsel(hi == vset(0), vset(0), vsel(lo == hi, vset(1), lo / hi)));
    r = vsel(ay > ax, vset(1.57079633f) - r, r);
    r = vsel((vi)x < 0, vset(3.14159265f) - r, r);
    r = (vf)((vi)r | ((vi)y & INT32_MIN));
    return vsel((x == x) & (y == y), r, x + y);
}
static vf atan_(vf x) {
    vf a = vabs(x), r = atan01(vsel(a > vset(1), vset(1) / a, a));
    r = vsel(a > vset(1), vset(1.57079633f) - r, r);
    return (vf)((vi)r | ((vi)x & INT32_MIN));
}
static vf asin_part(vf z, vf s) { return vfma(P(z, 4.2163199048e-2f, 2.4181311049e-2f, 4.5470025998e-2f, 7.4953002686e-2f, 1.6666752422e-1f) * z, s, s); }
static vf asin_(vf x) {
    vf a = vabs(x); vi big = a > vset(0.5f);
    vf z = vsel(big, vset(0.5f) * (vset(1) - a), a * a), s = vsel(big, vsqrt(z), a), r = asin_part(z, s);
    r = vsel(big, vset(1.57079633f) - r - r, r);
    return (vf)((vi)r ^ ((vi)x & INT32_MIN));
}
static vf acos_(vf x) {
    vf a = vabs(x); vi big = a > vset(0.5f);
    vf z = vsel(big, vset(0.5f) * (vset(1) - a), a * a), s = vsel(big, vsqrt(z), a), r = asin_part(z, s);
    vf two = r + r;
    return vsel(big, vsel(x < vset(0), vset(3.14159265f) - two, two), vset(1.57079633f) - (vf)((vi)r ^ ((vi)x & INT32_MIN)));
}
static vf sinh_(vf x) { vf z = x * x, e = exp_(x); return vsel(vabs(x) < vset(1), vfma(P(z, 2.03721912e-4f, 8.33028376e-3f, 1.66667160e-1f) * z, x, x), (e - vset(1) / e) * vset(0.5f)); }
static vf cosh_(vf x) { vf e = exp_(vabs(x)); return (e + vset(1) / e) * vset(0.5f); }
static vf tanh_(vf x) {
    vf z = x * x, e = exp_(vabs(x) * vset(2)), r = vset(1) - vset(2) / (e + vset(1));
    r = (vf)((vi)r | ((vi)x & INT32_MIN));
    return vsel(vabs(x) < vset(0.625f), vfma(P(z, -5.70498872745e-3f, 2.06390887954e-2f, -5.37397155531e-2f, 1.33314422036e-1f, -3.33332819422e-1f) * z, x, x), r);
}
static vf asinh_(vf x) { vf a = vabs(x); return (vf)((vi)log_(a + vsqrt(a * a + vset(1))) | ((vi)x & INT32_MIN)); }

float half_to_float(uint32_t h) {
    uint32_t e = (h >> 10) & 31, m = h & 1023; float v;
    if (e == 31) { uint32_t b = 0x7f800000 | m << 13; memcpy(&v, &b, 4); } else if (!e) v = (float)m * 5.9604644775390625e-8f;
    else { uint32_t b = (e + 112) << 23 | m << 13; memcpy(&v, &b, 4); }
    return h & 0x8000 ? -v : v;
}
static uint32_t float_to_half(float f) {
#if defined(__x86_64__)
    return (uint32_t)_mm_cvtsi128_si32(_mm_cvtps_ph(_mm_set_ss(f), 0));
#else
    __fp16 h = (__fp16)f; uint16_t b; memcpy(&b, &h, 2); return b;
#endif
}

#define A area[0]
#define B area[1]
#define FN(name, e) static void SHADER_CALL name(vf *area, const void *none, Thread *t) { (void)none; (void)t; area[RESULT] = e; }
#define LANES(name, e) static void SHADER_CALL name(vf *area, const void *none, Thread *t) { (void)none; (void)t; vu p = (vu)A, q = (vu)B, r; vi i = (vi)p, j = (vi)q; (void)i; (void)j; (void)q; for (int k = 0; k < 8; k++) r[k] = (uint32_t)(e); area[RESULT] = (vf)r; }
FN(f_sin, sine(A, 0)) FN(f_cos, sine(A, 1)) FN(f_tan, sine(A, 0) / sine(A, 1)) FN(f_asin, asin_(A)) FN(f_acos, acos_(A)) FN(f_atan, atan_(A)) FN(f_atan2, atan2_(A, B))
FN(f_sinh, sinh_(A)) FN(f_cosh, cosh_(A)) FN(f_tanh, tanh_(A)) FN(f_asinh, asinh_(A)) FN(f_acosh, log_(A + vsqrt(A * A - vset(1)))) FN(f_atanh, log_((vset(1) + A) / (vset(1) - A)) * vset(0.5f))
FN(f_pow, pow_(A, B)) FN(f_exp, exp_(A)) FN(f_exp2, exp2_(A)) FN(f_log, log_(A)) FN(f_log2, log2_(A))
LANES(f_idiv, j[k] == 0 ? 0xffffffffu : j[k] == -1 ? 0u - p[k] : (uint32_t)(i[k] / j[k])) LANES(f_udiv, q[k] ? p[k] / q[k] : 0xffffffffu)
LANES(f_imod, j[k] == 0 || j[k] == -1 ? 0 : i[k] % j[k]) LANES(f_umod, q[k] ? p[k] % q[k] : 0)
LANES(f_ftou, A[k] >= 0 && A[k] < 4294967296.f ? (uint32_t)A[k] : A[k] < 0 && A[k] >= -2147483648.f ? (uint32_t)(int32_t)A[k] : 0x80000000u)
LANES(f_half, float_to_half(A[k]) | float_to_half(B[k]) << 16)
static void SHADER_CALL f_unhalf(vf *area, const void *none, Thread *t) { (void)none; (void)t; vu p = (vu)A; vf r; for (int k = 0; k < 8; k++) r[k] = half_to_float(p[k] & 65535); area[RESULT] = r; }

Called math_call(uint32_t op) {
    switch (op) {
        case SIN: return f_sin; case COS: return f_cos; case TAN: return f_tan; case ASIN: return f_asin; case ACOS: return f_acos;
        case ATAN: return f_atan; case ATAN2: return f_atan2; case SINH: return f_sinh; case COSH: return f_cosh; case TANH: return f_tanh;
        case ASINH: return f_asinh; case ACOSH: return f_acosh; case ATANH: return f_atanh; case POW: return f_pow; case EXP: return f_exp;
        case EXP2: return f_exp2; case LOG: return f_log; case LOG2: return f_log2; case IDIV: return f_idiv; case UDIV: return f_udiv;
        case IMOD: return f_imod; case UMOD: return f_umod; case FTOU: return f_ftou; case HALF: return f_half; case UNHALF: return f_unhalf;
        default: return NULL;
    }
}
#include "end.h"
