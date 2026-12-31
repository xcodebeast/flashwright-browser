/* Flashwright: fills one tile with triangles: which pixels they cover, tests of depth and stencil, the fragment shader for two quads at a time,
 * and what of its colours goes to the target. Tiles share no pixels, so threads never write the same one. Positions are in sixteenths of a
 * pixel and edges in whole numbers, as in SwiftShader. */
#include <math.h>
#include "fwgl.h"

static const vf HALVES_X = {.5f, 1.5f, .5f, 1.5f, .5f, 1.5f, .5f, 1.5f}, HALVES_Y = {.5f, .5f, 1.5f, 1.5f, .5f, .5f, 1.5f, 1.5f};
static const vi STEPS = {0, 1, 2, 3, 4, 5, 6, 7};
INL vf two(float a, float b) { return (vf){a, a, a, a, b, b, b, b}; }

INL vi compared(uint32_t func, vf a, vf b) {
    switch (func) {
        case 512: return viset(0); case 513: return a < b; case 514: return a == b; case 515: return a <= b;
        case 516: return a > b; case 517: return a != b; case 518: return a >= b; default: return viset(-1);
    }
}
/* The same to the last bit before the shader and after it: a second pass may ask for equal depths. */
INL vf depth_at(vf zx, vf dx, vf zy, vf dy, vf z0) { return vfma(zx, dx, vfma(zy, dy, z0)); }
/* As the buffer keeps it. 24 bits are kept as floats, as SwiftShader does. */
INL vf kept(vf z, uint32_t bits) {
    z = vclamp01(z); return bits == 16 ? vfloor(z * vset(65535) + vset(.5f)) / vset(65535) : z;
}
INL vi stencil_op(uint32_t op, vi old, uint32_t value) {
    switch (op) {
        case 0: return viset(0); case 7681: return viset((int)value); case 7682: return vimin(old + 1, viset(255)); case 7683: return vimax(old - 1, viset(0));
        case 5386: return ~old & 255; case 34055: return (old + 1) & 255; case 34056: return (old - 1) & 255; default: return old;
    }
}
/* Depth and stencil for eight pixels: `d` and `s` are what the buffers have, and what they get. Returns those that pass. */
INL vi tested(const Draw *w, bool front, vi mask, vf z, vf *d, vi *s) {
    vi pass = w->test_z ? compared(w->s->compare, z, *d) : viset(-1);
    if (w->test_s) {
        const Side *o = front ? &w->s->front : &w->s->back; vi old = *s;
        vi ok = compared(o->func, vtof(viset((int)(o->value & o->read))), vtof(old & (int)o->read));
        vi fail = stencil_op(o->fail_op, old, o->value), zfail = stencil_op(o->zfail, old, o->value), done = stencil_op(o->pass_op, old, o->value);
        vi now = (vi)vsel(ok, vsel(pass, (vf)done, (vf)zfail), (vf)fail); now = (now & (int)o->write) | (old & ~(int)o->write);
        *s = (vi)vsel(mask, (vf)now, (vf)old); pass &= ok;
    }
    pass &= mask;
    if (w->write_z) *d = vsel(pass, z, *d);
    return pass;
}
/* The same for a row of eight in the tile, for one of a pixel's samples. */
static int test_row(const Draw *w, bool front, int x, int y, int bits, vf z, int sample) {
    const Target *t = w->t; size_t at = (size_t)y * (size_t)t->w + (size_t)x; float *depth = t->depth; uint8_t *stencil = t->stencil;
    if (t->many) { size_t plane = (size_t)sample * (size_t)t->w * (size_t)t->h; depth = t->depths + plane; stencil = t->stencils + plane; }
    int n = t->w - x < 8 ? t->w - x : 8; vf d = vset(0); vi s = viset(0);
    if (w->test_z) { z = kept(z, t->depth_bits); if (n == 8) d = vload(depth + at); else memcpy(&d, depth + at, (size_t)n * 4); }
    if (!w->test_s) { /* Most draws. */
        vi pass = compared(w->s->compare, z, d); int b = vbits(pass) & bits;
        if (b && w->write_z && !w->late_z) { d = vsel(b == 255 ? viset(-1) : vmask(b), z, d); if (n == 8) vstore(depth + at, d); else memcpy(depth + at, &d, (size_t)n * 4); }
        return b;
    }
    for (int k = 0; k < n; k++) s[k] = stencil[at + (size_t)k];
    vi pass = tested(w, front, vmask(bits), z, &d, &s);
    if (w->write_z) memcpy(depth + at, &d, (size_t)n * 4);
    for (int k = 0; k < n; k++) stencil[at + (size_t)k] = (uint8_t)s[k];
    return vbits(pass);
}

/* -- colours ---------------------------------------------------------------------------------------------- */

typedef struct { size_t at[8]; bool whole; } Spot; /* Where the lanes are. `whole`: all are inside the target. */

INL vf factor(uint32_t kind, const vf *a, const vf *b, const float *c, int j) {
    vf one = vset(1);
    switch (kind) {
        case 0: return vset(0); case 1: return one; case 768: return a[j]; case 769: return one - a[j]; case 770: return a[3]; case 771: return one - a[3];
        case 772: return b[3]; case 773: return one - b[3]; case 774: return b[j]; case 775: return one - b[j]; case 776: return j == 3 ? one : vmin(a[3], one - b[3]);
        case 32769: return vset(c[j]); case 32770: return vset(1 - c[j]); case 32771: return vset(c[3]); case 32772: return vset(1 - c[3]); default: return one;
    }
}
static void blended(const State *s, vf *a, const vf *b) {
    vf r[4];
    for (int j = 0; j < 4; j++) {
        uint32_t eq = j == 3 ? s->eq_a : s->eq;
        if (eq == 32775) { r[j] = vmin(a[j], b[j]); continue; }
        if (eq == 32776) { r[j] = vmax(a[j], b[j]); continue; }
        vf x = a[j] * factor(j == 3 ? s->src_a : s->src, a, b, s->constant, j), y = b[j] * factor(j == 3 ? s->dst_a : s->dst, a, b, s->constant, j);
        r[j] = eq == 32778 ? x - y : eq == 32779 ? y - x : x + y;
    }
    memcpy(a, r, sizeof r);
}
static vf to_srgb(vf x) {
    vf area[AREA]; x = vclamp01(x); area[0] = x; area[1] = vset(1 / 2.4f); math_call(POW)(area, NULL, NULL);
    return vsel(x <= vset(.0031308f), x * vset(12.92f), area[RESULT] * vset(1.055f) - vset(.055f));
}
static vf to_linear(vf x) {
    vf area[AREA]; area[0] = (x + vset(.055f)) * vset(1 / 1.055f); area[1] = vset(2.4f); math_call(POW)(area, NULL, NULL);
    return vsel(x <= vset(.04045f), x * vset(1 / 12.92f), area[RESULT]);
}
static void merge(const Draw *w, const Spot *o, vi mask, vf *c, uint8_t *rgba) {
    const Target *t = w->t; int bits = vbits(mask); uint32_t keep = 0; vi out;
    if (!bits || !w->mask) return;
    if (t->store == 0) {
        vi old = viset(0);
        for (int j = 0; j < 4; j++) c[j] = vclamp01(c[j]);
        if (w->mask != 15) { keep = ((w->mask & 1 ? 0 : 0xffu) | (w->mask & 2 ? 0 : 0xff00u) | (w->mask & 4 ? 0 : 0xff0000u) | (w->mask & 8 ? 0 : 0xff000000u)); }
        if (w->blend || keep || bits != 255) {
            if (o->whole) { uint64_t d[4]; for (int q = 0; q < 4; q++) memcpy(&d[q], rgba + o->at[q * 2] * 4, 8); memcpy(&old, d, 32); }
            else for (int k = 0; k < 8; k++) if (bits >> k & 1) memcpy((int32_t *)&old + k, rgba + o->at[k] * 4, 4);
        }
        vf k255 = vset(255), half = vset(.5f);
        if (w->blend && w->blend < 3 && !t->srgb) { /* As below, with colours up to 255. */
            vf a = c[3], g = vset(1) - a, f = w->blend == 1 ? k255 : a * k255;
            for (int j = 0; j < 4; j++) c[j] = vmin(vfma(vtof((vi)((vu)old >> (8 * j)) & 255), g, c[j] * (j == 3 && w->blend == 2 && w->s->src_a == 1 ? k255 : f)), k255);
            k255 = vset(1);
        } else if (w->blend) {
            vf b[4], k = vset(1 / 255.f), one = vset(1); for (int j = 0; j < 4; j++) b[j] = vtof((vi)((vu)old >> (8 * j)) & 255) * k;
            if (t->srgb) for (int j = 0; j < 3; j++) b[j] = to_linear(b[j]);
            if (w->blend == 1) { vf g = one - c[3]; for (int j = 0; j < 4; j++) c[j] = vfma(b[j], g, c[j]); }
            else if (w->blend == 2) { vf a = c[3], g = one - a; for (int j = 0; j < 3; j++) c[j] = vfma(b[j], g, c[j] * a); c[3] = vfma(b[3], g, w->s->src_a == 1 ? a : a * a); }
            else blended(w->s, c, b);
            for (int j = 0; j < 4; j++) c[j] = vclamp01(c[j]);
        }
        if (t->srgb) for (int j = 0; j < 3; j++) c[j] = to_srgb(c[j]);
        out = vtoi(c[0] * k255 + half) | vtoi(c[1] * k255 + half) << 8 | vtoi(c[2] * k255 + half) << 16 | (vi)((vu)vtoi(c[3] * k255 + half) << 24);
        if (keep) out = (out & (int)~keep) | (old & (int)keep);
        if (o->whole) { /* Pixels around are this thread's too. The second quad first: when it is there for nothing, it is where the first one is. */
            uint64_t d[4]; if (bits != 255) out = (vi)vsel(mask, (vf)out, (vf)old);
            memcpy(d, &out, 32); for (int q = 3; q >= 0; q--) memcpy(rgba + o->at[q * 2] * 4, &d[q], 8); return;
        }
        for (int k = 0; k < 8; k++) if (bits >> k & 1) memcpy(rgba + o->at[k] * 4, (int32_t *)&out + k, 4);
        return;
    }
    if (w->blend) {
        vf b[4] = {vset(0), vset(0), vset(0), vset(0)}; for (int k = 0; k < 8; k++) if (bits >> k & 1) for (int j = 0; j < 4; j++) b[j][k] = t->fp[o->at[k] * 4 + (size_t)j];
        blended(w->s, c, b);
    }
    for (int j = 0; j < 4; j++) if (w->mask >> j & 1) {
        vf v = t->store == 2 ? vhalf(c[j]) : c[j];
        for (int k = 0; k < 8; k++) if (bits >> k & 1) memcpy(t->fp + o->at[k] * 4 + j, (float *)&v + k, 4);
    }
}

/* The same for pixels with samples. One that a colour covers fully, and that has one colour, stays that way. */
static void merge_samples(const Draw *w, const Spot *o, const vi *cover, vf *c) {
    const Target *t = w->t; int b[SAMPLES], any = 0, all = 255, split = 0; size_t n = (size_t)t->w * (size_t)t->h;
    for (int s = 0; s < SAMPLES; s++) { b[s] = vbits(cover[s]); any |= b[s]; all &= b[s]; }
    if (!any || !w->mask) return;
    for (int k = 0; k < 8; k++) if (any >> k & 1 && t->split[o->at[k]]) split |= 1 << k;
    int one = all & (w->blend || w->mask != 15 ? ~split : 255), many = any & ~one; vf d[4];
    if (one) { memcpy(d, c, sizeof d); merge(w, o, vmask(one), d, t->rgba); if (split & one) for (int k = 0; k < 8; k++) if (split & one & 1 << k) t->split[o->at[k]] = 0; }
    if (!many) return;
    for (int k = 0; k < 8; k++) if (many & ~split & 1 << k) { t->split[o->at[k]] = 1; for (size_t s = 0; s < SAMPLES; s++) memcpy(t->colors + (s * n + o->at[k]) * 4, t->rgba + o->at[k] * 4, 4); }
    for (size_t s = 0; s < SAMPLES; s++) if (b[s] & many) { memcpy(d, c, sizeof d); merge(w, o, vmask(b[s] & many), d, t->colors + s * n * 4); }
}
/* The mean of a pixel's samples, rounded as SwiftShader does it: up, twice. */
void resolve(const Target *t, int tile_x, int tile_y) {
    int x1 = tile_x + TILE < t->w ? tile_x + TILE : t->w, y1 = tile_y + TILE < t->h ? tile_y + TILE : t->h; size_t n = (size_t)t->w * (size_t)t->h;
    for (int y = tile_y; y < y1; y++) for (int x = tile_x; x < x1; x += 8) {
        size_t at = (size_t)y * (size_t)t->w + (size_t)x; int m = x1 - x < 8 ? x1 - x : 8; uint64_t some = 0; memcpy(&some, t->split + at, (size_t)m); if (!some) continue;
        for (int k = 0; k < m; k++) if (t->split[at + (size_t)k]) {
            uint8_t *to = t->rgba + (at + (size_t)k) * 4; const uint8_t *p = t->colors + (at + (size_t)k) * 4;
            for (size_t j = 0; j < 4; j++) { uint32_t a = (p[j] + p[n * 4 + j] + 1u) >> 1, b = (p[n * 8 + j] + p[n * 12 + j] + 1u) >> 1; to[j] = (uint8_t)((a + b + 1) >> 1); }
        }
    }
}

/* -- quads ------------------------------------------------------------------------------------------------ */

static void plan(Planes *p, const Tri *t, Parts parts) {
    /* Each part changes evenly over the screen once it is divided by w. */
    const float *a = t->v[0], *b = t->v[1], *c = t->v[2]; p->tri = t;
    float x1 = (float)(t->x[1] - t->x[0]) * .0625f, y1 = (float)(t->y[1] - t->y[0]) * .0625f, x2 = (float)(t->x[2] - t->x[0]) * .0625f, y2 = (float)(t->y[2] - t->y[0]) * .0625f;
    float k = 1 / (x1 * y2 - x2 * y1), wa = a[V_IW], wb = b[V_IW], wc = c[V_IW], d1 = wb - wa, d2 = wc - wa; p->a[0] = wa; p->x[0] = (d1 * y2 - d2 * y1) * k; p->y[0] = (d2 * x1 - d1 * x2) * k;
    for (uint32_t i = 0; i < parts.nparts; i += 8) {
        vf ka = vset(wa), kb = vset(wb), kc = vset(wc), va, vb, vc; /* Vertices have room for eight more. */
        va = vload(a + HEAD + i) * ka; vb = vload(b + HEAD + i) * kb; vc = vload(c + HEAD + i) * kc;
        vf e1 = vb - va, e2 = vc - va; float *pa = p->a + 1 + i, *px = p->x + 1 + i, *py = p->y + 1 + i; vf ox = (e1 * vset(y2) - e2 * vset(y1)) * vset(k), oy = (e2 * vset(x1) - e1 * vset(x2)) * vset(k);
        size_t n = MOST_PARTS - i < 8 ? (MOST_PARTS - i) * 4 : 32; memcpy(pa, &va, n); memcpy(px, &ox, n); memcpy(py, &oy, n);
    }
}

#define EACH_COLOR(w, x) for (const Draw *x = (w); x; x = x->also) if (x->mask)
#define COLOR_OF(x, f) {(f)[(x)->at_color[0]], (f)[(x)->at_color[1]], (f)[(x)->at_color[2]], (f)[(x)->at_color[3]]}
/* What comes after the shader, for pixels with samples. */
static void shaded_samples(Thread *t, const Quad *a, const Quad *b, const Spot *o, vi mask, vf dx, vf dy) {
    const Draw *w = a->tri->d; const Tri *ta = a->tri, *tb = b->tri; const Target *g = w->t; vf *f = t->frame; size_t n = (size_t)g->w * (size_t)g->h; vi cover[SAMPLES], any = viset(0);
    for (int s = 0; s < SAMPLES; s++) {
        vi m = mask & vmask((int)((a->cover >> (4 * s) & 15) | (b->cover >> (4 * s) & 15) << 4)); if (!(w->s->flags >> (COVER_SHIFT + s) & 1)) m = viset(0);
        if (w->s->flags & BY_ALPHA && w->colors) m &= f[w->at_color[3]] >= vset(.2f * (float)(s + 1));
        int bits = vbits(m);
        if (bits && w->late_z) {
            vf d = vset(0), z = w->at_depth >= 0 ? f[w->at_depth] : depth_at(two(ta->zx, tb->zx), dx + vset((float)SAMPLE_X[s] * .0625f), two(ta->zy, tb->zy), dy + vset((float)(g->flipped ? -SAMPLE_Y[s] : SAMPLE_Y[s]) * .0625f), two(ta->z0, tb->z0));
            vi old = viset(0); size_t plane = (size_t)s * n;
            if (w->test_z) { z = kept(z, g->depth_bits); for (int k = 0; k < 8; k++) if (bits >> k & 1) d[k] = g->depths[plane + o->at[k]]; }
            if (w->test_s) for (int k = 0; k < 8; k++) if (bits >> k & 1) old[k] = g->stencils[plane + o->at[k]];
            vi lanes = (vi)two(1, 0) != 0, p1 = tested(w, ta->front, m & lanes, z, &d, &old), p2 = tested(w, tb->front, m & ~lanes, z, &d, &old);
            if (w->write_z) for (int k = 0; k < 8; k++) if (bits >> k & 1) g->depths[plane + o->at[k]] = d[k];
            if (w->test_s) for (int k = 0; k < 8; k++) if (bits >> k & 1) g->stencils[plane + o->at[k]] = (uint8_t)old[k];
            m = p1 | p2;
        }
        cover[s] = m; any |= m;
    }
    if (w->count) t->samples[w->query] += (uint64_t)__builtin_popcount((unsigned)vbits(any));
    EACH_COLOR(w, x) { vf c[4] = COLOR_OF(x, f); merge_samples(x, o, cover, c); }
}
static void shade(Thread *t, const Quad *a, const Quad *b) {
    const Draw *w = a->tri->d; const Tri *ta = a->tri, *tb = b->tri; const Target *g = w->t; vf *f = t->frame;
    if ((++t->ticks & 63) == 0 && out_of_time(t->batch)) return;
    vf x = vtof((vi){a->x, a->x, a->x, a->x, b->x, b->x, b->x, b->x}) + HALVES_X, y = vtof((vi){a->y, a->y, a->y, a->y, b->y, b->y, b->y, b->y}) + HALVES_Y;
    vf dx = x - two(ta->x0, tb->x0), dy = y - two(ta->y0, tb->y0); const Planes *p = a->p, *q = b->p;
    vf iw = vfma(two(p->x[0], q->x[0]), dx, vfma(two(p->y[0], q->y[0]), dy, two(p->a[0], q->a[0]))), z = vset(0), over = vset(1) / iw;
    if (w->at_x >= 0) f[w->at_x] = x;
    if (w->at_y >= 0) f[w->at_y] = y;
    if (w->at_w >= 0) f[w->at_w] = iw;
    if (w->at_z >= 0 || w->late_z || w->at_depth >= 0) { z = depth_at(two(ta->zx, tb->zx), dx, two(ta->zy, tb->zy), dy, two(ta->z0, tb->z0)); if (w->at_z >= 0) f[w->at_z] = z; if (w->at_depth >= 0) f[w->at_depth] = z; }
    if (w->at_front >= 0) f[w->at_front] = two(ta->front, tb->front);
    if (w->at_px >= 0) f[w->at_px] = (x - two(ta->px, tb->px)) * two(ta->size, tb->size);
    if (w->at_py >= 0) f[w->at_py] = vset(1) - (y - two(ta->py, tb->py)) * two(ta->size, tb->size);
    vi mask = vmask((int)(a->mask | b->mask << 4)); f[w->at_kill] = (vf)~mask;
    const Parts parts = w->parts;
    if (p == q) for (uint32_t i = 0; i < parts.nparts; i++) f[parts.slot[i]] = parts.flat[i] ? vset(ta->v[2][HEAD + i]) : vfma(vset(p->x[i + 1]), dx, vfma(vset(p->y[i + 1]), dy, vset(p->a[i + 1]))) * over;
    else for (uint32_t i = 0; i < parts.nparts; i++) f[parts.slot[i]] = parts.flat[i] ? two(ta->v[2][HEAD + i], tb->v[2][HEAD + i]) : vfma(two(p->x[i + 1], q->x[i + 1]), dx, vfma(two(p->y[i + 1], q->y[i + 1]), dy, two(p->a[i + 1], q->a[i + 1]))) * over;
    int done = w->fs->main(f, w->fs_consts, t);
    if (done == GONE) return;
    if (done == STUCK) { stuck(t->batch); return; }
    if (w->fs->kills) { mask &= ~(vi)f[w->at_kill]; if (!vbits(mask)) return; }
    Spot o; bool in = true;
    for (int h = 0; h < 2; h++) {
        const Quad *u = h ? b : a; size_t at = (size_t)u->y * (size_t)g->w + (size_t)u->x; in &= u->x + 1 < g->w && u->y + 1 < g->h;
        o.at[h * 4] = at; o.at[h * 4 + 1] = at + 1; o.at[h * 4 + 2] = at + (size_t)g->w; o.at[h * 4 + 3] = at + (size_t)g->w + 1;
    }
    o.whole = in;
    if (g->many) { shaded_samples(t, a, b, &o, mask, dx, dy); return; }
    if (w->late_z) { /* The shader had a say in it. */
        vf d = vset(0); vi s = viset(0); int bits = vbits(mask); if (w->at_depth >= 0) z = f[w->at_depth];
        if (w->test_z) { z = kept(z, g->depth_bits); for (int k = 0; k < 8; k++) if (bits >> k & 1) d[k] = g->depth[o.at[k]]; }
        if (w->test_s) for (int k = 0; k < 8; k++) if (bits >> k & 1) s[k] = g->stencil[o.at[k]];
        vi pass;
        if (w->test_s && ta->front != tb->front) { vi lanes = (vi)two(1, 0) != 0, p1 = tested(w, ta->front, mask & lanes, z, &d, &s), p2 = tested(w, tb->front, mask & ~lanes, z, &d, &s); pass = p1 | p2; }
        else pass = tested(w, ta->front, mask, z, &d, &s);
        if (w->write_z) for (int k = 0; k < 8; k++) if (bits >> k & 1) g->depth[o.at[k]] = d[k];
        if (w->test_s) for (int k = 0; k < 8; k++) if (bits >> k & 1) g->stencil[o.at[k]] = (uint8_t)s[k];
        mask = pass;
    }
    if (w->count) t->samples[w->query] += (uint64_t)__builtin_popcount((unsigned)vbits(mask));
    EACH_COLOR(w, d) { vf c[4] = COLOR_OF(d, f); merge(d, &o, mask, c, d->t->rgba); }
}
void flush_quads(Thread *t) {
    if (!t->holds) return;
    t->holds = false; Quad none = t->held; none.mask = none.cover = 0; shade(t, &t->held, &none);
}
INL void quad(Thread *t, const Tri *tri, Planes *p, int x, int y, uint32_t mask, uint32_t cover) {
    Quad q = {tri, p, x, y, mask, cover};
    if (t->holds && t->held.x == x && t->held.y == y) flush_quads(t); /* One above the other: in turn. */
    if (!t->holds) { t->held = q; t->holds = true; return; }
    t->holds = false; shade(t, &t->held, &q);
}

/* Whether the draw is plain, with its colour in `t->solid`. */
static bool solid(Thread *t, const Draw *w) {
    if (!w->plain) return false;
    if (t->solid_of != w) {
        vf *f = t->frame; f[w->at_kill] = vset(0); if (w->fs->main(f, w->fs_consts, t) != RAN) return false;
        vf k = vset(255), half = vset(.5f), c[4] = COLOR_OF(w, f); for (int j = 0; j < 4; j++) c[j] = vclamp01(c[j]) * k + half;
        vi out = vtoi(c[0]) | vtoi(c[1]) << 8 | vtoi(c[2]) << 16 | (vi)((vu)vtoi(c[3]) << 24); t->solid = (uint32_t)out[0]; t->solid_of = w;
    }
    flush_quads(t); /* What is below it comes first. */
    return true;
}
/* A row of eight pixels, those of `bits`. */
INL void fill_row(const Thread *t, const Target *g, int x, int y, int bits) {
    uint8_t *to = g->rgba + ((size_t)y * (size_t)g->w + (size_t)x) * 4;
    if (bits == 255) { vi c = viset((int)t->solid); memcpy(to, &c, 32); return; }
    for (int k = 0; k < 8; k++) if (bits >> k & 1) memcpy(to + k * 4, &t->solid, 4);
}

/* -- triangles -------------------------------------------------------------------------------------------- */

static void draw_tri_samples(Thread *t, const Tri *tri, int tile_x, int tile_y) {
    const Draw *w = tri->d; const int *clip = tri->point ? w->point_clip : w->clip; const int32_t *X = tri->x, *Y = tri->y;
    /* The box of pixels of which a sample can be inside. */
    int lx = X[0], hx = X[0], ly = Y[0], hy = Y[0];
    for (int i = 1; i < 3; i++) { if (X[i] < lx) lx = X[i]; if (X[i] > hx) hx = X[i]; if (Y[i] < ly) ly = Y[i]; if (Y[i] > hy) hy = Y[i]; }
    int left = (lx + 1) >> 4, right = ((hx - 2) >> 4) + 1, bottom = (ly + 1) >> 4, top = ((hy - 2) >> 4) + 1;
    if (left < clip[0]) left = clip[0];
    if (left < tile_x) left = tile_x;
    if (bottom < clip[1]) bottom = clip[1];
    if (bottom < tile_y) bottom = tile_y;
    if (right > clip[2]) right = clip[2];
    if (right > tile_x + TILE) right = tile_x + TILE;
    if (top > clip[3]) top = clip[3];
    if (top > tile_y + TILE) top = tile_y + TILE;
    if (left >= right || bottom >= top) return;
    int x0 = left & ~7, y0 = bottom & ~1, wide = right - x0, high = top - y0;
    /* Edges that cross this box, from the middle of its first pixel. Inside is 0 or more. */
    int32_t e0[3], ex[3], ey[3], off[3][SAMPLES], least[3], most_[3]; int n = 0; bool flipped = w->t->flipped;
    int sy_[SAMPLES]; vf zdx[SAMPLES]; for (int s = 0; s < SAMPLES; s++) { sy_[s] = flipped ? -SAMPLE_Y[s] : SAMPLE_Y[s]; zdx[s] = vset((float)SAMPLE_X[s] * .0625f); }
    for (int i = 0; i < 3; i++) {
        int k = i == 2 ? 0 : i + 1; int32_t dx = X[k] - X[i], dy = Y[k] - Y[i];
        bool inclusive = dy < 0 || (dy == 0 && (flipped ? dx < 0 : dx > 0));
        int64_t e = (int64_t)dx * (y0 * 16 + 8 - Y[i]) - (int64_t)dy * (x0 * 16 + 8 - X[i]) - !inclusive, sx = -(int64_t)dy * 16, sy = (int64_t)dx * 16;
        int64_t low = e + (sx < 0 ? sx * (wide - 1) : 0) + (sy < 0 ? sy * (high - 1) : 0), most = e + (sx > 0 ? sx * (wide - 1) : 0) + (sy > 0 ? sy * (high - 1) : 0);
        int32_t lo = INT32_MAX, hi = INT32_MIN; for (int s = 0; s < SAMPLES; s++) { int32_t o = dx * sy_[s] - dy * SAMPLE_X[s]; off[n][s] = o; if (o < lo) lo = o; if (o > hi) hi = o; }
        if (most + hi < 0) return;
        if (low + lo >= 0) continue;
        least[n] = lo; most_[n] = hi;
        e0[n] = (int32_t)e; ex[n] = (int32_t)sx; ey[n++] = (int32_t)sy;
    }
    bool rows = w->late_z ? w->probe : w->test_z || w->test_s; Planes *p = NULL;
    vi along[3]; for (int i = 0; i < n; i++) along[i] = STEPS * ex[i];
    for (int y = y0; y < top; y += 8) {
        int from = bottom > y ? bottom - y : 0, to = top - y < 8 ? top - y : 8;
        for (int x = x0; x < right; x += 8) {
            vi e[3]; bool out = false; int m = 0, edge[3] = {0, 0, 0}; int32_t ins[3] = {0, 0, 0};
            for (int i = 0; i < n; i++) {
                int32_t at = e0[i] + (x - x0) * ex[i] + (y - y0) * ey[i], a7 = ex[i] * 7, b7 = ey[i] * (to - 1);
                if (at + (a7 > 0 ? a7 : 0) + (b7 > 0 ? b7 : 0) + most_[i] < 0) { out = true; break; }
                if (at + (a7 < 0 ? a7 : 0) + (b7 < 0 ? b7 : 0) + least[i] >= 0) continue;
                e[m] = along[i] + at; edge[m] = i; ins[m++] = ey[i];
            }
            if (out) continue;
            int across = 255; if (x < left) across &= 255 << (left - x); if (x + 8 > right) across &= 255 >> (x + 8 - right);
            uint8_t bits[SAMPLES][8]; uint32_t any = 0; vf dx = vtof(STEPS + x) + vset(.5f) - vset(tri->x0); memset(bits, 0, sizeof bits);
            for (int r = from; r < to; r++) {
                int b[SAMPLES]; vi in = viset(0), some = viset(0);
                for (int i = 0; i < m; i++) { vi v = e[i] + ins[i] * r; in |= v + least[edge[i]]; some |= v + most_[edge[i]]; }
                int all = across & ~vbits(in), touched = across & ~vbits(some); if (!touched) continue;
                for (int s = 0; s < SAMPLES; s++) {
                    b[s] = all; if (touched == all) continue;
                    vi v = viset(0); for (int i = 0; i < m; i++) v |= e[i] + ins[i] * r + off[edge[i]][s];
                    b[s] = across & ~vbits(v);
                }
                float dy = (float)(y + r) + .5f - tri->y0;
                for (int s = 0; s < SAMPLES; s++) {
                    if (b[s] && rows) b[s] = test_row(w, tri->front, x, y + r, b[s], depth_at(vset(tri->zx), dx + zdx[s], vset(tri->zy), vset(dy + (float)sy_[s] * .0625f), vset(tri->z0)), s);
                    bits[s][r] = (uint8_t)b[s]; any |= (uint32_t)b[s];
                }
            }
            if (!any) continue;
            if (!w->colors && !w->late_z) { if (w->count) for (int r = 0; r < 8; r++) t->samples[w->query] += (uint64_t)__builtin_popcount(bits[0][r] | bits[1][r] | bits[2][r] | bits[3][r]); continue; } /* Only depth. */
            if (solid(t, w)) { /* Only pixels that some samples miss still need theirs. */
                any = 0;
                for (int r = from; r < to; r++) {
                    int all = bits[0][r] & bits[1][r] & bits[2][r] & bits[3][r]; if (!all) { any |= (uint32_t)(bits[0][r] | bits[1][r] | bits[2][r] | bits[3][r]); continue; }
                    fill_row(t, w->t, x, y + r, all); uint8_t *split = w->t->split + (size_t)(y + r) * (size_t)w->t->w + (size_t)x;
                    if (all == 255) memset(split, 0, 8); else for (int k = 0; k < 8; k++) if (all >> k & 1) split[k] = 0;
                    if (w->count) t->samples[w->query] += (uint64_t)__builtin_popcount((unsigned)all);
                    for (int s = 0; s < SAMPLES; s++) { bits[s][r] &= (uint8_t)~all; any |= bits[s][r]; }
                }
                if (!any) continue;
            }
            if (!p) { p = &t->planes[t->plane ^= 1]; plan(p, tri, w->parts); }
            for (int r = 0; r < 8; r += 2) for (int k = 0; k < 8; k += 2) {
                uint32_t cover = 0; for (int s = 0; s < SAMPLES; s++) cover |= ((uint32_t)bits[s][r] >> k & 3) << (4 * s) | ((uint32_t)bits[s][r + 1] >> k & 3) << (4 * s + 2);
                if (cover) quad(t, tri, p, x + k, y + r, (cover | cover >> 4 | cover >> 8 | cover >> 12) & 15, cover);
            }
        }
    }
}
void draw_tri(Thread *t, const Tri *tri, int tile_x, int tile_y) {
    const Draw *w = tri->d; if (w->t->many) { draw_tri_samples(t, tri, tile_x, tile_y); return; }
    const int *clip = tri->point ? w->point_clip : w->clip; const int32_t *X = tri->x, *Y = tri->y;
    /* The box of pixels whose middle can be inside. */
    int lx = X[0], hx = X[0], ly = Y[0], hy = Y[0];
    for (int i = 1; i < 3; i++) { if (X[i] < lx) lx = X[i]; if (X[i] > hx) hx = X[i]; if (Y[i] < ly) ly = Y[i]; if (Y[i] > hy) hy = Y[i]; }
    int left = (lx + 7) >> 4, right = ((hx - 8) >> 4) + 1, bottom = (ly + 7) >> 4, top = ((hy - 8) >> 4) + 1;
    if (left < clip[0]) left = clip[0];
    if (left < tile_x) left = tile_x;
    if (bottom < clip[1]) bottom = clip[1];
    if (bottom < tile_y) bottom = tile_y;
    if (right > clip[2]) right = clip[2];
    if (right > tile_x + TILE) right = tile_x + TILE;
    if (top > clip[3]) top = clip[3];
    if (top > tile_y + TILE) top = tile_y + TILE;
    if (left >= right || bottom >= top) return;
    int x0 = left & ~7, y0 = bottom & ~1, wide = right - x0, high = top - y0;
    /* Edges that cross this box, from the middle of its first pixel. Inside is 0 or more. */
    int32_t e0[3], ex[3], ey[3]; int n = 0; bool flipped = w->t->flipped;
    for (int i = 0; i < 3; i++) {
        int k = i == 2 ? 0 : i + 1; int32_t dx = X[k] - X[i], dy = Y[k] - Y[i];
        bool inclusive = dy < 0 || (dy == 0 && (flipped ? dx < 0 : dx > 0));
        int64_t e = (int64_t)dx * (y0 * 16 + 8 - Y[i]) - (int64_t)dy * (x0 * 16 + 8 - X[i]) - !inclusive, sx = -(int64_t)dy * 16, sy = (int64_t)dx * 16;
        int64_t low = e + (sx < 0 ? sx * (wide - 1) : 0) + (sy < 0 ? sy * (high - 1) : 0), most = e + (sx > 0 ? sx * (wide - 1) : 0) + (sy > 0 ? sy * (high - 1) : 0);
        if (most < 0) return;
        if (low >= 0) continue;
        e0[n] = (int32_t)e; ex[n] = (int32_t)sx; ey[n++] = (int32_t)sy;
    }
    bool rows = w->late_z ? w->probe : w->test_z || w->test_s; Planes *p = NULL;
    vi along[3]; for (int i = 0; i < n; i++) along[i] = STEPS * ex[i];
    for (int y = y0; y < top; y += 8) {
        int from = bottom > y ? bottom - y : 0, to = top - y < 8 ? top - y : 8;
        for (int x = x0; x < right; x += 8) {
            vi e[3]; bool out = false; int m = 0; int32_t ins[3] = {0, 0, 0};
            for (int i = 0; i < n; i++) {
                int32_t at = e0[i] + (x - x0) * ex[i] + (y - y0) * ey[i], a7 = ex[i] * 7, b7 = ey[i] * (to - 1);
                if (at + (a7 > 0 ? a7 : 0) + (b7 > 0 ? b7 : 0) < 0) { out = true; break; }
                if (at + (a7 < 0 ? a7 : 0) + (b7 < 0 ? b7 : 0) >= 0) continue;
                e[m] = along[i] + at; ins[m++] = ey[i];
            }
            if (out) continue;
            int across = 255; if (x < left) across &= 255 << (left - x); if (x + 8 > right) across &= 255 >> (x + 8 - right);
            uint8_t bits[8]; uint32_t any = 0; vf dx = vtof(STEPS + x) + vset(.5f) - vset(tri->x0);
            for (int r = 0; r < 8; r++) {
                bits[r] = 0; if (r < from || r >= to) continue;
                int b = across;
                if (m == 1) b &= ~vbits(e[0] + ins[0] * r); else if (m == 2) b &= ~vbits((e[0] + ins[0] * r) | (e[1] + ins[1] * r)); else if (m == 3) b &= ~vbits((e[0] + ins[0] * r) | (e[1] + ins[1] * r) | (e[2] + ins[2] * r));
                if (b && rows) b = test_row(w, tri->front, x, y + r, b, depth_at(vset(tri->zx), dx, vset(tri->zy), vset((float)(y + r) + .5f - tri->y0), vset(tri->z0)), 0);
                bits[r] = (uint8_t)b; any |= (uint32_t)b;
            }
            if (!any) continue;
            if (!w->colors && !w->late_z) { if (w->count) for (int r = 0; r < 8; r++) t->samples[w->query] += (uint64_t)__builtin_popcount(bits[r]); continue; } /* Only depth. */
            if (solid(t, w)) { for (int r = from; r < to; r++) if (bits[r]) { fill_row(t, w->t, x, y + r, bits[r]); if (w->count) t->samples[w->query] += (uint64_t)__builtin_popcount(bits[r]); } continue; }
            if (!p) { p = &t->planes[t->plane ^= 1]; plan(p, tri, w->parts); }
            for (int r = 0; r < 8; r += 2) {
                uint32_t a = bits[r], b = bits[r + 1]; if (!(a | b)) continue;
                for (int k = 0; k < 8; k += 2) { uint32_t q = (a >> k & 3) | (b >> k & 3) << 2; if (q) quad(t, tri, p, x + k, y + r, q, 0); }
            }
        }
    }
}
#include "end.h"
