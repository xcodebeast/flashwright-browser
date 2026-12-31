/* Flashwright: reads textures for eight lanes: level of detail, wrapping, filters, comparison with a depth, single texels and sizes. As lookup.blood. */
#include <math.h>
#include "fwgl.h"

typedef struct { vf c[4]; } Color;

static float linear_of[256] __attribute__((aligned(32)));
void sample_tables(void) {
    for (int i = 0; i < 256; i++) { double c = i / 255.0; linear_of[i] = (float)(c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4)); }
}
INL vf pick(uint32_t func, vf ref, vf d) {
    vi m;
    switch (func) {
        case 512: m = viset(0); break; case 513: m = ref < d; break; case 514: m = ref == d; break; case 515: m = ref <= d; break;
        case 516: m = ref > d; break; case 517: m = ref != d; break; case 518: m = ref >= d; break; default: m = viset(-1);
    }
    return (vf)(m & (vi)vset(1));
}
/* Texels `at`, all inside. Bytes come as 0 to 255, or as light from 0 to 1 for sRGB. */
INL Color texels(const Surface *s, vi at, uint32_t func, vf ref) {
    Color r;
    if (s->store == 0) {
        vi t = vgather(s->rgba, at), m = viset(255);
        if (s->srgb) for (int c = 0; c < 3; c++) r.c[c] = (vf)vgather((const uint8_t *)linear_of, (vi)((vu)t >> (8 * c)) & m);
        else for (int c = 0; c < 3; c++) r.c[c] = vtof((vi)((vu)t >> (8 * c)) & m);
        r.c[3] = vtof((vi)((vu)t >> 24));
    } else if (s->store == 3) {
        vf d = (vf)vgather((const uint8_t *)s->depth, at);
        if (func) { d = pick(func, ref, d); r.c[0] = r.c[1] = r.c[2] = d; } else { r.c[0] = d; r.c[1] = r.c[2] = vset(0); }
        r.c[3] = vset(1);
        return r;
    } else for (int c = 0; c < 4; c++) r.c[c] = (vf)vgather((const uint8_t *)(s->fp + c), at << 2);
    if (func) { r.c[0] = r.c[1] = r.c[2] = pick(func, ref, s->store ? r.c[0] : s->srgb ? r.c[0] : r.c[0] * vset(1 / 255.f)); r.c[3] = vset(s->store ? 1 : 255); }
    return r;
}
INL Color scaled(const Surface *s, Color r) {
    if (s->store == 0) { vf k = vset(1 / 255.f); if (!s->srgb) for (int c = 0; c < 3; c++) r.c[c] *= k; r.c[3] *= k; }
    return r;
}
INL Color lerped(Color a, Color b, vf f) { for (int c = 0; c < 4; c++) a.c[c] = vfma(b.c[c] - a.c[c], f, a.c[c]); return a; }
INL vi within(vi x, int n) { return vimax(vimin(x, viset(n - 1)), viset(0)); }
static vi wrapped(vi x, int n, uint32_t wrap) {
    if (wrap == 33071) return within(x, n);
    for (int k = 0; k < 8; k++) { int64_t m = 2 * (int64_t)n, i = ((int64_t)x[k] % m + m) % m; x[k] = (int32_t)(i < n ? i : wrap == 33648 ? m - 1 - i : i - n); }
    return x;
}
/* The one or two texels along an axis, and how far between them. */
INL void axis(vf u, int n, uint32_t wrap, bool linear, int offset, vi *a, vi *b, vf *f) {
    if (__builtin_expect(offset, 0)) {
        vf x = vmax(vmin(u * vset((float)n) - vset(linear ? 0.5f : 0), vset(1e9f)), vset(-1e9f)), i = vfloor(x);
        *f = x - i; *a = wrapped(vtoi(i) + offset, n, wrap); *b = wrapped(vtoi(i) + offset + 1, n, wrap);
        return;
    }
    if (wrap == 10497) u = u - vfloor(u);
    else if (wrap == 33648) u = vabs(u - vset(2) * vnear(u * vset(0.5f)));
    vf x = vfma(u, vset((float)n), vset(linear ? -0.5f : 0)), i = vfloor(x);
    *f = x - i;
    vi k = vtoi(vmax(vmin(i, vset(1e9f)), vset(-1e9f)));
    if (wrap == 10497) {
        vi over = k >= n; *a = within((k & ~over) + ((k < 0) & n), n); /* Rounding can reach the end itself. */
        vi next = k + 1; *b = within(next & (next < n), n);
    } else { *a = within(k, n); *b = within(k + 1, n); }
}
static Color plane(const Unit *u, const Surface *s, vf x, vf y, vf z, bool linear, bool volume, const int32_t *offset, uint32_t func, vf ref) {
    vi x0, x1, y0, y1, z0, z1; vf fx, fy, fz = vset(0); int w = (int)s->w, h = (int)s->h, d = (int)s->d;
    axis(x, w, u->s.wrap[0], linear, offset[0], &x0, &x1, &fx); axis(y, h, u->s.wrap[1], linear, offset[1], &y0, &y1, &fy);
    if (volume) axis(z, d, u->s.wrap[2], linear, offset[2], &z0, &z1, &fz);
    else z0 = z1 = d == 1 ? viset(0) : within(vtoi(vfloor(vmax(vmin(z, vset(1e6f)), vset(-1)) + vset(0.5f))) + offset[2], d);
    vi r0 = (z0 * h + y0) * w;
    if (!linear) return scaled(s, texels(s, r0 + x0, func, ref));
    vi r1 = (z0 * h + y1) * w;
    Color c = lerped(lerped(texels(s, r0 + x0, func, ref), texels(s, r0 + x1, func, ref), fx), lerped(texels(s, r1 + x0, func, ref), texels(s, r1 + x1, func, ref), fx), fy);
    if (volume && d > 1) {
        r0 = (z1 * h + y0) * w; r1 = (z1 * h + y1) * w;
        c = lerped(c, lerped(lerped(texels(s, r0 + x0, func, ref), texels(s, r0 + x1, func, ref), fx), lerped(texels(s, r1 + x0, func, ref), texels(s, r1 + x1, func, ref), fx), fy), fz);
    }
    return scaled(s, c);
}

/* The face each direction meets, and where on it. */
INL vi cube_face(vf x, vf y, vf z, vf *u, vf *v, vf *major) {
    vf ax = vabs(x), ay = vabs(y), az = vabs(z);
    vi mx = (ax >= ay) & (ax >= az), my = ~mx & (ay >= az), sx = x < vset(0), sy = y < vset(0), sz = z < vset(0);
    vf ma = vsel(mx, ax, vsel(my, ay, az)), s = vsel(mx, vsel(sx, z, -z), vsel(my, x, vsel(sz, -x, x))), t = vsel(my, vsel(sy, -z, z), -y);
    *major = ma; *u = (s / ma + vset(1)) * vset(0.5f); *v = (t / ma + vset(1)) * vset(0.5f);
    return (mx & (sx & 1)) | (my & (2 + (sy & 1))) | (~mx & ~my & (4 + (sz & 1)));
}
static void direction(int face, float s, float t, float *d) {
    const float v[6][3] = {{1, -t, -s}, {-1, -t, s}, {s, 1, t}, {s, -1, -t}, {s, -t, 1}, {-s, -t, -1}};
    memcpy(d, v[face], 12);
}
static Color cube(const Unit *u, int level, int face, vf x, vf y, bool linear, uint32_t func, vf ref) {
    static const int32_t none[3] = {0, 0, 0};
    const Surface *const *faces = &u->levels[level * 6], *s = faces[face]; int n = (int)s->w;
    Unit flat = {.s = {.wrap = {33071, 33071, 33071}}};
    Color c = plane(&flat, s, x, y, vset(0), linear, false, none, func, ref);
    if (!linear) return c;
    /* Filters go on over the edges of a cube's faces. */
    vf px = x * vset((float)n) - vset(0.5f), py = y * vset((float)n) - vset(0.5f), ix = vfloor(px), iy = vfloor(py), last = vset((float)(n - 1));
    int edge = vbits((ix < vset(0)) | (iy < vset(0)) | (ix >= last) | (iy >= last));
    while (edge) {
        int k = __builtin_ctz(edge); edge &= edge - 1;
        vi at[1] = {viset(0)}; const Surface *from[4]; Color got[1]; float out[4] = {0}; float fx = px[k] - ix[k], fy = py[k] - iy[k];
        if (!(fabsf(ix[k]) < 1e6f && fabsf(iy[k]) < 1e6f)) continue;
        for (int i = 0; i < 4; i++) {
            int qx = (int)ix[k] + (i & 1), qy = (int)iy[k] + (i >> 1); bool ox = qx < 0 || qx >= n, oy = qy < 0 || qy >= n; from[i] = s;
            if (ox != oy) {
                float d[3]; direction(face, ((float)qx + 0.5f) / (float)n * 2 - 1, ((float)qy + 0.5f) / (float)n * 2 - 1, d);
                vf a, b, m; vi g = cube_face(vset(d[0]), vset(d[1]), vset(d[2]), &a, &b, &m); from[i] = faces[g[0]];
                qx = (int)floorf(a[0] * (float)n); qy = (int)floorf(b[0] * (float)n);
            }
            qx = qx < 0 ? 0 : qx >= n ? n - 1 : qx; qy = qy < 0 ? 0 : qy >= n ? n - 1 : qy;
            at[0] = viset(qy * n + qx); got[0] = scaled(from[i], texels(from[i], at[0], func, vset(ref[k])));
            float weight = (i & 1 ? fx : 1 - fx) * (i >> 1 ? fy : 1 - fy);
            for (int j = 0; j < 4; j++) out[j] += got[0].c[j][0] * weight;
        }
        for (int j = 0; j < 4; j++) c.c[j][k] = out[j];
    }
    return c;
}

/* Half the logarithm of a squared length, straight between powers of two, as SwiftShader has it. */
INL vf half_log2(vf x) { x = vmin(x, vset(1e18f)); x *= x; return (vtof((vi)x) - vset(1065353216.f)) * vset(2.9802322387695312e-8f); }
#include "bytes.h"
/* What a step to the next pixel covers of the first level: the square of the longer side, in texels. */
INL vf cover(const Unit *u, const Look *l, const vf *at, const vf *dx, const vf *dy) {
    const Surface *s = u->levels[0]; vf w = vset((float)s->w), h = vset((float)s->h);
    if (l->slot == 1) {
        vf a, b, m; vi f = cube_face(at[0], at[1], at[2], &a, &b, &m); a = a * vset(2) - vset(1); b = b * vset(2) - vset(1); vf r[2];
        for (int i = 0; i < 2; i++) {
            const vf *d = i ? dy : dx; vi axis = f >> 1, back = -(f & 1);
            vf dm = vsel(axis == 0, d[0], vsel(axis == 1, d[1], d[2])); dm = vsel(back, -dm, dm);
            vf ds = vsel(axis == 0, vsel(back, d[2], -d[2]), vsel(f == 5, -d[0], d[0])), dt = vsel(axis == 1, vsel(back, -d[2], d[2]), -d[1]);
            vf p = (ds - a * dm) / m * vset(0.5f) * w, q = (dt - b * dm) / m * vset(0.5f) * h; r[i] = p * p + q * q;
        }
        return vmax(r[0], r[1]);
    }
    vf ax = dx[0] * w, ay = dx[1] * h, bx = dy[0] * w, by = dy[1] * h, a = ax * ax + ay * ay, b = bx * bx + by * by;
    if (l->slot == 2) { vf d = vset((float)s->d); a += dx[2] * dx[2] * d * d; b += dy[2] * dy[2] * d * d; }
    return vmax(a, b);
}
INL vf across(vf a, vf order) {
#if defined(__x86_64__)
    return (vf)_mm256_permutevar_ps((__m256)a, (__m256i)order);
#else
    vi o = (vi)order; vf r; for (int k = 0; k < 8; k++) r[k] = a[(k & 4) + o[k]]; return r;
#endif
}
static void put(vf *area, Color c) { memcpy(area + RESULT, c.c, sizeof c.c); }

void SHADER_CALL sample_call(vf *area, const Look *l, Thread *t) {
    uint32_t n = ((vu)area[11])[0]; const Unit *u = n < 32 ? t->units[n][l->slot] : NULL;
    vf one = l->kind == 5126 ? vset(1) : (vf)viset(1); Color out = {{vset(0), vset(0), vset(0), l->shadow ? vset(0) : one}};
    if (!u || !u->chain) { put(area, out); return; }
    if (u->plain && l->how < 2 && !(l->offset[0] | l->offset[1]) && l->kind == 5126) {
        const Surface *s = u->levels[0];
        if (s->w == 1 && s->h == 1 && !l->shadow && !u->shadow) { /* What libraries give shapes without a picture. */
            for (int j = 0; j < 4; j++) area[RESULT + j] = vset(s->srgb && j < 3 ? linear_of[s->rgba[j]] : (float)s->rgba[j] * (1 / 255.f));
            return;
        }
        if (l->shadow ? u->shadow && shadow_plain(area, u) : !u->shadow && sample_plain(area, l, u, ((vi)t->order[K_DX1])[0] == 3)) return;
    }
    if (l->how == 3) {
        vi level = (vi)area[3], x = (vi)area[0] + l->offset[0], y = (vi)area[1] + l->offset[1], z = (vi)area[2] + l->offset[2]; int left = 255;
        for (int c = 0; c < 4; c++) out.c[c] = vset(0);
        while (left) {
            int k = __builtin_ctz(left); vi m = level == level[k]; int g = vbits(m) & left; left &= ~g;
            if ((uint32_t)level[k] >= u->chain) continue;
            const Surface *s = u->levels[level[k]]; int w = (int)s->w, h = (int)s->h, d = (int)s->d;
            m &= vmask(g) & (x >= 0) & (x < w) & (y >= 0) & (y < h) & (z >= 0) & (z < d);
            Color got = scaled(s, texels(s, ((z * h + y) * w + x) & m, 0, vset(0)));
            for (int c = 0; c < 4; c++) out.c[c] = vsel(m, got.c[c], out.c[c]);
        }
        put(area, out); return;
    }
    if (u->dark) { put(area, out); return; }
    vf x = area[0], y = area[1], z = l->slot ? area[2] : vset(0), lod = vset(0); const vf *extra = t->order;
    if (l->how == 0) {
        if (u->mips || u->linear_mag != u->linear_min) {
            vf at[3] = {x, y, z}, dx[3], dy[3];
            for (int i = 0; i < 3; i++) { dx[i] = across(at[i], extra[K_DX1]) - across(at[i], extra[K_DX0]); dy[i] = across(at[i], extra[K_DY1]) - across(at[i], extra[K_DY0]); }
            lod = half_log2(cover(u, l, at, dx, dy));
        }
        lod += area[3];
    } else if (l->how == 1) lod = area[3];
    else { vf at[3] = {x, y, z}; lod = half_log2(cover(u, l, at, area + 5, area + 8)); }
    lod = vmin(vmax(lod, vset(u->s.min_lod)), vset(u->s.max_lod));
    vf ref = area[4]; uint32_t func = l->shadow ? u->func : 0;
    if (func && u->levels[0]->depth_bits < 32) ref = vclamp01(ref);
    vi face = viset(0);
    if (l->slot == 1) { vf a, b, m; face = cube_face(x, y, z, &a, &b, &m); x = a; y = b; }
    vi small = lod > vset(0); vf mip = u->mips ? (vf)(small & (vi)vmin(lod, vset((float)(u->chain - 1)))) : vset(0), base = u->two ? vfloor(mip) : vfloor(mip + vset(0.5f));
    vf part = u->two ? mip - base : vset(0); vi level = vtoi(base), key = level * 16 + (small & 8) + face;
    int left = 255; bool first = true;
    while (left) {
        int k = __builtin_ctz(left); vi same = key == key[k]; int g = vbits(same) & left; left &= ~g;
        int j = level[k]; bool linear = small[k] ? u->linear_min : u->linear_mag; int f = face[k]; Color c;
        if ((uint32_t)j >= u->chain) j = 0;
#define AT(j) (l->slot == 1 ? cube(u, j, f, x, y, linear, func, ref) : plane(u, u->levels[j], x, y, z, linear, l->slot == 2, l->offset, func, ref))
        c = AT(j);
        if (u->two && j + 1 < (int)u->chain && (vbits(part > vset(0)) & g)) c = lerped(c, AT(j + 1), part);
        if (first) out = c; else for (int i = 0; i < 4; i++) out.c[i] = vsel(same, c.c[i], out.c[i]);
        first = false;
    }
    put(area, out);
}
void SHADER_CALL size_call(vf *area, const Look *l, Thread *t) {
    uint32_t n = ((vu)area[11])[0]; const Unit *u = n < 32 ? t->units[n][l->slot] : NULL; vi level = (vi)area[3]; vu out[3] = {{0}};
    for (int k = 0; u && k < 8; k++) {
        if ((uint32_t)level[k] >= u->levels_known) continue;
        const Surface *s = u->levels[level[k] * (l->slot == 1 ? 6 : 1)]; if (!s) continue;
        out[0][k] = s->w; out[1][k] = s->h; out[2][k] = s->d;
    }
    for (int c = 0; c < 3; c++) area[RESULT + c] = (vf)out[c];
}
#include "end.h"
