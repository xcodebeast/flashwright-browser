#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>
#include "fwgl.h"
uint64_t fwgl_open(uint32_t); void fwgl_close(uint64_t); uint32_t fwgl_program(uint64_t, const uint32_t *, uint64_t); void fwgl_begin(uint64_t); void fwgl_buffer(uint64_t, uint32_t, const uint8_t *, uint64_t);
void fwgl_texture(uint64_t, uint32_t, const uint32_t *, uint64_t); void fwgl_surface(uint64_t, uint32_t, uint32_t, const uint32_t *, uint64_t, uint8_t *, uint64_t, float *, uint64_t, float *, uint64_t, uint8_t *, uint64_t);
uint32_t fwgl_run(uint64_t, const uint32_t *, uint64_t, uint32_t, uint64_t, uint32_t *, uint64_t);
static uint32_t W[1 << 20]; static size_t n; static void w(uint32_t x) { W[n++] = x; } static void f(float x) { memcpy(&W[n++], &x, 4); }
static uint32_t seed = 7; static uint32_t rnd(uint32_t m) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed % m; } static float rf(float a, float b) { return a + (b - a) * (float)rnd(1 << 20) / (1 << 20); }
static void ins(uint32_t op, uint32_t d, uint32_t a, uint32_t b, uint32_t c) { w(op); w(d); w(a); w(b); w(c); }
static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6; }
static void program(uint64_t s, uint32_t serial, int kind) { /* 0 colour, 1 colour with discard below .5 alpha */
    n = 0; w(serial);
    w(0); w(33); for (int k = 0; k < 33; k++) f(k == 1); w(8); for (uint32_t k = 0; k < 4; k++) ins(MOV, 2 + k, 21 + k, 0, 0); for (uint32_t k = 0; k < 4; k++) ins(MOV, 29 + k, 25 + k, 0, 0); w(0); w(0);
    w(0); w(30); for (int k = 0; k < 30; k++) f(k == 1 ? 1 : k == 29 ? .5f : 0); w(kind ? 7 : 4); for (uint32_t k = 0; k < 4; k++) ins(MOV, 25 + k, 21 + k, 0, 0); if (kind) { ins(LT, 20, 24, 29, 0); ins(MAX, 10, 10, 20, 0); ins(STOP, 0, 10, 0, 0); } w(0); w(0);
    w(25); w(5126); for (int k = 1; k < 6; k++) { w(2); w(0); } w(2); w(0); w(21); w(4); w(1); w(0); w(1); w(25); w(4); w(1); w(0); w(1); w(29); w(21); w(4); w(0); w(0); w(0);
    printf("program %u: %u\n", serial, fwgl_program(s, W, n));
}
typedef struct { float p[4], c[4]; } V;
static uint32_t state_at, attrs_at, units_at;
static void data(uint32_t many) { w(1); w(many); }
static void state(int W_, int H_, uint32_t flags, uint32_t func, uint32_t src, uint32_t dst) { data(39); state_at = (uint32_t)n; size_t e = n + 39; w(flags); w(0); w(0); w((uint32_t)W_); w((uint32_t)H_); for (int k = 0; k < 4; k++) w(0); f(0); f(1); w(func); w(src); w(dst); w(src); w(dst); w(32774); w(32774); for (int k = 0; k < 4; k++) f(0); w(1029); f(0); f(0); for (int k = 0; k < 2; k++) { w(519); w(0); w(255); w(255); w(7680); w(7680); w(7680); } if (n != e) abort(); }
static void attrs(void) { data(208); attrs_at = (uint32_t)n; for (int k = 0; k < 16; k++) { w(k < 2 ? 5 : 0); w(4); w(5126); w(0); w(0); w(32); w((uint32_t)k * 16); w(0); w(k < 2); for (int c = 0; c < 4; c++) f(c == 3); } data(0); units_at = (uint32_t)n; }
static void draw(uint32_t serial, uint32_t mode, uint32_t first, uint32_t count) { w(4); w(14); w(serial); w(state_at); w(attrs_at); w(units_at); w(0); w(0); w(mode); w(first); w(count); w(0); w(0); w(1); w(0); w(1); }
static void target(void) { w(2); w(33); w(1); w(0); w(0); w(0); w(1); w(0); w(0); w(0); w(1); w(0); w(0); w(0); w(1); for (int k = 0; k < 20; k++) w(0); }
static void clear(int W_, int H_) { w(3); w(14); w(0); w(0); w((uint32_t)W_); w((uint32_t)H_); w(7); w(15); f(0); f(0); f(0); f(0); f(1); w(0); w(255); w(1); }
int main(int argc, char **argv) {
    int bad = 0; enum { X = 333, Y = 211 }; static uint8_t rgba[2][X * Y * 4], st[X * Y]; static float dep[2][X * Y]; uint64_t s[2] = {fwgl_open(1), fwgl_open(4)};
    for (int k = 0; k < 2; k++) { program(s[k], 1, 0); program(s[k], 2, 1); }
    int cases = argc > 1 ? atoi(argv[1]) : 60;
    for (int t = 0; t < cases; t++) {
        /* A mesh of a jittered grid larger than the view: every pixel is covered once. With z and w that differ. */
        enum { G = 24 }; static V v[G * G * 6]; static float gx[G + 1][G + 1], gy[G + 1][G + 1], gw[G + 1][G + 1]; int m = 0; bool persp = t & 1; int kind = t % 6;
        for (int j = 0; j <= G; j++) for (int i = 0; i <= G; i++) { float jit = kind == 5 ? 0 : .024f; gx[j][i] = -1.2f + 2.4f * (float)i / G + rf(-jit, jit); gy[j][i] = -1.2f + 2.4f * (float)j / G + rf(-jit, jit); gw[j][i] = persp ? rf(.5f, 3) : 1; }
        for (int j = 0; j < G; j++) for (int i = 0; i < G; i++) { static const int o[6][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}}; for (int k = 0; k < 6; k++) { int a = i + o[k][0], b = j + o[k][1]; float ww = gw[b][a]; v[m++] = (V){{gx[b][a] * ww, gy[b][a] * ww, 0, ww}, {.2f, .2f, .2f, .2f}}; } }
        for (int k = 0; k < 2; k++) {
            n = 0; target(); clear(X, Y); state(X, Y, 2 | 4 | 8 | 32 | 15 << 9, 519, 1, 1); attrs(); draw(1, 4, 0, (uint32_t)m); memset(rgba[k], 9, sizeof rgba[k]);
            uint32_t info[8] = {X, Y, 1, 0, 4, 0, 5126, 24}, counts[1]; fwgl_begin(s[k]); fwgl_buffer(s[k], 5, (uint8_t *)v, sizeof v); fwgl_surface(s[k], 1, 0, info, 8, rgba[k], sizeof rgba[k], NULL, 0, dep[k], X * Y, st, X * Y);
            uint32_t r = fwgl_run(s[k], W, n, 0, 5000000000ull, counts, 1); int no = 0, many = 0; for (int i = 0; i < X * Y; i++) { no += rgba[k][i * 4] == 0; many += rgba[k][i * 4] > 51; }
            if (r || no || many || counts[0] != X * Y) { printf("case %d session %d: returned %u, %d pixels missed, %d covered twice, %u samples of %d\n", t, k, r, no, many, counts[0], X * Y); bad++; }
        }
        /* Random triangles, some behind the viewer, with depth, blending and discard: one thread and four give the same. */
        m = 0; int tris = 1 + (int)rnd(900); for (int k = 0; k < tris * 3 && m < G * G * 6; k++) { float ww = rf(-.3f, 2); v[m++] = (V){{rf(-2, 2) * (rnd(9) ? 1 : 40), rf(-2, 2), rf(-1.5f, 1.5f), ww}, {rf(0, 1), rf(0, 1), rf(0, 1), rf(0, 1)}}; }
        for (int k = 0; k < 2; k++) {
            n = 0; target(); clear(X, Y); attrs(); for (int q = 0; q < 3; q++) { static const uint32_t fl[] = {2 | 4 | 32, 2 | 4 | 8 | 16 | 32, 2 | 8 | 32}; uint32_t md = (uint32_t)(t + q) % 7; state(X, Y, fl[(t + q) % 3] | 15 << 9, q ? 515 : 513, 770, 771); draw(1 + ((t + q) & 1), md, (uint32_t)(m / 9 * 3 * q), (uint32_t)(m / 9 * 3)); }
            uint32_t info[8] = {X, Y, 1, 0, 4, 0, 5126, 24}, counts[1]; fwgl_begin(s[k]); fwgl_buffer(s[k], 5, (uint8_t *)v, sizeof v); fwgl_surface(s[k], 1, 0, info, 8, rgba[k], sizeof rgba[k], NULL, 0, dep[k], X * Y, st, X * Y);
            uint32_t r = fwgl_run(s[k], W, n, 0, 5000000000ull, counts, 1); if (r) { printf("case %d: returned %u\n", t, r); bad++; }
        }
        if (memcmp(rgba[0], rgba[1], sizeof rgba[0]) || memcmp(dep[0], dep[1], sizeof dep[0])) { printf("case %d: threads differ\n", t); bad++; }
        /* Depth first, then colour where the depth is equal: the same pixels whether the shader may discard or not. */
        for (int k = 0; k < m; k++) v[k].c[3] = 1;
        for (int k = 0; k < 2; k++) {
            n = 0; target(); clear(X, Y); attrs(); state(X, Y, 2 | 4 | 32, 513, 1, 0); draw(1, 4, 0, (uint32_t)(m / 3 * 3)); state(X, Y, 2 | 32 | 15 << 9, 514, 1, 0); draw(1 + (uint32_t)k, 4, 0, (uint32_t)(m / 3 * 3));
            uint32_t info[8] = {X, Y, 1, 0, 4, 0, 5126, 24}, counts[1]; fwgl_begin(s[1]); fwgl_buffer(s[1], 5, (uint8_t *)v, sizeof v); fwgl_surface(s[1], 1, 0, info, 8, rgba[k], sizeof rgba[k], NULL, 0, dep[k], X * Y, st, X * Y);
            uint32_t r = fwgl_run(s[1], W, n, 0, 5000000000ull, counts, 1); int no = 0; for (int i = 0; i < X * Y; i++) no += dep[k][i] < 1 && !rgba[k][i * 4 + 3]; if (r || no) { printf("case %d: returned %u, %d pixels lost to an equal depth\n", t, r, no); bad++; }
        }
        if (memcmp(rgba[0], rgba[1], sizeof rgba[0])) { printf("case %d: a discard changes equal depths\n", t); bad++; }
    }
    printf("%d cases, %d wrong\n", cases, bad);
    if (argc > 2) { /* Speed: a full screen of the mesh. */
        enum { BX = 1024, BY = 768 }; uint8_t *c = aligned_alloc(64, BX * BY * 4); float *d = aligned_alloc(64, BX * BY * 4); static V v[60000]; int m = 0; for (int k = 0; k < 20000; k++) { float x = rf(-1, 1), y = rf(-1, 1), z = rf(-1, 1); for (int q = 0; q < 3; q++) v[m++] = (V){{x + rf(-.05f, .05f), y + rf(-.05f, .05f), z, 1}, {rf(0, 1), rf(0, 1), rf(0, 1), 1}}; }
        for (int k = 0; k < 2; k++) { double t0 = ms(), c0 = (double)clock(); for (int q = 0; q < 20; q++) { n = 0; target(); clear(BX, BY); state(BX, BY, 2 | 4 | 32 | 15 << 9, 513, 1, 0); attrs(); draw(1, 4, 0, 60000); uint32_t info[8] = {BX, BY, 1, 0, 4, 0, 5126, 24}, counts[1]; fwgl_begin(s[k]); fwgl_buffer(s[k], 5, (uint8_t *)v, sizeof v); fwgl_surface(s[k], 1, 0, info, 8, c, BX * BY * 4, NULL, 0, d, BX * BY, NULL, 0); fwgl_run(s[k], W, n, 0, 5000000000ull, counts, 1); if (!q) printf("%u samples ", counts[0]); } printf("20000 triangles: %.2f ms, %.2f ms of processor\n", (ms() - t0) / 20, ((double)clock() - c0) / 20 / CLOCKS_PER_SEC * 1e3); }
    }
    fwgl_close(s[0]); fwgl_close(s[1]); return bad != 0;
}
#include "end.h"
