/* Flashwright: x86-64 with AVX2 for jit.c. ymm0 to ymm12 hold values, the others are for one instruction. rbx is the frame, r14 the constants, r15 the thread. */
enum { T0 = 13, T1 = 14, T2 = 15 };
INL Place in(int r) { return (Place){false, false, r}; }
static void vex(Bytes *b, int pp, int map, int op, int reg, int with, Place p) {
    int high = p.mem ? p.shared : p.at >> 3;
    if (map == 1 && !high) { byte(b, 0xc5); byte(b, (uint32_t)((reg < 8) << 7 | (~with & 15) << 3 | 4 | pp)); }
    else { byte(b, 0xc4); byte(b, (uint32_t)((reg < 8) << 7 | 1 << 6 | !high << 5 | map)); byte(b, (uint32_t)((~with & 15) << 3 | 4 | pp)); }
    byte(b, (uint32_t)op);
    if (!p.mem) { byte(b, (uint32_t)(0xc0 | (reg & 7) << 3 | (p.at & 7))); return; }
    int base = p.shared ? 6 : 3, disp = p.at * 32;
    if (disp >= -128 && disp < 128) { byte(b, (uint32_t)(0x40 | (reg & 7) << 3 | base)); byte(b, (uint32_t)disp); } else { byte(b, (uint32_t)(0x80 | (reg & 7) << 3 | base)); word(b, (uint32_t)disp); }
}
static void load(Bytes *b, int r, Place p) { if (p.mem || p.at != r) vex(b, 0, 1, 0x28, r, 0, p); }
static void store(Bytes *b, Place p, int r) { if (p.mem) vex(b, 0, 1, 0x29, r, 0, p); else load(b, p.at, in(r)); }
static int held(Bytes *b, Place p, int scratch) { if (!p.mem) return p.at; load(b, scratch, p); return scratch; }
static void call(Bytes *b, const void *fn, const void *with, int with_slot) {
    byte(b, 0x48); byte(b, 0x89); byte(b, 0xdf); /* mov rdi, rbx */
    if (with_slot) { byte(b, 0x48); byte(b, 0x8d); byte(b, 0x83); word(b, (uint32_t)with_slot * 32); byte(b, 0x49); byte(b, 0x89); byte(b, 0x47); byte(b, (uint32_t)offsetof(Thread, scatter)); } /* t->scatter = the slot */
    uint64_t w = (uint64_t)(uintptr_t)with, f = (uint64_t)(uintptr_t)fn;
    byte(b, 0x48); byte(b, 0xbe); word(b, (uint32_t)w); word(b, (uint32_t)(w >> 32));
    byte(b, 0x4c); byte(b, 0x89); byte(b, 0xfa); /* mov rdx, r15 */
    byte(b, 0x48); byte(b, 0xb8); word(b, (uint32_t)f); word(b, (uint32_t)(f >> 32)); byte(b, 0xff); byte(b, 0xd0);
}
static void patch(Bytes *b, size_t at, size_t to) { uint32_t d = (uint32_t)(to - at - 4); for (int k = 0; k < 4; k++) b->p[at + (size_t)k] = (uint8_t)(d >> (8 * k)); }

static bool emit(J *j, Bytes *b, const uint8_t *input) {
    static const struct { uint8_t pp, map, op; bool swap; } two[] = {
        [L_ADD] = {0, 1, 0x58, 1}, [L_SUB] = {0, 1, 0x5c, 0}, [L_MUL] = {0, 1, 0x59, 1}, [L_DIV] = {0, 1, 0x5e, 0}, [L_MIN] = {0, 1, 0x5d, 0}, [L_MAX] = {0, 1, 0x5f, 0},
        [L_AND] = {0, 1, 0x54, 1}, [L_ANDN] = {0, 1, 0x55, 0}, [L_OR] = {0, 1, 0x56, 1}, [L_XOR] = {0, 1, 0x57, 1}, [L_IADD] = {1, 1, 0xfe, 1}, [L_ISUB] = {1, 1, 0xfa, 0},
        [L_IMUL] = {1, 2, 0x40, 1}, [L_IMIN] = {1, 2, 0x39, 1}, [L_IMAX] = {1, 2, 0x3d, 1}, [L_UMIN] = {1, 2, 0x3b, 1}, [L_UMAX] = {1, 2, 0x3f, 1},
        [L_SHL] = {1, 2, 0x47, 0}, [L_SAR] = {1, 2, 0x46, 0}, [L_SHR] = {1, 2, 0x45, 0}, [L_IEQ] = {1, 1, 0x76, 1}, [L_IGT] = {1, 1, 0x66, 0},
        [L_LT] = {0, 1, 0xc2, 0}, [L_LE] = {0, 1, 0xc2, 0}, [L_EQ] = {0, 1, 0xc2, 1}, [L_NE] = {0, 1, 0xc2, 1}, [L_SHUF] = {1, 2, 0x0c, 0}};
    size_t *at = zeroed((size_t)j->nl + 1, sizeof *at); struct { size_t at; int to; } *jumps_ = NULL; int nj = 0, cj = 0, next = 0, holds[REGS];
    memset(holds, -1, sizeof holds);
    static const uint8_t begin[] = {0x53, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x08, 0x48, 0x89, 0xfb, 0x49, 0x89, 0xf6, 0x49, 0x89, 0xd7, 0xbd, 0, 0, (uint8_t)(MOST_TURNS >> 16), (uint8_t)(MOST_TURNS >> 24)};
    for (size_t k = 0; k < sizeof begin; k++) byte(b, begin[k]); /* push rbx, rbp, r14, r15; sub rsp, 8; mov rbx, rdi; mov r14, rsi; mov r15, rdx; mov ebp, MOST_TURNS */
    if (!j->pre) for (uint32_t r = 2; r < j->s->nregs; r++) {
        int v = j->val[r]; if (v < 0 || j->kind[v] != TEMP || j->end[v] < 0 || j->start[v] >= 0) continue;
        Place to = place(j, v); int t = to.mem ? T0 : to.at; load(b, t, entry_of(j, r, input));
        if (j->truth[r] && !input[r]) { vex(b, 0, 1, 0x57, T1, T1, in(T1)); vex(b, 0, 1, 0xc2, t, t, in(T1)); byte(b, 4); } /* 0 or 1 becomes a mask. */
        store(b, to, t);
    }
    for (int k = 0; k < j->nl; k++) {
        L *l = &j->l[k]; at[k] = b->n;
        Place D = l->d >= 0 ? place(j, l->d) : in(T0), A = l->a >= 0 ? place(j, l->a) : in(T0), B = l->b >= 0 ? place(j, l->b) : in(T0), C = l->c >= 0 ? place(j, l->c) : in(T0);
        int d = D.mem ? T0 : D.at;
        if (l->op == L_MOV) {
            if (D.mem && !A.mem) store(b, D, A.at); else { load(b, d, A); store(b, D, d); }
        } else if (l->op <= L_SHUF) {
            if (two[l->op].swap && A.mem && !B.mem) { Place x = A; A = B; B = x; }
            vex(b, two[l->op].pp, two[l->op].map, two[l->op].op, d, held(b, A, T1), B);
            if (l->op >= L_LT && l->op <= L_NE) byte(b, l->op == L_LT ? 1 : l->op == L_LE ? 2 : l->op == L_EQ ? 0 : 4);
            store(b, D, d);
        } else if (l->op < L_FMA) {
            switch (l->op) {
                case L_SQRT: vex(b, 0, 1, 0x51, d, 0, A); break;
                case L_TOI: vex(b, 2, 1, 0x5b, d, 0, A); break;
                case L_TOF: vex(b, 0, 1, 0x5b, d, 0, A); break;
                case L_IABS: vex(b, 1, 2, 0x1e, d, 0, A); break;
                case L_NOT: vex(b, 1, 1, 0x76, T1, T1, in(T1)); vex(b, 0, 1, 0x57, d, T1, A); break;
                default: vex(b, 1, 3, 0x08, d, 0, A); byte(b, l->op == L_FLOOR ? 9 : l->op == L_CEIL ? 10 : l->op == L_TRUNC ? 11 : 8);
            }
            store(b, D, d);
        } else if (l->op == L_FMA) { /* a * b + c */
            if (!C.mem && C.at == d) { if (A.mem) { Place x = A; A = B; B = x; } vex(b, 1, 2, 0xb8, d, held(b, A, T1), B); }
            else {
                if (!B.mem && B.at == d) { Place x = A; A = B; B = x; } /* d can be a, but not b. */
                if (B.mem && A.mem) { load(b, T1, B); B = in(T1); }
                if (!B.mem && B.at == d) { load(b, T1, B); B = in(T1); }
                load(b, d, A);
                if (!B.mem) vex(b, 1, 2, 0xa8, d, B.at, C); /* d = b * d + c */
                else { int c = held(b, C, T1); vex(b, 1, 2, 0x98, d, c, B); } /* d = d * b + c */
            }
            store(b, D, d);
        } else if (l->op == L_SEL) {
            int mask = held(b, A, T1), other = held(b, C, T2); vex(b, 1, 3, 0x4a, d, other, B); byte(b, (uint32_t)mask << 4); store(b, D, d);
        } else switch (l->op) {
            case L_ARG: store(b, (Place){true, false, (int)l->imm}, held(b, A, T0)); break;
            case L_RES: load(b, d, (Place){true, false, (int)l->imm}); store(b, D, d); break;
            case L_STORE: store(b, (Place){true, false, (int)l->imm}, held(b, A, T0)); break;
            case L_CALL: case L_SCATTER: {
                int live = alive(j, k, &next, holds);
                for (int r = 0; r < REGS; r++) if (live >> r & 1) store(b, (Place){true, false, j->save + r}, r);
                if (l->op == L_CALL) call(b, l->fn, l->with, 0); else call(b, (const void *)scatter_call, l->with, (int)l->imm);
                for (int r = 0; r < REGS; r++) if (live >> r & 1) load(b, r, (Place){true, false, j->save + r});
                break;
            }
            case L_GATHER: { /* vgatherdps T0, [base + index * 4 + slot], T1 */
                int x = held(b, B, T2); vex(b, 1, 1, 0x76, T1, T1, in(T1));
                byte(b, 0xc4); byte(b, (uint32_t)(0 << 7 | (x < 8) << 6 | !A.shared << 5 | 2)); byte(b, (uint32_t)((~T1 & 15) << 3 | 4 | 1)); byte(b, 0x92);
                byte(b, 0x84 | (T0 & 7) << 3); byte(b, (uint32_t)(2 << 6 | (x & 7) << 3 | (A.shared ? 6 : 3))); word(b, (uint32_t)A.at * 32);
                store(b, D, T0); break;
            }
            case L_JNONE: case L_LOOP: case L_STOP: {
                vex(b, 0, 1, 0x50, 0, 0, in(held(b, A, T0))); /* vmovmskps eax */
                if (l->op == L_STOP) { byte(b, 0x3d); word(b, 255); } else { byte(b, 0x85); byte(b, 0xc0); }
                if (l->op == L_LOOP) { /* jz over; dec ebp; jnz top; jmp stuck; over: */
                    byte(b, 0x74); byte(b, 13); byte(b, 0xff); byte(b, 0xcd); byte(b, 0x0f); byte(b, 0x85); size_t from = b->n; word(b, 0); patch(b, from, at[l->imm]);
                    byte(b, 0xe9); GROW(jumps_, nj, cj); jumps_[nj].at = b->n; jumps_[nj++].to = -2; word(b, 0);
                    break;
                }
                byte(b, 0x0f); byte(b, 0x84); GROW(jumps_, nj, cj); jumps_[nj].at = b->n; jumps_[nj++].to = l->op == L_STOP ? -1 : (int)l->imm; word(b, 0);
                break;
            }
            default: free(at); free(jumps_); return false;
        }
    }
    at[j->nl] = b->n;
    static const uint8_t end[] = {0x31, 0xc0, 0xeb, 12, 0xb8, 1, 0, 0, 0, 0xeb, 5, 0xb8, 2, 0, 0, 0, 0x48, 0x83, 0xc4, 0x08, 0x41, 0x5f, 0x41, 0x5e, 0x5d, 0x5b, 0xc3};
    size_t tail = b->n; for (size_t k = 0; k < sizeof end; k++) byte(b, end[k]); /* eax = RAN, GONE or STUCK; add rsp, 8; pop r15, r14, rbp, rbx; ret */
    for (int i = 0; i < nj; i++) patch(b, jumps_[i].at, jumps_[i].to == -1 ? tail + 4 : jumps_[i].to == -2 ? tail + 11 : at[jumps_[i].to]);
    free(at); free(jumps_); return true;
}
