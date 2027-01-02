/* Flashwright: opt.h's compiler: from a function's instructions to values that are set once, and those to registers. loops.c writes the code. */
#include <stdlib.h>
#include <string.h>
#include "opt_nodes.h"
#if defined(__x86_64__) || defined(__aarch64__)

static Step step_at(const Made *m, u32 pc) {
    const u32 *ip = m->code + pc; u32 i = *ip, op = i & 127; Step s = {op, i >> 8 & 255, i >> 16 & 255, i >> 24, 1, NIL, NIL, false};
    if (i & 128) { s.a = ip[1]; s.b = ip[2]; s.c = ip[3]; s.size = 4; }
    if (op == O_RARE) { s.op = i >> 8 & 255; if (s.op == O_SWITCH) s.size = 4 + (ip[3] + 1) * 2; }
    switch (s.op) {
        case O_JMP: s.ends = true; /* fall through */
        case O_JF: case O_JT: case O_JNULL: case O_JDEF: case O_JEMPTY: case O_JFCMP: case O_LOOP_LT: case O_LOOP_GT: case O_ENUM_NEXT: s.to = s.b; break;
        case O_LOOP_ENV: s.to = s.b + 5; s.other = m->code[s.b + 3]; break;
        case O_EXIT: s.to = s.b; s.ends = true; break;
        case O_RET: case O_SWITCH: case O_RESUME: s.ends = true; break;
        default: if (s.op == 44 /* RAISE */ || s.op == 53 /* CONST_ERR */) s.ends = true;
    }
    return s;
}
/* The registers that an instruction reads, and writes whatever they had. False for one that isn't known here, which may read all. */
#define SET(l, r) do { u32 r_ = (r); if (r_ != NIL && r_ < m->regs) (l)[r_ >> 6] |= 1ull << (r_ & 63); } while (0)
#define HAS(l, r) ((l)[(r) >> 6] >> ((r) & 63) & 1)
static bool effects(const Made *m, u32 pc, const Step *s, u64 *reads, u64 *writes) {
    u32 i = m->code[pc], a = s->a, b = s->b, c = s->c, k;
    switch (s->op) {
        case O_MOV: case O_UN: case O_GET: case O_TO_KEY: case O_AS_NUM: case O_UPDATE: case O_TO_TEXT: case O_ITER: case O_NEXT: SET(reads, b); SET(writes, a); return true;
        case O_LOAD: case O_ARG: case O_TOP: case O_SCOPED: case O_OBJECT: case O_CLOSURE: SET(writes, a); return true;
        case 2: case 3: case 4: case 5: case 6: case 8: case 9: case 10: case 11: case 12: case 13: case 14: case 15: case 16: case 17: case 18: case 19: case 20: case 21: case O_IN: case O_INSTANCEOF:
            SET(reads, b); SET(reads, REGISTER_OF(c)); SET(writes, a); return true;
        case O_JMP: return true;
        case O_JF: case O_JT: case O_JNULL: case O_JDEF: case O_JEMPTY: case O_SET_TOP: case O_SET_SCOPED: case O_COERCIBLE: case O_CHECK: case O_SWITCH: SET(reads, a); return true;
        case O_RET: SET(reads, a); return true;
        case O_PUT: SET(reads, a); SET(reads, b); return true;
        case O_INDEX: SET(reads, b); SET(reads, c); SET(writes, a); return true;
        case O_SETINDEX: SET(reads, a); SET(reads, b); SET(reads, c); return true;
        case O_CALL: for (k = 0; k < c + 2; k++) SET(reads, b + k); SET(writes, a); return true;
        case O_NEW: for (k = 0; k < c + 2; k++) SET(reads, b + k); SET(writes, a); return true;
        case O_BARE_CALL: SET(reads, b); for (k = 2; k < c + 2; k++) SET(reads, b + k); SET(writes, a); return true;
        case O_INVOKE: { const Site *t = m->sites + c; SET(reads, b); if (t->parameter) SET(reads, t->parameter - 1); SET(writes, a); return true; }
        case O_LEAVE: case O_STEP_LOCAL: case O_ENV: case O_REENV: SET(reads, a); SET(writes, a); return true;
        case O_CLEAR: for (k = 0; k < b; k++) SET(writes, a + k); return true;
        case O_LOOP_LT: case O_LOOP_GT: SET(reads, a); SET(reads, REGISTER_OF(c)); return true;
        case O_LOOP_ENV: SET(reads, a); return true;
        case O_JFCMP: SET(reads, a); if (c != NIL) SET(reads, REGISTER_OF(c)); return true;
        case O_RECORD: for (k = 0; k < ((const Shape *)m->q[Q_SHAPES])[b].count; k++) SET(reads, c + k); SET(writes, a); return true;
        case O_ARRAY: for (k = 0; k < b; k++) SET(reads, c + k); SET(writes, a); return true;
        case O_APPEND: SET(reads, a); SET(reads, b); return true;
        case O_DEFINE: SET(reads, a); SET(reads, b); SET(reads, c); return true;
    }
    (void)i; return false;
}
/* What may be used later, before each instruction, for the whole function: it can go on anywhere in the template code. */
static void liveness(Made *m) {
    int w = m->w; m->live = calloc((size_t)m->n_words * (size_t)w + 1, 8); if (!m->live) { m->failed = true; return; }
    u32 *starts = malloc((m->n_words + 1) * sizeof *starts); if (!starts) { m->failed = true; return; } int n = 0;
    for (u32 pc = m->from; pc < m->end;) { Step s = step_at(m, pc); starts[n++] = pc; if (s.op == O_TRY || s.op == O_FINALLY) m->all = true; pc += s.size; }
    for (bool more = true; more && !m->all;) {
        more = false;
        for (int i = n - 1; i >= 0; i--) {
            u32 pc = starts[i]; Step s = step_at(m, pc); u64 *l = m->live + (size_t)(pc - m->from) * (size_t)w, reads[4] = {0}, writes[4] = {0}, out[4] = {0}; bool known = effects(m, pc, &s, reads, writes);
#define ALSO_LIVE(at) do { u32 at_ = (at); if (at_ != NIL && at_ >= m->from && at_ < m->end) for (int k = 0; k < w; k++) out[k] |= m->live[(size_t)(at_ - m->from) * (size_t)w + (size_t)k]; } while (0)
            if (!s.ends) ALSO_LIVE(pc + s.size);
            if (s.op == O_SWITCH) { ALSO_LIVE(pc + s.size); ALSO_LIVE(m->code[pc + 2]); for (u32 k = 0; k <= m->code[pc + 3]; k++) if (m->code[pc + 4 + k * 2] != NIL) ALSO_LIVE(m->code[pc + 5 + k * 2]); }
            ALSO_LIVE(s.to); ALSO_LIVE(s.other);
            for (int k = 0; k < w; k++) { u64 v = known ? (out[k] & ~writes[k]) | reads[k] : ~0ull; if (!k) v |= 0x1E; if (v != l[k]) { l[k] = v; more = true; } }
        }
    }
    free(starts);
}
static bool alive(const Made *m, u32 pc, u32 r) { return m->all || (pc >= m->from && pc < m->end && HAS(m->live + (size_t)(pc - m->from) * (size_t)m->w, r)); }

/* Blocks. */
enum { BEFORE, ITSELF, AFTER };
static int block_new(Made *m, u32 pc, u32 near, u32 rank) { Block *b = PUSH(m->blocks, m->bn, m->bcap); memset(b, 0, sizeof *b); b->pc = b->end = pc; b->key = (near - m->from + 1) << 8 | rank; b->to = b->fall = b->term = b->dom = b->loop = b->state_of = b->phis = -1; return m->bn - 1; }
static void edge(Made *m, int from, int to) { Block *b = m->blocks + to; *PUSH(b->from, b->from_n, b->from_cap) = from; }
static const Note *note_at(const Made *m, u32 pc) { return m->o->notes + (pc - m->from); }
static int by_key(const void *a, const void *b) { u32 x = ((const Block *)a)->key, y = ((const Block *)b)->key; return x < y ? -1 : x > y; }
/* Finds the blocks that were seen running from ENTRY on, in the order of the code, with one in front of each loop, one for each way back and one for each way to where others come from as well.
 * What wasn't seen, and what lies before ENTRY, is where the template code goes on. */
static void blocks(Made *m) {
    uint8_t *mark = calloc(m->n_words + 1, 1); /* 1: runs, 2: a block starts, 4: a loop does. */ u32 *work = malloc((m->n_words + 1) * sizeof *work); int wn = 0; int32_t *at = malloc((m->n_words + 1) * sizeof *at), *where = NULL;
    if (!mark || !work || !at) abort();
#define INSIDE(to) ((to) >= m->entry && (to) < m->end)
#define LEAD(to) do { u32 to_ = (to); if (INSIDE(to_) && !(mark[to_ - m->from] & 2)) { mark[to_ - m->from] |= 2; work[wn++] = to_; } } while (0)
#define CASES(pc, s, DO) do { DO((pc) + (s).size); DO(m->code[(pc) + 2]); for (u32 k_ = 0; k_ <= m->code[(pc) + 3]; k_++) if (m->code[(pc) + 4 + k_ * 2] != NIL) DO(m->code[(pc) + 5 + k_ * 2]); } while (0)
    LEAD(m->entry);
    while (wn) for (u32 pc = work[--wn]; pc < m->end;) {
        if (mark[pc - m->from] & 1) break;
        mark[pc - m->from] |= 1; Step s = step_at(m, pc); if (!note_at(m, pc)->seen) break;
        if (s.to != NIL) { if (s.to <= pc && INSIDE(s.to)) mark[s.to - m->from] |= 4; LEAD(s.to); }
        if (s.other != NIL) LEAD(s.other);
        if (s.op == O_SWITCH) CASES(pc, s, LEAD);
        pc += s.size; if (s.ends) break;
        if (s.to != NIL) { LEAD(pc); break; }
    }
    for (u32 k = 0; k <= m->n_words; k++) at[k] = -1;
    block_new(m, m->entry, m->from - 1, BEFORE); m->blocks[0].enter = true;
    for (u32 pc = m->entry; pc < m->end; pc += step_at(m, pc).size) {
        uint8_t k = mark[pc - m->from]; if ((k & 3) != 3) continue;
        int pre = k & 4 ? block_new(m, pc, pc, BEFORE) : -1, b = block_new(m, pc, pc, ITSELF); at[pc - m->from] = pre >= 0 ? pre : b; if (pre >= 0) { m->blocks[b].head = true; m->blocks[pre].fall = b; }
    }
    int inside = m->bn;
#define PLACE_OF(pc_) ({ u32 to_ = (pc_); int p_ = INSIDE(to_) ? at[to_ - m->from] : -1; if (p_ < 0) { p_ = block_new(m, to_, m->blocks[b].pc, 250); m->blocks[p_].out = true; } p_; })
    for (int b = 1; b < inside; b++) {
        if (m->blocks[b].fall >= 0) continue; /* In front of a loop. */
        u32 pc = m->blocks[b].pc; Step s;
        for (;;) { s = step_at(m, pc); pc += s.size; if (!note_at(m, pc - s.size)->seen) { s.to = s.other = NIL; s.ends = true; s.op = O_RET; break; } if (s.ends || s.to != NIL || pc >= m->end || mark[pc - m->from] & 2) break; }
        m->blocks[b].end = pc; u32 last = pc - s.size, rank = AFTER; int to = -1, fall = -1;
        if (s.op == O_SWITCH) {
#define CASE(to_) do { u32 t_ = (to_); bool had = !INSIDE(t_) || at[t_ - m->from] < 0; for (int j = inside; j < m->bn && !had; j++) had = m->blocks[j].enter && m->blocks[j].pc == t_; if (!had) { int l = block_new(m, t_, m->blocks[b].pc, rank < 240 ? rank++ : 240); m->blocks[l].enter = true; m->blocks[l].fall = at[t_ - m->from]; m->blocks[l].of = b; } } while (0)
            CASES(last, s, CASE); continue;
        }
        if (s.to != NIL) {
            if (s.to <= last && INSIDE(s.to) && at[s.to - m->from] >= 0) { to = block_new(m, s.to, m->blocks[b].pc, rank++); m->blocks[to].turn = true; m->blocks[to].fall = at[s.to - m->from] + 1; } else to = PLACE_OF(s.to);
        }
        if (s.other != NIL) fall = PLACE_OF(s.other); else if (!s.ends) fall = PLACE_OF(pc);
        if (s.op == O_JMP || s.op == O_EXIT) { fall = to; to = -1; }
        m->blocks[b].to = to; m->blocks[b].fall = fall;
    }
    { int b = 0; m->blocks[0].fall = PLACE_OF(m->entry); }
    for (int b = 0, n = m->bn; b < n; b++) { if (m->blocks[b].to >= 0) edge(m, b, m->blocks[b].to); if (m->blocks[b].fall >= 0) edge(m, b, m->blocks[b].fall); if (b >= inside && m->blocks[b].enter) edge(m, m->blocks[b].of, b); }
    /* A way from where two go to where several come from. */
    for (int b = 1; b < inside; b++) for (int side = 0; side < 2 && m->blocks[b].to >= 0 && m->blocks[b].fall >= 0; side++) {
        int to = side ? m->blocks[b].fall : m->blocks[b].to; if (m->blocks[to].from_n < 2) continue;
        int l = block_new(m, m->blocks[to].pc, m->blocks[b].pc, 241 + (u32)side); m->blocks[l].fall = to; if (side) m->blocks[b].fall = l; else m->blocks[b].to = l;
        for (int k = 0; k < m->blocks[to].from_n; k++) if (m->blocks[to].from[k] == b) { m->blocks[to].from[k] = l; break; }
        edge(m, b, l);
    }
    /* In order. */
    for (int b = 0; b < m->bn; b++) m->blocks[b].of = b;
    qsort(m->blocks, (size_t)m->bn, sizeof *m->blocks, by_key); where = malloc((size_t)m->bn * sizeof *where); if (!where) abort();
    for (int b = 0; b < m->bn; b++) where[m->blocks[b].of] = b;
    for (int b = 0; b < m->bn; b++) { Block *x = m->blocks + b; if (x->to >= 0) x->to = where[x->to]; if (x->fall >= 0) x->fall = where[x->fall]; for (int k = 0; k < x->from_n; k++) x->from[k] = where[x->from[k]]; }
    free(mark); free(work); free(at); free(where);
}
/* Loops, from the outer ones to the inner ones, and what each block is always reached through. */
static void loops_of(Made *m) {
    for (int b = 0; b < m->bn; b++) if (m->blocks[b].head) { Loop *l = PUSH(m->loops, m->ln, m->lcap); memset(l, 0, sizeof *l); l->head = b; l->pre = b - 1; l->last = b; l->up = -1; for (int k = 0; k < m->blocks[b].from_n; k++) if (m->blocks[b].from[k] > l->last) l->last = m->blocks[b].from[k]; }
    for (int i = 0; i < m->ln; i++) {
        Loop *l = m->loops + i; for (int k = i - 1; k >= 0; k--) if (m->loops[k].last >= l->head) { if (m->loops[k].last < l->last) { m->failed = true; return; } l->up = k; break; }
        for (int b = l->head; b <= l->last; b++) { m->blocks[b].loop = i; if (b > l->head) for (int k = 0; k < m->blocks[b].from_n; k++) if (m->blocks[b].from[k] < l->head || m->blocks[b].from[k] > l->last) { m->failed = true; return; } }
    }
    for (bool more = true; more;) {
        more = false;
        for (int b = 1; b < m->bn; b++) {
            int d = -1;
            for (int k = 0; k < m->blocks[b].from_n; k++) { int p = m->blocks[b].from[k]; if (p && m->blocks[p].dom < 0) continue; if (d < 0) { d = p; continue; } while (p != d) { while (p > d) p = m->blocks[p].dom; while (d > p) d = m->blocks[d].dom; } }
            if (d >= 0 && d != m->blocks[b].dom) { m->blocks[b].dom = d; more = true; }
        }
    }
}
static bool dominates(const Made *m, int a, int b) { while (b > a) b = m->blocks[b].dom; return a == b; }
static bool in_loop(const Made *m, int b, int l) { return b >= m->loops[l].head && b <= m->loops[l].last; }

/* Values. */
#define N(i) (m->nodes + (i))
static int hash_of(const Node *n) { u64 h = (n->op | (u64)n->kind << 8 | (u64)n->t << 16) * 0x9E3779B97F4A7C15ull ^ (u32)n->a * 0xC2B2AE3D27D4EB4Full ^ (u32)n->b * 0x165667B19E3779F9ull ^ n->x * 0x27D4EB2F165667C5ull ^ n->k * 0x9E3779B185EBCA87ull; return (int)(h >> 54); }
static uint32_t memory(const Made *m, int part) { return part == M_NEVER ? 0 : m->mem[part]; }
static int node_in(Made *m, int block, Node n) {
    n.next = -1; n.block = block; n.reg = -1; n.spill = -1; n.hint = -1; n.from = -1; n.to = -1; int i = m->n; *PUSH(m->nodes, m->n, m->cap) = n; Block *b = m->blocks + block; if (n.op != N_CONST && n.op != N_PHI) *PUSH(b->list, b->n, b->cap) = i;
    if (m->n > 30000) m->failed = true;
    return i;
}
static int plain(Made *m, Node n) { n.state = -1; n.dep = n.dep ? n.dep : -1; n.gen = m->gen; return node_in(m, m->at, n); }
#define STATE_NOW (-2)
/* The frame as it has to be for the template code to go on at `pc`. */
static int state_of(Made *m, const Reg *r, u32 pc, bool counts) {
    int first = m->kn; for (u32 i = 0; i < m->regs; i++) if (r[i].v >= 0 && !r[i].clean && alive(m, pc, i)) *PUSH(m->kept, m->kn, m->kcap) = (Kept){(int32_t)i, r[i].v};
    *PUSH(m->exits, m->en, m->ecap) = (Exit){pc, (u32)first, (u32)(m->kn - first), NIL, counts}; return m->en - 1;
}
static int state_now(Made *m) { if (m->state < 0) m->state = state_of(m, m->r, m->pc, true); return m->state; }
/* A value that depends on nothing but its operands and a part of memory: the same as one before, if there is one, or else in front of all loops that don't change it. CHECKS: it may leave. */
static int pure(Made *m, Node n, int part, bool checks) {
    n.dep = n.dep ? n.dep : -1; n.ver = memory(m, part); n.gen = m->gen; int h = hash_of(&n), i;
    for (i = m->table[h]; i >= 0; i = N(i)->next) {
        const Node *o = N(i); if (o->op == n.op && o->kind == n.kind && o->t == n.t && o->a == n.a && o->b == n.b && o->x == n.x && o->k == n.k && o->ver == n.ver && (o->gen == n.gen || n.op == N_CONST) && (n.op == N_CONST || dominates(m, o->block, m->at))) return i;
    }
    int at = m->at, state = -1;
    if (n.op == N_CONST) at = 0;
    else {
        int l = m->blocks[at].loop; bool front = false;
        while (l >= 0 && !m->loops[l].calls && !(part < M_NEVER && m->loops[l].writes >> part & 1) && !(checks && m->o->near)) {
#define OUTSIDE_OF(i) ((i) < 0 || N(i)->op == N_CONST || !in_loop(m, N(i)->block, l))
            if (!OUTSIDE_OF(n.a) || !OUTSIDE_OF(n.b) || !OUTSIDE_OF(n.dep)) break;
            at = m->loops[l].pre; l = m->loops[l].up; front = true;
        }
        n.far = front; if (checks) state = front ? m->blocks[at].state_of : state_now(m);
    }
    n.state = state; i = node_in(m, at, n); N(i)->next = m->table[h]; m->table[h] = i; return i;
}
static int constant(Made *m, uint8_t t, u64 k) { return pure(m, (Node){.op = N_CONST, .t = t, .a = -1, .b = -1, .c = -1, .k = k}, M_NEVER, false); }
#define INT_OF(i) constant(m, INTS, (u32)(i))
static bool is_const(const Made *m, int i) { return m->nodes[i].op == N_CONST; }
/* A constant as what it is. */
static int known_value(Made *m, u64 v) {
    if (IS_INT(v)) return INT_OF(v);
    if (IS_NUM(v)) return constant(m, DBLS, v);
    if (v == TRUEV || v == FALSEV) return constant(m, BOOLS, v == TRUEV);
    return constant(m, BOXV, v);
}
static int one_of(Made *m, uint8_t op, uint8_t t, int a) { return pure(m, (Node){.op = op, .t = t, .a = a, .b = -1, .c = -1}, M_NEVER, false); }
static int two_of(Made *m, uint8_t op, uint8_t t, int a, int b) { return pure(m, (Node){.op = op, .t = t, .a = a, .b = b, .c = -1}, M_NEVER, false); }
static int check(Made *m, uint8_t op, uint8_t t, int a, u32 x, u64 k, int dep, int part) { return pure(m, (Node){.op = op, .t = t, .a = a, .b = -1, .c = -1, .x = x, .k = k, .dep = dep}, part, true); }
static int load(Made *m, uint8_t op, uint8_t t, int a, u32 x, int dep, int part) { return pure(m, (Node){.op = op, .t = t, .a = a, .b = -1, .c = -1, .x = x, .dep = dep}, part, false); }
/* From now on `part` of memory has something else. */
static void written(Made *m, int part) { m->mem[part] = ++m->next; if (part < M_ELEMENT) m->mem[M_ANY] = ++m->next; }

static uint8_t seen_of(const Made *m, int v) { switch (N(v)->t) { case INTS: return SEEN_INT; case DBLS: return SEEN_NUMBER; case BOOLS: return SEEN_BOOL; case CELL: return N(v)->op == N_TEXT ? SEEN_STRING : SEEN_OBJECT; } return N(v)->known_as; }
/* Everywhere where `from` was, its better known form goes. */
static int better(Made *m, int from, int to) { for (u32 i = 0; i < m->regs; i++) if (m->r[i].v == from) m->r[i].v = to; return to; }
/* The value of register `r`. */
static int read(Made *m, u32 r) {
    Reg *x = m->r + r; if (x->v >= 0) return x->v;
    uint8_t t = x->known == SEEN_INT ? INTS : x->known == SEEN_OBJECT ? CELL : BOXV;
    int i = pure(m, (Node){.op = N_REG, .t = t, .a = -1, .b = -1, .c = -1, .x = r}, M_STACK, false); if (t == BOXV) N(i)->known_as = x->known;
    x->v = i; x->clean = true; return i;
}
static int operand(Made *m, u32 c) { if (c < 128) return read(m, c); if (c < RHS_CONST) return INT_OF(c - 128); if (c >= 0x80000000u) return read(m, c & 0x7FFFFFFF); return known_value(m, m->K[c & ~RHS_CONST]); }
static void assign(Made *m, u32 r, int v) { m->r[r] = (Reg){v, false, 0}; }
/* What `v` is as far as the code knows, or else what the notes say it was. */
static uint8_t likely(const Made *m, int v, uint8_t noted) { uint8_t k = seen_of(m, v); return k ? k : noted; }

/* `v` as a boxed value, a number, and so on. -1: it can't be one. */
static int boxed(Made *m, int v) {
    const Node *n = N(v); if (n->t == BOXV) return v;
    if (n->op == N_CONST) return constant(m, BOXV, n->t == INTS ? INTV(n->k) : n->t == BOOLS ? BOOLV(n->k) : n->k);
    return pure(m, (Node){.op = N_BOX, .t = BOXV, .kind = n->op == N_TEXT ? 1 : 0, .a = v, .b = -1, .c = -1}, M_NEVER, false);
}
static int whole_number(Made *m, int v) {
    const Node *n = N(v); if (n->t == INTS) return v;
    if (n->t == DBLS) { if (n->op == I2D) return n->a; if (n->op == N_CONST) return -1; return pure(m, (Node){.op = D2I_X, .t = INTS, .a = v, .b = -1, .c = -1}, M_NEVER, true); }
    if (n->t != BOXV || n->op == N_CONST) return -1;
    return better(m, v, pure(m, (Node){.op = UNBOX_I, .t = INTS, .a = v, .b = -1, .c = -1}, M_NEVER, true));
}
static int number(Made *m, int v) {
    const Node *n = N(v); if (n->t == DBLS) return v;
    if (n->t == INTS) { if (n->op == N_CONST) return constant(m, DBLS, dblv((int32_t)n->k)); int d = one_of(m, I2D, DBLS, v); N(d)->whole = 31; return d; }
    if (n->t != BOXV || n->op == N_CONST) return -1;
    return better(m, v, pure(m, (Node){.op = UNBOX_D, .t = DBLS, .a = v, .b = -1, .c = -1}, M_NEVER, true));
}
static int object(Made *m, int v) {
    const Node *n = N(v); if (n->t == CELL && n->op != N_TEXT) return v;
    if (n->t != BOXV || n->op == N_CONST) return -1;
    return better(m, v, pure(m, (Node){.op = N_CELL, .t = CELL, .a = v, .b = -1, .c = -1}, M_NEVER, true));
}
static int truth(Made *m, int v) {
    const Node *n = N(v); if (n->t == BOOLS) return v;
    if (n->t != BOXV || n->op == N_CONST) return -1;
    return better(m, v, pure(m, (Node){.op = N_TRUTH, .t = BOOLS, .a = v, .b = -1, .c = -1}, M_NEVER, true));
}
/* A number that is used only for its low 32 bits. What was added up from whole numbers needn't have been a double. */
static int low_bits(Made *m, int v) {
    const Node *n = N(v); if (n->t == INTS || n->t == BOOLS) return v;
    if (n->t == BOXV) return -1;
    if (n->t != DBLS) return -1;
    if (n->op == I2D || n->op == U2D) return n->a;
    if (n->op == N_CONST) { u32 i; return bits_of(n->k, &i) ? INT_OF(i) : -1; }
    if (n->whole && n->whole <= 52 && (n->op == ADD_D || n->op == SUB_D || n->op == MUL_D)) { int a = n->a, b = n->b; uint8_t op = n->op; a = low_bits(m, a); b = low_bits(m, b); return pure(m, (Node){.op = op == ADD_D ? ADD_I : op == SUB_D ? SUB_I : IMUL_I, .t = INTS, .kind = 1, .a = a, .b = b, .c = -1}, M_NEVER, false); }
    return one_of(m, D2I, INTS, v);
}
static int as_number(Made *m, int v, uint8_t noted) { uint8_t k = likely(m, v, noted); return !k || k & ~SEEN_NUMBER ? -1 : k == SEEN_INT ? whole_number(m, v) : number(m, v); }

/* Everything that later code needs goes to the frame, for somebody else to go on, and what comes back is there. */
static void flush(Made *m, u32 pc) {
    for (u32 i = 0; i < m->regs; i++) if (m->r[i].v >= 0 && !m->r[i].clean && alive(m, pc, i)) { plain(m, (Node){.op = N_KEEP, .a = m->r[i].v, .b = -1, .c = -1, .x = i}); m->r[i].clean = true; m->mem[M_STACK] = ++m->next; }
}
static void forget(Made *m, bool keep) {
    for (u32 i = 0; i < m->regs; i++) { Reg *r = m->r + i; *r = (Reg){-1, true, keep && r->clean ? r->v >= 0 ? seen_of(m, r->v) : r->known : 0}; }
    m->gen = ++m->next; for (int i = 0; i < 64; i++) m->mem[i] = ++m->next;
}

/* Properties that a site finds in cells of a few shapes. */
static int ways_of(const Made *m, const Site *s, bool write, Way *to) {
    int n = 0; u32 epoch = (u32)m->q[Q_EPOCH];
    for (int i = 0; i < 4; i++) if (s->shapes[i]) { bool held = s->watched >> i & 1; if ((held && (write || s->epoch != epoch)) || (write && s->watched >> i & 16)) return 0; to[n++] = (Way){s->shapes[i], s->slots[i], held}; }
    if (!write && s->inherited && s->inherited < OF_STRING && s->epoch == epoch && s->holder) { for (int i = 0; i < n; i++) if (to[i].shape == s->inherited) return n; if (s->slot >= ACCESS_SLOT) return 0; to[n++] = (Way){s->inherited, s->holder, true}; }
    return n;
}
/* A property that a cell doesn't have yet and that has room in it. */
static bool grows_at(const Made *m, const Site *s) { const Shape *k = (const Shape *)m->q[Q_SHAPES] + s->inherited; return s->inherited && s->inherited < OF_STRING && !s->shapes[0] && !s->holder && s->epoch == (u32)m->q[Q_EPOCH] && k->count < k->inline_slots; }
static int part_of(u32 off) { return off & OVERFLOW_OFFSET ? M_FAR + (int)(off & 7) : M_WORD + (int)(off % 24); }
/* Where a top-level name is, and the cells whose shapes say so. 0: not for here. */
static u32 name_place(const Made *m, u32 b, u32 c, bool read, u32 *cell, u32 *owner) {
    if (c & 127 || !m->q[Q_NAMES]) return 0;
    u32 p = top_place(m->H, NULL, m->q, b, c, read); const NameIC *n = (const NameIC *)m->q[Q_NAMES] + b; *cell = (u32)m->q[Q_LEXICAL]; *owner = n->owner ? n->module ? n->module : (u32)m->q[Q_GLOBAL] : 0; return p;
}
static bool numbers(uint8_t k) { return k && !(k & ~SEEN_NUMBER); }
/* Built-in functions that need no call, as makes.h numbers them. */
enum { CODE_AT = 1, IMUL = 3, SQRT, FLOOR, CEIL, ABS, LEAST, MOST_OF, TYPED_LENGTH = 16, ROUND, TRUNC };
/* The getter that `length` of a typed array calls at this site, when it's the built-in one. 0: not that. */
static u32 typed_getter(const Made *m, const Note *n, const Site *s) {
    if (s->key != m->q[Q_LENGTH] || n->kind < KIND_TYPED || n->kind == KIND_SEVERAL || s->slot != ACCESS_SLOT || s->epoch != (u32)m->q[Q_EPOCH] || !s->holder || !s->inherited) return 0;
    u64 pair = m->H[s->holder], fn = m->H[(u32)pair + 1]; return IS_OBJ(fn) && CLASS(m->H[(u32)fn]) == C_NATIVE && opt_native(m->q, (u32)fn) == TYPED_LENGTH ? (u32)fn : 0;
}
/* What can be compared by its bits: nothing that is equal to something with others. */
static bool by_bits(uint8_t k) { return k && !(k & ~(SEEN_OBJECT | SEEN_NULL | SEEN_BOOL)); }
static uint8_t noted_operand(const Made *m, u32 c, uint8_t noted) {
    if (c < 128 || c >= 0x80000000u) return noted;
    u64 v = c < RHS_CONST ? INTV(c - 128) : m->K[c & ~RHS_CONST]; return IS_INT(v) ? SEEN_INT : IS_NUM(v) ? SEEN_DOUBLE : v == TRUEV || v == FALSEV ? SEEN_BOOL : NULLISH(v) ? SEEN_NULL : IS_STR(v) ? SEEN_STRING : SEEN_OTHER;
}
static bool compares(u32 k, uint8_t x, uint8_t y) { return (numbers(x) && numbers(y)) || (k >= 14 && k <= 15 && (by_bits(x) || by_bits(y))) || (k >= 12 && k <= 13 && ((x == SEEN_OBJECT && y == SEEN_OBJECT) || (x == SEEN_BOOL && y == SEEN_BOOL))); }
/* What a call is that needs none: a function of Math or of strings that it always was, with what it takes. 0: a call. */
static u32 arguments_of(const Made *m, const Step *s) { return s->op == O_INVOKE ? (m->sites + s->c)->parameter != 0 : s->c; }
static u32 argument(const Made *m, const Step *s, u32 i) { return s->op == O_INVOKE ? (m->sites + s->c)->parameter - 1u : s->b + 2 + i; }
static u32 builtin(const Made *m, const Note *n, const Step *s) {
    if (n->target < 2 || CLASS(m->H[n->target]) != C_NATIVE || (s->op != O_CALL && s->op != O_INVOKE)) return 0;
    u32 k = opt_native(m->q, n->target), argc = arguments_of(m, s); if (k == CODE_AT) return argc == 1 && numbers(n->a) && n->b == SEEN_STRING && n->r == SEEN_INT ? k : 0;
    return k == IMUL || k == LEAST || k == MOST_OF ? argc == 2 && numbers(n->a) && numbers(n->c) ? k : 0 : ((k >= SQRT && k <= ABS) || k == ROUND || k == TRUNC) && argc >= 1 && numbers(n->a) ? k : 0;
}
/* Whether an instruction is done right here, and then what parts of memory it writes. All others need the whole frame, and what is known of memory ends there. */
static bool simple(const Made *m, u32 pc, const Step *s, u64 *writes) {
    const Note *n = note_at(m, pc); uint8_t a = n->a, b = n->b, c = noted_operand(m, s->c, n->c); Way w[5]; const Site *site = m->sites + s->c; u32 x, y; if (!n->seen) return true; if (n->seen & HARD) return false;
    switch (s->op) {
        case O_CALL: case O_INVOKE: return builtin(m, n, s) && (s->op == O_CALL || ways_of(m, site, false, w) == 1 || n->b == SEEN_STRING);
        case O_MOV: case O_LOAD: case O_JMP: case O_JF: case O_JT: case O_JNULL: case O_JDEF: case O_JEMPTY: case O_CLEAR: case O_SCOPED: case O_COERCIBLE: case O_CHECK: case O_LEAVE: case O_ARG: case O_RET: return true;
        case O_EXIT: return !m->all;
        case 2: case 3: case 4: case 5: case 6: case 8: case 9: case 10: case 11: case 12: case 13: return numbers(b) && numbers(c);
        case 14: case 15: case 16: case 17: case 18: case 19: case 20: case 21: return compares(s->op - 2, b, c);
        case O_JFCMP: return s->c == NIL || compares(m->code[pc] >> 24, a, c);
        case O_UN: return s->c == 2 || s->c == 5 || ((s->c == 0 || s->c == 1 || s->c == 3) && numbers(b));
        case O_AS_NUM: case O_UPDATE: return numbers(b);
        case O_STEP_LOCAL: return numbers(a);
        case O_LOOP_LT: case O_LOOP_GT: return numbers(a) && numbers(c);
        case O_LOOP_ENV: return a == SEEN_INT;
        case O_TO_KEY: return b == SEEN_INT;
        case O_SET_SCOPED: *writes |= 1ull << (s->c < ENV_INLINE ? part_of(ENV_FIRST + s->c) : part_of(OVERFLOW_OFFSET | (1 + s->c - ENV_INLINE))); return true;
        case O_TOP: return name_place(m, s->b, s->c, true, &x, &y) != 0;
        case O_SET_TOP: if (!name_place(m, s->b, s->c, false, &x, &y)) return false; *writes |= 0xFFFFFFFFull | 1ull << M_ANY; return true;
        case O_GET: return (site->key == m->q[Q_LENGTH] && b == SEEN_OBJECT && n->kind == KIND_ARRAY) || (site->key == m->q[Q_LENGTH] && b == SEEN_STRING) || (b == SEEN_OBJECT && typed_getter(m, n, site)) || (b == SEEN_OBJECT && ways_of(m, site, false, w) > 0);
        case O_PUT:
            if (b != SEEN_OBJECT) return false;
            if (grows_at(m, site)) { *writes |= 1ull << part_of(2 + ((const Shape *)m->q[Q_SHAPES])[site->inherited].count) | 1ull << M_SHAPE | 1ull << M_ANY; return true; }
            switch (ways_of(m, site, true, w)) { case 0: return false; case 1: *writes |= 1ull << part_of(w[0].off) | 1ull << M_ANY; return true; default: *writes |= 0xFFFFFFFFull | 1ull << M_ANY; return true; }
        case O_INDEX: return b == SEEN_OBJECT && numbers(n->c) && n->kind && n->kind != KIND_SEVERAL;
        case O_SETINDEX: if (b != SEEN_OBJECT || !numbers(n->c) || !n->kind || n->kind == KIND_SEVERAL) return false; if (n->kind == KIND_ARRAY) { *writes |= 1ull << M_ELEMENT; return true; } if (!numbers(a)) return false; *writes |= 1ull << M_BYTES; return true;
    }
    return false;
}
/* Other instructions run no script either. They find what they work on in the frame, and change no more than these parts of memory. What's known stays so. */
static bool is_native(const Made *m, const Note *n, const Step *s) { return (s->op == O_CALL || s->op == O_INVOKE) && n->target > 1 && CLASS(m->H[n->target]) == C_NATIVE && arguments_of(m, s) < 8; }
static bool quiet(const Made *m, u32 pc, const Step *s, u64 *writes) {
    const u64 words = 0xFFFFFFFFull | 1ull << M_SHAPE | 1ull << M_LISTS | 1ull << M_ANY;
    if (note_at(m, pc)->seen & OUTSIDE) return false;
    switch (s->op) {
        case O_ITER: case O_NEXT: if (note_at(m, pc)->kind != KIND_ARRAY) return false; *writes |= words; return true; /* Those of arrays. */
        case O_OBJECT: case O_RECORD: case O_ARRAY: case O_CLOSURE: case O_ENV: case O_REENV: case O_TO_TEXT: case O_IN: case 2: case 14: case 15: case 16: case 17: case 18: case 19: case 20: case 21: case O_UN: case O_GET: case O_INDEX: case O_TO_KEY: case O_TOP: return true;
        case O_PUT: *writes |= words; return true;
        case O_SETINDEX: case O_APPEND: case O_DEFINE: case O_SET_TOP: *writes |= words | 1ull << M_ELEMENT | 1ull << M_BYTES; return true;
        case O_CALL: case O_INVOKE: if (note_at(m, pc)->seen & HARD || !is_native(m, note_at(m, pc), s)) return false; *writes |= 1ull << M_ELEMENT | 1ull << M_BYTES | 1ull << M_LISTS | 1ull << M_ANY; return true;
    }
    return false;
}
/* What a loop changes: registers, and parts of memory. */
static void scan_loops(Made *m) {
    for (int i = m->ln - 1; i >= 0; i--) {
        Loop *l = m->loops + i;
        for (int b = l->head; b <= l->last; b++) {
            const Block *x = m->blocks + b; if (x->enter) l->calls = true;
            for (u32 pc = x->pc; pc < x->end && !x->out;) { Step s = step_at(m, pc); u64 reads[4] = {0}; if (!note_at(m, pc)->seen) break; if (!effects(m, pc, &s, reads, l->regs)) l->calls = true; else if (!simple(m, pc, &s, &l->writes)) { if (quiet(m, pc, &s, &l->writes)) l->writes |= 1ull << M_STACK; else l->calls = true; } if (s.op == O_EXIT) l->regs[0] |= 2; if (s.op == O_LOOP_LT || s.op == O_LOOP_GT) SET(l->regs, s.a); if (s.op == O_LOOP_ENV) { SET(l->regs, s.a); SET(l->regs, s.c >> 8 & 255); } pc += s.size; }
        }
    }
}

static void save(Made *m) { Block *b = m->blocks + m->at; b->regs = malloc(m->regs * sizeof *b->regs); b->mem = malloc(64 * 4); if (!b->regs || !b->mem) abort(); memcpy(b->regs, m->r, m->regs * sizeof *b->regs); memcpy(b->mem, m->mem, 64 * 4); b->gen = m->gen; }
static void go_in(Made *m, int b) { const Block *x = m->blocks + b; m->at = b; m->state = -1; memcpy(m->r, x->regs, m->regs * sizeof *m->r); memcpy(m->mem, x->mem, 64 * 4); m->gen = x->gen; }
static int as(Made *m, int v, uint8_t t) {
    if (t == INTS && N(v)->t == DBLS && N(v)->op != I2D && !is_const(m, v)) return pure(m, (Node){.op = N_WHOLE, .t = INTS, .a = v, .b = -1, .c = -1}, M_NEVER, true);
    return N(v)->t == t && !(t == CELL && N(v)->op == N_TEXT) ? v : t == INTS ? whole_number(m, v) : t == DBLS ? number(m, v) : t == CELL ? object(m, v) : t == BOOLS ? truth(m, v) : boxed(m, v);
}
static int phi_new(Made *m, int block, uint8_t t, uint8_t known, u32 r) {
    int n = m->blocks[block].from_n, first = m->pn; for (int k = 0; k < n; k++) *PUSH(m->phi, m->pn, m->pcap) = -1;
    int i = node_in(m, block, (Node){.op = N_PHI, .t = t, .known_as = t == BOXV ? known : 0, .a = -1, .b = first, .c = n, .dep = -1, .state = -1, .gen = m->gen, .x = r}); N(i)->next = m->blocks[block].phis; m->blocks[block].phis = i; return i;
}
/* What is known where several ways meet. False: nobody comes here. */
static bool meet(Made *m, int b) {
    Block *x = m->blocks + b; int live = 0, first = -1; for (int k = 0; k < x->from_n; k++) if (m->blocks[x->from[k]].regs) { live++; if (first < 0) first = k; }
    if (x->enter && (!b || live)) { m->at = b; m->state = -1; for (u32 i = 0; i < m->regs; i++) m->r[i].clean = false; forget(m, false); return true; }
    if (!live) return false;
    if (x->head) live = 1;
    if (live == 1) { go_in(m, x->from[first]); m->at = b; return true; }
    Reg *now = malloc(m->regs * sizeof *now); uint32_t mem[64], gen = m->blocks[x->from[first]].gen; if (!now) abort(); memcpy(mem, m->blocks[x->from[first]].mem, sizeof mem);
    for (int k = first + 1; k < x->from_n; k++) { const Block *p = m->blocks + x->from[k]; if (!p->regs) continue; if (p->gen != gen) gen = 0; for (int i = 0; i < 64; i++) if (p->mem[i] != mem[i]) mem[i] = 0; }
    if (!gen) { gen = ++m->next; memset(mem, 0, sizeof mem); }
    for (int i = 0; i < 64; i++) if (!mem[i]) mem[i] = ++m->next;
    for (u32 i = 0; i < m->regs; i++) {
        now[i] = (Reg){-1, true, 0}; if (!alive(m, x->pc, i)) continue;
        bool same = true, held = true, clean = true; uint8_t known = 0, t = NONE; bool all = true; const Reg *one = m->blocks[x->from[first]].regs + i;
        for (int k = first; k < x->from_n; k++) {
            const Block *p = m->blocks + x->from[k]; if (!p->regs) continue;
            const Reg *r = p->regs + i; if (r->v != one->v) same = false;
            if (r->v >= 0) held = false; else t = BOXV;
            if (!r->clean) clean = false;
            uint8_t is = r->v >= 0 ? seen_of(m, r->v) : r->known, u = r->v >= 0 ? N(r->v)->op == N_TEXT ? BOXV : N(r->v)->t : BOXV; if (!is) all = false; known |= is; t = t == NONE || t == u ? u : (t == INTS || t == DBLS) && (u == INTS || u == DBLS) ? DBLS : BOXV;
        }
        if (!all) known = 0;
        if (same && !held) { now[i] = (Reg){one->v, clean, 0}; continue; }
        if (held || clean) { now[i] = (Reg){-1, true, known}; continue; }
        m->gen = gen; int v = phi_new(m, b, t, known, i);
        for (int k = first; k < x->from_n; k++) { int p = x->from[k]; if (!m->blocks[p].regs) continue; go_in(m, p); int w = as(m, read(m, i), t); if (w < 0) m->failed = true; m->phi[N(v)->b + k] = w; }
        now[i] = (Reg){v, false, 0};
    }
    m->at = b; m->state = -1; memcpy(m->r, now, m->regs * sizeof *now); memcpy(m->mem, mem, sizeof mem); m->gen = gen; free(now); return true;
}
/* The start of a loop: what it changes has a value of its own there. */
static void head(Made *m, int b) {
    Block *x = m->blocks + b; Loop *l = m->loops + x->loop; u32 pc = x->pc; if (l->calls) { forget(m, false); return; }
    const uint8_t *seen = note_at(m, pc)->head ? m->o->heads + (note_at(m, pc)->head - 1u) * m->regs : NULL;
    for (u32 i = 0; i < m->regs; i++) {
        if (!alive(m, pc, i)) { m->r[i] = (Reg){-1, true, 0}; continue; }
        if (!HAS(l->regs, i)) { if (m->r[i].v < 0 && l->writes >> M_STACK & 1) { m->at = l->pre; m->state = m->blocks[l->pre].state_of; read(m, i); } continue; }
        m->at = l->pre; m->state = m->blocks[l->pre].state_of; int v = read(m, i); uint8_t is = (seen ? seen[i] : 0) | seen_of(m, v), t = is == SEEN_INT ? INTS : numbers(is) ? DBLS : is == SEEN_BOOL ? BOOLS : is == SEEN_OBJECT ? CELL : BOXV;
        int w = as(m, v, t); if (w < 0) w = boxed(m, v), t = BOXV;
        m->at = b; int p = phi_new(m, b, t, 0, i); for (int k = 0; k < x->from_n; k++) if (x->from[k] == l->pre) m->phi[N(p)->b + k] = w;
        m->r[i] = (Reg){p, false, 0};
    }
    m->at = b; m->state = -1; for (int i = 0; i < 64; i++) if (l->writes >> i & 1) m->mem[i] = ++m->next;
}
static void leave(Made *m, u32 pc, bool counts) { plain(m, (Node){.op = N_LEAVE, .a = -1, .b = -1, .c = -1}); N(m->n - 1)->state = state_of(m, m->r, pc, counts); m->blocks[m->at].term = m->n - 1; }
/* In front of a loop, and on the way back in it. */
static void before(Made *m, int b) { Block *x = m->blocks + b; if (m->loops[m->blocks[x->fall].loop].calls) flush(m, x->pc); m->blocks[b].state_of = state_of(m, m->r, x->pc, true); }
static bool back(Made *m, int b) {
    Block *x = m->blocks + b; int h = x->fall, l = m->blocks[h].loop, k = 0; if (m->loops[l].calls) flush(m, x->pc);
    m->pc = x->pc; m->state = state_of(m, m->r, x->pc, true); plain(m, (Node){.op = N_TURN, .kind = !m->loops[l].calls, .a = -1, .b = -1, .c = -1}); N(m->n - 1)->state = state_of(m, m->r, x->pc, false);
    while (m->blocks[h].from[k] != b) k++;
    for (int p = m->blocks[h].phis; p >= 0; p = N(p)->next) { int v = read(m, N(p)->x);
        /* A check of this has to say which register it was. */
        if (N(v)->t != N(p)->t && N(p)->t != BOXV && !is_const(m, v)) { m->state = state_of(m, m->r, x->pc, true); m->exits[m->state].what = N(p)->x; }
        v = as(m, v, N(p)->t); if (v < 0) { leave(m, x->pc, true); return false; } m->phi[N(p)->b + k] = v; }
    return true;
}

enum { SAME_BITS = 32 };
/* The end of a block: on to `to` if the comparison of `a` and `b` is (isn't, with NOT) so. */
enum { NOT = 8 };
static void jump(Made *m, uint8_t op, int kind, int a, int b, u64 k) { m->blocks[m->at].term = plain(m, (Node){.op = op, .kind = (uint8_t)kind, .a = a, .b = b, .c = -1, .k = k}); }
/* A comparison as an operation and its operands: numbers as such, other values by their bits. False: can't be. */
typedef struct { uint8_t op, kind; int a, b; u64 k; } Test;
static bool test_of(Made *m, u32 k, int x, int y, uint8_t nx, uint8_t ny, Test *t) {
    uint8_t is = likely(m, x, nx), js = likely(m, y, ny); int kind = k >= 16 ? (int)k - 16 : EQ + (int)(k & 1); if (!compares(k, is, js)) return false;
    if (numbers(is) && numbers(js)) {
        bool ints = is == SEEN_INT && js == SEEN_INT; int a = ints ? whole_number(m, x) : as_number(m, x, nx), b; if (a < 0) return false;
        b = ints ? whole_number(m, y) : as_number(m, y, ny); if (b < 0) return false;
        if (!ints) { a = number(m, a); b = number(m, b); }
        *t = (Test){ints ? J_I : J_D, (uint8_t)kind, a, b, 0}; return true;
    }
    if (!by_bits(is)) { int z = x; uint8_t i = is; x = y; y = z; is = js; js = i; }
    if (k < 14) { x = is == SEEN_OBJECT ? object(m, x) : truth(m, x); y = is == SEEN_OBJECT ? object(m, y) : truth(m, y); if (x < 0 || y < 0) return false; }
    else if (N(x)->t == BOXV && !is_const(m, x) && !by_bits(seen_of(m, x))) { if (is == SEEN_OBJECT) x = object(m, x); else { int p = check(m, N_PLAIN, BOXV, x, 0, 0, -1, M_NEVER); N(p)->known_as = is; x = better(m, x, p); } }
    if (N(x)->t == N(y)->t && N(x)->t == BOOLS) { *t = (Test){J_I, (uint8_t)kind, x, y, 0}; return true; }
    x = boxed(m, x); y = boxed(m, y); if (is_const(m, x)) { int z = x; x = y; y = z; }
    *t = (Test){N_J_SAME, kind == NE ? NOT : 0, x, is_const(m, y) ? -1 : y, is_const(m, y) ? N(y)->k : 0}; return true;
}
static int set_of(Made *m, Test t) {
    if (t.op == N_J_SAME) return pure(m, (Node){.op = N_SAME, .t = BOOLS, .kind = t.kind, .a = t.a, .b = t.b, .c = -1, .k = t.k}, M_NEVER, false);
    return pure(m, (Node){.op = t.op == J_I ? SET_I : SET_D, .t = BOOLS, .kind = t.kind, .a = t.a, .b = t.b, .c = -1}, M_NEVER, false);
}
/* A whole number is less than 2 to this. 0: it isn't one, or too large. */
static uint8_t bits_in(u64 k) { double d; COPY(d, k); int32_t i = whole(d); u32 n = i < 0 ? 0u - (u32)i : (u32)i; uint8_t c = 1; if (dblv(i) != k) return 0; while (n >>= 1) c++; return c; }
/* x + y and the like. -1: can't be. */
static int calculate(Made *m, u32 k, int x, int y, uint8_t nx, uint8_t ny, uint8_t result) {
    uint8_t is = likely(m, x, nx), js = likely(m, y, ny); if (!numbers(is) || !numbers(js)) return -1;
    int a = as_number(m, x, nx), b = a < 0 ? -1 : as_number(m, y, ny); if (b < 0) return -1;
    if (k >= 6) {
        static const uint8_t op[] = {SHL_I, SAR_I, SHR_I, AND_I, OR_I, XOR_I}; a = low_bits(m, a); b = low_bits(m, b); if (a < 0 || b < 0) return -1;
        bool less = is_const(m, b) && N(b)->k & 31;
        /* `x | 0` and the like change nothing. */
        if (is_const(m, b) && (k == 10 || k == 11 || k == 6 || k == 7) && !(u32)N(b)->k && N(a)->t == INTS) return a;
        int v = two_of(m, op[k - 6], INTS, a, b); if (k != 8 || less) return v;
        if (result == SEEN_INT) return pure(m, (Node){.op = NONNEG, .t = INTS, .a = v, .b = -1, .c = -1}, M_NEVER, true);
        v = one_of(m, U2D, DBLS, v); N(v)->whole = 32; return v;
    }
    if (N(a)->t == INTS && N(b)->t == INTS && k != 3 && !(result & SEEN_DOUBLE)) { static const uint8_t op[] = {ADD_I, SUB_I, MUL_I, 0, MOD_I}; return pure(m, (Node){.op = op[k], .t = INTS, .a = a, .b = b, .c = -1}, M_NEVER, true); }
    a = number(m, a); b = number(m, b); static const uint8_t op[] = {ADD_D, SUB_D, MUL_D, DIV_D, MOD_D}; int v = two_of(m, op[k], DBLS, a, b); uint8_t p = N(a)->whole, r = N(b)->whole;
    if (is_const(m, a)) p = bits_in(N(a)->k);
    if (is_const(m, b)) r = bits_in(N(b)->k);
    if (p && r && k < 3) { int all = k == 2 ? p + r : (p > r ? p : r) + 1; if (all <= 52) N(v)->whole = (uint8_t)all; }
    return v;
}
static int shape_check(Made *m, int o, u32 shape) {
    if (m->grown_by && m->grown == o && m->grown_shape == shape && m->grown_ver == m->mem[M_SHAPE] && m->grown_gen == m->gen && dominates(m, N(m->grown_by)->block, m->at)) return m->grown_by;
    return check(m, N_SHAPE, NONE, o, shape, 0, -1, M_SHAPE);
}
/* The word `off` of cell `o`: what was just written there, or else what's read. */
static void remember(Made *m, int o, u32 off, int v, int part) { m->last[part].o = o; m->last[part].off = off; m->last[part].v = v; m->last[part].block = m->at; m->last[part].ver = m->mem[part]; m->last[part].gen = m->gen; }
static int word_of(Made *m, int o, u32 off, int dep, int part) {
    if (m->last[part].ver == m->mem[part] && m->last[part].gen == m->gen && m->last[part].o == o && m->last[part].off == off && dominates(m, m->last[part].block, m->at)) return m->last[part].v;
    return load(m, N_LOAD, BOXV, o, off, dep, part);
}
/* What a value read from memory turned out to be: looked at right away, when the notes agree, as nothing may be there at all. */
static int as_noted(Made *m, int v, uint8_t noted, bool hole) {
    if (N(v)->t != BOXV || is_const(m, v)) return v;
    int w = noted == SEEN_INT ? whole_number(m, v) : numbers(noted) ? number(m, v) : noted == SEEN_OBJECT ? object(m, v) : noted == SEEN_BOOL ? truth(m, v) : v;
    if (w == v && hole) { int c = check(m, N_NOT, BOXV, v, 0, EMPTY, -1, M_NEVER); N(c)->known_as = noted; return c; }
    return w < 0 ? v : w;
}
static int epoch_check(Made *m) { return check(m, N_EPOCH, NONE, -1, (u32)m->q[Q_EPOCH], 0, -1, M_KINDS); }
static int cell(Made *m, u32 at) { return constant(m, CELL, at); }
static int cell_behind(Made *m, int o, int dep) { return load(m, N_HIGH, CELL, o, 1, dep, M_LISTS); }
/* Where the elements of the typed array `o` are. */
static int view(Made *m, int o, u32 kind, int dep) { return pure(m, (Node){.op = N_VIEW, .t = WORD, .a = o, .b = -1, .c = -1, .x = kind, .dep = dep}, M_LISTS, true); }
static bool element_of(Made *m, const Note *n, const Step *s, bool store) {
    int o = object(m, read(m, s->b)), i, v = -1; if (o < 0) return false;
    i = read(m, s->c); if (!numbers(likely(m, i, n->c))) return false; i = whole_number(m, as_number(m, i, n->c)); if (i < 0) return false;
    if (n->kind == KIND_ARRAY) {
        int c = check(m, N_CLASS, NONE, o, C_ARRAY, 0, -1, M_KINDS), list = load(m, N_LOW, CELL, o, 1, c, M_LISTS), len = load(m, N_LOW, INTS, list, 0, c, M_LISTS);
        if (store) c = check(m, N_FLAGS, NONE, o, (u32)(HF_FROZEN >> 32), 0, c, M_KINDS);
        int ok = pure(m, (Node){.op = N_BOUND, .a = i, .b = len, .c = -1}, M_NEVER, true), at = one_of(m, N_LIST, WORD, list);
        if (store) { v = boxed(m, read(m, s->a)); plain(m, (Node){.op = STORE, .kind = BOXED, .a = at, .b = i, .c = v, .dep = ok}); N(m->n - 1)->state = state_now(m); written(m, M_ELEMENT); (void)c; return true; }
        v = pure(m, (Node){.op = LOAD, .t = BOXV, .kind = BOXED, .a = at, .b = i, .c = -1, .dep = ok}, M_ELEMENT, false); assign(m, s->a, as_noted(m, v, n->r, true)); return true;
    }
    u32 kind = n->kind - KIND_TYPED; int c = check(m, N_CLASS, NONE, o, C_TYPED, 0, -1, M_KINDS), at = view(m, o, kind | (store ? 16 : 0), c), len = load(m, N_COUNT, INTS, o, kind, at, M_LISTS);
    int ok = pure(m, (Node){.op = N_BOUND, .a = i, .b = len, .c = -1}, M_NEVER, true);
    if (store) {
        v = read(m, s->a); if (!numbers(likely(m, v, n->a))) return false; v = as_number(m, v, n->a); if (v < 0) return false;
        uint8_t how = (uint8_t)kind; if (kind == CLAMPED) { if (N(v)->t == DBLS) how = CLAMPED_D; } else v = kind < 7 ? low_bits(m, v) : number(m, v);
        plain(m, (Node){.op = STORE, .kind = how, .a = at, .b = i, .c = v, .dep = ok}); written(m, M_BYTES); return true;
    }
    uint8_t t = kind < 7 ? INTS : DBLS; v = pure(m, (Node){.op = LOAD, .t = t, .kind = (uint8_t)kind, .a = at, .b = i, .c = -1, .dep = ok}, M_BYTES, false);
    if (kind == UINT32) { if (n->r == SEEN_INT) v = pure(m, (Node){.op = NONNEG, .t = INTS, .a = v, .b = -1, .c = -1}, M_NEVER, true); else { v = one_of(m, U2D, DBLS, v); N(v)->whole = 32; } }
    assign(m, s->a, v); return true;
}
static int way_value(Made *m, int o, const Way *w) {
    int c = shape_check(m, o, w->shape);
    if (w->fixed) return load(m, N_LOAD, BOXV, cell(m, w->off), 0, pure(m, (Node){.op = N_EPOCH, .t = NONE, .a = -1, .b = -1, .c = -1, .x = (u32)m->q[Q_EPOCH], .dep = c}, M_KINDS, true), M_ANY);
    return w->off & OVERFLOW_OFFSET ? word_of(m, cell_behind(m, o, c), w->off & ~OVERFLOW_OFFSET, c, part_of(w->off)) : word_of(m, o, w->off, c, part_of(w->off));
}
/* Where these ways are among all. */
static u32 ways_at(Made *m, const Way *w, int n) {
    for (int i = 0; i + n <= m->wn; i++) { int k = 0; while (k < n && m->ways[i + k].shape == w[k].shape && m->ways[i + k].off == w[k].off && m->ways[i + k].fixed == w[k].fixed) k++; if (k == n) return (u32)i; }
    for (int k = 0; k < n; k++) *PUSH(m->ways, m->wn, m->wcap) = w[k];
    return (u32)(m->wn - n);
}
/* `v` is still the built-in function `fn`. Its cell may have been freed, and then have become another function. */
static void native_check(Made *m, int v, u32 fn, int dep) {
    check(m, N_EXACT, NONE, v, 0, BITS(T_OBJECT) | fn, dep, M_NEVER); int f = shape_check(m, cell(m, fn), (u32)m->H[fn]);
    check(m, N_EXACT, NONE, load(m, N_LOAD, BOXV, cell(m, fn), 2, f, M_KINDS), 0, m->H[fn + 2], f, M_NEVER);
}
static bool property(Made *m, const Note *n, const Step *s) {
    const Site *site = m->sites + s->c; int o = read(m, s->b), v; uint8_t is = likely(m, o, n->b); Way w[5];
    if (is == SEEN_STRING && site->key == m->q[Q_LENGTH]) { if (N(o)->op != N_TEXT) o = better(m, o, check(m, N_TEXT, CELL, o, 0, 0, -1, M_NEVER)); assign(m, s->a, load(m, N_LOW, INTS, o, 0, o, M_NEVER)); return true; }
    if (is != SEEN_OBJECT || (o = object(m, o)) < 0) return false;
    if (site->key == m->q[Q_LENGTH] && n->kind == KIND_ARRAY) { int c = check(m, N_CLASS, NONE, o, C_ARRAY, 0, -1, M_KINDS); assign(m, s->a, as_noted(m, load(m, N_LOAD, BOXV, o, 2, c, M_LISTS), n->r, false)); return true; }
    { u32 fn = typed_getter(m, n, site); if (fn) {
        int p = epoch_check(m), c = check(m, N_CLASS, NONE, o, C_TYPED, 0, shape_check(m, o, site->inherited), M_KINDS); u32 kind = n->kind - KIND_TYPED, pair = (u32)m->H[site->holder];
        p = check(m, N_EXACT, NONE, load(m, N_LOAD, BOXV, cell(m, site->holder), 0, p, M_ANY), 0, m->H[site->holder], p, M_NEVER); native_check(m, load(m, N_LOAD, BOXV, cell(m, pair), 1, p, M_ANY), fn, p);
        assign(m, s->a, load(m, N_COUNT, INTS, o, kind, view(m, o, kind, c), M_LISTS)); return true;
    } }
    int k = ways_of(m, site, false, w), c = -1; if (!k) return false;
    if (k == 1) v = way_value(m, o, w);
    else {
        for (int i = 0; i < k && c < 0; i++) if (w[i].fixed) c = epoch_check(m);
        v = pure(m, (Node){.op = N_PICK, .t = BOXV, .kind = (uint8_t)k, .a = o, .b = -1, .c = -1, .x = ways_at(m, w, k), .dep = c}, M_ANY, true);
    }
    assign(m, s->a, as_noted(m, v, n->r, false)); return true;
}
static void store(Made *m, int o, u32 off, int v, int dep, int part) { plain(m, (Node){.op = N_STORE, .a = o, .b = -1, .c = v, .x = off, .dep = dep}); written(m, part); remember(m, o, off, v, part); }
static bool put(Made *m, const Note *n, const Step *s) {
    const Site *site = m->sites + s->c; int o = read(m, s->b); Way w[5]; if (likely(m, o, n->b) != SEEN_OBJECT || (o = object(m, o)) < 0) return false;
    if (grows_at(m, site)) {
        u32 at = 2 + ((const Shape *)m->q[Q_SHAPES])[site->inherited].count; int c = shape_check(m, o, site->inherited), v; c = check(m, N_FLAGS, NONE, o, (u32)((HF_WATCHED | HF_LAZY) >> 32), 0, c, M_KINDS); c = pure(m, (Node){.op = N_EPOCH, .t = NONE, .a = -1, .b = -1, .c = -1, .x = (u32)m->q[Q_EPOCH], .dep = c}, M_KINDS, true);
        v = read(m, s->a); plain(m, (Node){.op = N_GROW, .a = o, .b = -1, .c = v, .x = at, .k = site->slot, .dep = c}); int g = m->n - 1; written(m, part_of(at)); written(m, M_SHAPE); remember(m, o, at, v, part_of(at));
        /* Its shape is known from here on. */
        m->grown = o; m->grown_shape = site->slot; m->grown_by = g; m->grown_ver = m->mem[M_SHAPE]; m->grown_gen = m->gen; return true;
    }
    int k = ways_of(m, site, true, w); if (!k) return false;
    if (k > 1) { int v = read(m, s->a); plain(m, (Node){.op = N_PLACE, .kind = (uint8_t)k, .a = o, .b = -1, .c = v, .x = ways_at(m, w, k)}); N(m->n - 1)->state = state_now(m); for (int i = 0; i < M_ELEMENT; i++) written(m, i); return true; }
    int c = shape_check(m, o, w->shape), v; v = read(m, s->a);
    if (w->off & OVERFLOW_OFFSET) store(m, cell_behind(m, o, c), w->off & ~OVERFLOW_OFFSET, v, c, part_of(w->off)); else store(m, o, w->off, v, c, part_of(w->off));
    return true;
}
/* The scope `up` levels out. What is around a scope never changes. */
static int scope(Made *m, u32 up) { int e = object(m, read(m, 1)); for (; up && e >= 0; up--) e = load(m, N_LOW, CELL, e, 2, e, M_NEVER); return e; }
static void variable(Made *m, u32 slot, int e, int *o, u32 *off, int *part) { if (slot < ENV_INLINE) { *o = e; *off = ENV_FIRST + slot; *part = part_of(*off); } else { *o = load(m, N_HIGH, CELL, e, 1, e, M_LISTS); *off = 1 + slot - ENV_INLINE; *part = part_of(OVERFLOW_OFFSET | *off); } }
/* What `builtin` says. */
static bool compute(Made *m, const Note *n, const Step *s) {
    u32 k = builtin(m, n, s); int o = -1, v, x, y = -1; Way w[5];
    if (s->op == O_CALL) { v = read(m, s->b); if (k == CODE_AT) o = read(m, s->b + 1); }
    else {
        const Site *site = m->sites + s->c; o = read(m, s->b); if (n->b == SEEN_STRING) { if (N(o)->op != N_TEXT) { if (N(o)->t != BOXV || is_const(m, o)) return false; o = better(m, o, check(m, N_TEXT, CELL, o, 0, 0, -1, M_NEVER)); } if (site->inherited != OF_STRING || site->epoch != (u32)m->q[Q_EPOCH] || !site->holder) return false; v = load(m, N_LOAD, BOXV, cell(m, site->holder), 0, epoch_check(m), M_ANY); }
        else { if ((o = object(m, o)) < 0 || ways_of(m, site, false, w) != 1) return false; v = way_value(m, o, w); }
    }
    v = boxed(m, v); if (is_const(m, v)) return false;
    native_check(m, v, n->target, -1); x = as_number(m, read(m, argument(m, s, 0)), n->a); if (x < 0) return false;
    if (k == IMUL || k == LEAST || k == MOST_OF) { y = as_number(m, read(m, argument(m, s, 1)), n->c); if (y < 0) return false; }
    bool ints = N(x)->t == INTS && (y < 0 || N(y)->t == INTS), whole_ = n->r == SEEN_INT; uint8_t op = 0;
    switch (k) {
        case CODE_AT: if (N(o)->op != N_TEXT) { if (N(o)->t != BOXV || is_const(m, o)) return false; o = check(m, N_TEXT, CELL, o, 0, 0, -1, M_NEVER); } if ((x = whole_number(m, x)) < 0) return false; assign(m, s->a, pure(m, (Node){.op = N_CODE_AT, .t = INTS, .a = o, .b = x, .c = -1, .x = opt_text_flags}, M_KINDS, true)); return true;
        case IMUL: x = low_bits(m, x); y = low_bits(m, y); if (x < 0 || y < 0) return false; assign(m, s->a, pure(m, (Node){.op = IMUL_I, .t = INTS, .kind = 1, .a = x, .b = y, .c = -1}, M_NEVER, false)); return true;
        case LEAST: case MOST_OF: if (ints) { assign(m, s->a, two_of(m, k == LEAST ? N_LESS : N_MORE, INTS, x, y)); return true; } v = two_of(m, k == LEAST ? MIN_D : MAX_D, DBLS, number(m, x), number(m, y)); break;
        case FLOOR: case CEIL: case ROUND: case TRUNC: if (ints) { assign(m, s->a, x); return true; } op = k == FLOOR ? FLOOR_D : k == CEIL ? CEIL_D : k == ROUND ? ROUND_D : TRUNC_D; break;
        default: op = k == SQRT ? SQRT_D : ABS_D; whole_ = whole_ && k == ABS;
    }
    if (op) v = one_of(m, op, DBLS, number(m, x));
    assign(m, s->a, whole_ ? as(m, v, INTS) : v); return true;
}
/* One instruction. 0: it's done, 1: the block ends with it, -1: not for here. */
static int translate(Made *m, const Step *s) {
    const Note *n = note_at(m, m->pc); u32 k; int v, x, y; Test t; uint8_t nc = noted_operand(m, s->c, n->c);
#define BRANCH_ON(op, kind, a, b, k) do { jump(m, op, kind, a, b, k); return 1; } while (0)
    switch (s->op) {
        case O_CALL: case O_INVOKE: return compute(m, n, s) ? 0 : -1;
        case O_MOV: v = read(m, s->b); if (s->a != s->b) assign(m, s->a, v); return 0;
        case O_LOAD: assign(m, s->a, known_value(m, m->K[s->b | s->c << 8])); return 0;
        case O_CLEAR: for (k = 0; k < s->b; k++) assign(m, s->a + k, constant(m, BOXV, s->c ? EMPTY : UNDEFINED)); return 0;
        case 2: case 3: case 4: case 5: case 6: case 8: case 9: case 10: case 11: case 12: case 13: x = read(m, s->b); y = operand(m, s->c); if ((v = calculate(m, s->op - 2, x, y, n->b, nc, n->r)) < 0) return -1; assign(m, s->a, v); return 0;
        case 14: case 15: case 16: case 17: case 18: case 19: case 20: case 21: x = read(m, s->b); y = operand(m, s->c); if (!test_of(m, s->op - 2, x, y, n->b, nc, &t)) return -1; assign(m, s->a, set_of(m, t)); return 0;
        case O_JFCMP:
            k = m->code[m->pc] >> 24; x = read(m, s->a);
            if (s->c == NIL) { x = boxed(m, x); if (k >= 14) BRANCH_ON(N_J_SAME, k & 1 ? 0 : NOT, x, -1, NULLV); BRANCH_ON(N_J_NULLISH, k & 1 ? 1 : 1 | NOT, x, -1, 0); }
            y = operand(m, s->c); if (!test_of(m, k, x, y, n->a, nc, &t)) return -1; BRANCH_ON(t.op, t.kind ^ NOT, t.a, t.b, t.k);
        case O_UN:
            x = read(m, s->b);
            if (s->c == 5) { assign(m, s->a, constant(m, BOXV, UNDEFINED)); return 0; }
            if (s->c == 2) {
                if (N(x)->t == BOXV && n->b == SEEN_BOOL && !is_const(m, x)) x = truth(m, x);
                if (N(x)->t == INTS || N(x)->t == BOOLS) v = set_of(m, (Test){J_I, EQ, x, INT_OF(0), 0}); else if (N(x)->t == CELL && N(x)->op != N_TEXT) v = pure(m, (Node){.op = N_HOLDS, .t = BOOLS, .kind = NOT, .a = boxed(m, x), .b = -1, .c = -1}, M_NEVER, false); else v = pure(m, (Node){.op = N_HOLDS, .t = BOOLS, .kind = NOT, .a = boxed(m, x), .b = -1, .c = -1}, M_NEVER, false);
                assign(m, s->a, v); return 0;
            }
            if ((x = as_number(m, x, n->b)) < 0) return -1;
            if (s->c == 1) v = x; else if (s->c == 3) { if ((x = low_bits(m, x)) < 0) return -1; v = one_of(m, NOT_I, INTS, x); } else if (s->c == 0) { if (N(x)->t == INTS && n->r == SEEN_INT) v = pure(m, (Node){.op = NEG_I, .t = INTS, .a = x, .b = -1, .c = -1}, M_NEVER, true); else v = one_of(m, NEG_D, DBLS, number(m, x)); } else return -1;
            assign(m, s->a, v); return 0;
        case O_JMP: return 1;
        case O_JF: case O_JT:
            x = read(m, s->a); k = s->op == O_JF ? NOT : 0; if (N(x)->t == BOXV && n->a == SEEN_BOOL && !is_const(m, x)) x = truth(m, x);
            /* What was just compared for this. */
            if (N(x)->op == SET_I || N(x)->op == SET_D) BRANCH_ON(N(x)->op == SET_I ? J_I : J_D, N(x)->kind ^ k, N(x)->a, N(x)->b, 0);
            if (N(x)->op == N_SAME) BRANCH_ON(N_J_SAME, N(x)->kind ^ k, N(x)->a, N(x)->b, N(x)->k);
            if (N(x)->op == N_HOLDS) BRANCH_ON(N_J_HOLDS, N(x)->kind ^ k, N(x)->a, -1, 0);
            if (N(x)->t == INTS || N(x)->t == BOOLS) BRANCH_ON(J_I, NE ^ k, x, INT_OF(0), 0);
            if (N(x)->t == DBLS) BRANCH_ON(J_D, TRUTHY ^ k, x, constant(m, DBLS, 0), 0);
            BRANCH_ON(N_J_HOLDS, k, boxed(m, x), -1, 0);
        case O_JNULL: BRANCH_ON(N_J_NULLISH, 0, boxed(m, read(m, s->a)), -1, 0);
        case O_JDEF: BRANCH_ON(N_J_SAME, NOT, boxed(m, read(m, s->a)), -1, UNDEFINED);
        case O_JEMPTY: BRANCH_ON(N_J_SAME, 0, boxed(m, read(m, s->a)), -1, EMPTY);
        case O_GET: return property(m, n, s) ? 0 : -1;
        case O_PUT: return put(m, n, s) ? 0 : -1;
        case O_INDEX: return element_of(m, n, s, false) ? 0 : -1;
        case O_SETINDEX: return element_of(m, n, s, true) ? 0 : -1;
        case O_ARG: assign(m, s->a, pure(m, (Node){.op = N_ARGUMENT, .t = BOXV, .a = -1, .b = -1, .c = -1, .x = s->b}, M_KINDS, false)); return 0;
        case O_LEAVE: if ((x = object(m, read(m, s->a))) < 0) return -1; assign(m, s->a, load(m, N_LOAD, BOXV, x, 2, x, M_NEVER)); return 0;
        case O_TO_KEY: if (likely(m, x = read(m, s->b), n->b) != SEEN_INT || (x = whole_number(m, x)) < 0) return -1; assign(m, s->a, pure(m, (Node){.op = NONNEG, .t = INTS, .a = x, .b = -1, .c = -1}, M_NEVER, true)); return 0;
        case O_AS_NUM: if ((x = as_number(m, read(m, s->b), n->b)) < 0) return -1; assign(m, s->a, x); return 0;
        case O_UPDATE: case O_STEP_LOCAL: k = s->op == O_UPDATE ? s->b : s->a; if ((v = calculate(m, s->c ? 1 : 0, read(m, k), INT_OF(1), s->op == O_UPDATE ? n->b : n->a, SEEN_INT, n->r)) < 0) return -1; assign(m, s->a, v); return 0;
        case O_LOOP_LT: case O_LOOP_GT: {
            if (REGISTER_OF(s->c) == s->a) return -1;
            y = operand(m, s->c); if (!numbers(likely(m, y, nc))) return -1; y = as_number(m, y, nc);
            x = read(m, s->a); if (y < 0 || (v = calculate(m, s->op == O_LOOP_LT ? 0 : 1, x, INT_OF(1), n->a, SEEN_INT, n->r)) < 0) return -1; assign(m, s->a, v);
            bool ints = N(v)->t == INTS && N(y)->t == INTS; if (!ints) { v = number(m, v); y = number(m, y); } BRANCH_ON(ints ? J_I : J_D, s->op == O_LOOP_LT ? LT : GT, v, y, 0);
        }
        case O_LOOP_ENV: {
            int o, part; u32 off; if (likely(m, x = read(m, s->a), n->a) != SEEN_INT || (x = whole_number(m, x)) < 0) return -1;
            if ((y = scope(m, s->c >> 16 & 255)) < 0) return -1;
            variable(m, s->c >> 24, y, &o, &off, &part); if ((y = whole_number(m, load(m, N_LOAD, BOXV, o, off, y, part))) < 0) return -1;
            v = pure(m, (Node){.op = ADD_I, .t = INTS, .a = x, .b = INT_OF(1), .c = -1}, M_NEVER, true); assign(m, s->a, v); assign(m, s->c >> 8 & 255, y); BRANCH_ON(J_I, LT, v, y, 0);
        }
        case O_SCOPED: {
            int o, part; u32 off; if ((x = scope(m, s->b)) < 0) return -1;
            variable(m, s->c, x, &o, &off, &part); if (is_const(m, y = word_of(m, o, off, x, part)) && N(y)->k == EMPTY) return -1;
            assign(m, s->a, as_noted(m, y, n->r, true)); return 0;
        }
        case O_SET_SCOPED: {
            int o, part, c; u32 off; if ((c = x = scope(m, s->b >> 1)) < 0) return -1;
            variable(m, s->c, x, &o, &off, &part); if (!(s->b & 1)) c = check(m, N_NOT, BOXV, load(m, N_LOAD, BOXV, o, off, x, part), 0, EMPTY, -1, M_NEVER); store(m, o, off, read(m, s->a), c, part); return 0;
        }
        case O_TOP: case O_SET_TOP: {
            u32 from, owner, p = name_place(m, s->b, s->c, s->op == O_TOP, &from, &owner); if (!p) return -1;
            int c = shape_check(m, cell(m, from), (u32)m->H[from]); if (owner) c = check(m, N_SHAPE, NONE, cell(m, owner), (u32)m->H[owner], 0, c, M_SHAPE);
            x = load(m, N_LOAD, BOXV, cell(m, p), 0, c, M_ANY);
            if (s->op == O_TOP) { assign(m, s->a, as_noted(m, x, n->r, true)); return 0; }
            c = check(m, N_NOT, BOXV, x, 0, EMPTY, -1, M_NEVER); plain(m, (Node){.op = N_STORE, .a = cell(m, p), .b = -1, .c = read(m, s->a), .dep = c}); for (int i = 0; i < M_ELEMENT; i++) written(m, i); return 0;
        }
        case O_COERCIBLE: x = read(m, s->a); if (N(x)->t == BOXV && !(seen_of(m, x) && !(seen_of(m, x) & SEEN_NULL))) { v = check(m, N_SOME, BOXV, x, 0, 0, -1, M_NEVER); N(v)->known_as = seen_of(m, x) & (uint8_t)~SEEN_NULL; better(m, x, v); } return 0;
        case O_CHECK: x = read(m, s->a); if (N(x)->t == BOXV) { v = check(m, N_NOT, BOXV, x, 0, EMPTY, -1, M_NEVER); N(v)->known_as = seen_of(m, x); better(m, x, v); } return 0;
        case O_EXIT: assign(m, 1, read(m, s->a)); return 1;
    }
    return -1;
}
/* What `makes` and the like give. */
static uint8_t gives(u32 op) { switch (op) { case O_OBJECT: case O_RECORD: case O_ARRAY: case O_APPEND: case O_CLOSURE: case O_ENV: case O_REENV: case O_DEFINE: case O_ITER: return SEEN_OBJECT; case O_IN: case 14: case 15: case 16: case 17: case 18: case 19: case 20: case 21: return SEEN_BOOL; case O_TO_TEXT: return SEEN_STRING; } return 0; }
/* The value of a built-in function that's called as a property. */
static int method(Made *m, const Note *n, const Step *s, int o) {
    const Site *site = m->sites + s->c; Way w[5]; uint8_t is = likely(m, o, n->b);
    if (is == SEEN_STRING) { if (site->inherited != OF_STRING || site->epoch != (u32)m->q[Q_EPOCH] || !site->holder) return -1; if (N(o)->op != N_TEXT) { if (N(o)->t != BOXV || is_const(m, o)) return -1; better(m, o, check(m, N_TEXT, CELL, o, 0, 0, -1, M_NEVER)); } return load(m, N_LOAD, BOXV, cell(m, site->holder), 0, epoch_check(m), M_ANY); }
    return is != SEEN_OBJECT || (o = object(m, o)) < 0 || ways_of(m, site, false, w) != 1 ? -1 : way_value(m, o, w);
}
static void keep(Made *m, u32 r) { Reg *x = m->r + r; if (x->v >= 0 && !x->clean) { plain(m, (Node){.op = N_KEEP, .a = x->v, .b = -1, .c = -1, .x = r}); x->clean = true; m->mem[M_STACK] = ++m->next; } }
/* An instruction that is `quiet`. */
static bool keeps(Made *m, const Note *n, const Step *s, const u64 *reads, const u64 *writes, u64 parts) {
    int i; bool call = s->op == O_CALL || s->op == O_INVOKE; u32 window = s->b, argc = 0;
    if (s->op == O_INVOKE) {
        const Site *site = m->sites + s->c; int o = read(m, s->b), v = method(m, n, s, o); if (v < 0) return false;
        window = site->scratch; argc = site->parameter != 0; if (window + 2 + argc > m->regs) return false;
        int a = argc ? read(m, site->parameter - 1u) : -1; o = read(m, s->b); assign(m, window, v); assign(m, window + 1, o); if (argc) assign(m, window + 2, a);
    } else if (call) argc = s->c;
    if (call) for (u32 k = 0; k < argc + 2; k++) keep(m, window + k); else for (u32 r = 0; r < m->regs; r++) if (HAS(reads, r) || (r && r < 5)) keep(m, r); /* 1 to 4 are the scope, `this`, the function and the target of `new`, which new functions may take with them. */
    m->mem[M_STACK] = ++m->next; m->state = -1; i = state_now(m);
    plain(m, (Node){.op = call ? N_NATIVE : N_PIECE, .a = -1, .b = -1, .c = -1, .x = call ? window : m->pc, .k = call ? (u64)argc | (u64)s->a << 32 : 0}); N(m->n - 1)->state = i;
    for (u32 r = 0; r < m->regs; r++) if (HAS(writes, r)) m->r[r] = (Reg){-1, true, gives(s->op)};
    for (int p = 0; p < 64; p++) if (parts >> p & 1) m->mem[p] = ++m->next;
    return true;
}
static void fill_block(Made *m, int b) {
    Block *x = m->blocks + b; if (x->out) { leave(m, x->pc, x->pc >= m->entry && x->pc < m->end); return; }
    if (x->head) head(m, b);
    if (x->turn) { if (back(m, b)) save(m); return; }
    u32 pc = x->pc; Step s = {0}; int done = 0;
    while (pc < m->blocks[b].end && !done && !m->failed) {
        m->pc = pc; m->state = -1; s = step_at(m, pc); const Note *n = note_at(m, pc);
        if (!n->seen) { leave(m, pc, true); return; }
        u64 reads[4] = {0}, writes[4] = {0}, parts = 0; bool known = effects(m, pc, &s, reads, writes) || s.op == O_EXIT;
        if (s.op == O_RET) { leave(m, pc, false); return; }
        if (!known || !simple(m, pc, &s, &parts)) {
            parts = 0; if (known && quiet(m, pc, &s, &parts)) {
                if (keeps(m, n, &s, reads, writes, parts)) { pc += s.size; continue; }
                if (m->blocks[b].loop >= 0 && !m->loops[m->blocks[b].loop].calls) { leave(m, pc, true); return; } /* Nothing in this loop may forget what it found. */
            }
            bool call = s.op == O_CALL || s.op == O_BARE_CALL || s.op == O_INVOKE || s.op == O_NEW; flush(m, pc);
            if (s.op == O_SWITCH || s.op == O_EXIT || s.to != NIL) { leave(m, pc, false); if (s.op == O_SWITCH) save(m); return; }
            if (s.ends) { leave(m, pc, false); return; }
            /* Anything may happen in it, and it may come back from somewhere else. */
            plain(m, (Node){.op = call ? N_CALL : N_PIECE, .a = -1, .b = -1, .c = -1, .x = pc, .k = pc + s.size}); if (!call) N(m->n - 1)->state = state_of(m, m->r, pc, false);
            forget(m, false);
            pc += s.size; continue;
        }
        done = translate(m, &s); if (done < 0) { m->state = -1; leave(m, pc, true); return; }
        pc += s.size;
    }
    if (x = m->blocks + b, x->to < 0 && x->fall >= 0 && m->blocks[x->fall].head && x->fall == b + 1) before(m, b);
    save(m);
}

/* Everything that changes something or may leave stays, with what it works on. The rest was for nothing. */
static bool idle(const Node *n) {
    switch (n->op) {
        case N_KEEP: case N_STORE: case STORE: case N_GROW: case N_PLACE: case N_TURN: case N_LEAVE: case N_PIECE: case N_CALL: case J_I: case J_D: case N_J_SAME: case N_J_HOLDS: case N_J_NULLISH: return false;
        case ADD_I: case SUB_I: case MUL_I: case MOD_I: case NEG_I: case D2I_X: case N_WHOLE: case NONNEG: return true; /* Of a number that nobody wants. */
    }
    return n->state < 0;
}
static void needed(Made *m) {
    int32_t *work = malloc(((size_t)m->n + 1) * sizeof *work); int wn = 0; if (!work) abort();
#define NEED(i_) do { int n_ = (i_); if (n_ >= 0 && N(n_)->dead) { N(n_)->dead = false; work[wn++] = n_; } } while (0)
    for (int i = 0; i < m->n; i++) N(i)->dead = true;
    for (int i = 0; i < m->n; i++) if (N(i)->op != N_PHI && N(i)->op != N_CONST && !idle(N(i))) NEED(i);
    while (wn) {
        int i = work[--wn]; const Node *n = N(i);
        if (n->op == N_PHI) { for (int k = 0; k < n->c; k++) NEED(m->phi[n->b + k]); continue; }
        NEED(n->a); NEED(n->b); NEED(n->c); NEED(n->dep);
        if (n->state >= 0) for (u32 k = 0; k < m->exits[n->state].n; k++) NEED(m->kept[m->exits[n->state].at + k].node);
    }
    free(work);
}

/* Registers. Each value is in one place for as long as it's needed: from FROM to TO, which count instructions in the order of the code. */
static void use(Made *m, int i, int b, int at) {
    if (i < 0 || N(i)->op == N_CONST) return;
    for (int l = m->blocks[b].loop; l >= 0 && !in_loop(m, N(i)->block, l); l = m->loops[l].up) { int end = m->blocks[m->loops[l].last].stop; if (end > at) at = end; }
    Node *n = N(i); if (at > n->to) n->to = at;
    int deep = 1; for (int l = m->blocks[b].loop; l >= 0 && deep < 100000; l = m->loops[l].up) deep *= 8;
    m->weight[i] += (float)deep;
}
static bool is_loop_phi(const Made *m, const Node *n, int k) { return m->blocks[n->block].head && m->blocks[n->block].from[k] >= n->block; }
static void spans(Made *m) {
    int at = 0; m->weight = calloc((size_t)m->n + 1, sizeof *m->weight); if (!m->weight) abort();
    for (int b = 0; b < m->bn; b++) { Block *x = m->blocks + b; x->start = at; at += 2; for (int k = 0; k < x->n; k++) if (!N(x->list[k])->dead) { N(x->list[k])->from = N(x->list[k])->to = at; at += 2; } x->stop = at; at += 2; }
    for (int i = 0; i < m->n; i++) if (!N(i)->dead && (N(i)->op == N_PIECE || N(i)->op == N_NATIVE)) *PUSH(m->clobbers, m->clobbers_n, m->clobbers_cap) = N(i)->from << 1 | (N(i)->op == N_NATIVE);
    for (int b = 0; b < m->bn; b++) {
        Block *x = m->blocks + b;
        for (int p = x->phis; p >= 0; p = N(p)->next) if (!N(p)->dead) {
            Node *n = N(p); n->from = n->to = x->start; n->hint = -1;
            for (int k = 0; k < n->c; k++) if (m->phi[n->b + k] >= 0 && !is_loop_phi(m, n, k) && m->blocks[x->from[k]].stop < n->from) n->from = m->blocks[x->from[k]].stop;
        }
    }
    for (int b = 0; b < m->bn; b++) {
        Block *x = m->blocks + b;
        for (int k = 0; k < x->n; k++) {
            int i = x->list[k]; const Node *n = N(i); if (n->dead) continue; int a = n->a, c = n->c, d = n->b, at_ = n->from, state = n->state;
            use(m, a, b, at_); use(m, d, b, at_); use(m, c, b, at_);
            if (state >= 0) for (u32 j = 0; j < m->exits[state].n; j++) { int w = m->kept[m->exits[state].at + j].node; float f = N(w)->op == N_CONST ? 0 : m->weight[w]; use(m, w, b, at_); if (N(w)->op != N_CONST) m->weight[w] = f; }
        }
        for (int p = x->phis; p >= 0; p = N(p)->next) if (!N(p)->dead) for (int k = 0; k < N(p)->c; k++) { int w = m->phi[N(p)->b + k]; if (w < 0) continue; use(m, w, x->from[k], m->blocks[x->from[k]].stop); if (N(w)->hint < 0) N(w)->hint = p; if (N(p)->hint < 0) N(p)->hint = w; }
    }
}
static int by_start(const void *a, const void *b) { u64 x = *(const u64 *)a, y = *(const u64 *)b; return x < y ? -1 : x > y; }
static void spill(Made *m, int i) {
    Node *n = N(i); n->reg = -1; int s = 0; while (s < m->spills && m->spilled[s] > n->from) s++;
    if (s == m->spills) { *PUSH(m->spilled, m->spills, m->spill_cap) = 0; }
    n->spill = s; m->spilled[s] = n->to;
}
/* Whether `n` is alive while a piece (1) or only built-in functions (2) use the registers. */
static int crosses(const Made *m, const Node *n) { int how = 0; for (int k = 0; k < m->clobbers_n && how != 1; k++) if (n->from < m->clobbers[k] >> 1 && n->to >= m->clobbers[k] >> 1) how = m->clobbers[k] & 1 ? 2 : 1; return how; }
static void registers(Made *m) {
    u64 *order = malloc(((size_t)m->n + 1) * sizeof *order); int32_t holder[2][32]; int n = 0; if (!order) abort();
    for (int i = 0; i < m->n; i++) { Node *x = N(i); x->reg = x->spill = -1; if (!x->dead && x->op != N_CONST && x->t != NONE && x->from >= 0) order[n++] = (u64)x->from << 32 | (u32)i; } /* By where they begin. */
    for (int i = 0; i < m->n && !m->calling; i++) m->calling = !N(i)->dead && (N(i)->op == N_CALL || N(i)->op == N_PIECE);
    for (int i = 0; i < m->ln; i++) if (!m->loops[i].calls && !(m->loops[i].writes >> M_STACK & 1)) m->calling = false; /* There every register counts. */
    qsort(order, (size_t)n, sizeof *order, by_start); memset(holder, 0xFF, sizeof holder);
    for (int o = 0; o < n; o++) {
        int i = (int)(u32)order[o], real = N(i)->t == DBLS, best = -1; Node *x = N(i); const int8_t *pool = real ? opt_real : m->calling ? opt_calling : opt_whole; int32_t *in = holder[real]; int over = crosses(m, x);
        if (over == 1 || (over && real)) { spill(m, i); continue; }
        for (const int8_t *r = pool; *r >= 0; r++) if (in[*r] >= 0 && N(in[*r])->to <= x->from) in[*r] = -1;
#define FOR_IT(r_) (!over || opt_kept >> (r_) & 1)
#define WANT(j_) do { int w_ = (j_); if (best < 0 && w_ >= 0 && FOR_IT(N(w_)->reg) && w_ >= 0 && (N(w_)->t == DBLS) == real && N(w_)->reg >= 0 && in[N(w_)->reg] < 0) best = N(w_)->reg; } while (0)
        WANT(x->hint); if (x->op != N_PHI) WANT(x->a); if (x->op != N_PHI && x->hint >= 0 && N(x->hint)->hint >= 0) WANT(N(x->hint)->hint);
        for (const int8_t *r = pool; *r >= 0 && best < 0; r++) if (in[*r] < 0 && FOR_IT(*r)) best = *r;
        if (best < 0) { /* The one that is used least goes to memory. */
            float least = m->weight[i] / (float)(x->to - x->from + 1); int who = i;
            for (const int8_t *r = pool; *r >= 0; r++) if (FOR_IT(*r)) { int w = in[*r]; float f = m->weight[w] / (float)(N(w)->to - N(w)->from + 1); if (f < least) { least = f; who = w; } }
            if (who != i) best = N(who)->reg;
            spill(m, who); if (who == i) continue;
        }
        x->reg = best; in[best] = i; m->used[real] |= 1u << best;
    }
    free(order);
}

#ifdef OPT_SAY
#include OPT_SAY
#endif
/* The whole way, up to code that isn't placed yet. */
static Made_code make(u64 *q, Opt *o, u32 func, u32 entry) {
#ifdef OPT_SAY
    say_start();
#endif
    Made_code code = {.failed = true}; const Func *f = (const Func *)(q[Q_FUNCS] + func * q[Q_FUNC_BYTES]); Made *m = calloc(1, sizeof *m); if (!m) return code;
    m->q = q; m->f = f; m->o = o; m->code = (const u32 *)q[Q_CODE]; m->K = (const u64 *)q[Q_CONSTS]; m->H = (const u64 *)q[Q_HEAP]; m->sites = (const Site *)q[Q_SITES] + f->first_site;
    m->from = f->start; m->end = f->start + o->words; m->n_words = o->words; m->regs = o->regs; m->entry = entry; m->w = (int)(m->regs + 63) / 64; m->state = -1; m->next = 1; m->gen = ++m->next;
    for (int i = 0; i < 1024; i++) m->table[i] = -1;
    for (int i = 0; i < 64; i++) m->mem[i] = ++m->next;
    liveness(m); if (!m->failed) blocks(m);
    if (!m->failed) loops_of(m);
    if (!m->failed) {
        m->r = calloc(m->regs + 1, sizeof *m->r); if (!m->r) abort(); scan_loops(m);
        for (int b = 0; b < m->bn && !m->failed; b++) if (meet(m, b)) fill_block(m, b);
    }
    if (!m->failed) { needed(m); spans(m); registers(m); code = opt_emit(m); }
#ifdef OPT_SAY
    say(m, func, &code);
#endif
    for (int b = 0; b < m->bn; b++) { free(m->blocks[b].from); free(m->blocks[b].list); free(m->blocks[b].regs); free(m->blocks[b].mem); }
    free(m->live); free(m->nodes); free(m->blocks); free(m->loops); free(m->exits); free(m->kept); free(m->phi); free(m->ways); free(m->r); free(m->weight); free(m->spilled); free(m->clobbers); free(m); return code;
}

u32 opt_after(const Made *m, u32 pc) { Step s = step_at(m, pc); return s.ends || pc + s.size >= m->end ? 0 : pc + s.size; }

/* Watching. */
u32 opt_heat = 60, opt_fail = 0;
enum { TRIES = 12, HEADS = 60, OF_LOOPS = 15 };
/* Instructions that are watched, and how often code may leave. */
static int32_t watched = 1000, leaves = 40;
#ifdef OPT_SAY
static void say_watched(int n) { watched = n; }
#endif
void fwlp_opt(uint32_t heat, uint32_t fail) { opt_heat = heat; opt_fail = fail; watched = heat ? 1000 : 40; leaves = heat ? 40 : 2; }
static uint8_t kind_of(u64 v) { return IS_INT(v) ? SEEN_INT : IS_NUM(v) ? SEEN_DOUBLE : v == TRUEV || v == FALSEV ? SEEN_BOOL : IS_OBJ(v) ? SEEN_OBJECT : IS_STR(v) ? SEEN_STRING : NULLISH(v) ? SEEN_NULL : v == EMPTY ? SEEN_EMPTY : SEEN_OTHER; }
void opt_free(Opt *o) { if (!o) return; for (int i = 0; i < UNITS; i++) free(o->units[i].places); free(o->pos); free(o->notes); free(o->heads); free(o); }
static Opt *opt_of(u64 *q, u32 n) {
#ifdef OPT_SAY
    crash_on();
#endif
    Opt **at = machine_opt(q, n); if (!at) return NULL;
    if (*at) return *at;
    const Entry *e = (const Entry *)q[Q_ENTRIES] + n; const Func *f = (const Func *)(q[Q_FUNCS] + n * q[Q_FUNC_BYTES]); u32 end = f->scalar ? f->scalar : f->end, words = end - f->start; Opt *o = calloc(1, sizeof *o); if (!o) return NULL;
    *at = o;
#ifdef OPT_SAY
    if (!may_opt(n)) { o->off = 1; return o; }
#endif
    o->words = words; o->regs = f->regs; o->from = f->start; o->begin = f->start + (f->quick & 255); o->code = e->code; if (f->regs > 256 || words > 5000 || opt_whole[0] < 0) { o->off = 1; return o; }
    return o;
}
/* What watching takes: most functions never get that far. */
static bool prepare(u64 *q, u32 n, Opt *o) {
    if (o->off || o->notes) return !o->off;
    const Entry *e = (const Entry *)q[Q_ENTRIES] + n; o->notes = calloc(o->words, sizeof *o->notes); o->pos = malloc(o->words * sizeof *o->pos); if (!o->notes || !o->pos) { o->off = 1; return false; }
    memcpy(o->pos, e->pos, o->words * sizeof *o->pos);
    Made m = {.q = q, .code = (const u32 *)q[Q_CODE], .from = o->from, .end = o->from + o->words, .regs = o->regs};
    for (u32 pc = m.from; pc < m.end;) { Step s = step_at(&m, pc); if (s.to <= pc && s.to >= m.from) { Note *x = o->notes + (s.to - m.from); if (!x->head) { if (o->heads_n == HEADS) { o->off = 1; break; } x->head = (uint16_t)++o->heads_n; } } pc += s.size; }
    o->heads = calloc(o->heads_n * o->regs + 1, 1); if (!o->heads) o->off = 1;
    return !o->off;
}
/* `pos` of the function again, from the template code and all units. */
static void places(u64 *q, u32 n, const Opt *o) {
    Entry *e = (Entry *)q[Q_ENTRIES] + n; memcpy(e->pos, o->pos, o->words * sizeof *o->pos);
    for (int i = 0; i < UNITS; i++) for (u32 k = 0; o->units[i].code && k < o->units[i].places_n; k++) e->pos[o->units[i].places[k * 2] - o->from] = o->units[i].places[k * 2 + 1];
}
static bool unit_drop(u64 *q, u32 n, Opt *o, Unit *u) { if (!u->code) return true; u64 at = (u64)(uintptr_t)opt_template(o, u->at); free(u->places); uint8_t saved[8], size = u->size; memcpy(saved, u->bytes, 8); *u = (Unit){0}; places(q, n, o); return machine_write(q, (uint8_t *)(uintptr_t)at, saved, size); }
static void watch(u64 *q, u32 n, Opt *o, u32 at) { if (!prepare(q, n, o)) return; Entry *e = (Entry *)q[Q_ENTRIES] + n; e->code = 0; o->at = at; o->left = (u32)watched + (opt_heat ? o->words : 0); o->last = NIL; o->starts = 0; o->ticks = 0; }
static u32 loop_around(const Made *m, u32 pc);
/* A check of instruction `pc` failed too often. What is noted next may help, but not twice, and not if it has to do with more shapes than it can know. */
static void harder(const u64 *q, u32 n, Opt *o, u32 pc, u32 what) {
    const Func *f = (const Func *)(q[Q_FUNCS] + n * q[Q_FUNC_BYTES]); Made m = {.q = q, .code = (const u32 *)q[Q_CODE]}; Step s = step_at(&m, pc); Note *x = o->notes + (pc - o->from); if (!(x->seen & 1)) return;
    if (what != NIL) { if (x->head && what < o->regs) { uint8_t *is = o->heads + (x->head - 1u) * o->regs + what; *is |= *is == SEEN_INT ? SEEN_DOUBLE : 0xFF; } return; }
    /* A whole number that got too large, or was none. */
    switch (s.op) {
        case 2: case 3: case 4: case 5: case 6: case O_UPDATE: case O_STEP_LOCAL: case O_LOOP_LT: case O_LOOP_GT: {
            bool a = s.op == O_STEP_LOCAL || s.op == O_LOOP_LT || s.op == O_LOOP_GT, c = s.op != O_STEP_LOCAL && s.op != O_UPDATE; uint8_t *y = a ? &x->a : &x->b; if (!numbers(*y) || (c && x->c && !numbers(x->c))) break;
            if (!(x->r & SEEN_DOUBLE)) { x->r |= SEEN_DOUBLE; return; }
            if (!(*y & SEEN_DOUBLE) || (c && x->c && !(x->c & SEEN_DOUBLE))) { *y |= SEEN_DOUBLE; if (c && x->c) x->c |= SEEN_DOUBLE; return; }
        }
    }
    bool many = (s.op == O_GET || s.op == O_PUT) && ((const Site *)q[Q_SITES] + f->first_site + s.c)->shapes[3];
    switch (s.op) { case O_GET: case O_PUT: case O_INDEX: case O_SETINDEX: case O_CALL: case O_INVOKE: case 2: case 14: case 15: case 16: case 17: case 18: case 19: case 20: case 21: case O_UN: case O_TO_KEY: case O_TOP: case O_SET_TOP: x->seen |= x->seen & HARD ? OUTSIDE : many || x->seen & FAILED ? HARD : FAILED; }
}
/* TIMES ticks for function `n` at its start, or in the innermost loop around IN. */
static void tick(u64 *q, u32 n, u32 in, u32 times) {
    Entry *e = (Entry *)q[Q_ENTRIES] + n; if (n >= q[Q_ENTRIES_N] || !e->code) return;
    Opt *o = opt_of(q, n); if (!o || o->off) return;
    u32 polls = *machine_polls(q);
    for (int i = 0; i < UNITS; i++) if (o->units[i].code && o->units[i].left < 0) {
        u32 at = o->units[i].at, why = o->units[i].why, left = (u32)(leaves - o->units[i].left), took = polls - o->units[i].since;
        if (opt_heat && left / 4 < took) { o->units[i].left = leaves; o->units[i].since = polls; continue; } /* Seldom enough. */
#ifdef OPT_SAY
        say_why(q, n, o, at, why);
#endif
        harder(q, n, o, why, o->units[i].what); if (!unit_drop(q, n, o, o->units + i)) return;
        if (why == at || o->tries > 4) o->near = 1;
        if (++o->tries > TRIES) { o->off = 1; return; }
        watch(q, n, o, at); if (!(o->notes[why - o->from].seen & 1)) { o->want = why; o->more = 20; } return;
    }
    /* Finding the loop takes a look at all of the function, so that's done less and less often where there is nothing to do. */
    if ((o->ticks += times) < (o->every ? o->every : opt_heat)) return;
    o->ticks = 0; Made m = {.q = q, .code = (const u32 *)q[Q_CODE], .from = o->from, .end = o->from + o->words, .regs = o->regs}; u32 pc = in == NIL ? NIL : loop_around(&m, in); if (pc == NIL) pc = o->begin;
    for (int i = 0; i < UNITS; i++) if (o->units[i].code && o->units[i].at == pc) { o->every = o->every ? o->every < 4096 ? o->every * 2 : o->every : 2 * opt_heat; return; }
    watch(q, n, o, pc);
}
/* The head of the innermost loop around `pc`, or NIL. */
static u32 loop_around(const Made *m, u32 pc) { { Step s = step_at(m, pc); if (s.to <= pc && s.to >= m->from) return s.to; } u32 best = NIL; for (u32 at = m->from; at < m->end;) { Step s = step_at(m, at); if (at >= pc && s.to <= pc && s.to >= m->from && (best == NIL || s.to > best)) best = s.to; at += s.size; } return best; }
/* What a call calls, or EMPTY. */
static u64 callee(const u64 *q, const Frame *f, const Step *s, const u64 *S) {
    if (s->op != O_INVOKE) return S[s->b];
    const u64 *H = (const u64 *)q[Q_HEAP]; u32 p = read_place(H, (const Site *)q[Q_SITES] + f->first_site + s->c, S[s->b], (u32)q[Q_EPOCH], q[Q_LENGTH]); return p ? H[p] : EMPTY;
}
void opt_tick(u64 *q, const Frame *f, const u32 *ip, const u64 *S) {
    const u32 *code = (const u32 *)q[Q_CODE]; const u64 *H = (const u64 *)q[Q_HEAP]; const Func *g = (const Func *)(q[Q_FUNCS] + f->func * q[Q_FUNC_BYTES]); u32 pc = (u32)(ip - code);
    Made m = {.q = q, .code = code, .from = g->start, .end = g->scalar ? g->scalar : g->end, .regs = g->regs}; Step s = step_at(&m, pc); u64 fn = EMPTY;
    ++*machine_polls(q);
    if (s.op == O_CALL || s.op == O_BARE_CALL || s.op == O_NEW || s.op == O_INVOKE) fn = callee(q, f, &s, S);
    if (IS_OBJ(fn) && CLASS(H[(u32)fn]) == C_FUNCTION) tick(q, (u32)H[(u32)fn + 2], NIL, 1);
    /* Loops that call nothing run longest by themselves, and there is most to gain. */
    tick(q, f->func, pc, s.to <= pc && s.to >= m.from ? OF_LOOPS : 1);
}
/* For tests: as if each function had used up its fuel at once. */
void opt_now(u64 *q, const Frame *f, const u32 *ip) {
    Opt *o = opt_of(q, f->func); u32 pc = (u32)(ip - (const u32 *)q[Q_CODE]); if (o && prepare(q, f->func, o)) tick(q, f->func, o->notes[pc - o->from].head ? pc : NIL, 1);
}
/* Puts the code of a unit where it can run. False: there's no machine code any more, and no Opt. */
static bool install(u64 *q, u32 n, Opt *o, Unit *u, Made_code *c) {
    Entry *e = (Entry *)q[Q_ENTRIES] + n; uint8_t *to = c->failed ? NULL : machine_room(q, c->n), jump[8]; u32 next = 0; if (!to) return true;
    for (u32 i = u->at + 1 - o->from; i < o->words && !next; i++) if (o->pos[i] != NIL) next = o->pos[i];
    uint8_t *old = (uint8_t *)(uintptr_t)opt_template(o, u->at); int size = machine_jump(jump, old, to + c->start); if (!size || (next && next - o->pos[u->at - o->from] < (u32)size)) return true;
    for (int i = 0; i < c->on; i++) if (!machine_aim(c->p, c->outer[i].at, to, c->outer[i].to)) return true;
    u->places = malloc(((size_t)c->places_n + 1) * 8); if (!u->places) return true;
    u64 base = (u64)(uintptr_t)to - o->code; if (base + c->n > UINT32_MAX) return true;
    u->places[0] = u->at; u->places[1] = (u32)base + c->start; for (int i = 0; i < c->places_n; i++) { u->places[i * 2 + 2] = c->places[i].pc; u->places[i * 2 + 3] = (u32)base + c->places[i].at; }
    memcpy(u->bytes, old, (size_t)size); u->size = (uint8_t)size;
    if (!machine_write(q, to, c->p, c->n) || !machine_write(q, old, jump, (size_t)size)) return false;
#ifdef OPT_SAY
    said_where(n, u->at, to, c->n);
#endif
    u->places_n = (u32)c->places_n + 1; u->left = leaves; u->since = *machine_polls(q); u->code = (u64)(uintptr_t)to; e->code = o->code; places(q, n, o); return true;
}
static void finish(u64 *q, u32 n, Opt *o) {
    Entry *e = (Entry *)q[Q_ENTRIES] + n; u32 at = o->at; e->code = o->code; o->left = 0;
    /* All of it when it's called again and again. Otherwise from the outermost loop that began meanwhile. */
    if (o->starts > 2 && o->notes[o->begin - o->from].seen) at = o->begin;
    else { const Func *f = (const Func *)(q[Q_FUNCS] + n * q[Q_FUNC_BYTES]); Made m = {.q = q, .code = (const u32 *)q[Q_CODE], .from = o->from, .end = o->from + o->words, .regs = f->regs}; if (at == NIL) at = o->begin;
        for (u32 pc = m.from; pc < m.end;) { Step s = step_at(&m, pc); if (s.to < at && s.to >= m.from && pc >= at && s.to <= pc && o->notes[s.to - o->from].seen && o->notes[pc - o->from].seen) { at = s.to; } pc += s.size; } }
    /* That has code already, and this is where it left to. */
    for (int i = 0; i < UNITS; i++) if (o->units[i].code && o->units[i].at == at) at = o->at;
    if (!o->notes[at - o->from].seen) { if (++o->tries > TRIES) o->off = 1; return; }
    Unit *u = NULL; for (int i = 0; i < UNITS; i++) { if (o->units[i].code && o->units[i].at == at) { if (!unit_drop(q, n, o, o->units + i)) return; } if (!o->units[i].code && !u) u = o->units + i; }
    if (!u) { o->off = 1; return; }
    *u = (Unit){.at = at}; o->unit = u; Made_code c = make(q, o, n, at); bool there = install(q, n, o, u, &c); free(c.p); free(c.outer); free(c.places); if (!there) return;
    if (!u->code) { free(u->places); *u = (Unit){0}; if (++o->tries > 2) o->off = 1; }
}
void opt_note(u64 *q, const Frame *f, const u64 *S, const u32 *ip) {
    Opt *o = *machine_opt(q, f->func); const u32 *code = (const u32 *)q[Q_CODE]; u32 pc = (u32)(ip - code); const u64 *H = (const u64 *)q[Q_HEAP]; Made m = {.q = q, .code = code};
    u64 frame = (u64)f - q[Q_FRAMES];
    if (o->last != NIL && o->last_frame == frame) { Step s = step_at(&m, o->last); if (s.a < o->regs) o->notes[o->last - o->from].r |= kind_of(S[s.a]); }
    Step s = step_at(&m, pc); Note *n = o->notes + (pc - o->from); u32 c = s.op == O_INDEX || s.op == O_SETINDEX ? s.c : REGISTER_OF(s.c); n->seen |= 1; if (pc == o->begin) o->starts++;
    if (s.op == O_CALL || s.op == O_BARE_CALL || s.op == O_NEW || s.op == O_INVOKE) {
        u64 fn = callee(q, f, &s, S); u32 cell = IS_OBJ(fn) && (CLASS(H[(u32)fn]) == C_FUNCTION || CLASS(H[(u32)fn]) == C_NATIVE) ? (u32)fn : 1; n->target = !n->target || n->target == cell ? cell : 1; Made k = {.sites = (const Site *)q[Q_SITES] + f->first_site}; u32 argc = arguments_of(&k, &s); c = NIL;
        if (argc) n->a |= kind_of(S[argument(&k, &s, 0)]);
        if (argc > 1) n->c |= kind_of(S[argument(&k, &s, 1)]);
    } else if (s.a < o->regs) n->a |= kind_of(S[s.a]);
    if (s.b < o->regs) n->b |= kind_of(S[s.b]);
    if (c < o->regs) n->c |= kind_of(S[c]);
    if ((s.op == O_INDEX || s.op == O_SETINDEX || s.op == O_GET) && IS_OBJ(S[s.b])) {
        u32 x = (u32)S[s.b]; uint8_t k = KIND_SEVERAL; if (CLASS(H[x]) == C_ARRAY) k = KIND_ARRAY; else if (CLASS(H[x]) == C_TYPED && ((u32)H[x + 5] <= 6 || (u32)H[x + 5] == 10 || (u32)H[x + 5] == 11)) k = (uint8_t)(KIND_TYPED + (u32)H[x + 5]);
        n->kind = !n->kind || n->kind == k ? k : KIND_SEVERAL;
    }
    if (s.op == O_ITER) n->kind = IS_OBJ(S[s.b]) && CLASS(H[(u32)S[s.b]]) == C_ARRAY && n->kind < KIND_SEVERAL ? KIND_ARRAY : KIND_SEVERAL;
    if (s.op == O_NEXT) n->kind = IS_OBJ(S[s.b]) && H[(u32)S[s.b] + 4] == q[Q_ARRAY_NEXT] && n->kind < KIND_SEVERAL ? KIND_ARRAY : KIND_SEVERAL;
    if (n->head) for (u32 i = 0; i < o->regs; i++) o->heads[(n->head - 1u) * o->regs + i] |= kind_of(S[i]);
    o->last = pc; o->last_frame = frame;
    if (o->want && pc == o->want) { o->want = 0; if (o->left < o->words * 2) o->left = o->words * 2; }
    if (o->left && !--o->left) { if (o->want && o->more) { o->more--; o->left = (u32)watched; } else { o->want = 0; finish(q, f->func, o); } }
}
#else
u32 opt_heat, opt_fail;
void fwlp_opt(uint32_t heat, uint32_t fail) { (void)heat; (void)fail; }
void opt_free(Opt *o) { (void)o; }
void opt_tick(u64 *q, const Frame *f, const u32 *ip, const u64 *S) { (void)q; (void)f; (void)ip; (void)S; }
void opt_now(u64 *q, const Frame *f, const u32 *ip) { (void)q; (void)f; (void)ip; }
void opt_note(u64 *q, const Frame *f, const u64 *S, const u32 *ip) { (void)q; (void)f; (void)S; (void)ip; }
#endif
