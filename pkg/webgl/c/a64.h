/* Flashwright: Arm64 for jit.c. Value r is in v(2r) and v(2r+1), up to v25; the others are for one instruction. x19 is the frame, x20 the constants, x21 the thread. */
enum { T0 = 13, T1 = 14, T2 = 15 };
INL Place in(int r) { return (Place){false, false, r}; }
static void wide(Bytes *b, uint32_t x, uint64_t v) { for (uint32_t k = 0; k < 4; k++) if (!k || v >> (16 * k) & 65535) word(b, (k ? 0xf2800000u : 0xd2800000u) | k << 21 | (uint32_t)(v >> (16 * k) & 65535) << 5 | x); }
static void pair(Bytes *b, uint32_t op, int r, Place p) {
    uint32_t base = p.shared ? 20 : 19, off = (uint32_t)p.at * 2;
    if (off >= 63) { wide(b, 9, (uint64_t)off * 16); word(b, 0x8b000000u | 9 << 16 | base << 5 | 9); base = 9; off = 0; }
    word(b, op | off << 15 | (uint32_t)(2 * r + 1) << 10 | base << 5 | (uint32_t)(2 * r));
}
/* Both halves of an instruction with up to two sources. */
static void both(Bytes *b, uint32_t op, int d, int n, int m) { for (uint32_t h = 0; h < 2; h++) word(b, op | (m < 0 ? 0 : (2 * (uint32_t)m + h) << 16) | (2 * (uint32_t)n + h) << 5 | (2 * (uint32_t)d + h)); }
static void copy(Bytes *b, int d, int n) { if (d != n) both(b, 0x4ea01c00, d, n, n); }
static void load(Bytes *b, int r, Place p) { if (p.mem) pair(b, 0xad400000, r, p); else copy(b, r, p.at); }
static void store(Bytes *b, Place p, int r) { if (p.mem) pair(b, 0xad000000, r, p); else copy(b, p.at, r); }
static int held(Bytes *b, Place p, int scratch) { if (!p.mem) return p.at; load(b, scratch, p); return scratch; }
static void same(Bytes *b, uint32_t op, int d) { word(b, op | (uint32_t)(2 * d)); word(b, op | (uint32_t)(2 * d + 1)); }
static void near_jump(Bytes *b, size_t at, size_t to) { /* 19 bits, or 26 for `b`. */
    uint32_t x; memcpy(&x, b->p + at, 4); int32_t d = (int32_t)((int64_t)to - (int64_t)at) / 4;
    x |= x >> 26 == 5 ? (uint32_t)d & 0x3ffffff : ((uint32_t)d & 0x7ffff) << 5; memcpy(b->p + at, &x, 4);
}

static bool emit(J *j, Bytes *b, const uint8_t *input) {
    static const uint32_t two[] = {[L_ADD] = 0x4e20d400, [L_SUB] = 0x4ea0d400, [L_MUL] = 0x6e20dc00, [L_DIV] = 0x6e20fc00, [L_AND] = 0x4e201c00, [L_OR] = 0x4ea01c00, [L_XOR] = 0x6e201c00,
        [L_IADD] = 0x4ea08400, [L_ISUB] = 0x6ea08400, [L_IMUL] = 0x4ea09c00, [L_IMIN] = 0x4ea06c00, [L_IMAX] = 0x4ea06400, [L_UMIN] = 0x6ea06c00, [L_UMAX] = 0x6ea06400,
        [L_SHL] = 0x6ea04400, [L_IEQ] = 0x6ea08c00, [L_IGT] = 0x4ea03400, [L_EQ] = 0x4e20e400, [L_SHUF] = 0x4e000000};
    static const uint32_t one[] = {[L_SQRT] = 0x6ea1f800, [L_FLOOR] = 0x4e219800, [L_CEIL] = 0x4ea18800, [L_TRUNC] = 0x4ea19800, [L_NEAR] = 0x4e218800, [L_TOF] = 0x4e21d800, [L_IABS] = 0x4ea0b800, [L_NOT] = 0x6e205800};
    size_t *at = zeroed((size_t)j->nl + 1, sizeof *at); struct { size_t at; int to; } *jumps_ = NULL; int nj = 0, cj = 0, next = 0, holds[REGS]; memset(holds, -1, sizeof holds);
    static const uint32_t begin[] = {0xa9b77bfd, 0xa90153f3, 0xa9025bf5, 0x6d0327e8, 0x6d042fea, 0x6d0537ec, 0x6d063fee, 0xaa0003f3, 0xaa0103f4, 0xaa0203f5, 0x52a00016 | (MOST_TURNS >> 16) << 5};
    for (size_t k = 0; k < sizeof begin / 4; k++) word(b, begin[k]); /* Saves x29, x30, x19 to x22, d8 to d15; x19 = x0; x20 = x1; x21 = x2; w22 = MOST_TURNS */
    if (!j->pre) for (uint32_t r = 2; r < j->s->nregs; r++) {
        int v = j->val[r]; if (v < 0 || j->kind[v] != TEMP || j->end[v] < 0 || j->start[v] >= 0) continue;
        Place to = place(j, v); int t = to.mem ? T0 : to.at; load(b, t, entry_of(j, r, input));
        if (j->truth[r] && !input[r]) { both(b, 0x4ea0d800, t, t, -1); both(b, 0x6e205800, t, t, -1); } /* 0 or 1 becomes a mask. */
        store(b, to, t);
    }
    for (int k = 0; k < j->nl; k++) {
        L *l = &j->l[k]; at[k] = b->n;
        Place D = l->d >= 0 ? place(j, l->d) : in(T0), A = l->a >= 0 ? place(j, l->a) : in(T0), B = l->b >= 0 ? place(j, l->b) : in(T0), C = l->c >= 0 ? place(j, l->c) : in(T0);
        int d = D.mem ? T0 : D.at;
        if (l->op == L_MOV) {
            if (D.mem && !A.mem) store(b, D, A.at); else { load(b, d, A); store(b, D, d); }
        } else if (l->op <= L_SHUF) {
            int x = held(b, A, T1), y = held(b, B, T2);
            switch (l->op) {
                case L_MIN: both(b, 0x6ea0e400, T0, y, x); both(b, 0x6e601c00, T0, x, y); copy(b, d, T0); break;
                case L_MAX: both(b, 0x6ea0e400, T0, x, y); both(b, 0x6e601c00, T0, x, y); copy(b, d, T0); break;
                case L_ANDN: both(b, 0x4e601c00, d, y, x); break;
                case L_SHR: both(b, 0x6ea0b800, T2, y, -1); both(b, 0x6ea04400, d, x, T2); break;
                case L_SAR: both(b, 0x6ea0b800, T2, y, -1); both(b, 0x4ea04400, d, x, T2); break;
                case L_LT: both(b, 0x6ea0e400, d, y, x); break;
                case L_LE: both(b, 0x6e20e400, d, y, x); break;
                case L_NE: both(b, 0x4e20e400, d, x, y); both(b, 0x6e205800, d, d, -1); break;
                default: both(b, two[l->op], d, x, y);
            }
            store(b, D, d);
        } else if (l->op < L_FMA) {
            int x = held(b, A, T1);
            if (l->op == L_TOI) { /* What doesn't fit becomes 0x80000000. */
                both(b, 0x4ea1b800, T2, x, -1); same(b, 0x4f0265e0, T0); both(b, 0x6ea0e400, T0, T0, x); same(b, 0x4f046400, T1); both(b, 0x6e601c00, T0, T2, T1); copy(b, d, T0);
            } else both(b, one[l->op], d, x, -1);
            store(b, D, d);
        } else if (l->op == L_FMA) {
            int x = held(b, A, T1), y = held(b, B, T2);
            if (!C.mem && C.at == d) both(b, 0x4e20cc00, d, x, y);
            else { load(b, T0, C); both(b, 0x4e20cc00, T0, x, y); copy(b, d, T0); }
            store(b, D, d);
        } else if (l->op == L_SEL) {
            int mask = held(b, A, T0), x = held(b, B, T1), y = held(b, C, T2);
            if (d == y) both(b, 0x6ea01c00, d, x, mask); else if (d == x) both(b, 0x6ee01c00, d, y, mask); else { copy(b, d, mask); both(b, 0x6e601c00, d, x, y); }
            store(b, D, d);
        } else switch (l->op) {
            case L_ARG: store(b, (Place){true, false, (int)l->imm}, held(b, A, T0)); break;
            case L_RES: load(b, d, (Place){true, false, (int)l->imm}); store(b, D, d); break;
            case L_STORE: store(b, (Place){true, false, (int)l->imm}, held(b, A, T0)); break;
            case L_CALL: case L_SCATTER: {
                int live = alive(j, k, &next, holds);
                for (int r = 0; r < REGS; r++) if (live >> r & 1) store(b, (Place){true, false, j->save + r}, r);
                if (l->op == L_SCATTER) { wide(b, 10, (uint64_t)l->imm * 32); word(b, 0x8b130000u | 10 << 5 | 10); word(b, 0xf9000000u | (uint32_t)(offsetof(Thread, scatter) / 8) << 10 | 21 << 5 | 10); }
                word(b, 0xaa1303e0); wide(b, 1, (uint64_t)(uintptr_t)l->with); word(b, 0xaa1503e2);
                wide(b, 9, (uint64_t)(uintptr_t)(l->op == L_CALL ? l->fn : (const void *)scatter_call)); word(b, 0xd63f0120);
                for (int r = 0; r < REGS; r++) if (live >> r & 1) load(b, r, (Place){true, false, j->save + r});
                break;
            }
            case L_GATHER: {
                int x = held(b, B, T2); wide(b, 11, (uint64_t)A.at * 32); word(b, 0x8b000000u | 11 << 16 | (A.shared ? 20u : 19u) << 5 | 11);
                for (uint32_t i = 0; i < 8; i++) {
                    uint32_t h = i >> 2, e = i & 3;
                    word(b, 0x0e003c00u | (e << 3 | 4) << 16 | (2 * (uint32_t)x + h) << 5 | 10); word(b, 0x8b2a4800u | 11 << 5 | 12); /* x12 = x11 + w10 * 4 */
                    word(b, 0x0d408000u | (e >> 1) << 30 | (e & 1) << 12 | 12 << 5 | (2 * (uint32_t)T0 + h));
                }
                store(b, D, T0); break;
            }
            case L_JNONE: case L_LOOP: case L_STOP: {
                uint32_t x = (uint32_t)held(b, A, T0), t = 2 * T1;
                word(b, (l->op == L_STOP ? 0x4e201c00u : 0x4ea01c00u) | (2 * x + 1) << 16 | (2 * x) << 5 | t);
                word(b, (l->op == L_STOP ? 0x6eb1a800u : 0x6eb0a800u) | t << 5 | t); word(b, 0x1e260000u | t << 5 | 10);
                if (l->op == L_LOOP) { /* cbz over; subs w22; b.ne top; b stuck; over: */
                    word(b, 0x34000000u | 4 << 5 | 10); word(b, 0x710006d6); word(b, 0x54000001); near_jump(b, b->n - 4, at[l->imm]);
                    GROW(jumps_, nj, cj); jumps_[nj].at = b->n; jumps_[nj++].to = -2; word(b, 0x14000000); break;
                }
                GROW(jumps_, nj, cj); jumps_[nj].at = b->n; jumps_[nj++].to = l->op == L_STOP ? -1 : (int)l->imm; word(b, (l->op == L_STOP ? 0x35000000u : 0x34000000u) | 10);
                break;
            }
            default: free(at); free(jumps_); return false;
        }
    }
    at[j->nl] = b->n;
    static const uint32_t end[] = {0x52800000, 0x14000004, 0x52800020, 0x14000002, 0x52800040, 0x6d463fee, 0x6d4537ec, 0x6d442fea, 0x6d4327e8, 0xa9425bf5, 0xa94153f3, 0xa8c97bfd, 0xd65f03c0};
    size_t tail = b->n; for (size_t k = 0; k < sizeof end / 4; k++) word(b, end[k]); /* w0 = RAN, GONE or STUCK; restores and returns */
    for (int i = 0; i < nj; i++) near_jump(b, jumps_[i].at, jumps_[i].to == -1 ? tail + 8 : jumps_[i].to == -2 ? tail + 16 : at[jumps_[i].to]);
    free(at); free(jumps_); return b->n < 1 << 20; /* What conditional jumps reach. */
}
