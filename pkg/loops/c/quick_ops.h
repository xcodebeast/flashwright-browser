/* Flashwright: the instructions of quick.c, once for their short form and once for the long one, and both once more for what machine code leaves to it. A, B and C are its operands, SIZE its words. */
#define STEP do { ip += SIZE; NEXT; } while (0)
#if SIZE == 1
#define RIGHT(c) ((c) < 128 ? S[c] : INTV((c) - 128))
#define REG_OF(c) ((c) < 128 ? (c) : NIL)
#else
#define RIGHT(c) ((c) < 128 ? S[c] : (c) < RHS_CONST ? INTV((c) - 128) : (c) < 0x80000000u ? K[(c) & ~RHS_CONST] : S[(c) & 0x7FFFFFFF])
#define REG_OF(c) ((c) < 128 ? (c) : (c) >= 0x80000000u ? (c) & 0x7FFFFFFF : NIL)
#endif
#define BINARY(name, k) L(name): { u32 c = C; u64 x = S[B], y = RIGHT(c); v = arith(k, x, y); if (UNLIKELY(v == EMPTY) && (v = other(q, H, k, x, y)) == EMPTY) END; S[A] = v; STEP; }
#define BRANCH(name, test) L(name): { v = S[A]; if (test) { u32 b = B; if (b <= (u32)(ip - code)) { if (fuel <= 1) END; if (MARKED(ip)) goto loop; BACK(b); } GO(b); } STEP; }
L(MOV): S[A] = S[B]; STEP;
L(LOAD): S[A] = K[B | C << 8]; STEP;
BINARY(ADD, 0) BINARY(SUB, 1) BINARY(MUL, 2) BINARY(DIV, 3) BINARY(MOD, 4) BINARY(SHL, 6) BINARY(SAR, 7) BINARY(SHR, 8) BINARY(AND, 9) BINARY(OR, 10) BINARY(XOR, 11)
BINARY(EQ, 12) BINARY(NE, 13) BINARY(SEQ, 14) BINARY(SNE, 15) BINARY(LT, 16) BINARY(LE, 17) BINARY(GT, 18) BINARY(GE, 19)
L(JFCMP): {
    u32 c = C, k = ins >> 24; u64 x = S[A], y;
    if (c == NIL) { int is = k >= 14 ? x == NULLV : NULLISH(x) || (IS_OBJ(x) && CLASS(H[(u32)x]) == C_HOST_ALL); if ((u32)is == (k & 1)) GO(B); STEP; }
    y = RIGHT(c);
#define CASE(k_) case k_: v = arith(k_, x, y); break;
    switch (k) { CASE(12) CASE(13) CASE(14) CASE(15) CASE(16) CASE(17) CASE(18) CASE(19) default: END; }
#undef CASE
    if (UNLIKELY(v == EMPTY) && (v = other(q, H, k, x, y)) == EMPTY) END;
    if (v == FALSEV) GO(B);
    STEP;
}
L(UN): {
    u64 x = S[B]; v = EMPTY;
    switch (C) {
        case 0: if (IS_INT(x) && (u32)x & 0x7FFFFFFF) v = INTV(-(int32_t)x); else if (IS_NUM(x)) v = numv(-num(x)); break;
        case 1: if (IS_NUM(x)) v = x; break;
        case 2: v = BOOLV(!holds(H, x)); break;
        case 3: { u32 i; if (IS_NUM(x) && bits_of(x, &i)) v = INTV(~i); break; }
        case 4: v = type_of(q, x); break;
        case 5: v = UNDEFINED; break;
    }
    if (v == EMPTY) END;
    S[A] = v; STEP;
}
BRANCH(JMP, 1) BRANCH(JF, !holds(H, v)) BRANCH(JT, holds(H, v)) BRANCH(JNULL, NULLISH(v)) BRANCH(JDEF, v != UNDEFINED) BRANCH(JEMPTY, v == EMPTY)
L(GET): {
    const Site *s = sites + C; u64 o = S[B];
    if (LIKELY((place = read_place(H, s, o, epoch, q[Q_LENGTH])) != 0)) S[A] = H[place];
    else if ((s->slot < ACCESS_SLOT || !IS_OBJ(o) || s->inherited != (u32)H[(u32)o]) && (v = read_named(q, s, o)) != EMPTY) S[A] = v;
    else if ((v = typed_length(q, s, o)) != EMPTY) S[A] = v;
    else { if (!IS_OBJ(o) || !(fn = accessor(q, s, o, 1))) END; on = o; to = A; v = EMPTY; place = SIZE; goto access; }
    STEP;
}
L(PUT): {
    const Site *s = sites + C; u64 o = S[B];
    if (!IS_OBJ(o)) END;
    if (LIKELY(s->shapes[0] == (u32)H[(u32)o] && s->inline_offset && !(s->watched & 16))) place = (u32)o + s->inline_offset;
    else if (!(place = write_more(H, s, o, epoch, (const Shape *)q[Q_SHAPES])) && !(place = write_new(q, s, o)) && !(place = write_named(q, s, o))) { if (!(fn = accessor(q, s, o, 2)) || S[A] == EMPTY) END; on = o; to = 0; v = S[A]; place = SIZE; goto access; }
    H[place] = S[A]; STEP;
}
L(INDEX): {
    u64 i = S[C], o = S[B]; u32 list; v = EMPTY;
    if (LIKELY(IS_INT(i) && IS_OBJ(o))) {
        if (LIKELY(CLASS(H[(u32)o]) == C_ARRAY)) { list = (u32)H[(u32)o + 1]; if ((u32)i < (u32)H[list]) v = H[list + 1 + (u32)i]; }
        else if (CLASS(H[(u32)o]) == C_TYPED && (int32_t)i >= 0) v = typed_get(q, H, (u32)o, (u32)i);
    }
    if (UNLIKELY(v == EMPTY) && (v = index_more(q, o, i)) == EMPTY) END;
    S[A] = v; STEP;
}
L(SETINDEX): {
    u64 i = S[C], o = S[B]; u32 list;
    if (LIKELY(IS_INT(i) && IS_OBJ(o) && CLASS(H[(u32)o]) == C_ARRAY && (list = (u32)H[(u32)o + 1], (u32)i < (u32)H[list]) && H[list + 1 + (u32)i] != EMPTY && !(H[(u32)o] & HF_FROZEN))) H[list + 1 + (u32)i] = S[A];
    else if (!set_index_more(q, o, i, S[A])) END;
    STEP;
}
L(MAKE): if ((v = makes(q, S, f, ins & 127, A, B, C)) == EMPTY) END; S[A] = v == NOTHING ? EMPTY : v; STEP;
L(NEXT_OF): if ((v = makes(q, S, f, ins & 127, A, B, C)) != EMPTY) { S[A] = v == NOTHING ? EMPTY : v; STEP; } if (C || fuel <= 1) END; args = B; to = A; place = SIZE; goto resume;
L(PAUSE): if (f->flags != (FRAME_RESUMED | FRAME_STEP)) END; v = S[A]; args = B; argc = C; to = A; place = SIZE; goto pause;
L(INSTANCEOF): { /* With a class's own test, whose frame says that its value becomes true or false. */
    u32 c = C; if (c >= 128) END; v = S[B]; on = S[c]; u64 r = relation(q, O_INSTANCEOF, v, on, &fn); if (r == EMPTY) END; if (r != NOTHING) { S[A] = r; STEP; } to = A; place = SIZE; goto test;
}
L(ENUM): /* As MAKE, and out of the loop after the last key. */
    v = S[C]; if (!IS_OBJ(v) && !(v >> 48) && IS_OBJ(S[C + 1]) && (u32)H[(u32)S[C + 1]] == (u32)v && (u32)(v >> 32) >= ((const Shape *)q[Q_SHAPES])[(u32)v].count) GO(B);
    goto L(MAKE);
L(SCOPED): { u32 e = (u32)S[1]; for (u32 i = B; i; i--) e = (u32)H[e + 2]; v = H[env_slot(H, e, C)]; if (UNLIKELY(v == EMPTY)) END; S[A] = v; STEP; }
L(SET_SCOPED): { u32 b = B, e = (u32)S[1]; for (u32 i = b >> 1; i; i--) e = (u32)H[e + 2]; place = env_slot(H, e, C); if (!(b & 1) && H[place] == EMPTY) END; H[place] = S[A]; STEP; }
L(TOP): if (!(place = top_place(H, S, q, B, C, 1)) || (v = H[place]) == EMPTY) END; S[A] = v; STEP;
L(SET_TOP): if (!(place = top_place(H, S, q, B, C, 0)) || H[place] == EMPTY) END; H[place] = S[A]; STEP;
L(ARG): { u32 b = B; S[A] = b < f->argc ? stack[f->args + b] : UNDEFINED; STEP; }
L(CALL): args = B; argc = C; to = A; fn = S[args]; on = S[args + 1]; param = 0; place = SIZE; goto call;
L(BARE_CALL): args = B; argc = C; to = A; fn = S[args]; on = UNDEFINED; param = 0; place = SIZE; goto call;
L(INVOKE): { const Site *s = sites + C; on = S[B]; if ((place = read_place(H, s, on, epoch, q[Q_LENGTH]))) fn = H[place]; else if ((fn = read_named(q, s, on)) == EMPTY) END; args = s->scratch; param = s->parameter; argc = param != 0; to = A; place = SIZE; goto call; }
L(CALL_LIST): args = B; to = A; fn = S[args]; on = S[args + 1]; v = S[C]; place = SIZE; if (NULLISH(v)) END; goto listed;
L(EXIT): v = S[A]; if (q[Q_HANDLERS] > f->handler + C) { args = B; argc = C; to = 0; goto leap; } S[1] = v; GO(B);
L(NEW): args = B; fn = on = S[args]; argc = C; to = A; place = SIZE; goto construct;
L(RET): v = S[A]; if (UNLIKELY(f->handler != q[Q_HANDLERS])) goto leave; RETURN;
L(RESUME): { const u64 *r = S + A; v = r[0]; if (r[1] == UNDEFINED) { S[0] = v; STEP; } if (r[1] == TRUEV) goto leave; if (r[1] != NULLV) END; args = (u32)r[2]; argc = (u32)r[3]; to = A + 1; goto leap; }
L(LOOP_LT): {
    u32 c = C; u64 r; v = S[A];
    if (fuel <= 1 || !IS_INT(v) || (int32_t)v == INT32_MAX || REG_OF(c) == A) END;
    if (MARKED(ip)) goto loop;
    r = RIGHT(c); if (!IS_INT(r)) END;
    int32_t n = (int32_t)v + 1; S[A] = INTV(n); if (LIKELY(n < (int32_t)r)) BACK(B); fuel--; STEP;
}
L(STEP_LOCAL): { int32_t n; v = S[A]; if (!IS_INT(v) || __builtin_add_overflow((int32_t)v, C == 0 ? 1 : -1, &n)) END; S[A] = INTV(n); STEP; }
L(UPDATE): { int32_t n; v = S[B]; if (!IS_INT(v) || __builtin_add_overflow((int32_t)v, C == 0 ? 1 : -1, &n)) END; S[A] = INTV(n); STEP; }
L(AS_NUM): v = S[B]; if (!IS_NUM(v)) END; S[A] = v; STEP;
L(TO_KEY): v = S[B]; if (!is_key(H, v)) END; S[A] = v; STEP;
L(LEAVE): S[A] = H[(u32)S[A] + 2]; STEP;
L(CLEAR): { u64 *r = S + A; v = C == 0 ? UNDEFINED : EMPTY; for (u32 i = B; i; i--) *r++ = v; STEP; }
L(COERCIBLE): if (NULLISH(S[A])) END; STEP;
L(CHECK): if (S[A] == EMPTY) END; STEP;
#undef STEP
#undef RIGHT
#undef REG_OF
#undef BINARY
#undef BRANCH
