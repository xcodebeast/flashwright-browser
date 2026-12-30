/* Flashwright: eight lanes of floats or integers, two quads of 2x2 pixels. AVX2 on x86-64, pairs of NEON registers on Arm. */
#pragma once
#include <stdint.h>
#include <string.h>
#if defined(__x86_64__)
#ifdef __clang__
#pragma clang attribute push(__attribute__((target("avx2,fma,f16c"))), apply_to = function)
#else
#pragma GCC target("avx2,fma,f16c")
#endif
#include <immintrin.h>
#elif defined(__aarch64__)
#include <arm_neon.h>
#else
#error "no vectors for this processor"
#endif

typedef float vf __attribute__((vector_size(32)));
typedef int32_t vi __attribute__((vector_size(32)));
typedef uint32_t vu __attribute__((vector_size(32)));
typedef float vf4 __attribute__((vector_size(16)));
typedef int32_t vi4 __attribute__((vector_size(16)));
#define INL static inline __attribute__((always_inline))
#ifndef __clang__
#pragma GCC diagnostic ignored "-Wpsabi"
#endif

INL vf vset(float x) { return (vf){x, x, x, x, x, x, x, x}; }
INL vi viset(int32_t x) { return (vi){x, x, x, x, x, x, x, x}; }
INL vf vload(const void *p) { vf v; memcpy(&v, p, 32); return v; }
INL void vstore(void *p, vf v) { memcpy(p, &v, 32); }

#if defined(__x86_64__)
INL vf vmin(vf a, vf b) { return (vf)_mm256_min_ps((__m256)a, (__m256)b); }
INL vf vmax(vf a, vf b) { return (vf)_mm256_max_ps((__m256)a, (__m256)b); }
INL vf vsqrt(vf a) { return (vf)_mm256_sqrt_ps((__m256)a); }
INL vf vfloor(vf a) { return (vf)_mm256_floor_ps((__m256)a); }
INL vf vceil(vf a) { return (vf)_mm256_ceil_ps((__m256)a); }
INL vf vtrunc(vf a) { return (vf)_mm256_round_ps((__m256)a, 3 | 8); }
INL vf vnear(vf a) { return (vf)_mm256_round_ps((__m256)a, 0 | 8); }
/* 0x80000000 where the value doesn't fit, as the instruction gives. */
INL vi vtoi(vf a) { return (vi)_mm256_cvttps_epi32((__m256)a); }
INL vf vtof(vi a) { return (vf)_mm256_cvtepi32_ps((__m256i)a); }
INL vf vfma(vf a, vf b, vf c) { return (vf)_mm256_fmadd_ps((__m256)a, (__m256)b, (__m256)c); }
INL vf vsel(vi m, vf a, vf b) { return (vf)_mm256_blendv_ps((__m256)b, (__m256)a, (__m256)m); }
INL int vbits(vi m) { return _mm256_movemask_ps((__m256)m); }
INL vi vimin(vi a, vi b) { return (vi)_mm256_min_epi32((__m256i)a, (__m256i)b); }
INL vi vimax(vi a, vi b) { return (vi)_mm256_max_epi32((__m256i)a, (__m256i)b); }
INL vf vhalf(vf a) { return (vf)_mm256_cvtph_ps(_mm256_cvtps_ph((__m256)a, 0)); }
INL vf4 vfma4(vf4 a, vf4 b, vf4 c) { return (vf4)_mm_fmadd_ps((__m128)a, (__m128)b, (__m128)c); }
INL int vbits4(vi4 m) { return _mm_movemask_ps((__m128)m); }
#else
typedef union { vf v; float32x4_t f[2]; int32x4_t i[2]; } vpair;
#define VP(x) ((vpair){.v = (vf)(x)})
#define EACH(name, op) INL vf name(vf a) { vpair p = VP(a); p.f[0] = op(p.f[0]); p.f[1] = op(p.f[1]); return p.v; }
EACH(vsqrt, vsqrtq_f32) EACH(vfloor, vrndmq_f32) EACH(vceil, vrndpq_f32) EACH(vtrunc, vrndq_f32) EACH(vnear, vrndnq_f32)
#undef EACH
/* The second operand where one is not a number, as on x86. */
INL vf vsel(vi m, vf a, vf b) { return (vf)((m & (vi)a) | (~m & (vi)b)); }
INL vf vmin(vf a, vf b) { return vsel(a < b, a, b); }
INL vf vmax(vf a, vf b) { return vsel(a > b, a, b); }
INL vi vtoi(vf a) {
    vpair p = VP(a), r; vi in = (a >= vset(-2147483648.f)) & (a < vset(2147483648.f));
    r.i[0] = vcvtq_s32_f32(p.f[0]); r.i[1] = vcvtq_s32_f32(p.f[1]);
    return (in & (vi)r.v) | (~in & viset(INT32_MIN));
}
INL vf vtof(vi a) { vpair p = VP(a); p.f[0] = vcvtq_f32_s32(p.i[0]); p.f[1] = vcvtq_f32_s32(p.i[1]); return p.v; }
INL vf vfma(vf a, vf b, vf c) { vpair x = VP(a), y = VP(b), z = VP(c); z.f[0] = vfmaq_f32(z.f[0], x.f[0], y.f[0]); z.f[1] = vfmaq_f32(z.f[1], x.f[1], y.f[1]); return z.v; }
INL int vbits4q(int32x4_t m) { static const int32_t w[4] = {1, 2, 4, 8}; return (int)vaddvq_u32(vandq_u32(vcltzq_s32(m), vreinterpretq_u32_s32(vld1q_s32(w)))); }
INL int vbits(vi m) { vpair p = VP(m); return vbits4q(p.i[0]) | vbits4q(p.i[1]) << 4; }
INL vi vimin(vi a, vi b) { vi m = a < b; return (m & a) | (~m & b); }
INL vi vimax(vi a, vi b) { vi m = a > b; return (m & a) | (~m & b); }
INL vf vhalf(vf a) { vpair p = VP(a); p.f[0] = vcvt_f32_f16(vcvt_f16_f32(p.f[0])); p.f[1] = vcvt_f32_f16(vcvt_f16_f32(p.f[1])); return p.v; }
INL vf4 vfma4(vf4 a, vf4 b, vf4 c) { return (vf4)vfmaq_f32((float32x4_t)c, (float32x4_t)a, (float32x4_t)b); }
INL int vbits4(vi4 m) { return vbits4q((int32x4_t)m); }
#endif
/* Not a number becomes 0. */
INL vf vclamp01(vf x) { return vmin(vmax(x, vset(0)), vset(1)); }
INL vf vabs(vf a) { return (vf)((vi)a & viset(0x7fffffff)); }
/* A mask from eight bits. */
INL vi vmask(int bits) { vi one = {1, 2, 4, 8, 16, 32, 64, 128}; return (viset(bits) & one) == one; }
/* Four 32-bit values from anywhere, for each lane. */
INL vi vgather(const uint8_t *base, vi at) {
#if defined(__x86_64__)
    return (vi)_mm256_i32gather_epi32((const int *)base, (__m256i)at, 4);
#else
    vi r; const int32_t *p = (const int32_t *)base; for (int k = 0; k < 8; k++) r[k] = p[at[k]]; return r;
#endif
}
