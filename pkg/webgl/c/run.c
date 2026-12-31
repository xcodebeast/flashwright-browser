/* Flashwright: draws a batch of commands that native.blood recorded. The draws up to a change of target or a limit are a pass: first its
 * triangles are made and sorted into tiles, in chunks, then each tile is filled, taking the chunks in order. Both steps are shared among a
 * few threads, which start with the first batch that is worth it. */
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <time.h>
#include "system.h"
#if defined(__x86_64__)
/* Before `fwgl.h`, which lets the compiler use AVX2 for everything after it. Asks the processor itself:
 * `__builtin_cpu_supports("f16c")` is false everywhere with the runtime library of some compilers. */
#include <cpuid.h>
static int fits(void) {
    unsigned a, b, c, d, kept, high; const unsigned need = bit_FMA | bit_F16C | bit_AVX | bit_OSXSAVE;
    if (!__get_cpuid(1, &a, &b, &c, &d) || (c & need) != need) return 0;
    __asm__("xgetbv" : "=a"(kept), "=d"(high) : "c"(0)); if ((kept & 6) != 6) return 0; /* The system keeps the wide registers. */
    return __get_cpuid_count(7, 0, &a, &b, &c, &d) && (b & bit_AVX2);
}
#else
static int fits(void) { return 1; }
#endif
#include "fwgl.h"

/* -- memory ----------------------------------------------------------------------------------------------- */

void *take(Arena *a, size_t n) {
    n = (n + 31) & ~(size_t)31;
    while (!a->now || a->now->used + n > a->now->cap) {
        if (a->now && a->now->next) { a->now = a->now->next; a->now->used = 64; continue; }
        size_t cap = n + 64 > 1 << 18 ? n + 64 : 1 << 18; Block *b = aligned_new(64, cap); if (!b) return NULL;
        b->cap = cap; b->used = 64; b->next = NULL;
        if (a->now) a->now->next = b; else a->first = b;
        a->now = b;
    }
    void *p = (uint8_t *)a->now + a->now->used; a->now->used += n; return p;
}
void arena_reset(Arena *a) { a->now = a->first; if (a->now) a->now->used = 64; }
void arena_free(Arena *a, size_t keep) {
    Block **at = &a->first; size_t sum = 0;
    while (*at) { Block *b = *at; if (sum + b->cap <= keep) { sum += b->cap; at = &b->next; } else { *at = b->next; aligned_free(b); } }
    arena_reset(a);
}

/* -- programs --------------------------------------------------------------------------------------------- */

typedef struct { uint32_t place, reg, rows, cols, whole; } AttrSlot;
typedef struct Program {
    uint32_t serial; Stage *vs, *fs; struct Program *next;
    uint32_t nattrs; AttrSlot attrs[16];
    uint32_t nparts; uint32_t from[MOST_PARTS], slot[MOST_PARTS]; uint8_t flat[MOST_PARTS]; /* Slots of the two frames. */
    vf *tmpl[2]; int32_t *given[2]; uint32_t nvalues; /* Constants that are always the same, and where the others are in a draw's values, or -1, or -18 to -20. */
    uint32_t color[MOST_COLORS], kind[MOST_COLORS]; int32_t pos[4], size; /* Where each output starts, and its family, or 0. */
    uint32_t ncaptured; uint32_t captured[MOST_PARTS];
} Program;

typedef struct { const uint32_t *p, *end; bool bad; } In;
static uint32_t word(In *i) { if (i->p >= i->end) { i->bad = true; return 0; } return *i->p++; }
static const uint32_t *words(In *i, size_t n) { if ((size_t)(i->end - i->p) < n) { i->bad = true; return NULL; } const uint32_t *p = i->p; i->p += n; return p; }

static void program_free(Program *p) {
    for (int k = 0; k < 2; k++) { aligned_free(p->tmpl[k]); free(p->given[k]); }
    if (p->vs) stage_free(p->vs);
    if (p->fs) stage_free(p->fs);
    free(p);
}
/* Registers an instruction reads, so that unused inputs cost nothing. */
static void note(uint8_t *used, uint32_t n, uint32_t r, uint32_t many) { for (uint32_t k = 0; k < many && r + k < n; k++) used[r + k] = 1; }
static void find_used(uint8_t *used, const Source *s) {
    for (uint32_t k = 0; k < s->ncode; k++) {
        const Ins *i = &s->code[k]; uint32_t n = s->nregs;
        if (i->op == SAMPLE || i->op == SIZE) { if (i->c < s->nlooks) { const Look *l = &s->looks[i->c]; note(used, n, l->unit, 1); note(used, n, l->at, 3); note(used, n, l->compare, 1); note(used, n, l->lod, 1); note(used, n, l->dx, 3); note(used, n, l->dy, 3); } continue; }
        note(used, n, i->a, 1); if (i->op != FILL) note(used, n, i->b, 1);
        if (i->op == SEL || i->op == MAD) note(used, n, i->c, 1);
        if ((i->op == LOAD || i->op == STORE) && i->c < s->nsteps) { const Steps *p = &s->steps[i->c]; if (i->op == STORE) note(used, n, p->mask, 1); for (uint32_t c = 0; c < p->count && c < n; c++) note(used, n, (i->op == LOAD ? i->a : i->dst) + c * p->stride, 1); }
    }
}
typedef struct { Source s; const uint32_t *seed; } Coded;
static Coded coded(In *in, bool vertex) {
    Coded c = {.s = {.vertex = vertex}}; c.s.per_draw = word(in);
    c.s.nregs = word(in); c.seed = words(in, c.s.nregs); c.s.seed = c.seed;
    c.s.ncode = word(in); c.s.code = (const Ins *)words(in, (size_t)c.s.ncode * 5);
    c.s.nsteps = word(in); c.s.steps = (const Steps *)words(in, (size_t)c.s.nsteps * 3);
    c.s.nlooks = word(in); c.s.looks = (const Look *)words(in, (size_t)c.s.nlooks * 13);
    if (c.s.nregs < 21 || c.s.nregs > 1 << 20 || c.s.per_draw > c.s.ncode) in->bad = true;
    return c;
}
static bool constants(Program *p, int k, const Stage *s, const uint32_t *seed, const int32_t *at) {
    p->tmpl[k] = aligned_new(32, (K_FIXED + s->nconsts) * sizeof(vf)); if (!p->tmpl[k]) return false;
    p->given[k] = malloc((s->nconsts + 1) * 4); if (!p->given[k]) return false;
    memset(p->tmpl[k], 0, K_FIXED * sizeof(vf));
    for (uint32_t c = 0; c < s->nconsts; c++) {
        const Constant *q = &s->consts[c]; p->given[k][c] = q->given ? -1 : q->v >= 18 && q->v <= 20 ? -(int32_t)q->v : at[q->v];
        p->tmpl[k][K_FIXED + c] = (vf)viset((int32_t)(q->given ? q->v : seed[q->v]));
    }
    return true;
}
/* NULL when it can't be compiled. */
static Program *program_new(In *in) {
    Program *p = calloc(1, sizeof *p); if (!p) return NULL;
    p->serial = word(in); Coded c[2]; c[0] = coded(in, true); c[1] = coded(in, false);
    for (int k = 0; k < MOST_COLORS; k++) { p->color[k] = word(in); p->kind[k] = word(in); }
    p->nattrs = word(in); if (p->nattrs > 16) in->bad = true;
    const uint32_t *attrs = words(in, in->bad ? 0 : p->nattrs * 5); uint32_t nvary = word(in); const uint32_t *vary = words(in, (size_t)nvary * 4);
    p->ncaptured = word(in); const uint32_t *captured = words(in, p->ncaptured); uint32_t nranges = word(in); const uint32_t *ranges = words(in, (size_t)nranges * 3);
    int32_t *at[2] = {NULL, NULL}; uint8_t *used = NULL; uint32_t *ins = NULL, *outs = NULL;
    if (in->bad || p->ncaptured > MOST_PARTS) goto fail;
    uint32_t nv = c[0].s.nregs, nf = c[1].s.nregs; for (int k = 0; k < MOST_COLORS; k++) if (p->color[k] >= nf || nf - p->color[k] < 4) goto fail;
    for (int k = 0; k < 2; k++) { at[k] = malloc(c[k].s.nregs * 4); if (!at[k]) goto fail; memset(at[k], -1, c[k].s.nregs * 4); }
    for (uint32_t i = 0; i < nranges; i++) { const uint32_t *r = ranges + i * 3; if (r[0] > 1 || r[2] > c[r[0]].s.nregs || r[1] > c[r[0]].s.nregs - r[2]) goto fail; for (uint32_t j = 0; j < r[2]; j++) at[r[0]][r[1] + j] = (int32_t)p->nvalues++; }
    used = calloc(nf, 1); ins = malloc((nv + nf + 32) * 4); outs = malloc((nv + nf + 32) * 4); if (!used || !ins || !outs) goto fail;
    /* Vertices. */
    uint32_t n = 0, m = 0; ins[n++] = 12; ins[n++] = 13;
    if (attrs) memcpy(p->attrs, attrs, p->nattrs * sizeof(AttrSlot));
    for (uint32_t i = 0; i < p->nattrs; i++) { AttrSlot *a = &p->attrs[i]; if (a->rows > 4 || a->cols > 4 || a->place + a->cols > 16 || a->reg > nv || a->rows * a->cols > nv - a->reg) goto fail; for (uint32_t j = 0; j < a->rows * a->cols; j++) ins[n++] = a->reg + j; }
    find_used(used, &c[1].s);
    for (uint32_t r = 2; r < 6; r++) outs[m++] = r;
    outs[m++] = 11; uint32_t nfs = 0; uint32_t *fins = ins + n; static const uint32_t own[] = {6, 7, 8, 9, 14, 15, 16}; fins[nfs++] = 10;
    for (size_t i = 0; i < sizeof own / 4; i++) if (used[own[i]]) fins[nfs++] = own[i];
    for (uint32_t i = 0; i < nvary; i++) for (uint32_t j = 0; j < vary[i * 4 + 2]; j++) {
        uint32_t a = vary[i * 4] + j, b = vary[i * 4 + 1] + j; if (a >= nv || b >= nf) goto fail;
        if (!used[b]) continue;
        if (p->nparts >= MOST_PARTS) goto fail;
        p->from[p->nparts] = a; p->slot[p->nparts] = b; p->flat[p->nparts++] = vary[i * 4 + 3] != 0; outs[m++] = a; fins[nfs++] = b;
    }
    for (uint32_t i = 0; i < p->ncaptured; i++) { if (captured[i] >= nv) goto fail; p->captured[i] = captured[i]; bool new = true; for (uint32_t j = 0; j < m; j++) new &= outs[j] != captured[i]; if (new) outs[m++] = captured[i]; }
    bool deep = false; for (uint32_t k = 0; k < c[1].s.ncode; k++) { const Ins *i = &c[1].s.code[k]; deep |= i->dst <= 17 && i->op != SKIP && i->op != REPEAT && i->op != STOP && i->op != STORE && i->dst + (i->op == FILL ? i->b : i->op == SAMPLE ? 4 : i->op == SIZE ? 3 : 1) > 17; }
    if (deep) fins[nfs++] = 17;
    c[0].s.inputs = ins; c[0].s.ninputs = n; c[0].s.outputs = outs; c[0].s.noutputs = m;
    p->vs = stage_new(&c[0].s); if (!p->vs) goto fail;
    uint32_t fouts[4 * MOST_COLORS + 2]; m = 0;
    for (int k = 0; k < MOST_COLORS; k++) { bool new = k == 0 || p->kind[k]; for (int q = 0; q < k; q++) new &= p->color[q] != p->color[k]; if (new) for (uint32_t j = 0; j < 4; j++) fouts[m++] = p->color[k] + j; }
    fouts[m++] = 10; if (deep) fouts[m++] = 17;
    c[1].s.inputs = fins; c[1].s.ninputs = nfs; c[1].s.outputs = fouts; c[1].s.noutputs = m;
    p->fs = stage_new(&c[1].s); if (!p->fs) goto fail;
    p->fs->sets_depth = deep;
    for (uint32_t i = 0; i < p->nparts; i++) { p->from[i] = (uint32_t)p->vs->home[p->from[i]]; p->slot[i] = (uint32_t)p->fs->home[p->slot[i]]; }
    for (int j = 0; j < 4; j++) p->pos[j] = p->vs->home[2 + j];
    p->size = p->vs->home[11];
    if (!constants(p, 0, p->vs, c[0].seed, at[0]) || !constants(p, 1, p->fs, c[1].seed, at[1])) goto fail;
    goto done;
fail:
    program_free(p); p = NULL;
done:
    free(at[0]); free(at[1]); free(used); free(ins); free(outs); return p;
}

/* -- a session -------------------------------------------------------------------------------------------- */

typedef struct { uint32_t id; Surface *levels; uint32_t nlevels, base, chain, whole, target; Sampler with; } Texture;
typedef struct { uint32_t id; uint8_t *p; size_t len; } Buffer;
typedef struct Fetch { bool on; const uint8_t *p; size_t len; uint32_t size, kind, normalized, whole, pitch, divisor; uint64_t offset, limit; vf generic[4]; } Fetch;
typedef struct { const Draw *d; uint32_t instance, from, count, base, run; } Piece; /* Primitives of one instance, of the run of elements from `base`. */
typedef struct { const Target *t; int box[4]; uint32_t planes, keep; uint32_t rgba; float color[4], z; uint32_t s, s_mask; } Wipe;
typedef struct { const Piece *pieces; uint32_t npieces; const Wipe *wipe; Bin *bins; } Chunk;
enum { MOST_THREADS = 8 };
struct Batch {
    uint64_t until; atomic_bool late, stuck, failed; /* What ends it early. */
    /* The pass. */
    const Target *target; int across, down; Chunk *chunks; uint32_t nchunks, cchunks; Piece *pieces; uint32_t npieces, cpieces; uint32_t *tiles, ntiles; uint64_t weight; uint32_t load;
    uint32_t nqueries;
};
typedef struct Session {
    vf order[2][K_FIXED]; Program *programs; Texture *textures; uint32_t ntextures, ctextures; Buffer *buffers; uint32_t nbuffers, cbuffers;
    struct { uint32_t id; Surface s; } *plain; uint32_t nplain, cplain; /* Renderbuffers, and 0 for the page's own. */
    Thread threads[MOST_THREADS]; int nthreads, started; Arena arena; Batch batch; uint64_t *samples;
    pthread_t ids[MOST_THREADS]; pthread_mutex_t lock; pthread_cond_t wake, idle; uint64_t job; int busy; bool quit; uint64_t from, spent;
    void (*work)(struct Session *, Thread *, uint32_t); atomic_uint next; uint32_t todo;
} Session;

static uint64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec; }
bool out_of_time(Batch *b) {
    if (atomic_load_explicit(&b->late, memory_order_relaxed)) return true;
    if (now() < b->until) return false;
    atomic_store(&b->late, true); return true;
}
void stuck(Batch *b) { atomic_store_explicit(&b->stuck, true, memory_order_relaxed); }
static bool over(Batch *b) { return atomic_load_explicit(&b->late, memory_order_relaxed) || atomic_load_explicit(&b->failed, memory_order_relaxed); }

static void work_on(Session *s, Thread *t) { for (;;) { uint32_t k = atomic_fetch_add_explicit(&s->next, 1, memory_order_relaxed); if (k >= s->todo) return; s->work(s, t, k); } }
typedef struct { Session *s; int k; } Start;
static void *helper(void *p) {
    Start a = *(Start *)p; free(p); Session *s = a.s; uint64_t seen = 0;
    pthread_mutex_lock(&s->lock);
    for (;;) {
        while (!s->quit && s->job == seen) pthread_cond_wait(&s->wake, &s->lock);
        if (s->quit) break;
        seen = s->job; pthread_mutex_unlock(&s->lock); work_on(s, &s->threads[a.k]); pthread_mutex_lock(&s->lock);
        if (!--s->busy) pthread_cond_signal(&s->idle);
    }
    pthread_mutex_unlock(&s->lock); return NULL;
}
static void share(Session *s, uint32_t n, bool big, void (*work)(Session *, Thread *, uint32_t)) {
    s->work = work; s->todo = n; atomic_store(&s->next, 0);
    if (n < 2 || !big || s->nthreads < 2) { work_on(s, &s->threads[0]); return; }
    if (!s->started) {
        pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 512 << 10); s->started = 1;
        for (int k = 1; k < s->nthreads; k++) { Start *p = malloc(sizeof *p); if (!p) break; *p = (Start){s, k}; if (pthread_create(&s->ids[k], &a, helper, p)) { free(p); break; } s->started++; }
        pthread_attr_destroy(&a);
    }
    pthread_mutex_lock(&s->lock); s->busy = s->started - 1; s->job++; pthread_cond_broadcast(&s->wake); pthread_mutex_unlock(&s->lock);
    work_on(s, &s->threads[0]);
    pthread_mutex_lock(&s->lock); while (s->busy) pthread_cond_wait(&s->idle, &s->lock); pthread_mutex_unlock(&s->lock);
}
static bool frame_for(Thread *t, const Stage *a, const Stage *b) {
    size_t n = a->frame > b->frame ? a->frame : b->frame; if (n <= t->frame_slots) return true;
    vf *p = aligned_new(64, n * sizeof(vf)); if (!p) return false;
    aligned_free(t->frame); t->frame = p; t->frame_slots = n; return true;
}

/* -- vertices --------------------------------------------------------------------------------------------- */

static uint32_t kind_size(uint32_t k) { return k == 5120 || k == 5121 ? 1 : k == 5122 || k == 5123 || k == 5131 || k == 36193 ? 2 : 4; }
static float unpacked(uint32_t kind, const uint8_t *p, bool norm) {
    float f; uint16_t h; uint32_t w; float x, most;
    switch (kind) {
        case 5126: memcpy(&f, p, 4); return f;
        case 5131: case 36193: memcpy(&h, p, 2); return half_to_float(h);
        case 5120: x = (int8_t)*p; most = 127; break; case 5121: x = *p; most = 255; break;
        case 5122: memcpy(&h, p, 2); x = (int16_t)h; most = 32767; break; case 5123: memcpy(&h, p, 2); x = h; most = 65535; break;
        case 5124: memcpy(&w, p, 4); x = (float)(int32_t)w; most = 2147483647.f; break; default: memcpy(&w, p, 4); x = (float)w; most = 4294967295.f;
    }
    if (!norm) return x;
    x /= most; return x < -1 ? -1 : x;
}
static void fetch(const Fetch *f, const uint32_t *id, uint32_t instance, vf *out) {
    if (!f->on) { memcpy(out, f->generic, sizeof f->generic); return; }
    const uint8_t *at[8]; bool all = true;
    for (int k = 0; k < 8; k++) { uint64_t j = f->divisor ? instance / f->divisor : id[k]; if (j < f->limit) at[k] = f->p + f->offset + j * f->pitch; else { at[k] = NULL; all = false; } }
    if (all && f->kind == 5126) { for (uint32_t c = 0; c < f->size; c++) { float *o = (float *)&out[c]; for (int k = 0; k < 8; k++) memcpy(o + k, at[k] + c * 4, 4); } }
    else if (all && f->kind == 5121 && f->size == 4 && !f->whole) {
        vi w; for (int k = 0; k < 8; k++) { int32_t x; memcpy(&x, at[k], 4); w[k] = x; }
        for (int c = 0; c < 4; c++) { out[c] = vtof((vi)((vu)w >> (8 * c)) & 255); if (f->normalized) out[c] *= vset(1 / 255.f); }
        return;
    } else if (f->kind == 36255 || f->kind == 33640) {
        for (int k = 0; k < 8; k++) {
            uint32_t w = 0; if (at[k]) memcpy(&w, at[k], 4);
            for (int c = 0; c < 4; c++) {
                int bits = c == 3 ? 2 : 10; uint32_t raw = w >> (10 * c) & ((1u << bits) - 1), most = f->kind == 36255 ? (1u << (bits - 1)) - 1 : (1u << bits) - 1;
                float y = f->kind == 36255 && raw > most ? (float)raw - (float)(1u << bits) : (float)raw; if (f->normalized) { y /= (float)most; if (y < -1) y = -1; }
                out[c][k] = y;
            }
        }
        return;
    } else {
        uint32_t n = kind_size(f->kind);
        for (uint32_t c = 0; c < f->size; c++) for (int k = 0; k < 8; k++) {
            if (!at[k]) { out[c][k] = 0; continue; }
            const uint8_t *p = at[k] + c * n;
            if (!f->whole) { out[c][k] = unpacked(f->kind, p, f->normalized); continue; }
            uint32_t w = 0; memcpy(&w, p, n); if (f->kind == 5120) w = (uint32_t)(int8_t)w; else if (f->kind == 5122) w = (uint32_t)(int16_t)w;
            memcpy((uint32_t *)&out[c] + k, &w, 4);
        }
    }
    for (uint32_t c = f->size; c < 4; c++) out[c] = c < 3 ? vset(0) : f->whole ? (vf)viset(1) : vset(1);
}
static bool run_vertices(Batch *b, Thread *t, const Draw *d, const uint32_t *id, uint32_t instance) {
    const Program *p = d->program; const int32_t *home = p->vs->home; vf *f = t->frame;
    f[home[12]] = vload(id); f[home[13]] = (vf)viset((int32_t)instance);
    for (uint32_t i = 0; i < p->nattrs; i++) {
        const AttrSlot *a = &p->attrs[i];
        for (uint32_t c = 0; c < a->cols; c++) { vf v[4]; fetch(&d->fetch[a->place + c], id, instance, v); for (uint32_t r = 0; r < a->rows; r++) f[home[a->reg + c * a->rows + r]] = v[r]; }
    }
    if (p->vs->main(f, d->vs_consts, t) == STUCK) { stuck(b); return false; }
    return true;
}
/* Shades the vertices `ids` and writes them one after the other. */
static float *shaded(Batch *b, Thread *t, const Draw *d, const uint32_t *ids, uint32_t n, uint32_t instance, uint32_t stride) {
    const Program *p = d->program; const State *s = d->s; float *out = take(&t->arena, ((size_t)n + 8) * stride * 4 + 64); if (!out) { atomic_store(&b->failed, true); return NULL; }
    vf cx = vset((float)s->viewport[0] + (float)s->viewport[2] * .5f), cy = vset((float)s->viewport[1] + (float)s->viewport[3] * .5f), rx = vset((float)s->viewport[2] * .5f), ry = vset((float)s->viewport[3] * .5f);
    vf dz = vset((s->far - s->near) * .5f), cz = vset((s->near + s->far) * .5f), most = vset(16380);
    t->units = d->units; t->order = d->order;
    if (!frame_for(t, p->vs, p->fs)) { atomic_store(&b->failed, true); return NULL; }
    for (uint32_t i = 0; i < n; i += 8) {
        uint32_t id[8]; for (uint32_t k = 0; k < 8; k++) id[k] = ids[i + k < n ? i + k : n - 1];
        if (!run_vertices(b, t, d, id, instance)) return NULL;
        vf *f = t->frame, x = f[p->pos[0]], y = f[p->pos[1]], z = f[p->pos[2]], w = f[p->pos[3]], iw = vset(1) / w, sx = vfma(x * iw, rx, cx), sy = vfma(y * iw, ry, cy), h[HEAD];
        vi sides = ((x < -w) & 1) | ((x > w) & 2) | ((y < -w) & 4) | ((y > w) & 8) | ((z < -w) & 16) | ((z > w) & 32);
        vi far = (vi)~((vabs(sx) < most) & (vabs(sy) < most) & (w > vset(1e-20f))); sides |= far & 64; /* 64: has to be clipped before it is on the screen. */
        h[0] = x; h[1] = y; h[2] = z; h[3] = w; h[V_FX] = (vf)vtoi(vfloor(sx * vset(16) + vset(.5f))); h[V_FY] = (vf)vtoi(vfloor(sy * vset(16) + vset(.5f)));
        h[V_Z] = vfma(z * iw, dz, cz); h[V_IW] = iw; h[V_SIZE] = f[p->size]; h[V_OUT] = (vf)sides;
        for (uint32_t c = 0; c < HEAD; c++) for (uint32_t k = 0; k < 8; k++) out[(i + k) * stride + c] = h[c][k];
        for (uint32_t c = 0; c < p->nparts; c++) { vf v = f[p->from[c]]; float *o = out + (size_t)i * stride + HEAD + c; for (uint32_t k = 0; k < 8; k++) o[k * stride] = v[k]; }
    }
    return out;
}

/* -- triangles -------------------------------------------------------------------------------------------- */

INL int32_t whole(const float *v, int at) { int32_t x; memcpy(&x, v + at, 4); return x; }
static void bin(Batch *b, Thread *t, Bin *bins, const Tri *tri, const int *clip) {
    const int32_t *X = tri->x, *Y = tri->y; int lx = X[0], hx = X[0], ly = Y[0], hy = Y[0];
    for (int i = 1; i < 3; i++) { if (X[i] < lx) lx = X[i]; if (X[i] > hx) hx = X[i]; if (Y[i] < ly) ly = Y[i]; if (Y[i] > hy) hy = Y[i]; }
    int lo = tri->d->t->many ? 1 : 7, hi = tri->d->t->many ? 2 : 8; /* Pixels whose middle, or one of whose samples, can be inside. */
    int left = (lx + lo) >> 4, right = ((hx - hi) >> 4) + 1, bottom = (ly + lo) >> 4, top = ((hy - hi) >> 4) + 1;
    if (left < clip[0]) left = clip[0];
    if (bottom < clip[1]) bottom = clip[1];
    if (right > clip[2]) right = clip[2];
    if (top > clip[3]) top = clip[3];
    int a = left / TILE, c = (right - 1) / TILE, e = bottom / TILE, g = (top - 1) / TILE; bool large = c - a > 1 || g - e > 1;
    for (int y = e; y <= g; y++) for (int x = a; x <= c; x++) {
        if (large) { /* Tiles an edge has on its outer side. */
            bool out = false;
            for (int i = 0; i < 3 && !out; i++) {
                int k = i == 2 ? 0 : i + 1; int64_t dx = X[k] - X[i], dy = Y[k] - Y[i]; int px = (x * TILE + (dy < 0 ? TILE : 0)) * 16, py = (y * TILE + (dx > 0 ? TILE : 0)) * 16;
                out = dx * (py - Y[i]) - dy * (px - X[i]) < 0;
            }
            if (out) continue;
        }
        Bin *o = &bins[y * b->across + x];
        if (!o->last || o->last->n == 30) { Refs *r = take(&t->arena, sizeof *r); if (!r) { atomic_store(&b->failed, true); return; } r->next = NULL; r->n = 0; if (o->last) o->last->next = r; else o->first = r; o->last = r; }
        o->last->tri[o->last->n++] = tri;
    }
}
typedef struct { int32_t x, y; const float *v; } Corner;
typedef struct { bool plain, point; float px, py, size; } Kind;
static void setup(Batch *b, Thread *t, Bin *bins, const Draw *d, Corner p, Corner q, Corner r, Kind kind) {
    const State *s = d->s; int64_t area = (int64_t)(q.x - p.x) * (r.y - p.y) - (int64_t)(q.y - p.y) * (r.x - p.x); if (!area) return;
    bool ccw = area > 0, front = kind.plain || ccw == ((s->flags & CCW) != 0);
    if (!kind.plain && (s->flags & CULL) && (s->face == 1032 || front == (s->face == 1028))) return;
    if (!ccw) { Corner c = p; p = q; q = c; }
    const int *clip = kind.plain ? d->point_clip : d->clip;
#define LEAST(f) (p.f < q.f ? p.f < r.f ? p.f : r.f : q.f < r.f ? q.f : r.f)
#define MOST(f) (p.f > q.f ? p.f > r.f ? p.f : r.f : q.f > r.f ? q.f : r.f)
    int lo = d->t->many ? 1 : 7, hi = d->t->many ? 2 : 8, left = (LEAST(x) + lo) >> 4, right = ((MOST(x) - hi) >> 4) + 1, bottom = (LEAST(y) + lo) >> 4, top = ((MOST(y) - hi) >> 4) + 1;
    if (left >= right || bottom >= top || left >= clip[2] || right <= clip[0] || bottom >= clip[3] || top <= clip[1]) return;
    Tri *o = take(&t->arena, sizeof *o); if (!o) { atomic_store(&b->failed, true); return; }
    *o = (Tri){.x = {p.x, q.x, r.x}, .y = {p.y, q.y, r.y}, .v = {p.v, q.v, r.v}, .d = d, .front = front, .point = kind.plain, .px = kind.px, .py = kind.py, .size = kind.size};
    float x1 = (float)(q.x - p.x) * .0625f, y1 = (float)(q.y - p.y) * .0625f, x2 = (float)(r.x - p.x) * .0625f, y2 = (float)(r.y - p.y) * .0625f, k = 1 / (x1 * y2 - x2 * y1), d1 = q.v[V_Z] - p.v[V_Z], d2 = r.v[V_Z] - p.v[V_Z];
    o->x0 = (float)p.x * .0625f; o->y0 = (float)p.y * .0625f; o->z0 = p.v[V_Z]; o->zx = (d1 * y2 - d2 * y1) * k; o->zy = (d2 * x1 - d1 * x2) * k;
    if ((s->flags & OFFSET) && !kind.plain) { float sx = fabsf(o->zx), sy = fabsf(o->zy); o->z0 += s->factor * (sx > sy ? sx : sy) + s->units * (d->t->depth_bits == 16 ? 1 / 65535.f : 1 / 16777215.f); }
    bin(b, t, bins, o, clip);
}
INL Corner corner(const float *v) { return (Corner){whole(v, V_FX), whole(v, V_FY), v}; }
static float side(const float *v, int plane) { return plane == 6 ? v[3] - 1e-6f : v[3] + (plane & 1 ? -v[plane >> 1] : v[plane >> 1]); }
static float *between(Batch *b, Thread *t, const State *s, const float *p, const float *q, float at, uint32_t stride) {
    float *o = take(&t->arena, stride * 4 + 64); if (!o) { atomic_store(&b->failed, true); return NULL; }
    for (uint32_t i = 0; i < stride; i++) o[i] = p[i] + (q[i] - p[i]) * at;
    float w = 1 / o[3]; o[V_IW] = w; o[V_Z] = s->near + (o[2] * w + 1) * .5f * (s->far - s->near); o[V_SIZE] = p[V_SIZE];
    float x = floorf(((float)s->viewport[0] + (o[0] * w + 1) * .5f * (float)s->viewport[2]) * 16 + .5f), y = floorf(((float)s->viewport[1] + (o[1] * w + 1) * .5f * (float)s->viewport[3]) * 16 + .5f);
    int32_t fx = x > -262144 && x < 262144 ? (int32_t)x : 0, fy = y > -262144 && y < 262144 ? (int32_t)y : 0; memcpy(o + V_FX, &fx, 4); memcpy(o + V_FY, &fy, 4); return o;
}
static void clipped(Batch *b, Thread *t, Bin *bins, const Draw *d, const float *p, const float *q, const float *r, uint32_t stride) {
    const float *in[16] = {p, q, r}, *out[16]; int n = 3;
    for (int plane = 0; plane < 7; plane++) {
        int m = 0; const float *last = in[n - 1]; float e = side(last, plane);
        for (int i = 0; i < n; i++) {
            const float *v = in[i]; float f = side(v, plane);
            if ((f >= 0) != (e >= 0)) { const float *x = e >= 0 ? between(b, t, d->s, last, v, e / (e - f), stride) : between(b, t, d->s, v, last, f / (f - e), stride); if (!x) return; out[m++] = x; } /* From inside, so that neighbours agree. */
            if (f >= 0) out[m++] = v;
            last = v; e = f;
        }
        if (m < 3) return;
        n = m; memcpy(in, out, (size_t)n * sizeof *in);
    }
    const Program *g = d->program; bool flat = false; for (uint32_t i = 0; i < g->nparts; i++) flat |= g->flat[i];
    if (flat) for (int i = 0; i < n; i++) { float *o = take(&t->arena, stride * 4 + 64); if (!o) { atomic_store(&b->failed, true); return; } memcpy(o, in[i], stride * 4); for (uint32_t c = 0; c < g->nparts; c++) if (g->flat[c]) o[HEAD + c] = r[HEAD + c]; in[i] = o; }
    for (int i = 2; i < n; i++) setup(b, t, bins, d, corner(in[0]), corner(in[i - 1]), corner(in[i]), (Kind){0});
}
static void triangle(Batch *b, Thread *t, Bin *bins, const Draw *d, const float *p, const float *q, const float *r, uint32_t stride) {
    int32_t x = whole(p, V_OUT), y = whole(q, V_OUT), z = whole(r, V_OUT); if (x & y & z & 63) return;
    if ((x | y | z) & (16 | 32 | 64)) clipped(b, t, bins, d, p, q, r, stride); else setup(b, t, bins, d, corner(p), corner(q), corner(r), (Kind){0});
}
static void line(Batch *b, Thread *t, Bin *bins, const Draw *d, const float *p, const float *q, uint32_t stride) {
    if (whole(p, V_OUT) & whole(q, V_OUT) & 63) return;
    if ((whole(p, V_OUT) | whole(q, V_OUT)) & 127) {
        const float *a = p, *c = q; float u0 = 0, u1 = 1;
        for (int plane = 0; plane < 7; plane++) { float e = side(a, plane), f = side(c, plane); if (e < 0 && f < 0) return; if (e < 0) { float u = e / (e - f); if (u > u0) u0 = u; } else if (f < 0) { float u = e / (e - f); if (u < u1) u1 = u; } }
        if (u0 >= u1) return;
        const float *flat = q;
        if (u0 > 0) p = between(b, t, d->s, a, c, u0, stride);
        if (u1 < 1) { float *o = between(b, t, d->s, a, c, u1, stride); if (o) for (uint32_t k = 0; k < d->program->nparts; k++) if (d->program->flat[k]) o[HEAD + k] = flat[HEAD + k]; q = o; }
        if (!p || !q) return;
    }
    /* One pixel across the axis it is closer to, as Bresenham's lines. With samples a rectangle. */
    Corner a = corner(p), c = corner(q); int dx = c.x - a.x, dy = c.y - a.y; bool flat = abs(dx) >= abs(dy); int ox = flat ? 0 : 8, oy = flat ? 8 : 0;
    if (d->t->many) { float k = 8 / sqrtf((float)dx * (float)dx + (float)dy * (float)dy); if (!dx && !dy) return; ox = (int)lrintf((float)dy * k); oy = -(int)lrintf((float)dx * k); } Kind k = {.plain = true};
    Corner a0 = {a.x - ox, a.y - oy, p}, a1 = {a.x + ox, a.y + oy, p}, c0 = {c.x - ox, c.y - oy, q}, c1 = {c.x + ox, c.y + oy, q};
    setup(b, t, bins, d, a0, a1, c1, k); setup(b, t, bins, d, a0, c0, c1, k);
}
static void point(Batch *b, Thread *t, Bin *bins, const Draw *d, const float *p) {
    if (whole(p, V_OUT) & (16 | 32 | 64)) return; /* Only depth cuts off a point. */
    float size = p[V_SIZE] >= 1 ? p[V_SIZE] : 1; if (size > 1023) size = 1023;
    int h = (int)(size * 8 + .5f); Corner a = corner(p); if (a.x < -(1 << 20) || a.x > 1 << 20 || a.y < -(1 << 20) || a.y > 1 << 20) return; int x0 = a.x - h, y0 = a.y - h, x1 = a.x + h, y1 = a.y + h; Kind k = {true, true, (float)x0 * .0625f, (float)y0 * .0625f, 1 / size};
    Corner q[4] = {{x0, y0, p}, {x1, y0, p}, {x1, y1, p}, {x0, y1, p}}; setup(b, t, bins, d, q[0], q[1], q[2], k); setup(b, t, bins, d, q[0], q[2], q[3], k);
}

INL uint32_t element(const Draw *d, uint32_t k) {
    if (!d->index) return d->first + k;
    size_t at = (size_t)d->first + (size_t)k * d->index; if (at + d->index > d->indices_len) return 0;
    if (d->index == 2) { uint16_t x; memcpy(&x, d->indices + at, 2); return x; }
    if (d->index == 1) return d->indices[at];
    uint32_t x; memcpy(&x, d->indices + at, 4); return x;
}
static uint32_t corners_of(uint32_t mode) { return mode == 0 ? 1 : mode < 4 ? 2 : 3; }
static uint32_t prims_of(uint32_t mode, uint32_t n) {
    switch (mode) { case 0: return n; case 1: return n / 2; case 2: return n > 1 ? n : 0; case 3: return n ? n - 1 : 0; case 4: return n / 3; default: return n > 2 ? n - 2 : 0; }
}
/* Which of the `n` elements of a run primitive `k` has. The last says what isn't interpolated. */
static void corners(uint32_t mode, uint32_t k, uint32_t n, uint32_t *e) {
    switch (mode) {
        case 0: e[0] = k; break; case 1: e[0] = 2 * k; e[1] = 2 * k + 1; break; case 2: e[0] = k; e[1] = k + 1 == n ? 0 : k + 1; break; case 3: e[0] = k; e[1] = k + 1; break;
        case 4: e[0] = 3 * k; e[1] = 3 * k + 1; e[2] = 3 * k + 2; break;
        case 5: e[0] = k + (k & 1); e[1] = k + !(k & 1); e[2] = k + 2; break; default: e[0] = 0; e[1] = k + 1; e[2] = k + 2;
    }
}
enum { SEEN = 1 << 14, MOST_PRIMS = 1024 };
static void piece(Session *s, Thread *t, Bin *bins, const Piece *p) {
    Batch *b = &s->batch; const Draw *d = p->d; uint32_t each = corners_of(d->mode), n = 0; static const uint32_t none = 0xffffffff;
    uint32_t *ids = take(&t->arena, (size_t)p->count * each * 4 + 32), *at = take(&t->arena, (size_t)p->count * each * 4 + 32); if (!ids || !at) { atomic_store(&b->failed, true); return; }
    uint32_t cut = d->restart ? d->index == 4 ? none : d->index == 2 ? 65535 : 255 : none; bool cuts = d->restart; uint32_t kept = 0;
    if (!++t->seen.now) { memset(t->seen.epoch, 0, SEEN * 4); t->seen.now = 1; }
    for (uint32_t k = 0; k < p->count; k++) {
        uint32_t e[3], id[3]; corners(d->mode, p->from + k, p->run, e); bool skip = false;
        for (uint32_t c = 0; c < each; c++) { id[c] = element(d, p->base + e[c]); skip |= cuts && id[c] == cut; }
        if (skip) continue;
        for (uint32_t c = 0; c < each; c++) {
            uint32_t h = (id[c] * 2654435761u) >> 18; while (t->seen.epoch[h] == t->seen.now && t->seen.key[h] != id[c]) h = (h + 1) & (SEEN - 1);
            if (t->seen.epoch[h] != t->seen.now) { t->seen.epoch[h] = t->seen.now; t->seen.key[h] = id[c]; t->seen.slot[h] = n; ids[n++] = id[c]; }
            at[kept * each + c] = t->seen.slot[h];
        }
        kept++;
    }
    if (!n) return;
    uint32_t stride = HEAD + d->program->nparts; float *v = shaded(b, t, d, ids, n, p->instance, stride + 0); if (!v) return;
    for (uint32_t k = 0; k < kept; k++) {
        const uint32_t *c = at + k * each; const float *q[3]; for (uint32_t i = 0; i < each; i++) q[i] = v + (size_t)c[i] * stride;
        if (each == 3) triangle(b, t, bins, d, q[0], q[1], q[2], stride); else if (each == 2) line(b, t, bins, d, q[0], q[1], stride); else point(b, t, bins, d, q[0]);
    }
}
static void make(Session *s, Thread *t, uint32_t k) {
    Batch *b = &s->batch; Chunk *c = &b->chunks[k]; if (c->wipe || over(b) || out_of_time(b)) return;
    size_t n = (size_t)(b->across * b->down) * sizeof(Bin); Bin *bins = take(&t->arena, n); if (!bins) { atomic_store(&b->failed, true); return; }
    memset(bins, 0, n); for (uint32_t i = 0; i < c->npieces && !over(b); i++) piece(s, t, bins, &c->pieces[i]);
    c->bins = bins;
}

/* -- clearing --------------------------------------------------------------------------------------------- */

static void wipe_samples(const Wipe *w, size_t at, size_t n) {
    const Target *t = w->t; size_t plane = (size_t)t->w * (size_t)t->h;
    if (w->planes & 1 && !w->keep) memset(t->split + at, 0, n);
    for (size_t s = 0; s < SAMPLES; s++) {
        if (w->planes & 1 && w->keep) for (size_t k = 0; k < n; k++) if (t->split[at + k]) { uint32_t c; uint8_t *p = t->colors + (s * plane + at + k) * 4; memcpy(&c, p, 4); c = (c & w->keep) | (w->rgba & ~w->keep); memcpy(p, &c, 4); }
        if (w->planes & 2) { float *p = t->depths + s * plane + at; for (size_t k = 0; k < n; k++) p[k] = w->z; }
        if (w->planes & 4) { uint8_t *p = t->stencils + s * plane + at; for (size_t k = 0; k < n; k++) p[k] = (uint8_t)((w->s & w->s_mask) | (p[k] & ~w->s_mask)); }
    }
}
static void wipe(const Wipe *w, int tile_x, int tile_y) {
    const Target *t = w->t; int x0 = w->box[0] > tile_x ? w->box[0] : tile_x, x1 = w->box[2] < tile_x + TILE ? w->box[2] : tile_x + TILE, y0 = w->box[1] > tile_y ? w->box[1] : tile_y, y1 = w->box[3] < tile_y + TILE ? w->box[3] : tile_y + TILE;
    if (x0 >= x1) return;
    size_t n = (size_t)(x1 - x0);
    for (int y = y0; y < y1; y++) {
        size_t at = (size_t)y * (size_t)t->w + (size_t)x0;
        if (t->many) wipe_samples(w, at, n);
        if (w->planes & 1) {
            if (t->store == 0) { uint32_t *p = (uint32_t *)(void *)(t->rgba + at * 4); if (!w->keep) for (size_t k = 0; k < n; k++) p[k] = w->rgba; else for (size_t k = 0; k < n; k++) p[k] = (p[k] & w->keep) | (w->rgba & ~w->keep); }
            else { float *p = t->fp + at * 4; for (size_t k = 0; k < n; k++) for (int j = 0; j < 4; j++) if (!(w->keep >> (8 * j) & 1)) memcpy(p + k * 4 + j, &w->color[j], 4); }
        }
        if (w->planes & 2 && !t->many) { float *p = t->depth + at; for (size_t k = 0; k < n; k++) p[k] = w->z; }
        if (w->planes & 4 && !t->many) { uint8_t *p = t->stencil + at; for (size_t k = 0; k < n; k++) p[k] = (uint8_t)((w->s & w->s_mask) | (p[k] & ~w->s_mask)); }
    }
}
static void fill(Session *s, Thread *t, uint32_t k) {
    Batch *b = &s->batch; int at = (int)b->tiles[k], x = at % b->across * TILE, y = at / b->across * TILE; const Draw *last = NULL; bool drew = false;
    for (uint32_t i = 0; i < b->nchunks && !over(b); i++) {
        const Chunk *c = &b->chunks[i];
        if (c->wipe) { flush_quads(t); wipe(c->wipe, x, y); drew = true; continue; }
        if (!c->bins) continue;
        for (const Refs *r = c->bins[at].first; r; r = r->next) for (uint32_t j = 0; j < r->n; j++) {
            const Tri *tri = r->tri[j];
            if (tri->d != last) { flush_quads(t); last = tri->d; t->units = last->units; t->order = last->order; if (!frame_for(t, last->program->vs, last->fs)) { atomic_store(&b->failed, true); return; } }
            draw_tri(t, tri, x, y);
        }
    }
    if (over(b)) t->holds = false; else flush_quads(t);
    if (drew || last) for (const Target *to = b->target; to; to = to->also) if (to->many && to->rgba) resolve(to, x, y);
}

/* -- passes ----------------------------------------------------------------------------------------------- */

static void pieces_place(Batch *b) { const Piece *p = b->pieces; for (uint32_t i = 0; i < b->nchunks; i++) if (!b->chunks[i].wipe) { b->chunks[i].pieces = p; p += b->chunks[i].npieces; } }
static void pass_end(Session *s) {
    Batch *b = &s->batch; if (!b->nchunks) return;
    bool draws = b->npieces != 0; pieces_place(b);
    if (!over(b)) {
        if (draws) share(s, b->nchunks, b->weight > 3000, make);
        b->ntiles = 0; b->tiles = take(&s->arena, (size_t)(b->across * b->down) * 4);
        if (!b->tiles) atomic_store(&b->failed, true);
        else {
            uint64_t refs = 0; bool wipes = false; for (uint32_t i = 0; i < b->nchunks; i++) wipes |= b->chunks[i].wipe != NULL;
            for (int k = 0; k < b->across * b->down; k++) {
                uint64_t n = 0; for (uint32_t i = 0; i < b->nchunks && n < 64; i++) if (b->chunks[i].bins) for (const Refs *r = b->chunks[i].bins[k].first; r && n < 64; r = r->next) n += r->n;
                if (n || wipes) b->tiles[b->ntiles++] = (uint32_t)k;
                refs += n;
            }
            share(s, b->ntiles, refs > 12 || (wipes && b->ntiles > 64), fill);
        }
    }
    for (int k = 0; k < s->nthreads; k++) { arena_reset(&s->threads[k].arena); s->threads[k].holds = false; s->threads[k].solid_of = NULL; }
    b->nchunks = b->npieces = 0; b->weight = 0;
}
static bool chunk_add(Batch *b, Chunk c) {
    if (b->nchunks == b->cchunks) { uint32_t n = b->cchunks ? b->cchunks * 2 : 64; Chunk *p = realloc(b->chunks, n * sizeof *p); if (!p) return false; b->chunks = p; b->cchunks = n; }
    b->chunks[b->nchunks++] = c; return true;
}
/* Pieces go to the last chunk until it has enough. */
static void piece_add(Session *s, Piece p) {
    Batch *b = &s->batch; if (b->weight > 400000) pass_end(s);
    if (b->npieces == b->cpieces) { uint32_t n = b->cpieces ? b->cpieces * 2 : 256; Piece *q = realloc(b->pieces, n * sizeof *q); if (!q) { atomic_store(&b->failed, true); return; } b->pieces = q; b->cpieces = n; }
    uint32_t load = b->load; Chunk *last = b->nchunks ? &b->chunks[b->nchunks - 1] : NULL; if (!last || last->wipe) load = 0;
    if (!last || last->wipe || load + p.count > MOST_PRIMS + 256 || last->npieces >= 256) { if (!chunk_add(b, (Chunk){.npieces = 0})) { atomic_store(&b->failed, true); return; } last = &b->chunks[b->nchunks - 1]; load = 0; }
    b->pieces[b->npieces++] = p; last->npieces++; b->load = load + p.count + 8; b->weight += p.count + 8;
}
static void run_add(Session *s, const Draw *d, uint32_t instance, uint32_t base, uint32_t n) {
    uint32_t all = prims_of(d->mode, n);
    for (uint32_t k = 0; k < all; k += MOST_PRIMS) { piece_add(s, (Piece){d, instance, k, all - k < MOST_PRIMS ? all - k : MOST_PRIMS, base, n}); if (over(&s->batch)) return; }
}

/* -- commands --------------------------------------------------------------------------------------------- */

enum { C_DATA = 1, C_TARGET, C_CLEAR, C_DRAW }; /* Data is what draws point into. */
static const Surface *plain_of(Session *s, uint32_t id) { for (uint32_t i = 0; i < s->nplain; i++) if (s->plain[i].id == id) return &s->plain[i].s; return NULL; }
static const Texture *texture_of(Session *s, uint32_t id) { for (uint32_t i = 0; i < s->ntextures; i++) if (s->textures[i].id == id) return &s->textures[i]; return NULL; }
static const Surface *surface_of(Session *s, const uint32_t *w) {
    if (w[0] == 0) return NULL;
    if (w[0] == 1) return plain_of(s, w[1]);
    const Texture *t = texture_of(s, w[1]); return t && w[2] < t->nlevels ? &t->levels[w[2]] : NULL;
}
static bool color_of(Target *t, const Surface *c, uint32_t layer, bool opaque) {
    size_t n = (size_t)t->w * (size_t)t->h, at = n * layer; if ((int)c->w != t->w || (int)c->h != t->h) return false;
    t->store = c->store; t->channels = opaque ? 3 : c->channels; t->srgb = c->srgb;
    if (c->store == 0) { if (c->nrgba < (at + n) * 4) return false; t->rgba = c->rgba + at * 4; } else { if (c->nfp < (at + n) * 4) return false; t->fp = c->fp + at * 4; }
    if (c->split) { t->many = true; t->split = c->split; t->colors = c->colors; }
    return true;
}
/* Where drawing goes: colour, depth and stencil, each a kind, an object, a level and a layer. Then flags, and more colours. */
static Target *target_of(Session *s, const uint32_t *w) {
    Target *t = take(&s->arena, sizeof *t); if (!t) return NULL; memset(t, 0, sizeof *t);
    const Surface *c = surface_of(s, w), *z = surface_of(s, w + 4), *m = surface_of(s, w + 8); t->flipped = w[12] & 1; t->depth_bits = 24;
    if (z && !z->ndepth) z = NULL;
    if (m && !m->nstencil) m = NULL;
    const Surface *any = c ? c : z ? z : m; for (int k = 0; !any && k < MOST_COLORS - 1; k++) any = surface_of(s, w + 13 + k * 4);
    if (!any || !any->w || !any->h || any->w > 16384 || any->h > 16384) return NULL;
    t->w = (int)any->w; t->h = (int)any->h; size_t n = (size_t)t->w * (size_t)t->h;
    t->off = w[12] & 4; bool split = false, whole = false; if (c) { if (!color_of(t, c, w[3], w[12] & 2)) return NULL; *(c->split ? &split : &whole) = true; }
    Target **next = &t->also;
    for (uint32_t k = 1; k < MOST_COLORS; k++) {
        const uint32_t *v = w + 9 + k * 4; const Surface *x = surface_of(s, v); if (!x) continue;
        Target *a = take(&s->arena, sizeof *a); if (!a) return NULL;
        memset(a, 0, sizeof *a); a->w = t->w; a->h = t->h; a->flipped = t->flipped; a->place = k; if (!color_of(a, x, v[3], false)) return NULL;
        *(x->split ? &split : &whole) = true; *next = a; next = &a->also;
    }
    if (split && whole) return NULL;
    t->many = split;
    if (z) { size_t at = n * w[7]; if (z->w != any->w || z->h != any->h || z->ndepth < at + n) return NULL; t->depth = z->depth + at; t->depth_bits = z->depth_bits; }
    if (z && z->depths && !whole) { t->many = true; t->depths = z->depths; }
    if (m && m->stencils && !whole) { t->many = true; t->stencils = m->stencils; }
    if (t->many && ((z && !t->depths) || (m && !t->stencils))) return NULL;
    if (m) { size_t at = n * w[11]; if (m->w != any->w || m->h != any->h || m->nstencil < at + n) return NULL; t->stencil = m->stencil + at; }
    return t;
}
static float word_float(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }
static float srgb_of(float x) { x = x < 0 ? 0 : x > 1 ? 1 : x; return x <= .0031308f ? x * 12.92f : powf(x, 1 / 2.4f) * 1.055f - .055f; }
static uint32_t byte_of(float x) { return x >= 1 ? 255 : x > 0 ? (uint32_t)(x * 255 + .5f) : 0; }
static void add_clear(Session *s, const Target *t, const uint32_t *w, uint32_t planes) {
    Wipe *c = take(&s->arena, sizeof *c); if (!c) return;
    memcpy(c->box, w, 16); c->t = t; c->planes = planes; c->keep = 0; uint32_t mask = w[5] & ((1u << t->channels) - 1);
    if (c->box[0] < 0) c->box[0] = 0;
    if (c->box[1] < 0) c->box[1] = 0;
    if (c->box[2] > t->w) c->box[2] = t->w;
    if (c->box[3] > t->h) c->box[3] = t->h;
    if (c->box[0] >= c->box[2] || c->box[1] >= c->box[3]) return;
    if (!t->depth) c->planes &= ~2u;
    if (!t->stencil) c->planes &= ~4u;
    if ((!t->rgba && !t->fp) || !mask || t->off || !(w[13] >> t->place & 1)) c->planes &= ~1u;
    if (!c->planes) return;
    memcpy(c->color, w + 6, 16); for (int j = 0; j < 4; j++) if (!(mask >> j & 1)) c->keep |= 0xffu << (8 * j);
    if (t->store == 0) { c->rgba = 0; for (int j = 0; j < 4; j++) c->rgba |= byte_of(t->srgb && j < 3 ? srgb_of(c->color[j]) : c->color[j]) << (8 * j); }
    else if (t->store == 2) for (int j = 0; j < 4; j++) c->color[j] = vhalf(vset(c->color[j]))[0];
    c->z = word_float(w[10]); c->z = c->z < 0 ? 0 : c->z > 1 ? 1 : c->z; if (t->depth_bits == 16) c->z = floorf(c->z * 65535 + .5f) / 65535;
    c->s = w[11]; c->s_mask = w[12]; if (!chunk_add(&s->batch, (Chunk){.wipe = c})) atomic_store(&s->batch.failed, true);
}
static const Fetch *attrs_of(Session *s, const uint32_t *w) { /* Sixteen times: buffer or 0, size, kind, normalized, whole, stride, offset, divisor, on; or the four values. */
    Fetch *f = take(&s->arena, 16 * sizeof *f); if (!f) return NULL; memset(f, 0, 16 * sizeof *f);
    for (int i = 0; i < 16; i++, w += 13) {
        for (int c = 0; c < 4; c++) f[i].generic[c] = vset(word_float(w[9 + c]));
        if (!w[8]) continue;
        const Buffer *b = NULL; for (uint32_t k = 0; k < s->nbuffers; k++) if (s->buffers[k].id == w[0]) b = &s->buffers[k];
        f[i].on = true; f[i].size = w[1] > 4 ? 4 : w[1]; f[i].kind = w[2]; f[i].normalized = w[3]; f[i].whole = w[4]; f[i].offset = w[6]; f[i].divisor = w[7];
        uint32_t bytes = w[2] == 36255 || w[2] == 33640 ? 4 : kind_size(w[2]) * f[i].size; f[i].pitch = w[5] ? w[5] : bytes;
        if (b) { f[i].p = b->p; f[i].len = b->len; if (f[i].offset + bytes <= b->len) f[i].limit = (b->len - f[i].offset - bytes) / f[i].pitch + 1; }
    }
    return f;
}
/* What the context lets textures do: linear filters for floats and halves, and the rules of WebGL 1. */
enum { F_FLOATS = 1, F_HALVES = 2, F_OLD = 4 };
static const Unit *unit_of(Session *s, const uint32_t *w, uint32_t flags) {
    const Texture *x = texture_of(s, w[2]); Unit *u = take(&s->arena, sizeof *u); if (!u || !x) return NULL;
    memset(u, 0, sizeof *u); u->s = x->with; if (w[3]) memcpy(&u->s, w + 4, sizeof(Sampler));
    uint32_t faces = w[1] == 1 ? 6 : 1; u->chain = x->chain > 14 ? 14 : x->chain;
    if (!u->chain || (uint64_t)(x->base + u->chain) * faces > x->nlevels) { u->chain = 0; }
    for (uint32_t k = 0; k < 14 * faces && x->base * faces + k < x->nlevels; k++) { const Surface *l = &x->levels[x->base * faces + k]; if (l->w) u->levels[k] = l; }
    while (u->levels_known < 14 && u->levels[u->levels_known * faces]) u->levels_known++;
    if (!u->chain) return u;
    for (uint32_t k = 0; k < u->chain * faces; k++) { /* All the texels the sizes promise. */
        const Surface *l = u->levels[k]; size_t n; if (!l) { u->chain = 0; return u; }
        n = (size_t)l->w * l->h * l->d; if ((l->store == 0 ? l->nrgba / 4 : l->store == 3 ? l->ndepth : l->nfp / 4) < n || (faces == 6 && l->w != l->h)) { u->chain = 0; return u; }
    }
    const Surface *l = u->levels[0]; uint32_t min = u->s.min, mag = u->s.mag; u->mips = min >= 9984; u->two = min >= 9986; u->linear_mag = mag == 9729; u->linear_min = min == 9729 || min == 9985 || min == 9987;
    bool smooth = mag == 9729 || !(min == 9728 || min == 9984), hard = l->store == 4 || (l->store == 1 && !(flags & F_FLOATS)) || (l->store == 2 && !(flags & F_HALVES)) || (l->store == 3 && !u->s.mode && !(flags & F_OLD));
    bool odd = (flags & F_OLD) && ((l->w & (l->w - 1)) || (l->h & (l->h - 1))) && (u->mips || u->s.wrap[0] != 33071 || u->s.wrap[1] != 33071);
    u->dark = odd || (u->mips && x->chain < x->whole) || (smooth && hard); u->func = u->s.mode ? u->s.compare : 0;
    u->plain = w[1] == 0 && !u->dark; u->shadow = u->func && !u->mips && u->linear_mag == u->linear_min; for (int k = 0; k < 2; k++) u->plain &= u->s.wrap[k] == 10497 || u->s.wrap[k] == 33071;
    if (u->func) u->plain &= u->shadow && u->levels[0]->store == 3; else for (uint32_t k = 0; k < u->chain; k++) u->plain &= u->levels[k]->store == 0;
    return u;
}
static vf *constants_of(Session *s, Thread *t, const Program *p, int k, const Stage *g, const uint32_t *values, const State *st, const vf *order) {
    vf *c = take(&s->arena, (K_FIXED + g->nconsts) * sizeof(vf)); if (!c) return NULL;
    memcpy(c, order, K_FIXED * sizeof(vf)); memcpy(c + K_FIXED, p->tmpl[k] + K_FIXED, g->nconsts * sizeof(vf));
    for (uint32_t i = 0; i < g->nconsts; i++) {
        int32_t at = p->given[k][i]; if (at == -1) continue;
        c[K_FIXED + i] = at >= 0 ? (vf)viset((int32_t)values[at]) : vset(at == -18 ? st->near : at == -19 ? st->far : st->far - st->near);
    }
    if (g->pre) { if (!frame_for(t, p->vs, p->fs)) return NULL; g->pre(t->frame, c, t); }
    return c;
}
static uint32_t mask_of(const State *s, const Target *t, const Program *p) { return !t->off && p->kind[t->place] && (t->rgba || t->fp) ? s->flags >> MASK_SHIFT & 15 & ((1u << t->channels) - 1) : 0; }
static uint32_t blend_of(const State *s) {
    if (s->eq == 32774 && s->eq_a == 32774) {
        if (s->src == 1 && s->src_a == 1 && s->dst == 771 && s->dst_a == 771) return 1;
        if (s->src == 770 && (s->src_a == 1 || s->src_a == 770) && s->dst == 771 && s->dst_a == 771) return 2;
        if (s->src == 1 && s->src_a == 1 && s->dst == 0 && s->dst_a == 0) return 0;
    }
    return 3;
}
/* The lanes of derivatives: rows are the other way up in the page's own buffer. Then the same as bytes, which Arm looks up. */
static void order_fill(vf *o, bool flipped) {
    static const int lanes[2][4] = {{1, 0, 2, 0}, {3, 2, 2, 0}}; memset(o, 0, K_FIXED * sizeof(vf)); o[K_LANES] = (vf)(vi){0, 1, 2, 3, 4, 5, 6, 7};
    for (int k = 0; k < 4; k++) { int v = lanes[flipped][k]; o[K_DX1 + k] = (vf)viset(v); o[K_DX1B + k] = (vf)viset(v * 0x04040404 + 0x03020100); }
}
typedef struct { uint32_t state, attrs, units, serial, values; const Fetch *fetch; const Unit *(*table)[4]; vf *consts[2]; } Same; /* What the last draw had. */
typedef struct { uint32_t serial, state, attrs, units, nunits, values, mode, first, count, index, buffer, instances, restart, query; } Call;

static const Program *program_of(Session *s, uint32_t serial) {
    for (Program **at = &s->programs; *at; at = &(*at)->next) if ((*at)->serial == serial) { Program *p = *at; *at = p->next; p->next = s->programs; s->programs = p; return p; } /* The latest first. */
    return NULL;
}
/* NULL when there is nothing to draw. */
static Draw *draw_of(Session *s, const uint32_t *w, size_t n, const uint32_t *call, const Target *t, uint32_t flags, Same *same) {
    Call c; memcpy(&c, call, sizeof c); const Program *p = program_of(s, c.serial); Draw *d = take(&s->arena, sizeof *d);
    if (!p || !d || c.state + sizeof(State) / 4 > n || c.attrs + 16 * 13 > n || c.nunits > 128 || c.units + (size_t)c.nunits * 14 > n || c.values + (size_t)p->nvalues > n) return NULL;
    memset(d, 0, sizeof *d); const State *g = (const State *)(const void *)(w + c.state); static const Target nothing; if (!t) t = &nothing;
    d->program = p; d->parts = (Parts){p->nparts, p->slot, p->flat}; d->s = g; d->t = t; d->fs = p->fs; d->order = s->order[t->flipped];
    if (same->attrs != c.attrs || !same->fetch) { same->fetch = attrs_of(s, w + c.attrs); same->attrs = c.attrs; }
    if (same->units != c.units || !same->table) {
        same->units = c.units; same->table = take(&s->arena, 32 * sizeof *same->table); if (!same->table) return NULL;
        memset(same->table, 0, 32 * sizeof *same->table);
        for (uint32_t k = 0; k < c.nunits; k++) { const uint32_t *u = w + c.units + k * 14; if (u[0] < 32 && u[1] < 4) same->table[u[0]][u[1]] = unit_of(s, u, flags); }
    }
    d->fetch = same->fetch; d->units = same->table; if (!d->fetch) return NULL;
    if (same->serial != c.serial || same->values != c.values || same->state != c.state || !same->consts[0] || !same->consts[1]) {
        s->threads[0].units = d->units; s->threads[0].order = d->order; same->serial = c.serial; same->values = c.values; same->state = c.state;
        same->consts[0] = constants_of(s, &s->threads[0], p, 0, p->vs, w + c.values, g, d->order); same->consts[1] = constants_of(s, &s->threads[0], p, 1, p->fs, w + c.values, g, d->order);
    }
    d->vs_consts = same->consts[0]; d->fs_consts = same->consts[1]; if (!d->vs_consts || !d->fs_consts) return NULL;
    d->mode = c.mode; d->first = c.first; d->count_ = c.count; d->index = c.index; d->instances = c.instances; d->restart = c.restart && c.index;
    if (c.index) { const Buffer *b = NULL; for (uint32_t k = 0; k < s->nbuffers; k++) if (s->buffers[k].id == c.buffer) b = &s->buffers[k]; if (!b) return NULL; d->indices = b->p; d->indices_len = b->len; }
    uint32_t f = g->flags; int *q = d->point_clip; q[0] = q[1] = 0; q[2] = t->w; q[3] = t->h;
#define CUT(box, r) do { int64_t r_ = (int64_t)(r)[0] + (r)[2], t_ = (int64_t)(r)[1] + (r)[3]; if ((r)[0] > (box)[0]) (box)[0] = (r)[0]; if ((r)[1] > (box)[1]) (box)[1] = (r)[1]; if (r_ < (box)[2]) (box)[2] = (int)r_; if (t_ < (box)[3]) (box)[3] = (int)t_; } while (0)
    if (f & CLIP) CUT(q, g->scissor);
    memcpy(d->clip, q, sizeof d->clip); CUT(d->clip, g->viewport);
    d->mask = mask_of(g, t, p); d->colors = d->mask; d->blend = (f & BLEND) && t->store != 4 ? blend_of(g) : 0;
    d->test_z = (f & DEPTH) && t->depth; d->write_z = d->test_z && (f & WRITE_Z); d->test_s = (f & STENCIL) && t->stencil;
    if (d->test_z && !d->write_z && g->compare == 519) d->test_z = false;
    bool asks = p->fs->kills || p->fs->sets_depth || (t->many && (f & BY_ALPHA || (f >> COVER_SHIFT & 15) != 15)); d->late_z = (d->test_z || d->test_s) && asks; d->probe = d->late_z && d->test_z && !d->test_s && !p->fs->sets_depth && g->compare != 517;
    if (c.query && c.query <= s->batch.nqueries) { d->count = true; d->query = c.query - 1; }
    const Stage *fs = p->fs; d->at_x = fs->home[6]; d->at_y = fs->home[7]; d->at_z = fs->home[8]; d->at_w = fs->home[9]; d->at_kill = fs->home[10]; d->at_front = fs->home[14]; d->at_px = fs->home[15]; d->at_py = fs->home[16]; d->at_depth = fs->sets_depth ? fs->home[17] : -1;
    for (uint32_t j = 0; j < 4; j++) d->at_color[j] = fs->home[p->color[0] + j];
    d->plain = d->mask == 15 && !d->blend && !d->late_z && !t->also && t->store == 0 && !t->srgb && !p->nparts && !p->fs->kills && !asks && d->at_x < 0 && d->at_y < 0 && d->at_z < 0 && d->at_w < 0 && d->at_front < 0 && d->at_px < 0 && d->at_py < 0;
    Draw *all = d;
    for (const Target *x = t->also; x; x = x->also) {
        Draw *e = take(&s->arena, sizeof *e); if (!e) return NULL;
        *e = *all; e->also = NULL; e->t = x; e->mask = mask_of(g, x, p); e->blend = (f & BLEND) && x->store != 4 ? blend_of(g) : 0; if (!e->mask) continue;
        for (uint32_t j = 0; j < 4; j++) e->at_color[j] = fs->home[p->color[x->place] + j];
        all->colors = true; d->also = e; d = e;
    }
    return all;
}
static void add_draw(Session *s, const Draw *d) {
    Batch *b = &s->batch; if ((d->s->flags & NO_RASTER) || d->point_clip[0] >= d->point_clip[2] || d->point_clip[1] >= d->point_clip[3]) return;
    if (!d->colors && !d->write_z && !d->test_s && !d->count) return;
    if (d->mode > 3 && (d->s->flags & CULL) && d->s->face == 1032) return;
    bool cut = d->restart && d->mode != 0 && d->mode != 1 && d->mode != 4; uint32_t stop = d->index == 4 ? 0xffffffff : d->index == 2 ? 65535 : 255;
    for (uint32_t i = 0; i < d->instances && !over(b); i++) {
        if (!cut) { run_add(s, d, i, 0, d->count_); continue; }
        uint32_t from = 0; for (uint32_t k = 0; k <= d->count_; k++) if (k == d->count_ || element(d, k) == stop) { if (k > from) run_add(s, d, i, from, k - from); from = k + 1; }
    }
}

/* -- what native.blood calls ------------------------------------------------------------------------------ */

static uint64_t open_session(uint32_t threads) {
    static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, sample_tables);
    Session *s = aligned_new(64, sizeof *s); if (!s) return 0;
    memset(s, 0, sizeof *s); long cores = processors(); if (threads > MOST_THREADS) threads = MOST_THREADS; if (cores > 0 && threads > (uint32_t)cores) threads = (uint32_t)cores; s->nthreads = threads ? (int)threads : 1;
    pthread_mutex_init(&s->lock, NULL); pthread_cond_init(&s->wake, NULL); pthread_cond_init(&s->idle, NULL); order_fill(s->order[0], false); order_fill(s->order[1], true);
    for (int k = 0; k < s->nthreads; k++) { Thread *t = &s->threads[k]; t->batch = &s->batch; t->seen.key = calloc(SEEN, 4); t->seen.slot = calloc(SEEN, 4); t->seen.epoch = calloc(SEEN, 4); if (!t->seen.key || !t->seen.slot || !t->seen.epoch) abort(); }
    return (uint64_t)(uintptr_t)s;
}
static void surfaces_free(Session *s) { for (uint32_t i = 0; i < s->ntextures; i++) free(s->textures[i].levels); s->ntextures = s->nbuffers = s->nplain = 0; }
void fwgl_close(uint64_t session) {
    Session *s = (Session *)(uintptr_t)session; if (!s) return;
    pthread_mutex_lock(&s->lock); s->quit = true; pthread_cond_broadcast(&s->wake); pthread_mutex_unlock(&s->lock);
    for (int k = 1; k < s->started; k++) pthread_join(s->ids[k], NULL);
    for (int k = 0; k < s->nthreads; k++) { Thread *t = &s->threads[k]; arena_free(&t->arena, 0); aligned_free(t->frame); free(t->seen.key); free(t->seen.slot); free(t->seen.epoch); }
    while (s->programs) { Program *p = s->programs; s->programs = p->next; program_free(p); }
    surfaces_free(s); arena_free(&s->arena, 0); free(s->textures); free(s->buffers); free(s->plain); free(s->batch.chunks); free(s->batch.pieces); free(s->samples);
    pthread_mutex_destroy(&s->lock); pthread_cond_destroy(&s->wake); pthread_cond_destroy(&s->idle); aligned_free(s);
}
/* Compiles a program. 0 when it can't be, or when code may not be made here. */
uint32_t fwgl_program(uint64_t session, const uint32_t *w, uint64_t n) {
    Session *s = (Session *)(uintptr_t)session; In in = {w, w + n, false}; Program *p = program_new(&in); if (!p) return 0;
    p->next = s->programs; s->programs = p;
    int kept = 1; while (p->next && kept < 512) { p = p->next; kept++; } /* Contexts come and go without a word: those not used for long are compiled again. */
    while (p->next) { Program *old = p->next; p->next = old->next; program_free(old); }
    return 1;
}
uint32_t fwgl_has(uint64_t session, uint32_t serial) { return program_of((Session *)(uintptr_t)session, serial) != NULL; }
/* What the next batch may use. The memory stays the page's; it doesn't move until `fwgl_run` has returned. */
void fwgl_begin(uint64_t session) { surfaces_free((Session *)(uintptr_t)session); }
#define ROOM(list, n, cap) do { if ((n) == (cap)) { uint32_t c_ = (cap) ? (cap) * 2 : 16; void *q_ = realloc((list), c_ * sizeof *(list)); if (!q_) return; (list) = q_; (cap) = c_; } } while (0)
void fwgl_buffer(uint64_t session, uint32_t id, const uint8_t *p, uint64_t n) { Session *s = (Session *)(uintptr_t)session; ROOM(s->buffers, s->nbuffers, s->cbuffers); s->buffers[s->nbuffers++] = (Buffer){id, (uint8_t *)(uintptr_t)p, n}; }
/* `info`: base level, chain, whole, levels, then the sampler. */
void fwgl_texture(uint64_t session, uint32_t id, const uint32_t *info, uint64_t n) {
    Session *s = (Session *)(uintptr_t)session; if (n < 4 + sizeof(Sampler) / 4) return;
    ROOM(s->textures, s->ntextures, s->ctextures); Texture t = {.id = id, .base = info[0], .chain = info[1], .whole = info[2]}; memcpy(&t.with, info + 4, sizeof(Sampler));
    t.levels = calloc(info[3] ? info[3] : 1, sizeof(Surface)); t.target = info[3]; if (!t.levels) return;
    s->textures[s->ntextures++] = t;
}
/* The next level of the last texture, or with `id` a surface of its own. `info`: w, h, d, store, channels, srgb, kind, depth bits. */
void fwgl_surface(uint64_t session, uint32_t plain, uint32_t id, const uint32_t *info, uint64_t n, uint8_t *rgba, uint64_t nrgba, float *fp, uint64_t nfp, float *depth, uint64_t ndepth, uint8_t *stencil, uint64_t nstencil) {
    Session *s = (Session *)(uintptr_t)session; if (n < 8) return;
    Surface f = {.w = info[0], .h = info[1], .d = info[2], .store = info[3], .channels = info[4], .srgb = info[5], .kind = info[6], .depth_bits = info[7], .rgba = rgba, .fp = fp, .depth = depth, .stencil = stencil, .nrgba = nrgba, .nfp = nfp, .ndepth = ndepth, .nstencil = nstencil};
    if (plain) { ROOM(s->plain, s->nplain, s->cplain); s->plain[s->nplain].id = id; s->plain[s->nplain++].s = f; return; }
    if (!s->ntextures) return;
    Texture *t = &s->textures[s->ntextures - 1]; if (t->nlevels < t->target) t->levels[t->nlevels++] = f;
}
void fwgl_samples(uint64_t session, uint32_t id, uint8_t *split, uint64_t n, uint8_t *colors, uint64_t ncolors, float *depths, uint64_t ndepths, uint8_t *stencils, uint64_t nstencils) {
    Surface *s = (Surface *)plain_of((Session *)(uintptr_t)session, id); if (!s) return;
    uint64_t each = (uint64_t)s->w * s->h; if (n == each && ncolors == each * 4 * SAMPLES) { s->split = split; s->colors = colors; }
    if (ndepths == each * SAMPLES) s->depths = depths;
    if (nstencils == each * SAMPLES) s->stencils = stencils;
}
static uint64_t used(void) { struct timespec t; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t); return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec; }
static void batch_begin(Session *s, uint64_t limit) { Batch *b = &s->batch; s->from = used(); b->until = limit ? now() + limit : UINT64_MAX; atomic_store(&b->late, false); atomic_store(&b->stuck, false); atomic_store(&b->failed, false); b->nchunks = b->npieces = 0; b->weight = 0; b->target = NULL; }
static uint32_t batch_end(Session *s) {
    Batch *b = &s->batch; s->spent += used() - s->from; arena_free(&s->arena, 16 << 20); for (int k = 0; k < s->nthreads; k++) arena_free(&s->threads[k].arena, 4 << 20);
    return (atomic_load(&b->stuck) ? 1u : 0) | (atomic_load(&b->late) ? 2u : 0) | (atomic_load(&b->failed) ? 4u : 0);
}
/* Nanoseconds of processor time since the last call. The page waits meanwhile. */
uint64_t fwgl_spent(uint64_t session) { Session *s = (Session *)(uintptr_t)session; uint64_t x = s->spent; s->spent = 0; return x; }
/* Commands are an operation, how many words follow, and those. `limit` in nanoseconds. `counts`: samples that passed, by query. */
uint32_t fwgl_run(uint64_t session, const uint32_t *w, uint64_t n, uint32_t flags, uint64_t limit, uint32_t *counts, uint64_t ncounts) {
    Session *s = (Session *)(uintptr_t)session; Batch *b = &s->batch; batch_begin(s, limit); Same same = {0};
    b->nqueries = (uint32_t)ncounts; if (ncounts) { free(s->samples); s->samples = calloc(ncounts * (size_t)s->nthreads, 8); if (!s->samples) return 4; }
    for (int k = 0; k < s->nthreads; k++) s->threads[k].samples = s->samples + (size_t)k * ncounts;
    for (size_t i = 0; i + 2 <= n && !over(b);) {
        const uint32_t *p = w + i + 2; uint32_t op = w[i], many = w[i + 1]; if (many > n - i - 2) break;
        i += 2 + (size_t)many;
        if (op == C_TARGET && many >= 9 + 4 * MOST_COLORS) { pass_end(s); b->target = target_of(s, p); if (b->target) { b->across = (b->target->w + TILE - 1) / TILE; b->down = (b->target->h + TILE - 1) / TILE; } }
        else if (op == C_CLEAR && many >= 14 && b->target) { add_clear(s, b->target, p, p[4]); for (const Target *t = b->target->also; t; t = t->also) add_clear(s, t, p, p[4] & 1); }
        else if (op == C_DRAW && many >= sizeof(Call) / 4 && b->target) { const Draw *d = draw_of(s, w, n, p, b->target, flags, &same); if (d) add_draw(s, d); }
    }
    pass_end(s);
    for (uint64_t q = 0; q < ncounts; q++) { uint64_t sum = 0; for (int k = 0; k < s->nthreads; k++) sum += s->threads[k].samples[q]; counts[q] = sum > 0xffffffff ? 0xffffffff : (uint32_t)sum; }
    return batch_end(s);
}
/* What the vertex shader of one draw writes to transform feedback, vertex by vertex. */
uint32_t fwgl_capture(uint64_t session, const uint32_t *w, uint64_t n, uint32_t flags, uint64_t limit, uint32_t *out, uint64_t nout) {
    Session *s = (Session *)(uintptr_t)session; Batch *b = &s->batch; batch_begin(s, limit); Same same = {0}; const Draw *d = NULL; Thread *t = &s->threads[0];
    for (size_t i = 0; i + 2 <= n && !d; i += 2 + (size_t)w[i + 1]) if (w[i] == C_DRAW && w[i + 1] >= sizeof(Call) / 4 && w[i + 1] <= n - i - 2) d = draw_of(s, w, n, w + i + 2, NULL, flags, &same);
    if (!d) return batch_end(s) | 8;
    const Program *p = d->program; uint32_t each = p->ncaptured; t->units = d->units; t->order = d->order;
    if ((uint64_t)d->count_ * d->instances * each > nout || !frame_for(t, p->vs, p->fs)) return batch_end(s) | 8;
    for (uint32_t i = 0; i < d->instances; i++) for (uint32_t k = 0; k < d->count_; k += 8) {
        uint32_t id[8], many = d->count_ - k < 8 ? d->count_ - k : 8; for (uint32_t j = 0; j < 8; j++) id[j] = element(d, k + (j < many ? j : many - 1));
        if (!run_vertices(b, t, d, id, i) || (!(k & 1023) && out_of_time(b))) return batch_end(s);
        for (uint32_t c = 0; c < each; c++) { vu v = (vu)t->frame[p->vs->home[p->captured[c]]]; for (uint32_t j = 0; j < many; j++) out[((uint64_t)i * d->count_ + k + j) * each + c] = v[j]; }
    }
    return batch_end(s);
}
#include "end.h"
/* 0 without memory, or on a processor this code isn't for. After `end.h`, for every processor: with AVX2 the compiler puts an instruction
 * of it before the return, also where `fits` said no. */
uint64_t fwgl_open(uint32_t threads) { return fits() ? open_session(threads) : 0; }
