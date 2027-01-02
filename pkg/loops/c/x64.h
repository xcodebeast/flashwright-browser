/* Flashwright: x86-64 for loops.c. rbx is the frame; rax, rcx, rdx and xmm13 to xmm15 are for one instruction. */
enum { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15 };
enum { X13 = 13, X14, X15 };
static const int8_t gp_regs[] = {RSI, RDI, R8, R9, R10, R11, RBP, R12, R13, R14, R15, -1}, fp_regs[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, -1};
static bool fits(void) { return __builtin_cpu_supports("sse4.1"); }

static P r_(int r) { return (P){REG, r, 0, 0}; }
/* pre: 0x66, 0xf2, 0xf3 or 0; w: 64 bits; esc: 1 for 0f, 3 for 0f 3a. */
static void head(Buf *b, int pre, int w, int esc, int op, int reg, int index, int base) {
    if (pre) byte(b, (uint32_t)pre);
    int rex = w << 3 | (reg >> 3) << 2 | (index >> 3) << 1 | base >> 3; if (rex) byte(b, (uint32_t)(0x40 | rex));
    if (esc) byte(b, 0x0f);
    if (esc == 3) byte(b, 0x3a);
    byte(b, (uint32_t)op);
}
static void in(Buf *b, int pre, int w, int esc, int op, int reg, P m) {
    bool stack = m.k == MEM && m.r >= ON_STACK && m.r < CONSTANT, state = m.k == MEM && m.r >= STATE; head(b, pre, w, esc, op, reg, 0, m.k == REG ? m.r : state ? R14 : m.r >= ON_STACK ? 0 : RBX);
    if (m.k == REG) { byte(b, (uint32_t)(0xc0 | (reg & 7) << 3 | (m.r & 7))); return; }
    if (m.r >= CONSTANT && !state) { byte(b, (uint32_t)((reg & 7) << 3 | 5)); GROW(b->pool, b->pool_n, b->pool_cap); b->pool[b->pool_n++] = (Fix){b->n, m.r - CONSTANT}; word(b, 0); return; } /* [rip + what emission fills in] */
    int d = (state ? m.r - STATE : stack ? m.r - ON_STACK : m.r) * 8; bool small = d < 128;
    byte(b, (uint32_t)((small ? 0x40 : 0x80) | (reg & 7) << 3 | (state ? R14 & 7 : stack ? RSP : RBX))); if (stack) byte(b, 0x24); if (small) byte(b, (uint32_t)d); else word(b, (uint32_t)d);
}
/* The element at base + (index << shift). */
static void el(Buf *b, int pre, int w, int esc, int op, int reg, int base, int index, int shift) {
    head(b, pre, w, esc, op, reg, index, base); byte(b, (uint32_t)(0x44 | (reg & 7) << 3)); byte(b, (uint32_t)(shift << 6 | (index & 7) << 3 | (base & 7))); byte(b, 0);
}
static void imm64(Buf *b, int r, uint64_t v) { byte(b, (uint32_t)(0x48 | r >> 3)); byte(b, (uint32_t)(0xb8 | (r & 7))); word(b, (uint32_t)v); word(b, (uint32_t)(v >> 32)); }
static void get(Buf *b, int r, P m) { /* 64 bits */
    if (m.k == WIDE) { imm64(b, r, m.w); return; }
    if (m.k == IMM) { if (r >> 3) byte(b, 0x41); byte(b, (uint32_t)(0xb8 | (r & 7))); word(b, m.v); }
    else if (m.k == MEM || m.r != r) in(b, 0, 1, 0, 0x8b, r, m);
}
static void put(Buf *b, P m, int r) { if (m.k == MEM || m.r != r) in(b, 0, 1, 0, 0x89, r, m); }
static int hold(Buf *b, P m, int scratch) { if (m.k == REG) return m.r; get(b, scratch, m); return scratch; }
static void getd(Buf *b, int r, P m) { if (m.k == REG) { if (m.r != r) in(b, 0, 0, 1, 0x28, r, m); } else in(b, 0xf2, 0, 1, 0x10, r, m); }
static void putd(Buf *b, P m, int r) { if (m.k == REG) getd(b, m.r, r_(r)); else in(b, 0xf2, 0, 1, 0x11, r, m); }
static int holdd(Buf *b, P m, int scratch) { if (m.k == REG) return m.r; getd(b, scratch, m); return scratch; }
/* op: 0 add, 1 or, 4 and, 5 sub, 6 xor, 7 cmp */
static void alu(Buf *b, int op, int r, P m) {
    if (m.k == IMM) { bool small = (int32_t)m.v == (int8_t)m.v; in(b, 0, 0, 0, small ? 0x83 : 0x81, op, r_(r)); if (small) byte(b, m.v); else word(b, m.v); }
    else in(b, 0, 0, 0, op << 3 | 3, r, m);
}
static void jcc(J *j, int cc, int32_t to) { byte(&j->b, 0x0f); byte(&j->b, (uint32_t)(0x80 | cc)); fix(j, to); word(&j->b, 0); }
static void jmp(J *j, int32_t to) { byte(&j->b, 0xe9); fix(j, to); word(&j->b, 0); }
static size_t hop(Buf *b, int cc) { byte(b, (uint32_t)(0x70 | cc)); byte(b, 0); return b->n; } /* A short jump, for `land`. */
static void land(Buf *b, size_t from) { b->p[from - 1] = (uint8_t)(b->n - from); }
static void slow(J *j, int cc, int ins, int what) { /* Its end is where the caller goes on: `resume`. */
    byte(&j->b, 0x0f); byte(&j->b, (uint32_t)(0x80 | cc)); word(&j->b, 0); GROW(j->slow, j->ns, j->cs); j->slow[j->ns++] = (Slow){j->b.n, 0, ins, what};
}
static void resume(J *j, int from) { for (int k = from; k < j->ns; k++) j->slow[k].back = j->b.n; }
enum { C_O = 0, C_B = 2, C_AE = 3, C_E = 4, C_NE = 5, C_BE = 6, C_A = 7, C_S = 8, C_P = 10, C_NP = 11, C_L = 12, C_GE = 13, C_LE = 14, C_G = 15 };
static const int whole_cc[] = {C_L, C_LE, C_G, C_GE, C_E, C_NE};
#define NO(e) (-1 - (int32_t)(e))

static void compare_d(Buf *b, int rel, P A, P B) { if (rel == LT || rel == LE) { P t = A; A = B; B = t; } in(b, 0x66, 0, 1, 0x2e, holdd(b, A, X15), B); }

/* The sum or difference of whole numbers, whatever the flags say. */
static void sum(Buf *b, bool minus, P D, P A, P B) {
    int d = D.k == REG ? D.r : RAX;
    if (!minus && ((B.k == REG && B.r == d) || A.k == IMM)) { P t = A; A = B; B = t; }
    if (minus && B.k == REG && B.r == d && !(A.k == REG && A.r == d)) d = RAX;
    if (A.k == REG && A.r != d && (B.k == IMM || (B.k == REG && !minus))) { /* lea */
        if (B.k == REG) { el(b, 0, 0, 0, 0x8d, d, A.r, B.r, 0); put(b, D, d); return; }
        head(b, 0, 0, 0, 0x8d, d, 0, A.r); byte(b, (uint32_t)(0x84 | (d & 7) << 3)); byte(b, (uint32_t)(0x20 | (A.r & 7))); word(b, minus ? 0u - B.v : B.v);
    } else { get(b, d, A); alu(b, minus ? 5 : 0, d, B); }
    put(b, D, d);
}

/* A double as a boxed value, in rcx. A whole number that an int32 can say is one; there is one NaN. */
static void box_d(Buf *b, int a) {
    in(b, 0x66, 1, 1, 0x7e, a, r_(RCX)); in(b, 0xf2, 0, 1, 0x2c, RAX, r_(a)); in(b, 0, 0, 1, 0x57, X15, r_(X15)); in(b, 0xf2, 0, 1, 0x2a, X15, r_(RAX));
    in(b, 0x66, 1, 1, 0x7e, X15, r_(RDX)); in(b, 0, 1, 0, 0x3b, RCX, r_(RDX)); size_t other = hop(b, C_NE);
    imm64(b, RCX, INT_BITS); in(b, 0, 1, 0, 0x0b, RCX, r_(RAX)); byte(b, 0xeb); byte(b, 0); size_t done = b->n;
    land(b, other); in(b, 0x66, 0, 1, 0x2e, a, r_(a)); size_t number = hop(b, C_NP); imm64(b, RCX, NAN_BITS); land(b, number); land(b, done);
}

static void one(J *j, int k) {
    Buf *b = &j->b; const Ins *i = &j->i[k]; int u = uses[i->op];
    P D = u & 1 ? place(j, i->d) : r_(RAX), A = u & 2 ? place(j, i->a) : D, B = u & 4 ? place(j, i->b) : D;
    int d = D.k == REG ? D.r : u & 1 && j->kind[i->d] & 1 ? X15 : RAX;
    switch (i->op) {
        case MOV_I: if (D.k == MEM && A.k == REG) put(b, D, A.r); else { get(b, d, A); put(b, D, d); } break;
        case MOV_D: if (D.k == MEM && A.k == REG) putd(b, D, A.r); else { getd(b, d, A); putd(b, D, d); } break;
        case I2D: case U2D: {
            int a = hold(b, A, RAX); in(b, 0, 0, 1, 0x57, d, r_(d)); in(b, 0xf2, i->op == U2D, 1, 0x2a, d, r_(a)); putd(b, D, d); break;
        }
        case D2I: { int s = j->ns; in(b, 0xf2, 1, 1, 0x2c, RAX, A); byte(b, 0x48); byte(b, 0x83); byte(b, 0xf8); byte(b, 1); slow(j, C_O, k, D2I); resume(j, s); in(b, 0, 0, 0, 0x8b, d, r_(RAX)); put(b, D, d); break; }
        case D2I_X: in(b, 0xf2, 0, 1, 0x2c, RAX, A); in(b, 0, 0, 1, 0x57, X15, r_(X15)); in(b, 0xf2, 0, 1, 0x2a, X15, r_(RAX)); in(b, 0x66, 0, 1, 0x2e, X15, A); jcc(j, C_NE, NO(i->x)); jcc(j, C_P, NO(i->x)); put(b, D, RAX); break;
        case BOX_I: imm64(b, RAX, INT_BITS); in(b, 0, 1, 0, 0x0b, RAX, r_(hold(b, A, RCX))); put(b, D, RAX); break;
        case BOX_B: imm64(b, RAX, FALSE_BITS); in(b, 0, 1, 0, 0x0b, RAX, r_(hold(b, A, RCX))); put(b, D, RAX); break;
        case BOX_D: box_d(b, holdd(b, A, X14)); put(b, D, RCX); break;
        case UNBOX_I: case UNBOX_D: {
            get(b, RCX, A); put(b, r_(RAX), RCX); byte(b, 0x48); byte(b, 0xc1); byte(b, 0xe8); byte(b, 48); /* shr rax, 48 */
            byte(b, 0x3d); word(b, 0xfff9);
            if (i->op == UNBOX_I) { jcc(j, C_NE, NO(i->x)); in(b, 0, 0, 0, 0x8b, d, r_(RCX)); put(b, D, d); break; }
            jcc(j, C_A, NO(i->x)); size_t whole_ = hop(b, C_E); in(b, 0x66, 1, 1, 0x6e, d, r_(RCX)); byte(b, 0xeb); byte(b, 0); size_t done = b->n;
            land(b, whole_); in(b, 0, 0, 1, 0x57, d, r_(d)); in(b, 0xf2, 0, 1, 0x2a, d, r_(RCX)); land(b, done); putd(b, D, d); break;
        }
        case ADD_I: case SUB_I: if (i->sure) { sum(b, i->op == SUB_I, D, A, B); break; } get(b, RAX, A); alu(b, i->op == ADD_I ? 0 : 5, RAX, B); jcc(j, C_O, NO(i->x)); put(b, D, RAX); break;
        case NEG_I: get(b, RAX, A); byte(b, 0xa9); word(b, 0x7fffffff); jcc(j, C_E, NO(i->x)); in(b, 0, 0, 0, 0xf7, 3, r_(RAX)); put(b, D, RAX); break;
        case MUL_I: case IMUL_I: {
            if (A.k == IMM) { P t = A; A = B; B = t; }
            if (i->sure && B.k == IMM && A.k != IMM) { in(b, 0, 0, 0, 0x69, d, A); word(b, B.v); put(b, D, d); break; }
            if (B.k == IMM) { if (A.k == IMM) { get(b, RCX, A); A = r_(RCX); } in(b, 0, 0, 0, 0x69, RAX, A); word(b, B.v); } else { get(b, RAX, A); in(b, 0, 0, 1, 0xaf, RAX, B); }
            if (i->op == MUL_I && !i->sure) {
                jcc(j, C_O, NO(i->x));
                if (B.k != IMM || (int32_t)B.v <= 0) { /* -0 */
                    in(b, 0, 0, 0, 0x85, RAX, r_(RAX)); size_t some = hop(b, C_NE); get(b, RCX, A); alu(b, 1, RCX, B); jcc(j, C_S, NO(i->x)); land(b, some);
                }
            }
            put(b, D, RAX); break;
        }
        case MOD_I: {
            get(b, RCX, B);
            if (B.k != IMM || B.v + 1 <= 1) { /* lea eax, [rcx + 1] */ byte(b, 0x8d); byte(b, 0x41); byte(b, 1); alu(b, 7, RAX, (P){IMM, 0, 1, 0}); jcc(j, C_BE, NO(i->x)); }
            get(b, RAX, A); byte(b, 0x99); in(b, 0, 0, 0, 0xf7, 7, r_(RCX)); in(b, 0, 0, 0, 0x85, RDX, r_(RDX)); size_t some = hop(b, C_NE);
            get(b, RAX, A); in(b, 0, 0, 0, 0x85, RAX, r_(RAX)); jcc(j, C_S, NO(i->x)); land(b, some); put(b, D, RDX); break;
        }
        case NONNEG: { int a = hold(b, A, RAX); in(b, 0, 0, 0, 0x85, a, r_(a)); jcc(j, C_S, NO(i->x)); break; }
        case AND_I: case OR_I: case XOR_I: {
            if (B.k == REG && B.r == d) { P t = A; A = B; B = t; }
            get(b, d, A); alu(b, i->op == AND_I ? 4 : i->op == OR_I ? 1 : 6, d, B); put(b, D, d); break;
        }
        case SHL_I: case SAR_I: case SHR_I: {
            int op = i->op == SHL_I ? 4 : i->op == SAR_I ? 7 : 5;
            if (B.k == IMM) { get(b, d, A); in(b, 0, 0, 0, 0xc1, op, r_(d)); byte(b, B.v & 31); if (!(B.v & 31)) in(b, 0, 0, 0, 0x8b, d, r_(d)); put(b, D, d); }
            else { get(b, RCX, B); get(b, RAX, A); in(b, 0, 0, 0, 0xd3, op, r_(RAX)); in(b, 0, 0, 0, 0x8b, RAX, r_(RAX)); put(b, D, RAX); }
            break;
        }
        case NOT_I: get(b, d, A); in(b, 0, 0, 0, 0xf7, 2, r_(d)); put(b, D, d); break;
        case ADD_D: case SUB_D: case MUL_D: case DIV_D: {
            static const uint8_t op[] = {0x58, 0x5c, 0x59, 0x5e};
            if (B.k == REG && B.r == d && (i->op == ADD_D || i->op == MUL_D)) { P t = A; A = B; B = t; }
            if (B.k == REG && B.r == d) d = X15;
            getd(b, d, A); in(b, 0xf2, 0, 1, op[i->op - ADD_D], d, B); putd(b, D, d); break;
        }
        case MIN_D: case MAX_D: { /* NaN and equal ones, which may be zeros, are for `fwlp_help`. */
            int s = j->ns; getd(b, X15, A); in(b, 0x66, 0, 1, 0x2e, X15, B); slow(j, C_E, k, i->op); in(b, 0xf2, 0, 1, i->op == MIN_D ? 0x5d : 0x5f, X15, B); resume(j, s); putd(b, D, X15); break;
        }
        case MOD_D: case ROUND_D: { int s = j->ns; in(b, 0, 0, 0, 0x3b, RAX, r_(RAX)); slow(j, C_E, k, i->op); resume(j, s); putd(b, D, X15); break; }
        case NEG_D: case ABS_D: getd(b, X15, A); imm64(b, RAX, 1ull << 63); in(b, 0x66, 1, 1, 0x6e, X14, r_(RAX)); if (i->op == NEG_D) in(b, 0, 0, 1, 0x57, X15, r_(X14)); else { in(b, 0, 0, 1, 0x55, X14, r_(X15)); getd(b, X15, r_(X14)); } putd(b, D, X15); break;
        case SQRT_D: getd(b, d, A); in(b, 0xf2, 0, 1, 0x51, d, r_(d)); putd(b, D, d); break;
        case FLOOR_D: case CEIL_D: case TRUNC_D: getd(b, d, A); in(b, 0x66, 0, 3, 0x0b, d, r_(d)); byte(b, i->op == FLOOR_D ? 9 : i->op == CEIL_D ? 10 : 11); putd(b, D, d); break;
        case JMP: if ((int)i->x != k + 1) jmp(j, (int32_t)i->x); break;
        case J_I: { int rel = i->kind & 7, cc = whole_cc[rel]; if (B.k == MEM && A.k == MEM) { get(b, RAX, A); A = r_(RAX); } alu(b, 7, hold(b, A, RAX), B); jcc(j, i->kind & 8 ? cc ^ 1 : cc, (int32_t)i->x); break; }
        case SET_I: { int cc = whole_cc[i->kind & 7]; alu(b, 7, hold(b, A, RAX), B); byte(b, 0x0f); byte(b, (uint32_t)(0x90 | cc)); byte(b, 0xc0); in(b, 0, 0, 1, 0xb6, d, r_(RAX)); put(b, D, d); break; }
        case J_D: {
            int rel = i->kind & 7; bool no = i->kind & 8; compare_d(b, rel, A, B); int32_t to = (int32_t)i->x;
            if (rel == LT || rel == GT) jcc(j, no ? C_BE : C_A, to); else if (rel == LE || rel == GE) jcc(j, no ? C_B : C_AE, to);
            else if (rel == TRUTHY) jcc(j, no ? C_E : C_NE, to);
            else if ((rel == EQ) != no) { size_t skip = hop(b, C_P); jcc(j, C_E, to); land(b, skip); } else { jcc(j, C_P, to); jcc(j, C_NE, to); }
            break;
        }
        case SET_D: {
            int rel = i->kind & 7; compare_d(b, rel, A, B);
            int cc = rel == LT || rel == GT ? C_A : rel == LE || rel == GE ? C_AE : rel == EQ ? C_E : C_NE; byte(b, 0x0f); byte(b, (uint32_t)(0x90 | cc)); byte(b, 0xc0);
            if (rel == EQ || rel == NE) { byte(b, 0x0f); byte(b, rel == EQ ? 0x9b : 0x9a); byte(b, 0xc1); byte(b, rel == EQ ? 0x20 : 0x08); byte(b, 0xc8); } /* set(n)p cl; and / or al, cl */
            in(b, 0, 0, 1, 0xb6, d, r_(RAX)); put(b, D, d); break;
        }
        case LOAD: case STORE: {
            static const uint8_t shifts[] = {0, 0, 0, 1, 1, 2, 2, 3, 3, 1, 2, 3, 3}; int kind = i->kind & 15, sh = shifts[kind];
            int x = hold(b, B, RCX), base; if (!i->sure) { alu(b, 7, x, place(j, i->a + 1)); jcc(j, C_AE, NO(i->x)); } base = hold(b, A, RDX);
            if (i->op == LOAD) {
                if (kind == FLOAT32) { in(b, 0, 0, 1, 0x57, d, r_(d)); el(b, 0xf3, 0, 1, 0x5a, d, base, x, sh); putd(b, D, d); break; }
                if (kind == FLOAT64) { el(b, 0xf2, 0, 1, 0x10, d, base, x, sh); putd(b, D, d); break; }
                static const uint8_t op[] = {0xbe, 0xb6, 0xb6, 0xbf, 0xb7, 0x8b, 0x8b, 0, 0, 0, 0, 0, 0x8b};
                el(b, 0, kind == BOXED, kind < INT32, op[kind], d, base, x, sh); put(b, D, d); break;
            }
            if (i->kind == CLAMPED_D) {
                in(b, 0xf2, 0, 1, 0x2d, RAX, D); alu(b, 7, RAX, (P){IMM, 0, 255, 0}); size_t fits_ = hop(b, C_BE); /* Most do. */
                getd(b, X14, D); in(b, 0, 0, 1, 0x57, X15, r_(X15)); in(b, 0xf2, 0, 1, 0x5f, X14, r_(X15)); imm64(b, RAX, 0x406fe00000000000ull); in(b, 0x66, 1, 1, 0x6e, X15, r_(RAX));
                in(b, 0xf2, 0, 1, 0x5d, X14, r_(X15)); in(b, 0xf2, 0, 1, 0x2d, RAX, r_(X14)); land(b, fits_); el(b, 0, 0, 0, 0x88, RAX, base, x, 0); break;
            }
            if (kind == FLOAT32) { in(b, 0, 0, 1, 0x57, X15, r_(X15)); in(b, 0xf2, 0, 1, 0x5a, X15, D); el(b, 0xf3, 0, 1, 0x11, X15, base, x, sh); break; }
            if (kind == FLOAT64) { el(b, 0xf2, 0, 1, 0x11, holdd(b, D, X15), base, x, sh); break; }
            if (kind == BOXED) { imm64(b, RAX, HOLE_BITS); el(b, 0, 1, 0, 0x39, RAX, base, x, sh); jcc(j, C_E, NO(i->x)); el(b, 0, 1, 0, 0x89, hold(b, D, RAX), base, x, sh); break; }
            get(b, RAX, D);
            if (kind == CLAMPED) { alu(b, 7, RAX, (P){IMM, 0, 255, 0}); size_t fine = hop(b, C_BE); in(b, 0, 0, 0, 0xc1, 7, r_(RAX)); byte(b, 31); in(b, 0, 0, 0, 0xf7, 2, r_(RAX)); land(b, fine); }
            el(b, sh == 1 ? 0x66 : 0, 0, 0, sh ? 0x89 : 0x88, RAX, base, x, sh); break;
        }
        case TURN: in(b, 0, 0, 0, 0x83, 5, (P){MEM, j->slots, 0, 0}); byte(b, 1); jcc(j, C_NE, (int32_t)i->x); jmp(j, NO(i->a)); break;
        case EXIT: jmp(j, NO(i->x)); break;
        default: j->failed = true;
    }
}
static void homes(J *j, bool back, bool all) { /* Registers to the frame, or back; not all: those a call may change. */
    for (int s = 0; s < j->slots; s++) if (j->reg[s] >= 0) {
        P m = {MEM, s, 0, 0}; int r = j->reg[s];
        if (j->kind[s] & 1) { if (back) getd(&j->b, r, m); else putd(&j->b, m, r); } else if (all || (r != RBP && r < R12)) { if (back) get(&j->b, r, m); else put(&j->b, m, r); }
    }
}
static void patch(Buf *b, size_t at, size_t to) { uint32_t d = (uint32_t)(to - at - 4); for (int k = 0; k < 4; k++) b->p[at + (size_t)k] = (uint8_t)(d >> (8 * k)); }
static void emit(J *j) {
    Buf *b = &j->b;
    static const uint8_t begin[] = {0x53, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 8, 0x48, 0x89, 0xfb}; /* push rbx, rbp, r12 to r15; sub rsp, 8; mov rbx, rdi */
    for (size_t k = 0; k < sizeof begin; k++) byte(b, begin[k]);
    homes(j, true, true);
    for (int k = 0; k < j->n; k++) { j->at[k] = b->n; one(j, k); }
    for (int k = 0; k < j->ns; k++) {
        Slow s = j->slow[k]; const Ins *i = &j->i[s.ins]; patch(b, s.from - 4, b->n);
        homes(j, false, false); getd(b, 0, (P){MEM, i->a, 0, 0}); if (uses[i->op] & 4) getd(b, 1, (P){MEM, i->b, 0, 0});
        byte(b, 0xbf); word(b, (uint32_t)s.what); imm64(b, RAX, (uint64_t)(uintptr_t)fwlp_help); byte(b, 0xff); byte(b, 0xd0);
        if (s.what == D2I) in(b, 0xf2, 1, 1, 0x2c, RAX, r_(0)); else getd(b, X15, r_(0));
        homes(j, true, false); byte(b, 0xe9); word(b, 0); patch(b, b->n - 4, s.back);
    }
    int exits = 0; for (int k = 0; k < j->nf; k++) if (j->fix[k].to < 0 && -j->fix[k].to > exits) exits = -j->fix[k].to;
    size_t *stub = calloc((size_t)exits + 1, sizeof *stub), *leave = calloc((size_t)exits + 1, sizeof *leave); if (!stub || !leave) abort();
    for (int k = 0; k < j->nf; k++) if (j->fix[k].to < 0) stub[-1 - j->fix[k].to] = 1;
    for (int e = 0; e < exits; e++) if (stub[e]) { stub[e] = b->n; byte(b, 0xb8); word(b, (uint32_t)e); byte(b, 0xe9); leave[e] = b->n; word(b, 0); }
    size_t out = b->n; for (int e = 0; e < exits; e++) if (stub[e]) patch(b, leave[e], out);
    homes(j, false, true);
    static const uint8_t end[] = {0x48, 0x83, 0xc4, 8, 0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c, 0x5d, 0x5b, 0xc3}; for (size_t k = 0; k < sizeof end; k++) byte(b, end[k]);
    for (int k = 0; k < j->nf; k++) patch(b, j->fix[k].at, j->fix[k].to < 0 ? stub[-1 - j->fix[k].to] : j->at[j->fix[k].to]);
    free(stub); free(leave);
}
