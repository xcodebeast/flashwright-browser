/* Flashwright: Arm64 for opt.c. x20: the registers of the frame, x21: the heap, x22: the state, x24: the frame, x25: the fuel, as in the pieces; sp: what has no register, then room for what a call may change, then x30.
 * x8, x9, x16, x17 and v28 to v31 are for one instruction. pieces.c has its own rules for all the others, which count wherever this code is entered and left. */
const int8_t opt_whole[] = {0, 1, 2, 3, 4, 5, 6, 7, 10, 11, 12, 13, 14, 15, 19, 26, 27, 28, -1}, opt_real[] = {0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 8, 9, 10, 11, 12, 13, 14, 15, -1};
const int8_t opt_calling[] = {0, 1, 2, 3, 4, 5, 6, 7, 10, 11, 12, 13, 14, 15, 19, 26, 27, 28, -1};
const u32 opt_kept = 1u << 19 | 1u << 26 | 1u << 27 | 1u << 28;
/* For opt_code.h: registers for one instruction, and the one that says where code leaves. */
enum { HEAP = 21, THE_STATE = 22, THE_FRAME = 24, FUEL = 25, LINK = 30, WHOLE_0 = S0, WHOLE_1 = S1, REAL_0 = F0, REAL_1 = F1, LEAVES_AT = 26, ASIDE_REAL = 16, ASIDE_ALL = 48 };
/* Loads and stores at base + off. */
enum { LDR = 0xf9400000, STR = 0xf9000000, LDR_W = 0xb9400000, STR_W = 0xb9000000, LDR_B = 0x39400000 };
static void mem(X *x, u32 op, int r, int base, u32 off) { u32 size = op >> 30; if (off >> size > 4095) x->j.failed = true; word(&x->j.b, op | (off >> size & 4095) << 10 | (u32)base << 5 | (u32)r); }
static void cmp_w(Buf *b, int r, u32 v, int t) { if (v < 4096) op2(b, 0x7100001f | v << 10, 0, r); else { imm64(b, t, v); op3(b, 0x6b00001f, 0, r, t); } }
static void cmp_x(Buf *b, int r, int s) { op3(b, 0xeb00001f, 0, r, s); }
static void cmp_bits(Buf *b, int r, u64 v, int t) { imm64(b, t, v); cmp_x(b, r, t); }
static void high(Buf *b, int d, int r) { op2(b, 0xd370fc00, d, r); } /* A value's tag: lsr 48 */
static void low(Buf *b, int d, int r) { op3(b, 0x2a0003e0, d, 0, r); } /* mov of 32 bits, which clears the others. */
static size_t hop(Buf *b, int cc) { word(b, 0x54000000u | (u32)cc); return b->n - 4; }
static void land(Buf *b, size_t from) { patch(b, from, b->n); }
/* The address of cell `c`, in `to`. Its upper half may have a tag. */
static int cell_at(Buf *b, P c, int to) { if (c.k == IMM) { imm64(b, to, (u64)c.v * 8); op3(b, 0x8b000000, to, HEAP, to); } else op3(b, 0x8b204c00, to, HEAP, hold(b, c, to)); return to; }
/* The boxed value of node `i`, in the register that this gives: its own, or S1. */
static int boxed_in(X *x, int i) {
    Buf *b = &x->j.b; const Node *n = x->m->nodes + i; P a = place(&x->j, i);
    if (n->op == N_CONST) { imm64(b, S1, constant_bits(n)); return S1; }
    if (n->t == BOXV) return hold(b, a, S1);
    if (n->t == DBLS) { box_d(b, holdd(b, a, F0), S1); return S1; }
    { int r = hold(b, a, S0); imm64(b, S1, tag_of(n)); op3(b, 0xaa000000, S1, S1, r); return S1; }
}
static void frame_of(X *x) { x->saves = x->m->spills; x->home = x->saves + ASIDE_ALL; x->frame = (x->home + 2) / 2 * 16; if (x->frame > 4095) x->j.failed = true; }
/* In from a template, or from this code to one. */
static void go_in_(X *x) { Buf *b = &x->j.b; word(b, 0xd10003ffu | ((u32)x->frame & 4095) << 10); put(b, (P){MEM, ON_STACK + x->home, 0, 0}, LINK); }
static void go_out(X *x) { Buf *b = &x->j.b; get(b, LINK, (P){MEM, ON_STACK + x->home, 0, 0}); word(b, 0x910003ffu | ((u32)x->frame & 4095) << 10); }
/* The same for a piece that comes back right here: what waits on the stack has to stay there. */
static void step_out(X *x) { get(&x->j.b, LINK, (P){MEM, ON_STACK + x->home, 0, 0}); }
static void step_in(X *x) { (void)x; }
/* Leaves NE in the flags if the value in S0 counts as true. Once for all, out of line. */
static void truth_code(X *x) {
    Buf *b = &x->j.b; const u32 ret = 0xd65f03c0; size_t at = b->n, other; for (int i = 0; i < x->cn; i++) { u32 d = (u32)((at - x->calls[i].at) / 4); u32 bl = 0x94000000u | d; memcpy(b->p + x->calls[i].at, &bl, 4); }
    if (!x->cn) return;
    high(b, S1, S0); cmp_w(b, S1, T_INT, S2); other = hop(b, C_NE); op3(b, 0x6a00001f, 0, S0, S0); word(b, ret); land(b, other);
    other = hop(b, C_HI); op2(b, 0x9e670000, F0, S0); op2(b, 0x1e602008, 0, F0); { size_t number = hop(b, C_VC); word(b, 0xeb1f03ff); land(b, number); } word(b, ret); land(b, other); /* fcmp with 0; NaN: cmp xzr, xzr */
    cmp_w(b, S1, T_SPECIAL, S2); other = hop(b, C_NE); op2(b, 0x71000c1f, 0, S0); word(b, 0x1a9f07e0u | C_NE << 12 | S0); op3(b, 0x6a00001f, 0, S0, S0); word(b, ret); land(b, other); /* true is 3: cset eq */
    cmp_w(b, S1, T_OBJECT, S2); other = hop(b, C_NE); mem(x, LDR_B, S0, cell_at(b, r_(S0), S2), 4); cmp_w(b, S0, C_HOST_ALL, S1); word(b, ret); land(b, other);
    cmp_w(b, S1, T_SYMBOL, S2); other = hop(b, C_NE); op3(b, 0xea00001f, 0, THE_STATE, THE_STATE); word(b, ret); land(b, other);
    mem(x, LDR_W, S0, cell_at(b, r_(S0), S2), 0); cmp_w(b, S0, 0, S1); word(b, ret);
}
static void truth_flags(X *x, int i) { Buf *b = &x->j.b; get(b, S0, r_(boxed_in(x, i))); *PUSH(x->calls, x->cn, x->ccap) = (Fix){b->n, 0}; word(b, 0x94000000); }
/* Flags: whether the value, which this gives, is undefined or null, and with KIND 1 also whether it's the object that says it's undefined. */
static int missing_flags(X *x, int i, int kind) {
    Buf *b = &x->j.b; int a = boxed_in(x, i); op2(b, 0xb2400000, S0, a); cmp_bits(b, S0, NULLV, S2); if (!kind) return a; /* orr 1 */
    size_t yes = hop(b, C_EQ); high(b, S0, a); cmp_w(b, S0, T_OBJECT, S2); size_t no = hop(b, C_NE); mem(x, LDR_B, S0, cell_at(b, r_(a), S2), 4); cmp_w(b, S0, C_HOST_ALL, S2); land(b, yes); land(b, no); return a;
}
static void same_flags(X *x, const Node *n) { Buf *b = &x->j.b; int a = hold(b, place(&x->j, n->a), S0); if (n->b < 0) cmp_bits(b, a, n->k, S1); else cmp_x(b, a, hold(b, place(&x->j, n->b), S1)); }
static void flag_to(X *x, P D, int cc) { Buf *b = &x->j.b; int d = D.k == REG ? D.r : S0; word(b, 0x1a9f07e0u | (u32)(cc ^ 1) << 12 | (u32)d); put(b, D, d); }
static void node_here(X *x, int i) {
    Made *m = x->m; J *j = &x->j; Buf *b = &j->b; const Node *n = m->nodes + i; const Block *at = m->blocks + n->block; P D = n->t ? place(j, i) : r_(S0), A = n->a >= 0 ? place(j, n->a) : D; int d = D.k == REG ? D.r : S0, s = n->state;
#define CHECKED_TAG(tag) do { int a_ = hold(b, A, S1); high(b, S0, a_); cmp_w(b, S0, tag, S2); to_exit(x, C_NE, s); low(b, d, a_); put(b, D, d); } while (0)
#define SAME_AS(a_) do { int r_ = (a_); if (D.k == MEM) put(b, D, r_); else get(b, d, (P){REG, r_, 0, 0}); } while (0)
    if (n->op < OPS) switch (n->op) {
        case J_I: case J_D: { int k = j->n++; j->i[k] = (Ins){.op = n->op, .kind = n->kind, .a = n->a, .b = n->b, .x = (uint32_t)at->to}; one(j, k); return; }
        case NONNEG: { int a = hold(b, A, S0); cmp_w(b, a, 0, S1); to_exit(x, C_MI, s); SAME_AS(a); return; }
        default: plain_one(x, n, i); return;
    }
    switch (n->op) {
        case N_WHOLE: { int a = holdd(b, A, F0); op2(b, 0x1e780000, S0, a); op2(b, 0x1e620000, F1, S0); op2(b, 0x9e660000, S1, F1); op2(b, 0x9e660000, S2, a); cmp_x(b, S1, S2); to_exit(x, C_NE, s); put(b, D, S0); return; }
        case N_REG: if (n->t == BOXV) get(b, d, (P){MEM, (int)n->x, 0, 0}); else mem(x, LDR_W, d, FRAME, n->x * 8); put(b, D, d); return;
        case N_KEEP: put(b, (P){MEM, (int)n->x, 0, 0}, boxed_in(x, n->a)); return;
        case N_BOX: SAME_AS(boxed_in(x, n->a)); return;
        case N_CELL: CHECKED_TAG(T_OBJECT); return;
        case N_TEXT: CHECKED_TAG(T_STRING); return;
        case N_TRUTH: imm64(b, S1, FALSEV); op3(b, 0xcb000000, S0, hold(b, A, S0), S1); op2(b, 0xf100041f, 0, S0); to_exit(x, C_HI, s); put(b, D, S0); return;
        case N_NOT: { int a = hold(b, A, S0); cmp_bits(b, a, n->k, S1); to_exit(x, C_EQ, s); SAME_AS(a); return; }
        case N_EXACT: cmp_bits(b, hold(b, A, S0), n->k, S1); to_exit(x, C_NE, s); return;
        case N_LESS: case N_MORE: { int p = hold(b, A, S0), q = hold(b, place(j, n->b), S1); op3(b, 0x6b00001f, 0, p, q); op3(b, 0x1a800000u | (u32)(n->op == N_LESS ? C_LT : C_GT) << 12, d, p, q); put(b, D, d); return; }
        case N_CODE_AT: {
            int c = cell_at(b, A, S2), k; mem(x, LDR_W, S0, c, 4); imm64(b, S1, n->x); op3(b, 0x6a00001f, 0, S0, S1); to_exit(x, C_NE, s); k = hold(b, place(j, n->b), S3); mem(x, LDR_W, S0, c, 0); op3(b, 0x6b00001f, 0, k, S0); to_exit(x, C_HS, s);
            mem(x, LDR_W, S1, c, 8); get(b, S0, q_(Q_LATIN)); op3(b, 0x8b000000, S0, S0, S1); op3(b, 0x38606800, d, S0, k); put(b, D, d); return;
        }
        case N_PLAIN: { int a = hold(b, A, S1); high(b, S0, a); imm64(b, S2, T_SPECIAL); op3(b, 0x4b000000, S0, S0, S2); cmp_w(b, S0, 1, S2); to_exit(x, C_HI, s); SAME_AS(a); return; }
        case N_SOME: { int a = missing_flags(x, n->a, 0); to_exit(x, C_EQ, s); SAME_AS(a); return; }
        case N_ARGUMENT: {
            imm64(b, S0, UNDEFINED); mem(x, LDR_W, S1, THE_FRAME, offsetof(Frame, argc)); cmp_w(b, S1, n->x, S2); size_t none = hop(b, C_LS);
            mem(x, LDR_W, S1, THE_FRAME, offsetof(Frame, args)); imm64(b, S2, n->x); op3(b, 0x0b000000, S1, S1, S2); get(b, S2, q_(Q_STACK)); op3(b, 0xf8607800, S0, S2, S1); land(b, none); put(b, D, S0); return;
        }
        case N_SHAPE: mem(x, LDR_W, S0, cell_at(b, A, S2), 0); cmp_w(b, S0, n->x, S1); to_exit(x, C_NE, s); return;
        case N_CLASS: mem(x, LDR_B, S0, cell_at(b, A, S2), 4); cmp_w(b, S0, n->x, S1); to_exit(x, C_NE, s); return;
        case N_FLAGS: mem(x, LDR_W, S0, cell_at(b, A, S2), 4); imm64(b, S1, n->x); op3(b, 0x6a00001f, 0, S0, S1); to_exit(x, C_NE, s); return;
        case N_EPOCH: mem(x, LDR_W, S0, THE_STATE, Q_EPOCH * 8); cmp_w(b, S0, n->x, S1); to_exit(x, C_NE, s); return;
        case N_LOAD: mem(x, LDR, d, cell_at(b, A, S2), n->x * 8); put(b, D, d); return;
        case N_LOW: case N_HIGH: mem(x, LDR_W, d, cell_at(b, A, S2), n->x * 8 + (n->op == N_HIGH ? 4 : 0)); put(b, D, d); return;
        case N_STORE: case N_GROW: { int c = boxed_in(x, n->c), to = cell_at(b, A, S2); if (n->op == N_GROW) { imm64(b, S0, (u32)n->k); mem(x, STR_W, S0, to, 0); } mem(x, STR, c, to, n->x * 8); return; }
        case N_PICK: case N_PLACE: { /* The shape and then the list behind are in S0. */
            int v = n->op == N_PLACE ? boxed_in(x, n->c) : d, c = cell_at(b, A, S2); u32 op = n->op == N_PLACE ? STR : LDR; size_t done[8]; mem(x, LDR_W, S0, c, 0);
            for (int k = 0; k < n->kind; k++) {
                const Way *w = m->ways + n->x + k; size_t no = 0; bool last = k == n->kind - 1; cmp_w(b, S0, w->shape, S3); if (last) to_exit(x, C_NE, s); else no = hop(b, C_NE);
                if (w->fixed) mem(x, op, v, cell_at(b, (P){IMM, 0, w->off, 0}, S3), 0); else if (w->off & OVERFLOW_OFFSET) { mem(x, LDR_W, S0, c, 12); mem(x, op, v, cell_at(b, r_(S0), S3), (w->off & ~OVERFLOW_OFFSET) * 8); } else mem(x, op, v, c, w->off * 8);
                if (!last) { done[k] = b->n; word(b, LEAP); land(b, no); }
            }
            for (int k = 0; k < n->kind - 1; k++) land(b, done[k]);
            if (n->op == N_PICK) put(b, D, d);
            return;
        }
        case N_BOUND: op3(b, 0x6b00001f, 0, hold(b, A, S0), hold(b, place(j, n->b), S1)); to_exit(x, C_HS, s); return;
        case N_LIST: op2(b, 0x91002000, d, cell_at(b, A, S2)); put(b, D, d); return;
        case N_VIEW: { /* As `element` of values.h. */
            int c = cell_at(b, A, S2); mem(x, LDR_W, S0, c, 40); cmp_w(b, S0, n->x & 15, S1); to_exit(x, C_NE, s); mem(x, LDR_W, S0, c, 16); int of = cell_at(b, r_(S0), S3);
            if (n->x & 16) { mem(x, LDR, S0, of, 40); cmp_bits(b, S0, TRUEV, S1); to_exit(x, C_EQ, s); }
            mem(x, LDR_W, S0, of, 20); cmp_w(b, S0, 0xfff90000, S1); to_exit(x, C_NE, s); mem(x, LDR_W, S0, of, 16); cmp_w(b, S0, 0, S1); to_exit(x, C_MI, s);
            imm64(b, S1, m->q[Q_BUFFER_BYTES]); op3(b, 0x9b007c00, S0, S0, S1); get(b, S1, q_(Q_BUFFERS)); op3(b, 0x8b000000, S3, S1, S0);
            mem(x, LDR_W, S0, c, 28); cmp_w(b, S0, 0xfff90000, S1); to_exit(x, C_NE, s); mem(x, LDR_W, S0, c, 36); cmp_w(b, S0, 0xfff90000, S1); to_exit(x, C_NE, s);
            mem(x, LDR_W, S0, c, 24); mem(x, LDR_W, S1, c, 32); op3(b, 0x8b000000, S1, S0, S1); mem(x, LDR, S2, of, 8); cmp_x(b, S1, S2); to_exit(x, C_HI, s); mem(x, LDR, S3, of, 0); op3(b, 0x8b000000, d, S3, S0); put(b, D, d); return;
        }
        case N_COUNT: { static const uint8_t shifts[] = {0, 0, 0, 1, 1, 2, 2, 3, 3, 1, 2, 3}; mem(x, LDR_W, d, cell_at(b, A, S2), 32); if (shifts[n->x]) op2(b, 0x53007c00u | (u32)shifts[n->x] << 16, d, d); put(b, D, d); return; }
        case N_SAME: same_flags(x, n); flag_to(x, D, n->kind & 8 ? C_NE : C_EQ); return;
        case N_HOLDS: truth_flags(x, n->a); flag_to(x, D, n->kind & 8 ? C_EQ : C_NE); return;
        case N_J_SAME: same_flags(x, n); jcc(j, n->kind & 8 ? C_NE : C_EQ, at->to); return;
        case N_J_HOLDS: truth_flags(x, n->a); jcc(j, n->kind & 8 ? C_EQ : C_NE, at->to); return;
        case N_J_NULLISH: missing_flags(x, n->a, n->kind & 1); jcc(j, n->kind & 8 ? C_NE : C_EQ, at->to); return;
        case N_TURN:
            op2(b, 0xf1000400, FUEL, FUEL); if (!n->kind) { jcc(j, C_LE, TO_EXIT(s)); return; }
            { int f = x->fn_; PUSH(x->fuel, x->fn_, x->fcap); x->fuel[f].from = hop(b, C_LE); x->fuel[f].back = b->n; x->fuel[f].exit = s; return; }
        case N_LEAVE: to_exit(x, -1, s); return;
        case N_PIECE: if (n->k) go_out(x); else step_out(x); piece_here(x, n->x, true, (u32)n->k, s); return;
        case N_NATIVE: /* native_help(q, window, argc, 0). A test may not have it fail: it has done its work by then. */
            get(b, 0, r_(THE_STATE)); word(b, 0x91000000u | (n->x * 8 & 4095) << 10 | FRAME << 5 | 1); imm64(b, 2, (u32)n->k); get(b, S0, q_(Q_NATIVE)); op2(b, 0xd63f0000, 0, S0);
            cmp_bits(b, 0, EMPTY, S1); jcc(j, C_EQ, TO_EXIT(s)); put(b, (P){MEM, (int)(n->k >> 32), 0, 0}, 0); return;
        case N_CALL: go_out(x); to_template(x, n->x); *PUSH(x->out.places, x->out.places_n, x->out.pcap) = (Resume){(u32)n->k, (u32)b->n}; go_in_(x); return;
    }
    j->failed = true;
}
/* A call of fwlp_help in the middle of an instruction: what it may change is put aside. */
static void help_here(X *x, Slow s) {
    J *j = &x->j; Buf *b = &j->b; const Ins *i = &j->i[s.ins]; patch(b, s.from, b->n); u32 whole_ = x->m->used[0] & 0xffff, real = x->m->used[1] & 0xffff00ff; /* v8 to v15 are kept. */
#define ASIDE(r_, real_) ((P){MEM, ON_STACK + x->saves + ((real_) ? ASIDE_REAL + (r_) : (r_)), 0, 0})
    for (int r = 0; r < 32; r++) { if (whole_ >> r & 1) put(b, ASIDE(r, 0), r); if (real >> r & 1) putd(b, ASIDE(r, 1), r); }
    P A = place(j, i->a), B = place(j, i->b); if (A.k == REG && real >> A.r & 1) A = ASIDE(A.r, 1);
    if (uses[i->op] & 4 && B.k == REG && real >> B.r & 1) B = ASIDE(B.r, 1);
    getd(b, 0, A); if (uses[i->op] & 4) getd(b, 1, B);
    imm64(b, 0, (u64)s.what); imm64(b, S0, (u64)(uintptr_t)fwlp_help); op2(b, 0xd63f0000, 0, S0); if (s.what == D2I) op2(b, 0x9e780000, S0, 0); else getd(b, F0, r_(0));
    for (int r = 0; r < 32; r++) { if (whole_ >> r & 1) get(b, r, ASIDE(r, 0)); if (real >> r & 1) getd(b, r, ASIDE(r, 1)); }
    word(b, LEAP); patch(b, b->n - 4, s.back);
}
/* Out of fuel: some more, so many times, in loops that call nothing. */
static void more_fuel(X *x, int k) {
    Buf *b = &x->j.b; patch(b, x->fuel[k].from, b->n); imm64(b, S0, (u64)(uintptr_t)machine_rounds(x->m->q)); mem(x, LDR_W, S1, S0, 0); op2(b, 0x71000400, S1, S1); mem(x, STR_W, S1, S0, 0); to_exit(x, C_MI, x->fuel[k].exit);
    imm64(b, FUEL, 256); word(b, LEAP); patch(b, b->n - 4, x->fuel[k].back);
}
static void count_exit(X *x, u32 pc, u32 what) { Buf *b = &x->j.b; imm64(b, S0, (u64)(uintptr_t)x->m->o->unit); mem(x, LDR_W, S1, S0, 0); op2(b, 0x51000400, S1, S1); mem(x, STR_W, S1, S0, 0); imm64(b, S1, pc); mem(x, STR_W, S1, S0, 4); imm64(b, S1, what); mem(x, STR_W, S1, S0, 8); }
