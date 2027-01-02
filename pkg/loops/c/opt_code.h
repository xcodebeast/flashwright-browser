/* Flashwright: writes the code of what opt.c made, as far as that's the same for all processors. opt_x64.h and opt_a64.h do the instructions. */
typedef struct { J j; Made *m; Made_code out; int saves, home, frame; size_t *stub; Fix *calls; int cn, ccap; struct { size_t from, back; int exit; } *fuel; int fn_, fcap; } X;
#define TO_EXIT(s) (-1 - (int32_t)(s))
static P q_(int word) { return (P){MEM, STATE + word, 0, 0}; }
/* The instruction behind a jump's start: where it goes to isn't known yet. */
#ifdef __x86_64__
enum { LEAP = 0 };
static void leap(Buf *b) { byte(b, 0xe9); }
#else
enum { LEAP = 0x14000000 };
static void leap(Buf *b) { (void)b; }
#endif
/* For tests: each check whose turn it is fails. */
static bool fails(void) { static u32 n; return opt_fail && ++n % opt_fail == 0; }
static void to_exit(X *x, int cc, int state) { if (cc < 0 || fails()) jmp(&x->j, TO_EXIT(state)); else jcc(&x->j, cc, TO_EXIT(state)); }
static void to_exit_now(X *x, int state) { jmp(&x->j, TO_EXIT(state)); }
static void outer(X *x, const uint8_t *to) { *PUSH(x->out.outer, x->out.on, x->out.ocap) = (Outer){(u32)x->j.b.n, to}; word(&x->j.b, LEAP); }
/* To the template code of instruction `pc`. That of ENTRY is a jump to this code, so this has a copy of it. */
static void to_template(X *x, u32 pc) { leap(&x->j.b); if (pc == x->m->entry) { fix(&x->j, x->m->bn); word(&x->j.b, LEAP); } else outer(x, opt_template(x->m->o, pc)); }
static u64 tag_of(const Node *n) { return n->t == INTS ? INT_BITS : n->t == BOOLS ? FALSE_BITS : n->op == N_TEXT ? BITS(T_STRING) : BITS(T_OBJECT); }
static u64 constant_bits(const Node *n) { if (n->t == DBLS) { double d; COPY(d, n->k); return numv(d); } return n->t == BOXV ? n->k : tag_of(n) | n->k; }
/* One of the instructions of loops.h. */
static void plain_one(X *x, const Node *n, int i) {
    J *j = &x->j; if (j->n == x->m->n + 8) abort();
    if (n->state >= 0 && fails()) jmp(j, TO_EXIT(n->state));
    int k = j->n++; j->i[k] = (Ins){.op = n->op, .kind = n->kind, .d = n->op == STORE ? n->c : i, .a = n->a, .b = n->b, .x = (uint32_t)n->state, .sure = n->op == LOAD || n->op == STORE || n->state < 0}; one(j, k);
}
static void piece_here(X *x, u32 pc, bool next, u32 after, int state);
#ifdef __x86_64__
#include "opt_x64.h"
#else
#include "opt_a64.h"
#endif
/* The template's code for instruction `pc`, right here. NEXT: what's behind it, which is AFTER if others may come back there, comes next, and it leaves at exit `state`; otherwise it goes on in the template code by itself. */
static void piece_here(X *x, u32 pc, bool next, u32 after, int state) {
    Buf *b = &x->j.b; uint8_t *code = NULL; size_t n = 0; Jump *jumps = NULL; u32 jn = 0; if (!machine_piece(x->m->q, x->m->f, pc, &code, &n, &jumps, &jn)) { x->j.failed = true; return; }
    size_t at = b->n, leave = 0; for (size_t i = 0; i < n; i++) byte(b, code[i]);
    if (!next) { if (after) { leap(b); outer(x, opt_template(x->m->o, after)); } leave = b->n; get(b, LEAVES_AT, (P){IMM, 0, pc, 0}); leap(b); outer(x, machine_way(x->m->q, machine_leave())); }
    if (next) { if (after) *PUSH(x->out.places, x->out.places_n, x->out.pcap) = (Resume){after, (u32)b->n}; if (after) go_in_(x); else step_in(x); leap(b); size_t over = b->n; word(b, LEAP); leave = b->n; if (after) go_in_(x); else step_in(x); to_exit_now(x, state); patch(b, over, b->n); }
    for (u32 i = 0; i < jn; i++) {
        size_t end = b->n; b->n = at + jumps[i].at; int how = machine_goes(jumps[i].what);
        if (how == GOES_SHARED || (how == GOES_OUT && jumps[i].to == NOWHERE && !next)) outer(x, machine_way(x->m->q, jumps[i].what));
        else if (how == GOES_OUT) patch(b, b->n, leave);
        else outer(x, opt_template(x->m->o, jumps[i].to));
        b->n = end;
    }
    free(code); free(jumps);
}
/* The values that meet in block `to`, all at once. */
static void moves(X *x, int b_, int to) {
    Made *m = x->m; Buf *b = &x->j.b; int k = 0, n = 0; while (m->blocks[to].from[k] != b_) k++;
    struct { P to, from; bool real, done; } *w = NULL; int cap = 0;
    for (int p = m->blocks[to].phis; p >= 0; p = m->nodes[p].next) if (!m->nodes[p].dead) {
        int v = m->phi[m->nodes[p].b + k]; if (v < 0) { x->j.failed = true; continue; }
        P d = place(&x->j, p), s = place(&x->j, v); if (d.k == s.k && d.r == s.r && (d.k == REG || d.k == MEM)) continue;
        if (n == cap) { cap = cap ? cap * 2 : 16; w = realloc(w, (size_t)cap * sizeof *w); if (!w) abort(); }
        w[n].to = d; w[n].from = s; w[n].real = m->nodes[p].t == DBLS; w[n++].done = false;
    }
#define SAME_PLACE(a_, b_) ((a_).k == (b_).k && (a_).r == (b_).r && ((a_).k == MEM || (a_).k == REG))
    for (int left = n; left;) {
        bool some = false;
        for (int i = 0; i < n; i++) if (!w[i].done) {
            bool busy = false; for (int o = 0; o < n && !busy; o++) busy = o != i && !w[o].done && SAME_PLACE(w[o].from, w[i].to) && (w[o].real == w[i].real || w[i].to.k == MEM); if (busy) continue;
            if (w[i].real) putd(b, w[i].to, holdd(b, w[i].from, REAL_1)); else if (w[i].to.k == REG) get(b, w[i].to.r, w[i].from); else put(b, w[i].to, hold(b, w[i].from, WHOLE_1));
            w[i].done = some = true; left--;
        }
        if (!some) for (int i = 0; i < n; i++) if (!w[i].done) { /* A circle: one waits in a register that is nobody's. A second can't, as the first is done by then. */
            P wait = r_(w[i].real ? REAL_0 : WHOLE_0); P was = w[i].from; if (w[i].real) getd(b, REAL_0, was); else get(b, WHOLE_0, was);
            for (int o = 0; o < n; o++) if (!w[o].done && SAME_PLACE(w[o].from, was) && w[o].real == w[i].real) w[o].from = wait;
            break;
        }
    }
    free(w);
}
Made_code opt_emit(Made *m) {
    X x = {.m = m}; J *j = &x.j; Buf *b = &j->b; if (!fits()) { x.out.failed = true; return x.out; }
    j->slots = m->n; j->kind = calloc((size_t)m->n + 1, 1); j->value = calloc((size_t)m->n + 1, 4); j->reg = malloc((size_t)m->n + 1); j->spill = calloc((size_t)m->n + 1, 4); j->wide = calloc((size_t)m->n + 1, 8); j->i = malloc(((size_t)m->n + 8) * sizeof *j->i); j->at = calloc((size_t)m->bn + 2, sizeof *j->at);
    if (!j->kind || !j->value || !j->reg || !j->spill || !j->wide || !j->i || !j->at) abort();
    for (int i = 0; i < m->n; i++) {
        const Node *n = m->nodes + i; j->reg[i] = (int8_t)n->reg; j->kind[i] = n->t == DBLS; j->spill[i] = ON_STACK + n->spill; if (n->op != N_CONST) continue;
        if (n->t == DBLS) j->spill[i] = CONSTANT + i; else if (n->t == BOXV) { j->kind[i] = WIDE_SLOT; j->wide[i] = n->k; } else { j->kind[i] = 2; j->value[i] = (uint32_t)n->k; }
    }
    frame_of(&x);
    x.out.start = 0;
    for (int k = 0; k < m->bn; k++) {
        Block *at = m->blocks + k; j->at[k] = b->n; if (!at->regs && !at->n) continue;
        if (at->enter) { if (k) *PUSH(x.out.places, x.out.places_n, x.out.pcap) = (Resume){at->pc, (u32)b->n}; go_in_(&x); }
        for (int i = 0; i < at->n; i++) if (!m->nodes[at->list[i]].dead && at->list[i] != at->term) node_here(&x, at->list[i]);
        if (at->term >= 0) { node_here(&x, at->term); if (m->nodes[at->term].op == N_LEAVE) continue; }
        if (at->fall < 0) continue;
        if (at->to < 0) moves(&x, k, at->fall);
        int next = k + 1; while (next < m->bn && !m->blocks[next].regs && !m->blocks[next].n) next++;
        if (at->fall != next) jmp(j, at->fall);
    }
    for (int k = 0; k < j->ns; k++) help_here(&x, j->slow[k]);
    truth_code(&x);
    for (int k = 0; k < x.fn_; k++) more_fuel(&x, k);
    /* Where it leaves. */
    x.stub = calloc((size_t)m->en + 1, sizeof *x.stub); if (!x.stub) abort();
    for (int k = 0; k < j->nf; k++) if (j->fix[k].to < 0) x.stub[-1 - j->fix[k].to] = 1;
    struct { u32 pc, what; size_t at; } way[2] = {{0, 0, 0}, {0, 0, 0}};
    for (int e = 0; e < m->en; e++) if (x.stub[e]) {
        const Exit *at = m->exits + e; x.stub[e] = b->n; for (u32 k = 0; k < at->n; k++) put(b, (P){MEM, m->kept[at->at + k].r, 0, 0}, boxed_in(&x, m->kept[at->at + k].node));
        /* The rest is the same for all checks of an instruction. */
        if (way[at->counts].at && way[at->counts].pc == at->pc && way[at->counts].what == at->what) { leap(b); size_t to = b->n; word(b, LEAP); patch(b, to, way[at->counts].at); continue; }
        way[at->counts].pc = at->pc; way[at->counts].what = at->what; way[at->counts].at = b->n;
        if (at->counts) count_exit(&x, at->pc, at->what);
        go_out(&x); to_template(&x, at->pc);
    }
    j->at[m->bn] = b->n; { u32 after = opt_after(m, m->entry); piece_here(&x, m->entry, false, after, -1); }
    for (int k = 0; k < j->nf; k++) patch(b, j->fix[k].at, j->fix[k].to < 0 ? x.stub[-1 - j->fix[k].to] : j->at[j->fix[k].to]);
    while (b->n & 7) byte(b, 0);
    for (int k = 0; k < b->pool_n; k++) { u64 v = m->nodes[b->pool[k].to].k; size_t at = b->n; patch(b, b->pool[k].at, at); word(b, (uint32_t)v); word(b, (uint32_t)(v >> 32)); }
    x.out.p = b->p; x.out.n = b->n; x.out.failed = j->failed;
    free(j->kind); free(j->value); free(j->reg); free(j->spill); free(j->wide); free(j->i); free(j->at); free(j->fix); free(j->slow); free(b->pool); free(x.stub); free(x.calls); free(x.fuel); return x.out;
}
