/* Flashwright: draws WebGL. A page's draws come in batches from native.blood. jit.c compiles their shaders to machine code, run.c shades
 * vertices and sorts triangles into tiles, tile.c fills the tiles, sample.c reads textures. Values of a register are eight lanes: two quads
 * of fragments, each bottom left, bottom right, top left, top right, or eight vertices. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "system.h"
#include "vec.h"

/* The order of `Op` in vm.blood. */
enum {
    MOV, ADD, SUB, MUL, DIV, MIN, MAX, ABS, SQRT, SEL, LT, LE, EQ, NE, FLOOR, CEIL, ROUND, ROUNDEVEN, TRUNC, SIN, COS, TAN, ASIN, ACOS, ATAN, ATAN2,
    SINH, COSH, TANH, ASINH, ACOSH, ATANH, POW, EXP, EXP2, LOG, LOG2, IADD, ISUB, IMUL, IDIV, UDIV, IMOD, UMOD, IMIN, IMAX, UMIN, UMAX, IABS, ISIGN,
    ILT, ILE, ULT, ULE, IEQ, INE, AND, OR, XOR, SHL, SHR, USHR, FTOI, FTOU, ITOF, UTOF, HALF, UNHALF, MAD, DX, DY, REPEAT, SKIP, STOP, FILL, LOAD,
    STORE, SAMPLE, SIZE
};
typedef struct { uint32_t op, dst, a, b, c; } Ins;
typedef struct { uint32_t count, stride, mask; } Steps;
/* `Lookup` of lookup.blood, as 32-bit words. */
typedef struct { uint32_t slot, shadow, kind, unit, at, compare, how, lod, dx, dy; int32_t offset[3]; } Look;

/* What goes to and comes from C functions called by compiled code: arguments from 0, results from RESULT. */
enum { AREA = 16, RESULT = 12 };
/* The first constants of each block. */
enum { K_LANES, K_DX1, K_DX0, K_DY1, K_DY0, K_DX1B, K_DX0B, K_DY1B, K_DY0B, K_FIXED }; /* The lanes a derivative takes, also as bytes. */

typedef struct { bool given; uint32_t v; } Constant; /* The bits, or the register that has them. */
typedef struct Thread Thread;
typedef int (SHADER_CALL *Code)(vf *frame, vf *consts, Thread *t);
typedef void (SHADER_CALL *Called)(vf *area, const void *with, Thread *t);
enum { RAN, GONE, STUCK }; /* What it returns: GONE when all lanes are discarded, STUCK after `MOST_TURNS` turns of a loop, minutes for one place of the canvas: it would never end. */
#ifndef MOST_TURNS
#define MOST_TURNS 0x40000000u /* Whole times 65536. */
#endif
typedef struct Stage {
    uint64_t hash;
    uint32_t *key, key_len;
    uint32_t used;           /* When a batch used it last. */
    bool vertex, sets_depth, kills;
    Code main, pre;          /* `pre` works out what is the same for the whole draw. */
    uint8_t *mem;
    size_t mem_len;
    Constant *consts;        /* From K_FIXED on. */
    uint32_t nconsts;
    int32_t *home;           /* Where the frame has a register that goes in or out, or -1. */
    uint32_t nregs, frame;   /* Slots of the frame. */
    Look *looks;
    uint32_t nlooks;
    Steps *steps;
} Stage;

typedef struct {
    bool vertex;
    const Ins *code; uint32_t ncode, per_draw, nregs;
    const Steps *steps; uint32_t nsteps;
    const Look *looks; uint32_t nlooks;
    const uint32_t *seed;                       /* The bits each register starts with, unless a draw or run sets it. */
    const uint32_t *inputs; uint32_t ninputs;   /* Registers set before each run. */
    const uint32_t *outputs; uint32_t noutputs; /* Registers read after it. */
} Source;
/* NULL when it can't: too large, or no memory that may run. */
Stage *stage_new(const Source *s);
void stage_free(Stage *s);

/* Texture storage as the page thread keeps it: bytes, floats (also halves and the bits of integers) or depth. */
typedef struct {
    uint32_t w, h, d, store, channels, srgb, kind, depth_bits;
    uint8_t *rgba; float *fp; float *depth; uint8_t *stencil;
    size_t nrgba, nfp, ndepth, nstencil;
    uint8_t *split, *colors, *stencils; float *depths; /* With antialiasing, or NULL: `split` says which pixels have a colour for each sample. The others have four planes, one for each sample. */
} Surface;
typedef struct { uint32_t wrap[3], min, mag, mode, compare; float min_lod, max_lod; } Sampler;
typedef struct {
    const Surface *levels[14 * 6];
    uint32_t chain, levels_known; /* Usable levels in a row, and those that exist. A cube has six of each. */
    Sampler s;
    bool dark, mips, linear_mag, linear_min, two, plain, shadow; /* `plain`: for bytes.h, as a shadow map or bytes. */
    uint32_t func;
} Unit;

/* -- one batch -------------------------------------------------------------------------------------------- */

typedef struct Block { struct Block *next; size_t cap, used; } Block;
typedef struct { Block *first, *now; } Arena; /* Memory given back all at once; its blocks stay for the next time. */
void *take(Arena *a, size_t n); /* Aligned to 32 bytes, not cleared. NULL without memory. */
void arena_reset(Arena *a);
void arena_free(Arena *a, size_t keep);

typedef struct { uint32_t func, value, read, write, fail_op, zfail, pass_op; } Side;
/* As native.blood writes it, a word each. */
typedef struct {
    uint32_t flags; int32_t viewport[4], scissor[4]; float near, far; uint32_t compare, src, dst, src_a, dst_a, eq, eq_a; float constant[4];
    uint32_t face; float factor, units; Side front, back;
} State;
enum { CLIP = 1, DEPTH = 2, WRITE_Z = 4, BLEND = 8, CULL = 16, CCW = 32, STENCIL = 64, OFFSET = 128, NO_RASTER = 256, MASK_SHIFT = 9, BY_ALPHA = 1 << 13, COVER_SHIFT = 14 };

typedef struct Target {
    int w, h; uint32_t store, channels, srgb, depth_bits; bool flipped; /* The page's own buffer: its rows are the other way up in Chromium. */
    uint8_t *rgba; float *fp; float *depth; uint8_t *stencil;
    bool many; uint8_t *split, *colors, *stencils; float *depths; /* As in `Surface`. `rgba` has the mean of a split pixel after each pass. */
    bool off; uint32_t place; struct Target *also; /* Nothing goes to this colour; which output of the shader does; the next colour, which has nothing but itself. */
} Target;
enum { SAMPLES = 4, MOST_COLORS = 6 };
/* From the middle of a pixel, in sixteenths. `y` is for rows from the top. */
static const int SAMPLE_X[SAMPLES] = {-2, 6, -6, 2}, SAMPLE_Y[SAMPLES] = {-6, -2, 2, 6};

enum { HEAD = 10, MOST_PARTS = 64 }; /* A vertex: x y z w in clip space, x y in sixteenths of a pixel, z, 1/w, point size, sides it is outside of; then its varyings. */
enum { V_FX = 4, V_FY, V_Z, V_IW, V_SIZE, V_OUT };

struct Program;
/* The parts of a program a tile needs. */
typedef struct { uint32_t nparts; const uint32_t *slot; const uint8_t *flat; } Parts;
typedef struct Draw {
    Parts parts;
    const struct Program *program; const State *s; const Target *t; const Stage *fs; vf *vs_consts, *fs_consts;
    const Unit *(*units)[4]; const vf *order;
    int clip[4], point_clip[4]; /* Left, bottom, right, top. */
    bool plain; /* The shader gives every pixel the same colour, which replaces what is there: `solid` in tile.c. */
    bool late_z, probe, test_z, write_z, test_s, count; /* `late_z`: tests come after the shader; `probe`: but what is hidden already isn't shaded. */
    uint32_t mask, blend, query; bool colors; const struct Draw *also; /* `colors`: it writes to any. `also`: the same draw for the next colour, whose target, mask, blend and at_color count. */
    uint32_t mode, first, count_, index, instances; const uint8_t *indices; size_t indices_len; const struct Fetch *fetch; bool restart;
    int32_t at_x, at_y, at_z, at_w, at_kill, at_front, at_px, at_py, at_depth, at_color[4]; /* Slots of the frame, or -1. */
} Draw;
typedef struct { int32_t x[3], y[3]; const float *v[3]; const Draw *d; float z0, zx, zy, x0, y0; bool front, point; float px, py, size; } Tri;
typedef struct Refs { struct Refs *next; uint32_t n; const Tri *tri[30]; } Refs;
typedef struct { Refs *first, *last; } Bin;

typedef struct { float a[MOST_PARTS + 1], x[MOST_PARTS + 1], y[MOST_PARTS + 1]; const Tri *tri; } Planes; /* The first is 1/w. */
typedef struct { const Tri *tri; Planes *p; int x, y; uint32_t mask, cover; } Quad; /* `cover`: the mask of each sample, four bits each. */

typedef struct Batch Batch;
struct Thread {
    const vf *order; /* The first constants: K_LANES to K_DY0. */
    const Unit *(*units)[4];
    vf *scatter; /* Where compiled code stores with an index. */
    vf *frame;
    size_t frame_slots;
    Planes planes[2]; int plane;
    Quad held; bool holds;
    const Draw *solid_of; uint32_t solid; /* The colour of a plain draw. */
    uint32_t ticks;
    uint64_t *samples; /* By query of the batch. */
    Arena arena;
    Batch *batch;
    struct { uint32_t *key, *slot, *epoch, now; } seen; /* Vertices of the piece at hand. */
};
bool out_of_time(Batch *b);
void stuck(Batch *b);
void draw_tri(Thread *t, const Tri *tri, int tile_x, int tile_y);
void flush_quads(Thread *t);
void resolve(const Target *t, int tile_x, int tile_y);
enum { TILE = 64 };
void SHADER_CALL sample_call(vf *area, const Look *l, Thread *t);
void sample_tables(void);
void SHADER_CALL size_call(vf *area, const Look *l, Thread *t);
/* The function of math.c for an operation, or NULL. */
Called math_call(uint32_t op);
float half_to_float(uint32_t h);
