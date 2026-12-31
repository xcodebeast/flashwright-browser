/* Flashwright: what a loop needn't do twice, or at all. Within a run of instructions that nothing jumps into, it follows which slots hold the same
 * number, or one a constant away, and between which limits it lies. Every slot still has the value it had before at every exit. */
enum { MOST = 1 << 30 }; /* Elements of an array. */
typedef struct { int run, id; int64_t off; } Held; /* A number `off` from the one called `id`. */
typedef struct { int64_t lo, hi; } Span;
typedef struct { int index, count; int64_t off, count_off; } Checked; /* The index was below that count, and not negative. */
typedef struct { J *j; Held *held; Span *span; int n, cap, run; Checked checked[32]; int nc; } Tidy;
#define FULL ((Span){INT32_MIN, INT32_MAX})
static bool inside(int64_t lo, int64_t hi) { return lo >= INT32_MIN && hi <= INT32_MAX; }

static int fresh(Tidy *t, Span s) { GROW(t->span, t->n, t->cap); t->span[t->n] = s; return t->n++; }
static Held *held(Tidy *t, int s) {
    Held *h = &t->held[s]; if (h->run == t->run) return h;
    Span v = FULL; if ((t->j->kind[s] & 3) == 2) v.lo = v.hi = (int32_t)t->j->value[s];
    *h = (Held){t->run, fresh(t, v), 0}; return h;
}
static int64_t limit(int64_t x) { return x < INT32_MIN ? INT32_MIN : x > INT32_MAX ? INT32_MAX : x; }
/* Its limits. The lower one is above the other where nothing can get to. */
static Span span(Tidy *t, int s) { Held *h = held(t, s); Span v = t->span[h->id]; return (Span){limit(v.lo + h->off), limit(v.hi + h->off)}; }
/* It turned out to be between these. */
static void narrow(Tidy *t, int s, int64_t lo, int64_t hi) {
    Held *h = held(t, s); Span *v = &t->span[h->id]; if (v->lo < lo - h->off) v->lo = lo - h->off;
    if (v->hi > hi - h->off) v->hi = hi - h->off;
}
static void set(Tidy *t, int s, int64_t lo, int64_t hi) { Span v = inside(lo, hi) ? (Span){lo, hi} : FULL; int id = fresh(t, v); t->held[s] = (Held){t->run, id, 0}; }
static void skip(Tidy *t, int k) { t->j->i[k] = (Ins){.op = JMP, .x = (uint32_t)k + 1}; }
/* d = a + c, which has no other exit than for a result that is no int32. */
static void add(Tidy *t, int k, int a, int64_t c) {
    J *j = t->j; Ins *i = &j->i[k]; Held h = *held(t, a); Span v = span(t, a); int d = i->d;
    i->sure = inside(v.lo + c, v.hi + c); narrow(t, a, INT32_MIN - c, INT32_MAX - c); h.off += c;
    /* Another slot may have it already. The last ones are the likeliest. */
    for (int b = k - 1; b >= 0 && b > k - 24; b--) {
        const Ins *o = &j->i[b]; if (o->op == STORE || !(uses[o->op] & 1) || j->kind[o->d] & 1) continue;
        const Held *g = &t->held[o->d]; if (g->run != t->run || g->id != h.id || g->off != h.off) continue;
        if (o->d == d) skip(t, k); else *i = (Ins){.op = MOV_I, .d = d, .a = o->d};
        break;
    }
    t->held[d] = h;
}
static bool below(Tidy *t, int index, int count) { /* Notes it when it wasn't known. */
    Held x = *held(t, index), n = *held(t, count); Span v = span(t, index);
    if (v.lo >= 0) for (int k = 0; k < t->nc; k++) { const Checked *c = &t->checked[k]; if (c->index == x.id && c->count == n.id && c->count_off == n.off && x.off <= c->off) return true; }
    narrow(t, index, 0, MOST - 1); t->checked[t->nc < 32 ? t->nc++ : 31] = (Checked){x.id, n.id, x.off, n.off}; return false;
}
static void compare(Tidy *t, int a, int b, int rel) { /* a rel b holds. */
    if (rel == GT || rel == GE) { int s = a; a = b; b = s; rel = rel == GT ? LT : LE; }
    if (rel == NE || rel > NE) return;
    Span x = span(t, a), y = span(t, b); int less = rel == LT;
    if (rel == EQ) { narrow(t, a, y.lo, y.hi); narrow(t, b, x.lo, x.hi); return; }
    narrow(t, a, INT32_MIN, y.hi - less); narrow(t, b, x.lo + less, INT32_MAX);
}

static void follow(Tidy *t, int k) {
    J *j = t->j; Ins *i = &j->i[k]; int u = uses[i->op]; int64_t lo = INT32_MIN, hi = INT32_MAX;
    Span a = FULL, b = FULL; if (u & 2 && !(j->kind[i->a] & 1)) a = span(t, i->a);
    if (u & 4 && !(j->kind[i->b] & 1)) b = span(t, i->b);
    switch (i->op) {
        case MOV_I: { Held h = *held(t, i->a), *d = held(t, i->d); if (d->id == h.id && d->off == h.off) skip(t, k); else *d = h; return; }
        case ADD_I:
            if (b.lo == b.hi) { add(t, k, i->a, b.lo); return; }
            if (a.lo == a.hi) { add(t, k, i->b, a.lo); return; }
            lo = a.lo + b.lo; hi = a.hi + b.hi; i->sure = inside(lo, hi); break;
        case SUB_I: if (b.lo == b.hi) { add(t, k, i->a, -b.lo); return; } lo = a.lo - b.hi; hi = a.hi - b.lo; i->sure = inside(lo, hi); break;
        case MUL_I: case IMUL_I: {
            int64_t p[] = {a.lo * b.lo, a.lo * b.hi, a.hi * b.lo, a.hi * b.hi}; lo = hi = p[0]; for (int n = 1; n < 4; n++) { if (p[n] < lo) lo = p[n]; if (p[n] > hi) hi = p[n]; }
            i->sure = inside(lo, hi) && ((a.lo >= 0 && b.lo >= 0) || a.lo > 0 || b.lo > 0); break; /* Not -0. */
        }
        case MOD_I: if (a.lo >= 0) { lo = 0; hi = a.hi; } break;
        case NEG_I: lo = -a.hi; hi = -a.lo; break;
        case NONNEG: if (a.lo >= 0) skip(t, k); else narrow(t, i->a, 0, INT32_MAX); return;
        case AND_I: if (b.lo >= 0) { lo = 0; hi = b.hi; } if (a.lo >= 0) { lo = 0; if (a.hi < hi) hi = a.hi; } break;
        case OR_I: case XOR_I: if (a.lo >= 0 && b.lo >= 0) { lo = 0; hi = a.hi | b.hi; for (int n = 1; n < 32; n *= 2) hi |= hi >> n; } break;
        case NOT_I: lo = -a.hi - 1; hi = -a.lo - 1; break;
        case SAR_I: if (b.lo == b.hi) { lo = a.lo >> (b.lo & 31); hi = a.hi >> (b.lo & 31); } break;
        case SHR_I: if (b.lo == b.hi && (b.lo & 31 || a.lo >= 0)) { int n = b.lo & 31; lo = 0; hi = a.lo >= 0 ? a.hi >> n : UINT32_MAX >> n; if (a.lo >= 0) lo = a.lo >> n; } break;
        case SHL_I: if (b.lo == b.hi) { lo = a.lo * (1ll << (b.lo & 31)); hi = a.hi * (1ll << (b.lo & 31)); } break;
        case SET_I: case SET_D: case J_I: lo = 0; hi = 1; break;
        case LOAD: case STORE: {
            if ((i->kind & 15) == CLAMPED && i->kind != CLAMPED_D && i->op == STORE) { Span v = span(t, i->d); if (v.lo >= 0 && v.hi <= 255) i->kind = UINT8; }
            i->sure = below(t, i->b, i->a + 1); if (i->op == STORE) return;
            static const int32_t least[] = {INT8_MIN, 0, 0, INT16_MIN, 0}, most[] = {INT8_MAX, 255, 255, INT16_MAX, 65535}; if (i->kind <= UINT16) { lo = least[i->kind]; hi = most[i->kind]; }
            break;
        }
        default: break;
    }
    if (i->op == J_I) { static const int other[] = {GE, GT, LE, LT, NE, EQ}; int rel = i->kind & 7; if (rel <= NE) compare(t, i->a, i->b, i->kind & 8 ? rel : other[rel]); return; }
    if (u & 1 && !(j->kind[i->d] & 1)) set(t, i->d, lo, hi);
}

static void tidy(J *j) {
    uint8_t *into = calloc((size_t)j->n + 1, 1); Tidy t = {.j = j, .held = calloc((size_t)j->slots + 1, sizeof(Held))}; if (!into || !t.held) abort();
    #define JUMPS(i) ((i)->op == JMP || (i)->op == J_I || (i)->op == J_D || (i)->op == TURN)
    for (int k = 0; k < j->n; k++) if (JUMPS(&j->i[k]) && into[j->i[k].x] < 2) into[j->i[k].x]++;
    /* A jump over a jump: the other way round it's one. */
    for (int k = 0; k + 2 < j->n; k++) {
        Ins *i = &j->i[k], *o = i + 1; if ((i->op != J_I && i->op != J_D) || i->x != (uint32_t)k + 2 || o->op != JMP || into[k + 1] || o->x == (uint32_t)k + 1) continue;
        i->kind ^= 8; i->x = o->x; if (into[k + 2] == 1) into[k + 2] = 0;
        *o = (Ins){.op = JMP, .x = (uint32_t)k + 2};
    }
    for (int k = 0; k < j->n; k++) { if (!k || into[k]) { t.run++; t.nc = 0; t.n = 0; } follow(&t, k); }
    free(into); free(t.held); free(t.span);
    #undef JUMPS
}
