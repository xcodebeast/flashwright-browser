/* Flashwright: x86-64 for opt.c. rbx: the registers of the frame, r13: the heap, r14: the state, rsi: the fuel; rsp: what has no register, then room for what a call may change, then rbp.
 * rax, rcx, rdx and xmm13 to xmm15 are for one instruction. pieces.c has its own rules for all the others, which count wherever this code is entered and left. */
const int8_t opt_whole[] = {R8, R9, R10, R11, R12, R15, RDI, RBP, -1}, opt_real[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, -1};
const u32 opt_kept = 1u << R12 | 1u << R15 | 1u << RBP;
typedef struct { J j; Made *m; Made_code out; int saves, home, frame; size_t *stub; Fix *calls; int cn, ccap; struct { size_t from, back; int exit; } *fuel; int fn_, fcap; } X;
#define TO_EXIT(s) (-1 - (int32_t)(s))
static P q_(int word) { return (P){MEM, STATE + word, 0, 0}; }
/* The word `off` bytes after cell `c`, which goes to `scratch` if it's in no register. */
static void cell_in(Buf *b, int pre, int w, int esc, int op, int reg, P c, uint32_t off, int scratch) {
    if (c.k == IMM && (uint64_t)c.v * 8 + off < 0x7fffffff) { head(b, pre, w, esc, op, reg, 0, R13); byte(b, (uint32_t)(0x80 | (reg & 7) << 3 | 5)); word(b, c.v * 8 + off); return; }
    int x = hold(b, c, scratch); bool small = off < 128;
    head(b, pre, w, esc, op, reg, x, R13); byte(b, (uint32_t)((small ? 0x40 : 0x80) | (reg & 7) << 3 | 4)); byte(b, (uint32_t)(3 << 6 | (x & 7) << 3 | 5)); if (small) byte(b, off); else word(b, off);
}
static void from(Buf *b, int w, int reg, int base, uint32_t off) { head(b, 0, w, 0, 0x8b, reg, 0, base); byte(b, (uint32_t)(0x80 | (reg & 7) << 3 | (base & 7))); if ((base & 7) == 4) byte(b, 0x24); word(b, off); }
/* For tests: each check whose turn it is fails. */
static bool fails(void) { static u32 n; return opt_fail && ++n % opt_fail == 0; }
static void to_exit(X *x, int cc, int state) { if (cc < 0 || fails()) jmp(&x->j, TO_EXIT(state)); else jcc(&x->j, cc, TO_EXIT(state)); }
static void to_exit_now(X *x, int state) { jmp(&x->j, TO_EXIT(state)); }
static void outer(X *x, const uint8_t *to) { *PUSH(x->out.outer, x->out.on, x->out.ocap) = (Outer){(u32)x->j.b.n, to}; word(&x->j.b, 0); }
/* To the template code of instruction `pc`. That of ENTRY is a jump to this code, so this has a copy of it. */
static void to_template(X *x, u32 pc) { byte(&x->j.b, 0xe9); if (pc == x->m->entry) { fix(&x->j, x->m->bn); word(&x->j.b, 0); } else outer(x, opt_template(x->m->o, pc)); }

static u64 tag_of(const Node *n) { return n->t == INTS ? INT_BITS : n->t == BOOLS ? FALSE_BITS : n->op == N_TEXT ? BITS(T_STRING) : BITS(T_OBJECT); }
static u64 constant_bits(const Node *n) { if (n->t == DBLS) { double d; COPY(d, n->k); return numv(d); } return n->t == BOXV ? n->k : tag_of(n) | n->k; }
/* The boxed value of node `i`, in the register that this gives: its own, or rcx. */
static int boxed_in(X *x, int i) {
    Buf *b = &x->j.b; const Node *n = x->m->nodes + i; P a = place(&x->j, i);
    if (n->op == N_CONST) { imm64(b, RCX, constant_bits(n)); return RCX; }
    if (n->t == BOXV) return hold(b, a, RCX);
    if (n->t == DBLS) { box_d(b, holdd(b, a, X14)); return RCX; }
    imm64(b, RCX, tag_of(n)); in(b, 0, 1, 0, 0x0b, RCX, a); return RCX;
}
/* In from a template, or from this code to one. */
static void go_in_(X *x) {
    Buf *b = &x->j.b; byte(b, 0x48); byte(b, 0x81); byte(b, 0xec); word(b, (uint32_t)x->frame); if (x->m->used[0] >> RBP & 1) put(b, (P){MEM, ON_STACK + x->home, 0, 0}, RBP);
    put(b, r_(RBX), R12); in(b, 0, 1, 0, 0x89, RDI, q_(Q_FRAME));
}
static void go_out(X *x) {
    Buf *b = &x->j.b; if (x->m->used[0] >> RBP & 1) get(b, RBP, (P){MEM, ON_STACK + x->home, 0, 0});
    byte(b, 0x48); byte(b, 0x81); byte(b, 0xc4); word(b, (uint32_t)x->frame); put(b, r_(R12), RBX); get(b, RDI, q_(Q_FRAME)); get(b, R15, q_(Q_SITES)); byte(b, 0x49); byte(b, 0x81); byte(b, 0xc7); word(b, x->m->f->first_site * (u32)sizeof(Site));
}
/* The template's code for instruction `pc`, right here. NEXT: what's behind it comes next, and it leaves at exit `state`; otherwise it goes on in the template code by itself. */
static void piece_here(X *x, u32 pc, bool next, u32 after, int state) {
    Buf *b = &x->j.b; uint8_t *code = NULL; size_t n = 0; Jump *jumps = NULL; u32 jn = 0; if (!machine_piece(x->m->q, x->m->f, pc, &code, &n, &jumps, &jn)) { x->j.failed = true; return; }
    size_t at = b->n, leave = 0; for (size_t i = 0; i < n; i++) byte(b, code[i]);
    if (!next) { if (after) { byte(b, 0xe9); outer(x, opt_template(x->m->o, after)); } leave = b->n; byte(b, 0xba); word(b, pc); byte(b, 0xe9); outer(x, machine_way(x->m->q, machine_leave())); }
    if (next) { go_in_(x); byte(b, 0xe9); size_t over = b->n; word(b, 0); leave = b->n; go_in_(x); to_exit_now(x, state); patch(b, over, b->n); }
    for (u32 i = 0; i < jn; i++) {
        size_t end = b->n; b->n = at + jumps[i].at; int how = machine_goes(jumps[i].what);
        if (how == GOES_SHARED || (how == GOES_OUT && jumps[i].to == NOWHERE && !next)) outer(x, machine_way(x->m->q, jumps[i].what));
        else if (how == GOES_OUT) patch(b, b->n, leave);
        else outer(x, opt_template(x->m->o, jumps[i].to));
        b->n = end;
    }
    free(code); free(jumps);
}

static void jump_if(X *x, int cc, int to) { jcc(&x->j, cc, to); }
/* Leaves zero or not in the flags: whether the value in rax counts as true. Once for all, out of line. */
static void truth_code(X *x) {
    Buf *b = &x->j.b; size_t at = b->n; for (int i = 0; i < x->cn; i++) patch(b, x->calls[i].at, at);
    if (!x->cn) return;
    get(b, RCX, r_(RAX)); byte(b, 0x48); byte(b, 0xc1); byte(b, 0xe9); byte(b, 48); /* shr rcx, 48 */
    alu(b, 7, RCX, (P){IMM, 0, T_INT, 0}); size_t some = hop(b, C_NE); in(b, 0, 0, 0, 0x85, RAX, r_(RAX)); byte(b, 0xc3); land(b, some);
    size_t other = hop(b, C_A); in(b, 0x66, 1, 1, 0x6e, X15, r_(RAX)); in(b, 0, 0, 1, 0x57, X14, r_(X14)); in(b, 0x66, 0, 1, 0x2e, X15, r_(X14)); byte(b, 0xc3); land(b, other); /* NaN is equal here. */
    alu(b, 7, RCX, (P){IMM, 0, T_SPECIAL, 0}); size_t cell = hop(b, C_NE); alu(b, 5, RAX, (P){IMM, 0, 3, 0}); in(b, 0, 0, 0, 0x85, RAX, r_(RAX)); byte(b, 0x0f); byte(b, 0x94); byte(b, 0xc0); byte(b, 0x84); byte(b, 0xc0); byte(b, 0xc3); land(b, cell); /* true is 3: sete al; test al, al */
    get(b, RDX, r_(RAX)); in(b, 0, 0, 0, 0x8b, RDX, r_(RDX)); alu(b, 7, RCX, (P){IMM, 0, T_OBJECT, 0}); size_t text = hop(b, C_NE); cell_in(b, 0, 0, 0, 0x80, 7, r_(RDX), 4, RDX); byte(b, C_HOST_ALL); byte(b, 0xc3); land(b, text);
    alu(b, 7, RCX, (P){IMM, 0, T_SYMBOL, 0}); size_t size = hop(b, C_NE); in(b, 0, 1, 0, 0x85, RSP, r_(RSP)); byte(b, 0xc3); land(b, size); cell_in(b, 0, 0, 0, 0x83, 7, r_(RDX), 0, RDX); byte(b, 0); byte(b, 0xc3);
}
static void truth_flags(X *x, int i) { Buf *b = &x->j.b; get(b, RAX, r_(boxed_in(x, i))); byte(b, 0xe8); *PUSH(x->calls, x->cn, x->ccap) = (Fix){b->n, 0}; word(b, 0); }
/* Flags: whether the value is undefined or null, and with KIND 1 also whether it's the object that says it's undefined. */
static void missing_flags(X *x, int i, int kind) {
    Buf *b = &x->j.b; get(b, RAX, r_(boxed_in(x, i))); get(b, RDX, r_(RAX)); byte(b, 0x48); byte(b, 0x83); byte(b, 0xc8); byte(b, 1); imm64(b, RCX, NULLV); in(b, 0, 1, 0, 0x3b, RAX, r_(RCX)); if (!kind) return;
    size_t yes = hop(b, C_E); get(b, RAX, r_(RDX)); byte(b, 0x48); byte(b, 0xc1); byte(b, 0xe8); byte(b, 48); alu(b, 7, RAX, (P){IMM, 0, T_OBJECT, 0}); size_t no = hop(b, C_NE); in(b, 0, 0, 0, 0x8b, RDX, r_(RDX)); cell_in(b, 0, 0, 0, 0x80, 7, r_(RDX), 4, RDX); byte(b, C_HOST_ALL); land(b, yes); land(b, no);
}
static void same_flags(X *x, const Node *n) { Buf *b = &x->j.b; int a = hold(b, place(&x->j, n->a), RAX); if (n->b < 0) { imm64(b, RCX, n->k); in(b, 0, 1, 0, 0x3b, a, r_(RCX)); } else in(b, 0, 1, 0, 0x3b, a, r_(hold(b, place(&x->j, n->b), RCX))); }
static void flag_to(X *x, P D, int cc) { Buf *b = &x->j.b; byte(b, 0x0f); byte(b, (uint32_t)(0x90 | cc)); byte(b, 0xc0); in(b, 0, 0, 1, 0xb6, RAX, r_(RAX)); put(b, D, RAX); }
/* One of the instructions of loops.h. */
static void plain_one(X *x, const Node *n, int i) {
    J *j = &x->j; if (j->n == x->m->n + 8) abort();
    if (n->state >= 0 && fails()) jmp(j, TO_EXIT(n->state));
    int k = j->n++; j->i[k] = (Ins){.op = n->op, .kind = n->kind, .d = n->op == STORE ? n->c : i, .a = n->a, .b = n->b, .x = (uint32_t)n->state, .sure = n->op == LOAD || n->op == STORE || n->state < 0}; one(j, k);
}
static void node_here(X *x, int i) {
    Made *m = x->m; J *j = &x->j; Buf *b = &j->b; const Node *n = m->nodes + i; const Block *at = m->blocks + n->block; P D = n->t ? place(j, i) : r_(RAX), A = n->a >= 0 ? place(j, n->a) : D; int d = D.k == REG ? D.r : RAX, s = n->state;
#define CHECKED_TAG(tag) do { get(b, RCX, A); get(b, RAX, r_(RCX)); byte(b, 0x48); byte(b, 0xc1); byte(b, 0xe8); byte(b, 48); alu(b, 7, RAX, (P){IMM, 0, tag, 0}); to_exit(x, C_NE, s); in(b, 0, 0, 0, 0x8b, d, r_(RCX)); put(b, D, d); } while (0)
    if (n->op < OPS) switch (n->op) {
        case J_I: case J_D: { int k = j->n++; j->i[k] = (Ins){.op = n->op, .kind = n->kind, .a = n->a, .b = n->b, .x = (uint32_t)at->to}; one(j, k); return; }
        case NONNEG: { int a = hold(b, A, RAX); in(b, 0, 0, 0, 0x85, a, r_(a)); to_exit(x, C_S, s); get(b, d, r_(a)); put(b, D, d); return; }
        default: plain_one(x, n, i); return;
    }
    switch (n->op) {
        case N_WHOLE: { /* -0 is none: what is 0 may have no sign. */
            int a = holdd(b, A, X14); in(b, 0xf2, 0, 1, 0x2c, RAX, r_(a)); in(b, 0, 0, 1, 0x57, X15, r_(X15)); in(b, 0xf2, 0, 1, 0x2a, X15, r_(RAX)); in(b, 0x66, 1, 1, 0x7e, X15, r_(RCX)); in(b, 0x66, 1, 1, 0x7e, a, r_(RDX)); in(b, 0, 1, 0, 0x3b, RCX, r_(RDX)); to_exit(x, C_NE, s); put(b, D, RAX); return;
        }
        case N_REG: if (n->t == BOXV) get(b, d, (P){MEM, (int)n->x, 0, 0}); else in(b, 0, 0, 0, 0x8b, d, (P){MEM, (int)n->x, 0, 0}); put(b, D, d); return;
        case N_KEEP: put(b, (P){MEM, (int)n->x, 0, 0}, boxed_in(x, n->a)); return;
        case N_BOX: { int r = boxed_in(x, n->a); get(b, d, r_(r)); put(b, D, d); return; }
        case N_CELL: CHECKED_TAG(T_OBJECT); return;
        case N_TEXT: CHECKED_TAG(T_STRING); return;
        case N_TRUTH: get(b, RAX, A); imm64(b, RCX, FALSEV); in(b, 0, 1, 0, 0x2b, RAX, r_(RCX)); byte(b, 0x48); byte(b, 0x83); byte(b, 0xf8); byte(b, 1); to_exit(x, C_A, s); put(b, D, RAX); return;
        case N_NOT: { int a = hold(b, A, RAX); imm64(b, RCX, n->k); in(b, 0, 1, 0, 0x3b, a, r_(RCX)); to_exit(x, C_E, s); get(b, d, r_(a)); put(b, D, d); return; }
        case N_EXACT: { int a = hold(b, A, RAX); imm64(b, RCX, n->k); in(b, 0, 1, 0, 0x3b, a, r_(RCX)); to_exit(x, C_NE, s); return; }
        case N_LESS: case N_MORE: { P B = place(j, n->b); get(b, RAX, A); get(b, RCX, B); alu(b, 7, RAX, r_(RCX)); in(b, 0, 0, 1, n->op == N_LESS ? 0x4f : 0x4c, RAX, r_(RCX)); put(b, D, RAX); return; }
        case N_CODE_AT: {
            int i_; cell_in(b, 0, 0, 0, 0xf7, 0, A, 4, RDX); word(b, n->x); to_exit(x, C_NE, s); i_ = hold(b, place(j, n->b), RAX); cell_in(b, 0, 0, 0, 0x3b, i_, A, 0, RDX); to_exit(x, C_AE, s);
            cell_in(b, 0, 0, 0, 0x8b, RCX, A, 8, RDX); in(b, 0, 1, 0, 0x03, RCX, q_(Q_LATIN)); el(b, 0, 0, 1, 0xb6, d, RCX, i_, 0); put(b, D, d); return;
        }
        case N_PLAIN: get(b, RCX, A); get(b, RAX, r_(RCX)); byte(b, 0x48); byte(b, 0xc1); byte(b, 0xe8); byte(b, 48); alu(b, 5, RAX, (P){IMM, 0, T_SPECIAL, 0}); alu(b, 7, RAX, (P){IMM, 0, 1, 0}); to_exit(x, C_A, s); get(b, d, r_(RCX)); put(b, D, d); return;
        case N_SOME: missing_flags(x, n->a, 0); to_exit(x, C_E, s); get(b, d, r_(RDX)); put(b, D, d); return;
        case N_ARGUMENT: {
            get(b, RCX, q_(Q_FRAME)); imm64(b, RAX, UNDEFINED); head(b, 0, 0, 0, 0x81, 7, 0, RCX); byte(b, 0x80 | 7 << 3 | RCX); word(b, offsetof(Frame, argc)); word(b, n->x); size_t none = hop(b, C_BE);
            from(b, 0, RAX, RCX, offsetof(Frame, args)); get(b, RDX, q_(Q_STACK)); head(b, 0, 1, 0, 0x8b, RAX, RAX, RDX); byte(b, 0x84); byte(b, 3 << 6 | RAX << 3 | RDX); word(b, n->x * 8); land(b, none); put(b, D, RAX); return;
        }
        case N_SHAPE: cell_in(b, 0, 0, 0, 0x81, 7, A, 0, RDX); word(b, n->x); to_exit(x, C_NE, s); return;
        case N_CLASS: cell_in(b, 0, 0, 0, 0x80, 7, A, 4, RDX); byte(b, n->x); to_exit(x, C_NE, s); return;
        case N_FLAGS: cell_in(b, 0, 0, 0, 0xf7, 0, A, 4, RDX); word(b, n->x); to_exit(x, C_NE, s); return;
        case N_EPOCH: in(b, 0, 0, 0, 0x81, 7, q_(Q_EPOCH)); word(b, n->x); to_exit(x, C_NE, s); return;
        case N_LOAD: cell_in(b, 0, 1, 0, 0x8b, d, A, n->x * 8, RDX); put(b, D, d); return;
        case N_LOW: case N_HIGH: cell_in(b, 0, 0, 0, 0x8b, d, A, n->x * 8 + (n->op == N_HIGH ? 4 : 0), RDX); put(b, D, d); return;
        case N_STORE: case N_GROW: { int c = boxed_in(x, n->c); if (n->op == N_GROW) { cell_in(b, 0, 0, 0, 0xc7, 0, A, 0, RDX); word(b, (uint32_t)n->k); if (A.k != IMM) A = r_(A.k == REG ? A.r : RDX); } cell_in(b, 0, 1, 0, 0x89, c, A, n->x * 8, RDX); return; }
        case N_BOUND: { P B = place(j, n->b); if (A.k == IMM || (A.k == MEM && B.k == MEM)) { get(b, RAX, A); A = r_(RAX); } alu(b, 7, hold(b, A, RAX), B); to_exit(x, C_AE, s); return; }
        case N_LIST: cell_in(b, 0, 1, 0, 0x8d, d, A, 8, RDX); put(b, D, d); return;
        case N_VIEW: { /* As `element` of values.h. */
            cell_in(b, 0, 0, 0, 0x81, 7, A, 40, RDX); word(b, n->x & 15); to_exit(x, C_NE, s); cell_in(b, 0, 0, 0, 0x8b, RDX, A, 16, RDX);
            if (n->x & 16) { imm64(b, RAX, TRUEV); cell_in(b, 0, 1, 0, 0x39, RAX, r_(RDX), 40, RDX); to_exit(x, C_E, s); }
            cell_in(b, 0, 0, 0, 0x81, 7, r_(RDX), 20, RDX); word(b, 0xfff90000); to_exit(x, C_NE, s); cell_in(b, 0, 0, 0, 0x8b, RDX, r_(RDX), 16, RDX); in(b, 0, 0, 0, 0x85, RDX, r_(RDX)); to_exit(x, C_S, s);
            in(b, 0, 1, 0, 0x69, RDX, r_(RDX)); word(b, (uint32_t)m->q[Q_BUFFER_BYTES]); in(b, 0, 1, 0, 0x03, RDX, q_(Q_BUFFERS));
            cell_in(b, 0, 0, 0, 0x81, 7, A, 28, RAX); word(b, 0xfff90000); to_exit(x, C_NE, s); cell_in(b, 0, 0, 0, 0x8b, RCX, A, 24, RAX);
            cell_in(b, 0, 0, 0, 0x81, 7, A, 36, RAX); word(b, 0xfff90000); to_exit(x, C_NE, s); cell_in(b, 0, 0, 0, 0x8b, RAX, A, 32, RAX);
            in(b, 0, 1, 0, 0x03, RAX, r_(RCX)); head(b, 0, 1, 0, 0x3b, RAX, 0, RDX); byte(b, 0x40 | RAX << 3 | RDX); byte(b, 8); to_exit(x, C_A, s);
            in(b, 0, 1, 0, 0x8b, RDX, r_(RDX)); b->p[b->n - 1] = RDX << 3 | RDX; /* mov rdx, [rdx] */ el(b, 0, 1, 0, 0x8d, d, RDX, RCX, 0); put(b, D, d); return;
        }
        case N_COUNT: { static const uint8_t shifts[] = {0, 0, 0, 1, 1, 2, 2, 3, 3, 1, 2, 3}; cell_in(b, 0, 0, 0, 0x8b, d, A, 32, RDX); if (shifts[n->x]) { in(b, 0, 0, 0, 0xc1, 5, r_(d)); byte(b, shifts[n->x]); } put(b, D, d); return; }
        case N_SAME: same_flags(x, n); flag_to(x, D, n->kind & 8 ? C_NE : C_E); return;
        case N_HOLDS: truth_flags(x, n->a); flag_to(x, D, n->kind & 8 ? C_E : C_NE); return;
        case N_J_SAME: same_flags(x, n); jump_if(x, n->kind & 8 ? C_NE : C_E, at->to); return;
        case N_J_HOLDS: truth_flags(x, n->a); jump_if(x, n->kind & 8 ? C_E : C_NE, at->to); return;
        case N_J_NULLISH: missing_flags(x, n->a, n->kind & 1); jump_if(x, n->kind & 8 ? C_NE : C_E, at->to); return;
        case N_TURN:
            byte(b, 0x48); byte(b, 0x83); byte(b, 0xee); byte(b, 1); byte(b, 0x0f); byte(b, 0x80 | C_LE); if (!n->kind) { fix(j, TO_EXIT(s)); word(b, 0); return; }
            { size_t to = b->n; word(b, 0); int f = x->fn_; PUSH(x->fuel, x->fn_, x->fcap); x->fuel[f].from = to; x->fuel[f].back = b->n; x->fuel[f].exit = s; return; }
        case N_LEAVE: to_exit(x, -1, s); return;
        case N_PIECE: go_out(x); piece_here(x, n->x, true, 0, s); return;
        case N_NATIVE: /* native_help(q, window, argc, 0) */
            put(b, (P){MEM, ON_STACK + x->saves, 0, 0}, RSI); get(b, RDI, r_(R14)); head(b, 0, 1, 0, 0x8d, RSI, 0, RBX); byte(b, 0x80 | (RSI & 7) << 3 | RBX); word(b, n->x * 8); get(b, RDX, (P){IMM, 0, (uint32_t)n->k, 0}); in(b, 0, 0, 0, 0xff, 2, q_(Q_NATIVE));
            get(b, RSI, (P){MEM, ON_STACK + x->saves, 0, 0}); imm64(b, RCX, EMPTY); in(b, 0, 1, 0, 0x3b, RAX, r_(RCX)); to_exit(x, C_E, s); put(b, (P){MEM, (int)(n->k >> 32), 0, 0}, RAX); return;
        case N_CALL: go_out(x); to_template(x, n->x); *PUSH(x->out.places, x->out.places_n, x->out.pcap) = (Resume){(u32)n->k, (u32)b->n}; go_in_(x); return;
    }
    j->failed = true;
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
            if (w[i].real) putd(b, w[i].to, holdd(b, w[i].from, X14)); else if (w[i].to.k == REG) get(b, w[i].to.r, w[i].from); else put(b, w[i].to, hold(b, w[i].from, RCX));
            w[i].done = some = true; left--;
        }
        if (!some) for (int i = 0; i < n; i++) if (!w[i].done) { /* A circle: one waits in a register that is nobody's. A second can't, as the first is done by then. */
            P wait = r_(w[i].real ? X15 : RAX); P was = w[i].from; if (w[i].real) getd(b, X15, was); else get(b, RAX, was);
            for (int o = 0; o < n; o++) if (!w[o].done && SAME_PLACE(w[o].from, was) && w[o].real == w[i].real) w[o].from = wait;
            break;
        }
    }
    free(w);
}
/* A call of fwlp_help in the middle of an instruction: what it may change is put aside. */
static void help_here(X *x, Slow s) {
    J *j = &x->j; Buf *b = &j->b; const Ins *i = &j->i[s.ins]; patch(b, s.from - 4, b->n); u32 whole_ = (x->m->used[0] & (1u << R8 | 1u << R9 | 1u << R10 | 1u << R11 | 1u << RDI)) | 1u << RSI, real = x->m->used[1];
#define ASIDE(r_, real_) ((P){MEM, ON_STACK + x->saves + ((real_) ? 16 + (r_) : (r_)), 0, 0})
    for (int r = 0; r < 16; r++) { if (whole_ >> r & 1) put(b, ASIDE(r, 0), r); if (real >> r & 1) putd(b, ASIDE(r, 1), r); }
    P A = place(j, i->a), B = place(j, i->b); if (A.k == REG) A = ASIDE(A.r, 1);
    if (uses[i->op] & 4 && B.k == REG) B = ASIDE(B.r, 1);
    getd(b, 0, A); if (uses[i->op] & 4) getd(b, 1, B);
    byte(b, 0xbf); word(b, (uint32_t)s.what); imm64(b, RAX, (uint64_t)(uintptr_t)fwlp_help); byte(b, 0xff); byte(b, 0xd0); if (s.what == D2I) in(b, 0xf2, 1, 1, 0x2c, RAX, r_(0)); else getd(b, X15, r_(0));
    for (int r = 0; r < 16; r++) { if (whole_ >> r & 1) get(b, r, ASIDE(r, 0)); if (real >> r & 1) getd(b, r, ASIDE(r, 1)); }
    byte(b, 0xe9); word(b, 0); patch(b, b->n - 4, s.back);
}
Made_code opt_emit(Made *m) {
    X x = {.m = m}; J *j = &x.j; Buf *b = &j->b; if (!fits()) { x.out.failed = true; return x.out; }
    j->slots = m->n; j->kind = calloc((size_t)m->n + 1, 1); j->value = calloc((size_t)m->n + 1, 4); j->reg = malloc((size_t)m->n + 1); j->spill = calloc((size_t)m->n + 1, 4); j->wide = calloc((size_t)m->n + 1, 8); j->i = malloc(((size_t)m->n + 8) * sizeof *j->i); j->at = calloc((size_t)m->bn + 2, sizeof *j->at);
    if (!j->kind || !j->value || !j->reg || !j->spill || !j->wide || !j->i || !j->at) abort();
    for (int i = 0; i < m->n; i++) {
        const Node *n = m->nodes + i; j->reg[i] = (int8_t)n->reg; j->kind[i] = n->t == DBLS; j->spill[i] = ON_STACK + n->spill; if (n->op != N_CONST) continue;
        if (n->t == DBLS) j->spill[i] = CONSTANT + i; else if (n->t == BOXV) { j->kind[i] = WIDE_SLOT; j->wide[i] = n->k; } else { j->kind[i] = 2; j->value[i] = (uint32_t)n->k; }
    }
    /* On entry, rsp is 8 bytes from what a call needs. */
    x.saves = m->spills; x.home = x.saves + 32; x.frame = (x.home + 1) * 8; if (x.frame % 16 == 0) x.frame += 8;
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
    /* Out of fuel: some more, so many times, in loops that call nothing. */
    for (int k = 0; k < x.fn_; k++) {
        patch(b, x.fuel[k].from, b->n); imm64(b, RAX, (u64)(uintptr_t)machine_rounds(m->q)); head(b, 0, 0, 0, 0x83, 5, 0, RAX); byte(b, 5 << 3 | RAX); byte(b, 1); to_exit(&x, C_S, x.fuel[k].exit);
        get(b, RSI, (P){IMM, 0, 256, 0}); byte(b, 0xe9); word(b, 0); patch(b, b->n - 4, x.fuel[k].back);
    }
    /* Where it leaves. */
    x.stub = calloc((size_t)m->en + 1, sizeof *x.stub); if (!x.stub) abort();
    for (int k = 0; k < j->nf; k++) if (j->fix[k].to < 0) x.stub[-1 - j->fix[k].to] = 1;
    for (int e = 0; e < m->en; e++) if (x.stub[e]) {
        const Exit *at = m->exits + e; x.stub[e] = b->n; for (u32 k = 0; k < at->n; k++) put(b, (P){MEM, m->kept[at->at + k].r, 0, 0}, boxed_in(&x, m->kept[at->at + k].node));
        if (at->counts) { imm64(b, RAX, (u64)(uintptr_t)m->o->unit); head(b, 0, 0, 0, 0x83, 5, 0, RAX); byte(b, 5 << 3 | RAX); byte(b, 1); head(b, 0, 0, 0, 0xc7, 0, 0, RAX); byte(b, 0x40 | RAX); byte(b, 4); word(b, at->pc); }
        go_out(&x); to_template(&x, at->pc);
    }
    j->at[m->bn] = b->n; { u32 after = opt_after(m, m->entry); piece_here(&x, m->entry, false, after, -1); }
    for (int k = 0; k < j->nf; k++) patch(b, j->fix[k].at, j->fix[k].to < 0 ? x.stub[-1 - j->fix[k].to] : j->at[j->fix[k].to]);
    while (b->n & 7) byte(b, 0xcc);
    for (int k = 0; k < b->pool_n; k++) { u64 v = m->nodes[b->pool[k].to].k; size_t at = b->n; patch(b, b->pool[k].at, at); word(b, (uint32_t)v); word(b, (uint32_t)(v >> 32)); }
    x.out.p = b->p; x.out.n = b->n; x.out.failed = j->failed;
    free(j->kind); free(j->value); free(j->reg); free(j->spill); free(j->wide); free(j->i); free(j->at); free(j->fix); free(j->slow); free(b->pool); free(x.stub); free(x.calls); free(x.fuel); return x.out;
}
