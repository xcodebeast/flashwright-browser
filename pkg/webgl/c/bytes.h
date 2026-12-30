/* Flashwright: the short way to read plain textures of bytes and shadow maps, which most are: two dimensions, all lanes from the same level. Texels stay 16-bit numbers, a byte times 128, until they are filtered. Lanes are 0 1 | 2 3 in the first half, 4 5 | 6 7 in the second. */
#pragma once
#if defined(__x86_64__)
typedef struct { __m256i a, b; } Bytes16;
INL __m256i mixed(__m256i a, __m256i b, __m256i f) { return _mm256_add_epi16(a, _mm256_mulhrs_epi16(_mm256_sub_epi16(b, a), f)); }
/* From 0 to 1, as 15 bits. */
INL __m256i weight(vf f) { return (__m256i)vimin(vtoi(f * vset(32768)), viset(32767)); }
/* sRGB bytes as light: two pieces, off by less than a tenth of a byte's step. Alpha stays. */
INL __m256i light(__m256i x) {
#define K(v) _mm256_set1_epi16(v)
#define STEP(r, c) _mm256_add_epi16(_mm256_mulhrs_epi16(r, x), K(c))
    __m256i dark = _mm256_mulhrs_epi16(x, K(2536)), r = STEP(STEP(STEP(STEP(K(-3636), 16927), 18696), 886), 36);
    return _mm256_blend_epi16(_mm256_blendv_epi8(dark, r, _mm256_cmpgt_epi16(x, K(10 * 128))), x, 0x88);
#undef STEP
#undef K
}
#define EVERY(a, b, c, d) _mm256_setr_epi8(a, a + 1, a, a + 1, b, b + 1, b, b + 1, c, c + 1, c, c + 1, d, d + 1, d, d + 1, a, a + 1, a, a + 1, b, b + 1, b, b + 1, c, c + 1, c, c + 1, d, d + 1, d, d + 1)
INL __m256i half_taps(__m256i a, __m256i b, __m256i fx, __m256i fy, bool srgb) { /* Rows `a` and `b`, two texels side by side for each of four lanes. */
    __m256i z = _mm256_setzero_si256();
#define WIDE(k, v) _mm256_srli_epi16(_mm256_unpack##k##_epi8(z, v), 1)
    __m256i a0 = WIDE(lo, a), a1 = WIDE(hi, a), b0 = WIDE(lo, b), b1 = WIDE(hi, b); if (srgb) { a0 = light(a0); a1 = light(a1); b0 = light(b0); b1 = light(b1); }
    __m256i lo = mixed(a0, b0, _mm256_shuffle_epi8(fy, EVERY(0, 0, 0, 0))), hi = mixed(a1, b1, _mm256_shuffle_epi8(fy, EVERY(4, 4, 4, 4)));
#undef WIDE
    return mixed(_mm256_unpacklo_epi64(lo, hi), _mm256_unpackhi_epi64(lo, hi), _mm256_shuffle_epi8(fx, EVERY(0, 0, 4, 4)));
}
/* The first of two texels along an axis and the way to the second; where the second is. */
INL vi near_axis(vf u, int n, bool repeat, vf *f, vi *next) {
    if (repeat) {
        vf x = vmax(vfma(u - vfloor(u), vset((float)n), vset(-.5f)), vset(-1)), i = vfloor(x); vi k = vtoi(i), up = k + 1; *f = x - i;
        *next = up & (up < n); return vimin(k + ((k < 0) & n), viset(n - 1));
    }
    vf x = vmin(vmax(vfma(u, vset((float)n), vset(-.5f)), vset(0)), vset((float)(n - 1))), i = vmax(vmin(vfloor(x), vset((float)(n - 2))), vset(0)); vi k = vtoi(i); *f = x - i;
    *next = vimin(k + 1, viset(n - 1)); return k;
}
INL vi one_axis(vf u, int n, bool repeat) {
    if (repeat) u -= vfloor(u);
    return vtoi(vmin(vmax(vfloor(u * vset((float)n)), vset(0)), vset((float)(n - 1))));
}
INL Bytes16 taps(const Unit *u, const Surface *s, vf x, vf y, bool linear) {
    int w = (int)s->w, h = (int)s->h; bool rx = u->s.wrap[0] == 10497, ry = u->s.wrap[1] == 10497;
    if (!linear) {
        __m256i t = (__m256i)vgather(s->rgba, one_axis(y, h, ry) * w + one_axis(x, w, rx));
        Bytes16 c = {_mm256_slli_epi16(_mm256_cvtepu8_epi16(_mm256_castsi256_si128(t)), 7), _mm256_slli_epi16(_mm256_cvtepu8_epi16(_mm256_extracti128_si256(t, 1)), 7)};
        if (s->srgb) { c.a = light(c.a); c.b = light(c.b); }
        return c;
    }
    vf fx, fy; vi x1, y1, x0 = near_axis(x, w, rx, &fx, &x1), y0 = near_axis(y, h, ry, &fy, &y1); y0 *= w; y1 *= w;
    __m256i r0 = (__m256i)(y0 + x0), r1 = (__m256i)(y1 + x0), a0, a1, b0, b1, wx = weight(fx), wy = weight(fy);
    if (vbits(x1 - x0 == 1) == 255) {
#define PAIRS(r) _mm256_i32gather_epi64((const long long *)s->rgba, r, 4)
        a0 = PAIRS(_mm256_castsi256_si128(r0)); a1 = PAIRS(_mm256_extracti128_si256(r0, 1)); b0 = PAIRS(_mm256_castsi256_si128(r1)); b1 = PAIRS(_mm256_extracti128_si256(r1, 1));
#undef PAIRS
    } else {
        __m256i p = (__m256i)vgather(s->rgba, (vi)r0), q = (__m256i)vgather(s->rgba, y0 + x1), l = _mm256_unpacklo_epi32(p, q), m = _mm256_unpackhi_epi32(p, q);
        a0 = _mm256_permute2x128_si256(l, m, 0x20); a1 = _mm256_permute2x128_si256(l, m, 0x31);
        p = (__m256i)vgather(s->rgba, (vi)r1); q = (__m256i)vgather(s->rgba, y1 + x1); l = _mm256_unpacklo_epi32(p, q); m = _mm256_unpackhi_epi32(p, q);
        b0 = _mm256_permute2x128_si256(l, m, 0x20); b1 = _mm256_permute2x128_si256(l, m, 0x31);
    }
#define FIRST(w) _mm256_permute4x64_epi64(w, 0x50)
#define SECOND(w) _mm256_permute4x64_epi64(w, 0xfa)
    return (Bytes16){half_taps(a0, b0, FIRST(wx), FIRST(wy), s->srgb), half_taps(a1, b1, SECOND(wx), SECOND(wy), s->srgb)};
}
/* Depths of a shadow map, compared and then filtered. */
INL void depth_pair(const float *depth, vi row, vi x0, vi x1, bool side, vf *a, vf *b) {
    if (side) {
        __m256i r = (__m256i)(row + x0); __m256 p = _mm256_castsi256_ps(_mm256_i32gather_epi64((const long long *)(const void *)depth, _mm256_castsi256_si128(r), 4)), q = _mm256_castsi256_ps(_mm256_i32gather_epi64((const long long *)(const void *)depth, _mm256_extracti128_si256(r, 1), 4));
        *a = (vf)_mm256_permute4x64_epi64(_mm256_castps_si256(_mm256_shuffle_ps(p, q, 0x88)), 0xd8); *b = (vf)_mm256_permute4x64_epi64(_mm256_castps_si256(_mm256_shuffle_ps(p, q, 0xdd)), 0xd8);
    } else { *a = (vf)vgather((const uint8_t *)depth, row + x0); *b = (vf)vgather((const uint8_t *)depth, row + x1); }
}
static bool shadow_plain(vf *area, const Unit *u) {
    const Surface *s = u->levels[0]; int w = (int)s->w, h = (int)s->h; bool rx = u->s.wrap[0] == 10497, ry = u->s.wrap[1] == 10497; vf ref = area[4], r;
    if (s->depth_bits < 32) ref = vclamp01(ref);
    if (u->linear_mag) {
        vf fx, fy, a, b, c, d; vi x1, y1, x0 = near_axis(area[0], w, rx, &fx, &x1), y0 = near_axis(area[1], h, ry, &fy, &y1); bool side = vbits(x1 - x0 == 1) == 255;
        depth_pair(s->depth, y0 * w, x0, x1, side, &a, &b); depth_pair(s->depth, y1 * w, x0, x1, side, &c, &d);
        a = pick(u->func, ref, a); b = pick(u->func, ref, b); c = pick(u->func, ref, c); d = pick(u->func, ref, d);
        a = vfma(b - a, fx, a); c = vfma(d - c, fx, c); r = vfma(c - a, fy, a);
    } else r = pick(u->func, ref, (vf)vgather((const uint8_t *)s->depth, one_axis(area[1], h, ry) * w + one_axis(area[0], w, rx)));
    area[RESULT] = area[RESULT + 1] = area[RESULT + 2] = r; area[RESULT + 3] = vset(1); return true;
}
/* The square of the longer side that a step to the next pixel covers, in texels of the first level. */
INL vf cover_plain(const Surface *s, vf x, vf y, bool flipped) {
    __m256 a, b; float w = (float)s->w, h = (float)s->h;
    if (flipped) { a = _mm256_shuffle_ps((__m256)x, (__m256)y, _MM_SHUFFLE(2, 3, 2, 3)); b = _mm256_shuffle_ps((__m256)x, (__m256)y, _MM_SHUFFLE(0, 2, 0, 2)); }
    else { a = _mm256_shuffle_ps((__m256)x, (__m256)y, _MM_SHUFFLE(2, 1, 2, 1)); b = _mm256_shuffle_ps((__m256)x, (__m256)y, _MM_SHUFFLE(0, 0, 0, 0)); }
    vf d = ((vf)a - (vf)b) * (vf){w, w, h, h, w, w, h, h}; d *= d; d += (vf)_mm256_permute_ps((__m256)d, _MM_SHUFFLE(3, 2, 3, 2));
    return vmax((vf)_mm256_permute_ps((__m256)d, 0), (vf)_mm256_permute_ps((__m256)d, 0x55));
}
/* False when it isn't that simple. */
static bool sample_plain(vf *area, const Look *l, const Unit *u, bool flipped) {
    vf x = area[0], y = area[1], part = vset(0); const Surface *s = u->levels[0], *smaller = NULL; bool linear = u->linear_mag;
    if (u->mips || u->linear_mag != u->linear_min) {
        vf lod = area[3]; if (l->how == 0) lod += half_log2(cover_plain(s, x, y, flipped));
        lod = vmin(vmax(lod, vset(u->s.min_lod)), vset(u->s.max_lod));
        vi small = lod > vset(0); int some = vbits(small);
        if (some && u->linear_mag != u->linear_min) { if (some != 255) return false; linear = u->linear_min; }
        if (some && u->mips) {
            vf mip = (vf)(small & (vi)vmin(lod, vset((float)(u->chain - 1)))), base = vfloor(u->two ? mip : mip + vset(.5f)); vi level = vtoi(base); uint32_t j = (uint32_t)level[0];
            if (vbits(level == (int)j) != 255) return false;
            s = u->levels[j]; part = mip - base; if (u->two && j + 1 < u->chain && vbits(part > vset(0))) smaller = u->levels[j + 1];
        }
    }
    Bytes16 c = taps(u, s, x, y, linear);
    if (smaller) {
        Bytes16 d = taps(u, smaller, x, y, linear); __m256i f = weight(part), four = EVERY(0, 0, 4, 4);
        c.a = mixed(c.a, d.a, _mm256_shuffle_epi8(FIRST(f), four)); c.b = mixed(c.b, d.b, _mm256_shuffle_epi8(SECOND(f), four));
    }
    __m256i p = _mm256_permute2x128_si256(c.a, c.b, 0x20), q = _mm256_permute2x128_si256(c.a, c.b, 0x31), m = _mm256_unpacklo_epi16(p, q), n = _mm256_unpackhi_epi16(p, q), z = _mm256_setzero_si256();
    p = _mm256_unpacklo_epi16(m, n); q = _mm256_unpackhi_epi16(m, n); const vf k = vset(1 / (255 * 128.f));
    area[RESULT] = vtof((vi)_mm256_unpacklo_epi16(p, z)) * k; area[RESULT + 1] = vtof((vi)_mm256_unpackhi_epi16(p, z)) * k;
    area[RESULT + 2] = vtof((vi)_mm256_unpacklo_epi16(q, z)) * k; area[RESULT + 3] = vtof((vi)_mm256_unpackhi_epi16(q, z)) * k; return true;
}
#undef FIRST
#undef SECOND
#undef EVERY
#else
static bool shadow_plain(vf *area, const Unit *u) { (void)area; (void)u; return false; }
static bool sample_plain(vf *area, const Look *l, const Unit *u, bool flipped) { (void)area; (void)l; (void)u; (void)flipped; return false; }
#endif
