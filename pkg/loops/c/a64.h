/* Flashwright: Arm64 for loops.c. x20 is the frame; x8, x9, x16, x17 and v28 to v31 are for one instruction. */
enum { S0 = 8, S1 = 9, S2 = 16, S3 = 17, F0 = 28, F1, F2, F3, FRAME = 20 };
static const int8_t gp_regs[] = {0, 1, 2, 3, 4, 5, 6, 7, 10, 11, 12, 13, 14, 15, -1}, fp_regs[] = {0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, -1};
static bool fits(void) { return true; }
enum { C_EQ, C_NE, C_HS, C_LO, C_MI, C_PL, C_VS, C_VC, C_HI, C_LS, C_GE, C_LT, C_GT, C_LE };
static const int whole_cc[] = {C_LT, C_LE, C_GT, C_GE, C_EQ, C_NE}, real_cc[] = {C_MI, C_LS, C_GT, C_GE, C_EQ, C_NE};
#define NO(e) (-1 - (int32_t)(e))

static void op3(Buf *b, uint32_t op, int d, int n, int m) { word(b, op | (uint32_t)m << 16 | (uint32_t)n << 5 | (uint32_t)d); }
static void op2(Buf *b, uint32_t op, int d, int n) { word(b, op | (uint32_t)n << 5 | (uint32_t)d); }
static void imm64(Buf *b, int r, uint64_t v) { bool any = false; for (uint32_t k = 0; k < 4; k++) { uint32_t x = (uint32_t)(v >> (16 * k)) & 65535; if (x || (k == 3 && !any)) { word(b, (any ? 0xf2800000u : 0xd2800000u) | k << 21 | x << 5 | (uint32_t)r); any = true; } } }
/* Loads or stores 64 bits. */
static void word_at(Buf *b, uint32_t op, int r, P m) {
    if (m.r >= CONSTANT && m.r < STATE) { GROW(b->pool, b->pool_n, b->pool_cap); b->pool[b->pool_n++] = (Fix){b->n, m.r - CONSTANT}; word(b, 0x5c000000u | (uint32_t)r); return; } /* A double behind the code. */
    int base = m.r >= STATE ? 22 : m.r >= ON_STACK ? 31 : FRAME, n = m.r >= STATE ? m.r - STATE : m.r >= ON_STACK ? m.r - ON_STACK : m.r;
    word(b, op | (uint32_t)n << 10 | (uint32_t)base << 5 | (uint32_t)r);
}
static P r_(int r) { return (P){REG, r, 0, 0}; }
static void get(Buf *b, int r, P m) { if (m.k == IMM || m.k == WIDE) imm64(b, r, m.k == WIDE ? m.w : m.v); else if (m.k == MEM) word_at(b, 0xf9400000u, r, m); else if (m.r != r) op3(b, 0xaa0003e0, r, 0, m.r); }
static void put(Buf *b, P m, int r) { if (m.k == MEM) word_at(b, 0xf9000000u, r, m); else if (m.r != r) op3(b, 0xaa0003e0, m.r, 0, r); }
static int hold(Buf *b, P m, int scratch) { if (m.k == REG) return m.r; get(b, scratch, m); return scratch; }
static void getd(Buf *b, int r, P m) { if (m.k != REG) word_at(b, 0xfd400000u, r, m); else if (m.r != r) op2(b, 0x1e604000, r, m.r); }
static void putd(Buf *b, P m, int r) { if (m.k == MEM) word_at(b, 0xfd000000u, r, m); else if (m.r != r) op2(b, 0x1e604000, m.r, r); }
static int holdd(Buf *b, P m, int scratch) { if (m.k == REG) return m.r; getd(b, scratch, m); return scratch; }
static void jcc(J *j, int cc, int32_t to) { fix(j, to); word(&j->b, 0x54000000u | (uint32_t)cc); }
static void jmp(J *j, int32_t to) { fix(j, to); word(&j->b, 0x14000000u); }
static void patch(Buf *b, size_t at, size_t to) { /* 19 bits, or 26 for `b`. */
    uint32_t x; memcpy(&x, b->p + at, 4); int32_t d = (int32_t)((int64_t)to - (int64_t)at) / 4;
    x |= x >> 26 == 5 ? (uint32_t)d & 0x3ffffff : ((uint32_t)d & 0x7ffff) << 5; memcpy(b->p + at, &x, 4);
}
static void slow(J *j, int cc, int ins, int what) { size_t at = j->b.n; word(&j->b, cc < 0 ? 0x14000000u : 0x54000000u | (uint32_t)cc); GROW(j->slow, j->ns, j->cs); j->slow[j->ns++] = (Slow){at, j->b.n, ins, what}; }

/* A double as a boxed value, in `to`, which is S0 or S1. A whole number that an int32 can say is one; there is one NaN. */
static void box_d(Buf *b, int a, int to) {
    op2(b, 0x9e660000, S1, a); op2(b, 0x1e780000, S0, a); op2(b, 0x1e620000, F1, S0); op2(b, 0x9e660000, S2, F1); imm64(b, S3, NAN_BITS);
    op3(b, 0x1e602000, 0, a, a); op3(b, 0x9a800000 | C_VC << 12, S3, S1, S3); op3(b, 0xeb00001f, 0, S1, S2); imm64(b, S1, INT_BITS); op3(b, 0xaa000000, S0, S0, S1); op3(b, 0x9a800000 | C_EQ << 12, to, S0, S3);
}
static void one(J *j, int k) {
    Buf *b = &j->b; const Ins *i = &j->i[k]; int u = uses[i->op];
    P none = {REG, S0, 0, 0}, D = u & 1 ? place(j, i->d) : none, A = u & 2 ? place(j, i->a) : none, B = u & 4 ? place(j, i->b) : none;
    int d = D.k == REG ? D.r : u & 1 && j->kind[i->d] & 1 ? F0 : S0;
    switch (i->op) {
        case MOV_I: if (D.k == MEM && A.k == REG) put(b, D, A.r); else { get(b, d, A); put(b, D, d); } break;
        case MOV_D: if (D.k == MEM && A.k == REG) putd(b, D, A.r); else { getd(b, d, A); putd(b, D, d); } break;
        case I2D: case U2D: op2(b, i->op == I2D ? 0x1e620000 : 0x1e630000, d, hold(b, A, S0)); putd(b, D, d); break;
        case D2I: /* What doesn't fit 64 bits becomes the first or last number that does. */
            op2(b, 0x9e780000, S0, holdd(b, A, F0)); op2(b, 0xf100041f, 0, S0); word(b, 0xba400800u | 1u << 16 | C_VC << 12 | S0 << 5 | 1); slow(j, C_VS, k, D2I);
            op3(b, 0x2a0003e0, d, 0, S0); put(b, D, d); break;
        case D2I_X: { int a = holdd(b, A, F0); op2(b, 0x1e780000, S0, a); op2(b, 0x1e620000, F1, S0); op3(b, 0x1e602000, 0, F1, a); jcc(j, C_NE, NO(i->x)); put(b, D, S0); break; }
        case BOX_I: case BOX_B: imm64(b, S1, i->op == BOX_I ? INT_BITS : FALSE_BITS); op3(b, 0xaa000000, S0, S1, hold(b, A, S0)); put(b, D, S0); break;
        case BOX_D: box_d(b, holdd(b, A, F0), S0); put(b, D, S0); break;
        case UNBOX_I: case UNBOX_D: {
            int a = hold(b, A, S1); op2(b, 0xd370fc00, S0, a); imm64(b, S2, 0xfff9); op3(b, 0x6b00001f, 0, S0, S2);
            if (i->op == UNBOX_I) { jcc(j, C_NE, NO(i->x)); op3(b, 0x2a0003e0, d, 0, a); put(b, D, d); break; }
            jcc(j, C_HI, NO(i->x)); op2(b, 0x1e620000, F1, a); op2(b, 0x9e670000, F2, a); op3(b, 0x1e600c00 | C_EQ << 12, d, F1, F2); putd(b, D, d); break;
        }
        case ADD_I: case SUB_I: { int x = hold(b, A, S0), y = hold(b, B, S1); if (i->sure) { op3(b, i->op == ADD_I ? 0x0b000000 : 0x4b000000, d, x, y); put(b, D, d); break; }
            op3(b, i->op == ADD_I ? 0x2b000000 : 0x6b000000, S0, x, y); jcc(j, C_VS, NO(i->x)); put(b, D, S0); break; }
        case NEG_I: { int a = hold(b, A, S0); op3(b, 0x2b000000, S1, a, a); jcc(j, C_EQ, NO(i->x)); op3(b, 0x4b0003e0, d, 0, a); put(b, D, d); break; }
        case IMUL_I: op3(b, 0x1b007c00, d, hold(b, A, S0), hold(b, B, S1)); put(b, D, d); break;
        case MUL_I: { /* Zero from a negative number is -0. */
            int x = hold(b, A, S0), y = hold(b, B, S1); if (i->sure) { op3(b, 0x1b007c00, d, x, y); put(b, D, d); break; }
            op3(b, 0x9b207c00, S2, x, y); op3(b, 0xeb20c01f, 0, S2, S2); jcc(j, C_NE, NO(i->x));
            op3(b, 0x2a000000, S3, x, y); word(b, 0x35000000u | 3 << 5 | S2); op2(b, 0x7100001f, 0, S3); jcc(j, C_MI, NO(i->x)); op3(b, 0x2a0003e0, d, 0, S2); put(b, D, d); break;
        }
        case MOD_I: {
            int x = hold(b, A, S0), y = hold(b, B, S1); word(b, 0x11000400u | (uint32_t)y << 5 | S2); op2(b, 0x7100041f, 0, S2); jcc(j, C_LS, NO(i->x)); /* 0 and -1 */
            op3(b, 0x1ac00c00, S2, x, y); word(b, 0x1b008000u | (uint32_t)y << 16 | (uint32_t)x << 10 | S2 << 5 | S3); word(b, 0x35000000u | 3 << 5 | S3); op2(b, 0x7100001f, 0, x); jcc(j, C_MI, NO(i->x)); put(b, D, S3); break;
        }
        case NONNEG: op2(b, 0x7100001f, 0, hold(b, A, S0)); jcc(j, C_MI, NO(i->x)); break;
        case AND_I: case OR_I: case XOR_I: case SHL_I: case SAR_I: case SHR_I: {
            static const uint32_t op[] = {0x0a000000, 0x2a000000, 0x4a000000, 0x1ac02000, 0x1ac02800, 0x1ac02400}; op3(b, op[i->op - AND_I], d, hold(b, A, S0), hold(b, B, S1)); put(b, D, d); break;
        }
        case NOT_I: op3(b, 0x2a2003e0, d, 0, hold(b, A, S0)); put(b, D, d); break;
        case ADD_D: case SUB_D: case MUL_D: case DIV_D: case MIN_D: case MAX_D: {
            static const uint32_t op[] = {0x1e602800, 0x1e603800, 0x1e600800, 0x1e601800, 0x1e605800, 0x1e604800}; op3(b, op[i->op - ADD_D], d, holdd(b, A, F0), holdd(b, B, F1)); putd(b, D, d); break;
        }
        case MOD_D: case ROUND_D: slow(j, -1, k, i->op); putd(b, D, F0); break;
        case NEG_D: case ABS_D: case SQRT_D: case FLOOR_D: case CEIL_D: case TRUNC_D: {
            static const uint32_t op[] = {0x1e614000, 0x1e60c000, 0x1e61c000, 0x1e654000, 0x1e64c000, 0x1e65c000}; op2(b, op[i->op - NEG_D], d, holdd(b, A, F0)); putd(b, D, d); break;
        }
        case JMP: if ((int)i->x != k + 1) jmp(j, (int32_t)i->x); break;
        case J_I: op3(b, 0x6b00001f, 0, hold(b, A, S0), hold(b, B, S1)); jcc(j, whole_cc[i->kind & 7] ^ (i->kind >> 3 & 1), (int32_t)i->x); break;
        case SET_I: op3(b, 0x6b00001f, 0, hold(b, A, S0), hold(b, B, S1)); word(b, 0x1a9f07e0u | (uint32_t)(whole_cc[i->kind & 7] ^ 1) << 12 | (uint32_t)d); put(b, D, d); break;
        case J_D: {
            op3(b, 0x1e602000, 0, holdd(b, A, F0), holdd(b, B, F1)); bool no = i->kind & 8; int32_t to = (int32_t)i->x;
            if ((i->kind & 7) == TRUTHY) { jcc(j, no ? C_EQ : C_MI, to); jcc(j, no ? C_VS : C_GT, to); } else jcc(j, real_cc[i->kind & 7] ^ no, to);
            break;
        }
        case SET_D: {
            op3(b, 0x1e602000, 0, holdd(b, A, F0), holdd(b, B, F1)); int rel = i->kind & 7;
            if (rel == TRUTHY) { word(b, 0x1a9f07e0u | (C_MI ^ 1) << 12 | S0); word(b, 0x1a9f07e0u | (C_GT ^ 1) << 12 | S1); op3(b, 0x2a000000, d, S0, S1); } else word(b, 0x1a9f07e0u | (uint32_t)(real_cc[rel] ^ 1) << 12 | (uint32_t)d);
            put(b, D, d); break;
        }
        case LOAD: case STORE: {
            static const uint32_t loads[] = {0x38e06800, 0x38606800, 0x38606800, 0x78e07800, 0x78607800, 0xb8607800, 0xb8607800, 0, 0, 0, 0xbc607800, 0xfc607800, 0xf8607800},
                stores[] = {0x38206800, 0x38206800, 0x38206800, 0x78207800, 0x78207800, 0xb8207800, 0xb8207800, 0, 0, 0, 0xbc207800, 0xfc207800, 0xf8207800};
            int kind = i->kind & 15, x = hold(b, B, S1); if (!i->sure) { op3(b, 0x6b00001f, 0, x, hold(b, place(j, i->a + 1), S2)); jcc(j, C_HS, NO(i->x)); } int base = hold(b, A, S2);
            if (i->op == LOAD) { op3(b, loads[kind], d, base, x); if (kind == FLOAT32) op2(b, 0x1e22c000, d, d); if (kind == FLOAT32 || kind == FLOAT64) putd(b, D, d); else put(b, D, d); break; }
            int v;
            if (kind == FLOAT64) v = holdd(b, D, F0); else if (kind == FLOAT32) { op2(b, 0x1e624000, F0, holdd(b, D, F0)); v = F0; }
            else if (kind == CLAMPED) {
                if (i->kind == CLAMPED_D) op2(b, 0x1e610000, S0, holdd(b, D, F0)); else { int a = hold(b, D, S0); op3(b, 0x0aa07c00, S0, a, a); } /* max(a, 0) */
                imm64(b, S3, 255); op3(b, 0x6b00001f, 0, S0, S3); op3(b, 0x1a800000 | C_LS << 12, S0, S0, S3); v = S0;
            } else if (kind == BOXED) { op3(b, loads[kind], S0, base, x); imm64(b, S3, HOLE_BITS); op3(b, 0xeb00001f, 0, S0, S3); jcc(j, C_EQ, NO(i->x)); v = hold(b, D, S0); }
            else v = hold(b, D, S0);
            op3(b, stores[kind], v, base, x); break;
        }
        case TURN: { P turns = {MEM, j->slots, 0, 0}; get(b, S0, turns); op2(b, 0x71000400, S0, S0); put(b, turns, S0); jcc(j, C_NE, (int32_t)i->x); jmp(j, NO(i->a)); break; }
        case EXIT: jmp(j, NO(i->x)); break;
        default: j->failed = true;
    }
}
static void homes(J *j, bool back) {
    for (int s = 0; s < j->slots; s++) if (j->reg[s] >= 0) { P m = {MEM, s, 0, 0}; int r = j->reg[s]; if (j->kind[s] & 1) { if (back) getd(&j->b, r, m); else putd(&j->b, m, r); } else if (back) get(&j->b, r, m); else put(&j->b, m, r); }
}
static void emit(J *j) {
    Buf *b = &j->b; word(b, 0xa9be7bfd); word(b, 0xf9000bf4); word(b, 0xaa0003f4); /* Saves x29, x30 and x20; x20 = x0 */
    homes(j, true);
    for (int k = 0; k < j->n; k++) { j->at[k] = b->n; one(j, k); }
    for (int k = 0; k < j->ns; k++) {
        Slow s = j->slow[k]; const Ins *i = &j->i[s.ins]; patch(b, s.from, b->n);
        homes(j, false); getd(b, 0, (P){MEM, i->a, 0, 0}); if (uses[i->op] & 4) getd(b, 1, (P){MEM, i->b, 0, 0});
        imm64(b, 0, (uint64_t)s.what); imm64(b, S0, (uint64_t)(uintptr_t)fwlp_help); op2(b, 0xd63f0000, 0, S0);
        if (s.what == D2I) op2(b, 0x9e780000, S0, 0); else getd(b, F0, (P){REG, 0, 0, 0});
        homes(j, true); word(b, 0x14000000); patch(b, b->n - 4, s.back);
    }
    int exits = 0; for (int k = 0; k < j->nf; k++) if (j->fix[k].to < 0 && -j->fix[k].to > exits) exits = -j->fix[k].to;
    size_t *stub = calloc((size_t)exits + 1, sizeof *stub); if (!stub) abort();
    for (int k = 0; k < j->nf; k++) if (j->fix[k].to < 0) stub[-1 - j->fix[k].to] = 1;
    size_t out = b->n; homes(j, false); op3(b, 0x2a0003e0, 0, 0, S0); word(b, 0xf9400bf4); word(b, 0xa8c27bfd); word(b, 0xd65f03c0);
    for (int e = 0; e < exits; e++) if (stub[e]) { stub[e] = b->n; imm64(b, S0, (uint64_t)e); word(b, 0x14000000); patch(b, b->n - 4, out); }
    for (int k = 0; k < j->nf; k++) patch(b, j->fix[k].at, j->fix[k].to < 0 ? stub[-1 - j->fix[k].to] : j->at[j->fix[k].to]);
    free(stub); if (b->n >= 1 << 20) j->failed = true; /* What conditional jumps reach. */
}
