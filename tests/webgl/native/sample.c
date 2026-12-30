/* The short ways to read a texture (bytes.h) against the general one: random sizes, wraps, filters and coordinates, sRGB and shadow maps. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "fwgl.h"
static uint32_t seed = 9;
static uint32_t rnd(uint32_t m) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed % m; }
static float rf(float a, float b) { return a + (b - a) * (float)rnd(1 << 20) / (1 << 20); }
static float level_of(float x) { return x <= 0 ? 0 : 255 * (x <= .0031308f ? 12.92f * x : 1.055f * powf(x, 1 / 2.4f) - .055f); }
int main(int argc, char **argv) {
    int cases = argc > 1 ? atoi(argv[1]) : 1000, bad = 0; long quick = 0, all = 0; double worst = 0; sample_tables(); vf order[K_FIXED] = {{0}}; static const uint32_t wraps[] = {10497, 33071}, mins[] = {9728, 9729, 9984, 9985, 9986, 9987};
    for (int c = 0; c < cases; c++) {
        bool shadow = rnd(4) == 0, srgb = !shadow && rnd(2), flipped = rnd(2); uint32_t w = 1 + rnd(rnd(2) ? 70 : 5), h = 1 + rnd(rnd(2) ? 70 : 5); Surface lv[8]; Unit u = {.s = {.wrap = {wraps[rnd(2)], wraps[rnd(2)], 10497}, .min_lod = rnd(5) ? -1000 : .7f, .max_lod = rnd(5) ? 1000 : 1.4f}};
        u.s.min = shadow ? mins[rnd(2)] : mins[rnd(6)]; u.s.mag = shadow ? u.s.min : mins[rnd(2)]; u.mips = u.s.min >= 9984; u.two = u.s.min >= 9986; u.linear_mag = u.s.mag == 9729; u.linear_min = u.s.min == 9729 || u.s.min == 9985 || u.s.min == 9987; u.func = shadow ? 512 + rnd(8) : 0; u.shadow = shadow;
        for (uint32_t k = 0, a = w, b = h; k < 8; k++, a = a > 1 ? a / 2 : 1, b = b > 1 ? b / 2 : 1) {
            size_t n = (size_t)a * b; lv[k] = (Surface){.w = a, .h = b, .d = 1, .store = shadow ? 3 : 0, .channels = 4, .srgb = srgb, .kind = 5126, .depth_bits = rnd(2) ? 24 : 32, .rgba = malloc(n * 4), .depth = malloc(n * 4)};
            for (size_t i = 0; i < n * 4; i++) lv[k].rgba[i] = (uint8_t)rnd(256);
            for (size_t i = 0; i < n; i++) lv[k].depth[i] = (float)rnd(9) / 8;
            u.levels[k] = &lv[k]; u.levels_known = u.chain = k + 1; if (a == 1 && b == 1) break;
        }
        static const int lanes[2][4] = {{1, 0, 2, 0}, {3, 2, 2, 0}}; for (int k = 0; k < 4; k++) order[K_DX1 + k] = (vf)viset(lanes[flipped][k]);
        const Unit *units[1][4] = {{&u}}; static Thread room, *t = &room; t->units = units; t->order = order; Look l = {.shadow = shadow, .kind = 5126, .how = rnd(3) == 0};
        for (int q = 0; q < 20; q++) {
            vf area[AREA] = {{0}}, got[2][4]; float x = rf(-2, 2), y = rf(-2, 2), step = rf(0, 3) / (float)(w > h ? w : h) * (rnd(3) ? 1 : 6), turn = rf(0, 6); if (!rnd(9)) x = rnd(2) ? 0 : 1; if (!rnd(40)) y = rnd(2) ? NAN : 1e30f;
            for (int k = 0; k < 8; k++) { float i = (float)(k & 1) + (float)(k >> 2) * 2, j = (float)(k >> 1 & 1); area[0][k] = x + (i * cosf(turn) - j * sinf(turn)) * step; area[1][k] = y + (i * sinf(turn) + j * cosf(turn)) * step; area[3][k] = l.how ? rf(-1, 5) : rnd(3) ? 0 : rf(-1, 1); area[4][k] = (float)rnd(17) / 16; }
            if (l.how && rnd(2)) area[3] = vset(area[3][0]);
            for (int k = 0; k < 2; k++) { u.plain = k; vf a[AREA]; memcpy(a, area, sizeof a); sample_call(a, &l, t); memcpy(got[k], a + RESULT, sizeof got[k]); }
            all++; if (y != y) continue; /* Any texel will do. */
            quick += memcmp(got[0], got[1], sizeof got[0]) != 0;
            for (int k = 0; k < 8; k++) for (int j = 0; j < 4; j++) {
                float a = got[0][j][k], b = got[1][j][k]; double off = shadow ? fabsf(a - b) * 255 : srgb && j < 3 ? fabsf(level_of(a) - level_of(b)) : fabsf(a - b) * 255; if (off > worst) worst = off;
                if (!(off < .25)) { if (bad++ < 9) printf("case %d: %ux%u srgb %d shadow %d min %u mag %u how %u lane %d.%d at %g,%g: %g, not %g\n", c, w, h, srgb, shadow, u.s.min, u.s.mag, l.how, k, j, area[0][k], area[1][k], b, a); }
            }
        }
        for (uint32_t k = 0; k < u.chain; k++) { free(lv[k].rgba); free(lv[k].depth); }
    }
    printf("%ld lookups, %ld not to the last bit, at most %.3f of a colour level off, %d wrong\n", all, quick, worst, bad); return bad != 0;
}
#include "end.h"
