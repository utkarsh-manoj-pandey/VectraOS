// SPDX-License-Identifier: GPL-3.0-or-later
// Micro Rust, first part: from the source to a tree. Local variables are looked up here; paths and types wait until
// everything is read.
#include "rust.h"

struct rmod *root, *stdmod;
static struct rmod *M;  // the module that is being read
struct generics *G;
struct impl *impls;
static struct impl **impl_end = &impls;
struct type **rtypes;
struct func **rfns;
int nrtypes, nrfns;
static int patbase;
static bool nostruct;  // "if x == y {": the brace opens the block, not a struct
static struct node *parse_expr(void), *parse_block(void), *parse_bin(int prec), *parse_unary(void);
static struct type *parse_type(void);
static void parse_items(bool file);

#define OPEN 1  // around what a macro puts in: one unit
#define SHUT 2

struct attrs {
    u32 derive;
    bool skip, dflt, exported;
};

struct scope {
    int nv, slots;
};

struct hidden {
    int n;
    struct var v[80];
};

static struct scope open_scope(void) { return (struct scope){ C->nv, C->slots }; }
static void close_scope(struct scope s) { C->nv = s.nv, C->slots = s.slots; }
static void hide(struct hidden *h, int base)  // "let x = x + 1": the new x is not there yet

{
    h->n = MIN(C->nv - base, LEN(h->v));
    memcpy(h->v, C->v + base, h->n * sizeof *h->v);
    C->nv = base;
}

static void show(struct hidden *h) { memcpy(C->v + C->nv, h->v, h->n * sizeof *h->v), C->nv += h->n; }

struct item *add_item(struct rmod *m, struct sym *s, int kind, void *p) {
    struct item *i = mem(sizeof *i);
    *i = (struct item){ .next = m->items, .name = s, .kind = kind, .p = p, .in = m };
    m->items = i;
    return i;
}

static bool in_lib = true;  // reading prelude.rs

struct cls *rclass(struct sym *s, int kind) {
    struct cls *c = new_class(s, kind);
    c->lib = in_lib;
    struct rcls *r = c->lang = mem(sizeof *r);
    r->c = c;
    return c;
}

// ---- brackets, attributes -----------------------------------------------------------------------
static void prepare(void)  // every bracket learns where its other half is; blocks with items in them are marked

{
    int cap = 256, n = 0, *st = malloc(cap * sizeof *st);
    for (int i = 0; i < ntok && T[i].t != TK_END; i++) {
        struct tok *t = &T[i];
        if (t->t == TK_NAME && n && T[st[n - 1]].id == '{') {
            switch (t->id) {
            case N_fn:
            case N_struct:
            case N_enum:
            case N_trait:
            case N_impl:
            case N_mod:
            case N_use:
            case N_const:
            case N_static:
            case N_type:
            case N_macro_rules:
            case N_extern: T[st[n - 1]].byte = 1;
            }
            continue;
        }
        if (t->t != TK_OP) continue;
        if (t->id == '(' || t->id == '[' || t->id == '{') {
            if (n == cap) st = realloc(st, (cap *= 2) * sizeof *st);
            st[n++] = i;
        } else if (t->id == ')' || t->id == ']' || t->id == '}') {
            if (!n) syntax_error(t->line, t->col, "unexpected closing delimiter: `%c`", t->id);
            struct tok *o = &T[st[--n]];
            if (o->id != (t->id == ')' ? '(' : t->id == ']' ? '[' : '{'))
                syntax_error(t->line, t->col, "mismatched closing delimiter: `%c`", t->id);
            o->v.i = i;
        }
    }
    if (n) syntax_error(T[st[n - 1]].line, T[st[n - 1]].col, "this file contains an unclosed delimiter");
    free(st);
}

static void skip_group(void) { at = (int)T[at].v.i + 1; }  // T[at] is an opening bracket

static struct attrs attributes(void) {
    struct attrs a = { 0 };
    while (isop('#')) {
        at++, accept('!');
        if (!isop('[')) unexpected("`[`");
        int end = (int)T[at].v.i;
        at++;
        if (isname(N_derive)) {
            for (at += 2; at < end - 1; at++) {
                if (T[at].t != TK_NAME || isopat(at + 1, SCOPE_OP)) continue;
                switch (T[at].id) {
                case N_Debug: a.derive |= DV_DEBUG; break;
                case N_Clone: a.derive |= DV_CLONE; break;
                case N_Copy: a.derive |= DV_COPY; break;
                case N_PartialEq: a.derive |= DV_EQ; break;
                case N_PartialOrd:
                case N_Ord: a.derive |= DV_ORD; break;
                case N_Hash: a.derive |= DV_HASH; break;
                case N_Default: a.derive |= DV_DEFAULT; break;
                case N_Eq: break;
                default: syntax_error(T[at].line, T[at].col, "cannot find derive macro `%s` in this scope", T[at].s->s);
                }
            }
        } else if (isname(N_test) || (isname(N_cfg) && isnameat(at + 2, N_test))) a.skip = true;
        else if (isname(N_default)) a.dflt = true;
        else if (isname(N_macro_export)) a.exported = true;
        at = end + 1;
    }
    return a;
}

static void visibility(void) {
    if (acceptn(N_pub) && isop('(') && T[at + 1].t == TK_NAME &&
        (T[at + 1].id == N_crate || T[at + 1].id == N_self || T[at + 1].id == N_super || T[at + 1].id == N_in))
        skip_group();
}

// ---- types --------------------------------------------------------------------------------------
static void close_angle(void)  // ">", also as the first half of ">="

{
    if (isop(OP2('>', '='))) T[at].id = '=', T[at].len = 1, T[at].col++, T[at].p++;
    else expect('>');
}

static bool angle_end(void) { return isop('>') || isop(OP2('>', '=')) || T[at].t == TK_END; }

struct type *path_type(struct rpath *p) {
    static int cap;
    if (nrtypes == cap) rtypes = realloc(rtypes, (cap = cap * 2 + 256) * sizeof *rtypes);
    struct type *t = mktype(TY_NAME);
    t->name = p->n ? p->s[p->n - 1] : NULL, t->size = (struct node *)p;
    return rtypes[nrtypes++] = t;
}

static struct type *add_type(struct type *t)  // the parts are looked at again when everything is known

{
    struct rpath *p = mem(sizeof *p);
    p->m = M, p->g = G;
    struct type *r = path_type(p);
    nrtypes--, rtypes[nrtypes++] = t;
    (void)r;
    return t;
}

static struct type *with_args(int k, struct type **a, int n) {
    struct type *t = mktype(k);
    t->narg = n, t->arg = mem((n + 1) * sizeof *t->arg);
    if (n) memcpy(t->arg, a, n * sizeof *a);
    return add_type(t);
}

struct type *tyname(int id, int n, struct type *a, struct type *b) {
    struct type *t = named(known_name(id)), *v[2] = { a, b };
    t->narg = n, t->arg = v;
    return hashed(t);
}

static struct type **parse_args(int *n)  // behind "<"

{
    struct type *a[24];
    int k = 0;
    while (!angle_end()) {
        if (k == 24) unexpected("fewer type arguments");
        if (T[at].t == TK_LIFE) at++;
        else if (T[at].t == TK_NAME && isopat(at + 1, '=')) at += 2, a[k++] = parse_type();
        else if (T[at].t == TK_NUM || isop('-') || isop('{') || isname(N_true) || isname(N_false) ||
            T[at].t == TK_CHAR) {
            struct type *t = a[k++] = mktype(TY_NUM);
            bool old = nostruct;
            nostruct = false;
            struct node *e = isop('{') ? parse_block() : parse_unary();
            nostruct = old;
            while (e->op == E_BLOCK && !e->a && e->b) e = e->b;
            if (e->op == E_CONST) t->num = to_i(e->v);
            else t->size = e, add_type(t);
        } else a[k++] = parse_type();
        if (!accept(',')) break;
    }
    close_angle();
    *n = k;
    struct type **r = mem((k + 1) * sizeof *r);
    memcpy(r, a, k * sizeof *r);
    return r;
}

static struct rpath *parse_path(bool type) {
    struct rpath *p = mem(sizeof *p);
    p->m = M, p->g = G, p->pos = POS(&T[at]);
    if (accept('<')) {  // <T as Trait>::name
        p->self = parse_type();
        if (acceptn(N_as)) p->as = parse_type();
        close_angle();
        if (!isop(SCOPE_OP)) return p;
        at++;
    } else if (accept(SCOPE_OP)) p->root = true;
    for (;;) {
        if (p->n == LEN(p->s)) unexpected("a shorter path");
        p->s[p->n++] = expect_name();
        if ((type && isop('<')) || (isop(SCOPE_OP) && isopat(at + 1, '<'))) {
            at += isop('<') ? 1 : 2;
            p->ga[p->n - 1] = parse_args(&p->nga[p->n - 1]);
        }
        if (!isop(SCOPE_OP) || T[at + 1].t != TK_NAME) return p;
        at++;
    }
}

static struct type *fn_type(void)  // T[at] is "(" of the parameters

{
    struct type *a[24];
    int n = 0;
    expect('(');
    while (!isop(')') && n < 23) {
        if (T[at].t == TK_NAME && isopat(at + 1, ':')) at += 2;  // names are allowed: fn(x: i32)
        a[n++] = parse_type();
        if (!accept(',')) break;
    }
    expect(')');
    a[n++] = accept(ARROW_OP) ? parse_type() : mktype(TY_VOID);
    return with_args(TY_FN, a, n);
}

static struct type *bounds[32];
static int nbounds;
static struct type *parse_bounds(void)  // A + B<T> + 'a: the first one that says something

{
    struct type *r = NULL;
    nbounds = 0;
    do {
        if (T[at].t == TK_LIFE) {
            at++;
            continue;
        }
        if (T[at].t != TK_NAME && !isop('(') && !isop('?') && !isop(SCOPE_OP)) break;
        bool par = accept('(');
        accept('?');
        if (acceptn(N_for)) {
            expect('<');
            while (!angle_end()) at++;
            close_angle();
        }
        struct type *t;
        int n = nbounds;
        struct type *old[32];
        memcpy(old, bounds, sizeof old);
        struct rpath *p = parse_path(true);
        if (isop('(') && p->n) t = fn_type();
        else t = path_type(p);
        memcpy(bounds, old, sizeof old), nbounds = n;
        if (par) expect(')');
        if (nbounds < LEN(bounds)) bounds[nbounds++] = t;
        int id = t->k == TY_NAME && t->name ? t->name->id : 0;
        if (!r ||
            (r->k == TY_NAME && r->name &&
                (r->name->id == N_Send || r->name->id == N_Sync || r->name->id == N_Sized || r->name->id == N_Unpin)))
            r = id == N_Copy || id == N_Clone ? r ? r : t : t;
    } while (accept('+'));
    return r;
}

static struct type *parse_type(void) {
    struct type *a[24];
    int n = 0;
    if (accept(OPEN)) {
        a[0] = parse_type();
        expect(SHUT);
        return a[0];
    }
    if (isop('&') || isop(OP2('&', '&'))) {
        bool two = T[at++].id != '&';
        if (T[at].t == TK_LIFE) at++;
        bool mut = acceptn(N_mut);
        a[0] = parse_type();
        struct type *t = with_args(TY_REF, a, 1);
        t->mut = mut;
        if (!two) return t;
        a[0] = t;
        return with_args(TY_REF, a, 1);
    }
    if (accept('*')) {
        bool mut = acceptn(N_mut);
        if (!mut && !acceptn(N_const)) unexpected("`mut` or `const` keyword in raw pointer type");
        a[0] = parse_type();
        struct type *t = with_args(TY_REF, a, 1);
        t->mut = mut;
        return t;
    }
    if (accept('[')) {
        a[0] = parse_type();
        struct type *t = with_args(TY_ARR, a, 1);
        if (accept(';')) {
            bool old = nostruct;
            nostruct = false;
            t->size = parse_expr();
            nostruct = old;
        }
        expect(']');
        return t;
    }
    if (accept('(')) {
        while (!isop(')') && n < 24) {
            a[n++] = parse_type();
            if (isop('+')) at++, parse_bounds();
            if (!accept(',')) {
                expect(')');
                return n == 1 ? a[0] : with_args(TY_TUPLE, a, n);
            }
        }
        expect(')');
        return n ? with_args(TY_TUPLE, a, n) : mktype(TY_VOID);
    }
    if (accept('!')) return mktype(TY_VOID);
    if (acceptn(N_dyn) || acceptn(N_impl)) {
        struct type *t = parse_bounds();
        return t ? t : mktype(TY_AUTO);
    }
    if (acceptn(N_for)) {
        expect('<');
        while (!angle_end()) at++;
        close_angle();
        return parse_type();
    }
    if (isname(N_unsafe) || isname(N_extern)) {
        acceptn(N_unsafe);
        if (acceptn(N_extern) && T[at].t == TK_STR) at++;
    }
    if (acceptn(N_fn)) return fn_type();
    if (acceptn(N__)) return mktype(TY_AUTO);
    if (T[at].t != TK_NAME && !isop('<') && !isop(SCOPE_OP)) unexpected("type");
    struct rpath *p = parse_path(true);
    if (p->n == 1 && isop('(') && (p->s[0]->id == N_Fn || p->s[0]->id == N_FnMut || p->s[0]->id == N_FnOnce))
        return fn_type();
    return path_type(p);
}

static struct generics *parse_generics(void)  // <'a, T: Bound = Default, const N: usize>; the new scope becomes G

{
    struct generics *g = mem(sizeof *g);
    struct param tp[24];
    int n = 0;
    g->up = G;
    if (G) g->self = G->self, g->trait = G->trait;
    G = g;
    if (!accept('<')) return g;
    g->tp = mem(LEN(tp) * sizeof *tp);
    while (!angle_end()) {
        attributes();
        if (T[at].t == TK_LIFE) {
            at++;
            if (accept(':'))
                while (T[at].t == TK_LIFE || isop('+')) at++;
        } else {
            if (n == LEN(tp)) unexpected("fewer type parameters");
            bool num = acceptn(N_const);
            g->tp[n] = (struct param){ .name = expect_name(), .tag = num };
            g->n = ++n;
            if (accept(':')) {
                if (num) parse_type();
                else g->tp[n - 1].ty = parse_bounds();
            }
            if (accept('=')) {
                if (num) parse_unary();
                else parse_type();
            }
        }
        if (!accept(',')) break;
    }
    close_angle();
    return g;
}

static void parse_where(void) {
    if (!acceptn(N_where)) return;
    while (!isop('{') && !isop(';') && !isop('=') && T[at].t != TK_END) {
        if (T[at].t == TK_LIFE) at++;
        else {
            if (acceptn(N_for)) {
                expect('<');
                while (!angle_end()) at++;
                close_angle();
            }
            struct type *t = parse_type();
            (void)t;
        }
        if (accept(':')) parse_bounds();
        if (!accept(',')) break;
    }
}

// ---- patterns -----------------------------------------------------------------------------------
static struct node *path_node(struct rpath *p) {
    struct node *n = mknode(E_NAME, p->pos);
    n->p = p, n->s = p->n ? p->s[p->n - 1] : NULL;
    return n;
}

static struct node *parse_pat(void);
static struct node *bind_pat(struct sym *s, int pos, int mode, bool mut)  // mode: 1 ref, 2 ref mut

{
    struct node *n = mknode(E_PBIND, pos);
    n->s = s, n->q = (u8)mode, n->w = mut;
    for (int i = patbase; i < C->nv; i++)  // A(x) | B(x)
        if (C->v[i].s == s) {
            n->slot = C->v[i].slot;
            return n;
        }
    n->slot = declare(s, NULL, false);
    return n;
}

static struct node *pat_const(void)  // a number, a character, a constant

{
    struct tok *t = &T[at];
    int pos = POS(t);
    bool neg = accept('-');
    t = &T[at];
    if (t->t == TK_NUM) {
        at++;
        val v = t->v;
        if (neg) v = is_big(v) ? big_new(-big_of(v), N_i128) : IS_FLT(v) ? (val){ .t = v.t, .d = -v.d } : mk(v.t, -v.i);
        return konst(v, pos);
    }
    if (t->t == TK_CHAR || t->t == TK_STR) return at++, konst(t->v, pos);
    if (acceptn(N_true)) return konst(vbool(true), pos);
    if (acceptn(N_false)) return konst(vbool(false), pos);
    if (t->t == TK_NAME || isop('<')) return path_node(parse_path(false));
    unexpected("pattern");
}

static bool const_start(void) {
    return T[at].t == TK_NUM || T[at].t == TK_CHAR || T[at].t == TK_STR || isop('-') ||
        (T[at].t == TK_NAME && !isname(N_if));
}

static struct node *range_pat(struct node *from, int pos) {
    struct node *n = mknode(E_PRANGE, pos);
    n->a = from, n->q = !accept(OP2('.', '.'));
    if (n->q) at++;
    if (const_start()) n->b = pat_const();
    return n;
}

static struct node *pat_list(struct node *n, int close)  // a, b, .., c: slot = where the ".." is

{
    struct node **t = &n->a;
    int k = 0;
    n->slot = -1;
    while (!isop(close)) {
        attributes();
        struct node *p = parse_pat();
        if (p->op == E_PREST || (p->op == E_PBIND && p->a && p->a->op == E_PREST)) n->slot = k;
        *t = p, t = &p->next, k++;
        if (!accept(',')) break;
        n->lin = 1;  // there was a comma
    }
    expect(close);
    return n;
}

static struct node *parse_pat1(void) {
    struct tok *t = &T[at];
    int pos = POS(t);
    struct node *n;
    if (accept(OPEN)) {
        n = parse_pat();
        expect(SHUT);
        return n;
    }
    if (acceptn(N__)) return mknode(E_PANY, pos);
    if (isop(OP3('.', '.', '='))) return range_pat(NULL, pos);
    if (isop(OP2('.', '.'))) {
        at++;
        if (T[at].t == TK_NUM || T[at].t == TK_CHAR || isop('-')) return at--, range_pat(NULL, pos);
        return mknode(E_PREST, pos);
    }
    if (isop('&') || isop(OP2('&', '&'))) {
        bool two = T[at++].id != '&';
        bool mut = acceptn(N_mut) && !isopat(at, '@');
        n = mknode(E_PREF, pos);
        if (mut && T[at].t == TK_NAME &&
            (isopat(at + 1, ')') || isopat(at + 1, ',') || isopat(at + 1, '|') || isopat(at + 1, '=')))
            n->a = parse_pat1();
        else n->a = parse_pat1();
        if (two) {
            struct node *o = mknode(E_PREF, pos);
            o->a = n, n = o;
        }
        return n;
    }
    if (accept('(')) {
        n = pat_list(mknode(E_PTUPLE, pos), ')');
        if (n->a && !n->a->next && !n->lin && n->slot < 0) return n->a;  // only brackets
        return n;
    }
    if (accept('[')) return pat_list(mknode(E_PSLICE, pos), ']');
    if (isname(N_ref) || isname(N_mut)) {
        int mode = 0;
        if (acceptn(N_ref)) mode = acceptn(N_mut) ? 2 : 1;
        bool mut = acceptn(N_mut);
        n = bind_pat(expect_name(), pos, mode, mut);
        if (accept('@')) n->a = parse_pat1();
        return n;
    }
    if (t->t != TK_NAME && !isop('<') && !isop(SCOPE_OP)) {
        struct node *c = pat_const();
        if (isop(OP3('.', '.', '=')) || isop(OP2('.', '.')) || isop(OP3('.', '.', '.'))) return range_pat(c, pos);
        n = mknode(E_PCONST, pos), n->a = c;
        return n;
    }
    if (isname(N_true) || isname(N_false)) {
        n = mknode(E_PCONST, pos), n->a = pat_const();
        return n;
    }
    struct rpath *p = parse_path(false);
    if (isop('(') || isop('{')) {
        n = mknode(E_PSTRUCT, pos), n->p2 = p, n->s = p->s[p->n - 1];
        if (accept('(')) {
            n->q = 1;
            return pat_list(n, ')');
        }
        at++, n->q = 2;
        struct node **e = &n->a;
        while (!isop('}')) {
            attributes();
            if (accept(OP2('.', '.'))) break;
            struct node *f = mknode(E_FIELD, POS(&T[at]));
            if (T[at].t == TK_NUM || (T[at].t == TK_NAME && isopat(at + 1, ':'))) {
                f->s = T[at].t == TK_NUM ? internf("%d", (int)T[at].v.i) : T[at].s;
                at += 2;
                f->a = parse_pat();
            } else {
                int mode = 0, fp = POS(&T[at]);
                if (acceptn(N_ref)) mode = acceptn(N_mut) ? 2 : 1;
                bool mut = acceptn(N_mut);
                f->s = expect_name();
                f->a = bind_pat(f->s, fp, mode, mut);
            }
            *e = f, e = &f->next;
            if (!accept(',')) break;
        }
        expect('}');
        return n;
    }
    if (isop(OP3('.', '.', '=')) || isop(OP3('.', '.', '.')) ||
        (isop(OP2('.', '.')) && !isupper((u8)p->s[0]->s[0]) == false))
        return range_pat(path_node(p), pos);
    if (p->n == 1 && !p->self && !p->root && !p->ga[0] && !isupper((u8)p->s[0]->s[0])) {
        n = bind_pat(p->s[0], pos, 0, false);
        if (accept('@')) n->a = parse_pat1();
        return n;
    }
    n = mknode(E_PCONST, pos), n->a = path_node(p);
    return n;
}

static struct node *parse_pat(void) {
    int pos = POS(&T[at]);
    accept('|');
    struct node *p = parse_pat1();
    if (!isop('|')) return p;
    struct node *n = mknode(E_POR, pos), **t = &p->next;
    n->a = p;
    while (accept('|')) *t = parse_pat1(), t = &(*t)->next;
    return n;
}

// ---- macros of the program: rules on tokens -----------------------------------------------------
struct arm {
    struct arm *next;
    struct tok *pat, *body;
    int np, nb;
};

struct macro {
    struct macro *next;
    struct sym *name;
    struct arm *arms;
};

// rep: one list for each round
struct mbind {
    struct mbind *next;
    struct sym *name;
    struct tok *t;
    int n, count;
    bool unit;
    struct mbind **rep;
};

static struct macro *macros;
static int mdepth;

struct input {
    struct tok *t;
    int at, n;
};

static struct input enter(struct tok *t, int n)  // read from these tokens instead; there is an end token behind them

{
    struct input old = { T, at, ntok };
    T = t, at = 0, ntok = n;
    prepare();
    return old;
}

static void leave_input(struct input i) { T = i.t, at = i.at, ntok = i.n; }
static struct tok *cut(struct tok *t, int n)  // a copy with an end behind it

{
    struct tok *r = mem((n + 12) * sizeof *r);
    if (n) memcpy(r, t, n * sizeof *r);
    struct tok e = n ? t[n - 1] : T[at];
    e.t = TK_END, e.id = 0;
    for (int i = 0; i < 12; i++) r[n + i] = e;
    return r;
}

static void parse_macro_rules(struct attrs a) {
    at += 2;
    struct macro *m = mem(sizeof *m);
    m->name = expect_name();
    struct arm **e = &m->arms;
    if (!isop('{') && !isop('(') && !isop('[')) unexpected("`{`");
    int end = (int)T[at].v.i;
    for (at++; at < end;) {
        struct arm *r = mem(sizeof *r);
        int c = (int)T[at].v.i;
        r->np = c - at - 1, r->pat = cut(T + at + 1, r->np);
        at = c + 1;
        expect(FAT_OP);
        c = (int)T[at].v.i;
        r->nb = c - at - 1, r->body = cut(T + at + 1, r->nb);
        at = c + 1;
        *e = r, e = &r->next;
        if (!accept(';')) break;
    }
    at = end + 1, accept(';');
    m->next = macros, macros = m;
    (void)a;
}

static bool same_tok(struct tok *a, struct tok *b) {
    return a->t == b->t &&
        (a->t == TK_NAME || a->t == TK_LIFE ? a->s == b->s
                : a->t == TK_OP             ? a->id == b->id
                                            : a->t == TK_END || eq_val(a->v, b->v));
}

static bool can_start(int kind)  // may T[at] begin such a piece?

{
    struct tok *t = &T[at];
    if (kind == N_vis) return true;
    if (t->t == TK_END) return false;
    switch (kind) {
    case N_ident: return t->t == TK_NAME && t->id != N__;
    case N_lifetime: return t->t == TK_LIFE;
    case N_literal:
        return t->t == TK_NUM || t->t == TK_STR || t->t == TK_CHAR || isname(N_true) || isname(N_false) || isop('-') ||
            isop(OPEN);
    case N_block: return isop('{') || isop(OPEN);
    case N_tt: return !(t->t == TK_OP && (t->id == ')' || t->id == ']' || t->id == '}'));
    case N_ty:
    case N_path:
        return t->t == TK_NAME || isop('&') || isop('(') || isop('[') || isop('<') || isop('*') || isop('!') ||
            isop(OPEN) || isop(SCOPE_OP) || isop(OP2('&', '&'));
    default: return t->t != TK_OP || strchr("([{-!*&|<#.\1", t->id & 255) != NULL || t->id == SCOPE_OP;
    }
}

static void to_end_of(int kind)  // moves at behind the piece

{
    struct scope s = { 0 };
    static struct fctx none;
    bool own = !C, old = nostruct;
    if (own) fctx_push(&none, new_func(intern("macro", 5), 0));
    else s = open_scope();
    nostruct = false;
    switch (kind) {
    case N_expr:
    case N_expr_2021: parse_expr(); break;
    case N_ty: parse_type(); break;
    case N_path: parse_path(true); break;
    case N_pat:
    case N_pat_param: {
        int pb = patbase;
        patbase = C->nv;
        kind == N_pat ? parse_pat() : parse_pat1();
        patbase = pb;
        break;
    }
    case N_stmt:
        if (isname(N_let))
            while (!isop(';') && T[at].t != TK_END) isop('{') || isop('(') || isop('[') ? skip_group() : (void)at++;
        else parse_expr();
        break;
    case N_vis: visibility(); break;
    case N_literal: accept('-'), at++; break;
    case N_item:
        while (!isop(';') && !isop('{') && T[at].t != TK_END) isop('(') || isop('[') ? skip_group() : (void)at++;
        isop('{') ? skip_group() : (void)at++;
        break;
    case N_block:
    case N_tt:
        if (isop('(') || isop('[') || isop('{')) skip_group();
        else if (isop(OPEN)) {
            int d = 0;
            do d += isop(OPEN) ? 1 : isop(SHUT) ? -1 : 0, at++;
            while (d);
        } else at++;
        break;
    default: at++;
    }
    nostruct = old;
    if (own) fctx_pop();
    else close_scope(s);
}

static int group_end(struct tok *t, int i, int n) {
    int d = 0;
    for (; i < n; i++)
        if (t[i].t == TK_OP) {
            if (t[i].id == '(' || t[i].id == '[' || t[i].id == '{') d++;
            else if ((t[i].id == ')' || t[i].id == ']' || t[i].id == '}') && !--d) return i;
        }
    return n;
}

static bool match_rule(struct tok *p, int np, struct mbind **out, bool all)  // against T[at…]

{
    for (int i = 0; i < np; i++) {
        if (p[i].t == TK_OP && p[i].id == '$' && i + 1 < np) {
            if (p[i + 1].t == TK_NAME && i + 3 < np && p[i + 2].t == TK_OP && p[i + 2].id == ':') {  // $name:kind
                int kind = p[i + 3].id;
                if (!can_start(kind)) return false;
                int from = at;
                to_end_of(kind);
                struct mbind *b = mem(sizeof *b);
                b->name = p[i + 1].s, b->n = at - from, b->t = cut(T + from, b->n);
                b->unit = (kind == N_expr || kind == N_expr_2021 || kind == N_ty) && b->n > 1;
                b->next = *out, *out = b;
                i += 3;
                continue;
            }
            if (p[i + 1].t == TK_OP && p[i + 1].id == '(') {  // $( … ) separator? operator
                int e = group_end(p, i + 1, np), op = e + 1;
                struct tok *sep = NULL, *sub = p + i + 2;
                int ns = e - i - 2, rounds = 0;
                if (op < np &&
                    !(p[op].t == TK_OP && (p[op].id == '*' || p[op].id == '+' || p[op].id == '?') &&
                        !(op + 1 < np && p[op + 1].t == TK_OP && (p[op + 1].id == '*' || p[op + 1].id == '+') &&
                            p[op].id != '?')))
                    sep = &p[op++];
                int kind = op < np ? p[op].id : '*';
                struct mbind *lists[256];
                while (rounds < LEN(lists)) {
                    int save = at;
                    if (T[at].t == TK_END) break;
                    if (rounds && sep) {
                        if (!same_tok(sep, &T[at])) break;
                        at++;
                    }
                    struct mbind *l = NULL;
                    int start = at;
                    if (T[at].t == TK_END || !match_rule(sub, ns, &l, false) || (at == start && !sep)) {
                        at = save;
                        break;
                    }
                    lists[rounds++] = l;
                    if (kind == '?') break;
                }
                if (kind == '+' && !rounds) return false;
                struct mbind *names = NULL;  // which names are in it, also when there was no round
                for (int j = 0; j + 1 < ns; j++)
                    if (sub[j].t == TK_OP && sub[j].id == '$' && sub[j + 1].t == TK_NAME) {
                        struct mbind *b = mem(sizeof *b);
                        b->name = sub[j + 1].s, b->count = rounds, b->rep = mem((rounds + 1) * sizeof *b->rep);
                        for (int r = 0; r < rounds; r++) b->rep[r] = lists[r];
                        b->next = names, names = b;
                    }
                if (!names) {
                    names = mem(sizeof *names);
                    names->name = internf("$%d", i), names->count = rounds,
                    names->rep = mem((rounds + 1) * sizeof *names->rep);
                }
                for (struct mbind *b = names, *nx; b; b = nx) nx = b->next, b->next = *out, *out = b;
                i = op;
                continue;
            }
        }
        if (!same_tok(&p[i], &T[at])) return false;
        at++;
    }
    return !all || T[at].t == TK_END;
}

static struct mbind *bound(struct mbind *b, struct sym *s) {
    while (b && b->name != s) b = b->next;
    return b;
}

struct tokens {
    struct tok *t;
    int n, cap;
};

static void put_tok(struct tokens *o, struct tok *t) {
    if (o->n + 16 >= o->cap) {
        struct tok *b = mem((size_t)(o->cap = o->cap * 2 + 64) * sizeof *b);
        if (o->n) memcpy(b, o->t, o->n * sizeof *b);
        o->t = b;
    }
    o->t[o->n++] = *t;
}

static void fill_in(struct tokens *o, struct tok *b, int n, struct mbind *binds) {
    for (int i = 0; i < n; i++) {
        if (b[i].t != TK_OP || b[i].id != '$' || i + 1 >= n) {
            put_tok(o, &b[i]);
            continue;
        }
        struct tok *k = &b[i + 1];
        if (k->t == TK_NAME) {
            struct mbind *m = bound(binds, k->s);
            i++;
            if (k->id == N_crate) put_tok(o, k);
            else if (!m) put_tok(o, &b[i - 1]), put_tok(o, k);
            else if (m->rep) syntax_error(k->line, k->col, "variable '%s' is still repeating at this depth", k->s->s);
            else {
                struct tok u = *k;
                u.t = TK_OP, u.id = OPEN;
                if (m->unit) put_tok(o, &u);
                for (int j = 0; j < m->n; j++) put_tok(o, &m->t[j]);
                u.id = SHUT;
                if (m->unit) put_tok(o, &u);
            }
            continue;
        }
        if (k->t != TK_OP || k->id != '(') {
            put_tok(o, &b[i]);
            continue;
        }
        int e = group_end(b, i + 1, n), op = e + 1, rounds = -1;
        struct tok *sep = NULL;
        if (op < n && !(b[op].t == TK_OP && (b[op].id == '*' || b[op].id == '+' || b[op].id == '?'))) sep = &b[op++];
        for (int j = i + 2; j + 1 < e; j++)
            if (b[j].t == TK_OP && b[j].id == '$' && b[j + 1].t == TK_NAME) {
                struct mbind *m = bound(binds, b[j + 1].s);
                if (m && m->rep) rounds = MAX(rounds, m->count);
            }
        if (rounds < 0)
            syntax_error(k->line, k->col,
                "attempted to repeat an expression containing no syntax variables matched as repeating at this depth");
        for (int r = 0; r < rounds; r++) {
            struct mbind *l = binds;
            for (int j = i + 2; j + 1 < e; j++)  // the names of this round in front
                if (b[j].t == TK_OP && b[j].id == '$' && b[j + 1].t == TK_NAME) {
                    struct mbind *m = bound(binds, b[j + 1].s),
                                 *in = m && m->rep && r < m->count ? bound(m->rep[r], b[j + 1].s) : NULL;
                    if (!in) continue;
                    struct mbind *c = mem(sizeof *c);
                    *c = *in, c->next = l, l = c;
                }
            if (r && sep) put_tok(o, sep);
            fill_in(o, b + i + 2, e - i - 2, l);
        }
        i = op;
    }
}

static struct macro *find_macro(struct sym *s) {
    struct macro *m = macros;
    while (m && m->name != s) m = m->next;
    return m;
}

static struct tokens expand(struct macro *m)  // T[at] is the bracket behind "name!"

{
    int line = T[at].line, col = T[at].col, end = (int)T[at].v.i, n = end - at - 1;
    struct tok *in = cut(T + at + 1, n);
    struct tokens o = { 0 };
    at = end + 1;
    if (++mdepth > 128) syntax_error(line, col, "recursion limit reached while expanding `%s!`", m->name->s);
    struct input old = enter(in, n);
    bool hit = false;
    for (struct arm *a = m->arms; a && !hit; a = a->next) {
        struct mbind *b = NULL;
        at = 0;
        if (!match_rule(a->pat, a->np, &b, true)) continue;
        hit = true;
        fill_in(&o, a->body, a->nb, b);
    }
    int bad = MIN(at, n);
    if (!hit && n) line = T[bad].line, col = T[bad].col;
    leave_input(old);
    if (!hit)
        syntax_error(line, col,
            n ? "no rules of the macro `%s` expected this" : "unexpected end of macro invocation of `%s`", m->name->s);
    o.t = cut(o.t, o.n);
    return o;
}

// ---- texts with holes: println! and its family --------------------------------------------------
struct node *fmt_node(int q, struct tok *t, struct node *args, struct sym **names, int nargs) {
    struct node *n = mknode(E_FMT, POS(t));
    struct rfmt *r = mem(sizeof *r);
    struct node *arg[128];
    struct fpiece ps[200];
    struct sym *nm[128];
    bool used[128] = { 0 };
    int na = 0, np = 0, next = 0, given = nargs, places = 0;
    for (struct node *a = args; a && na < 100; a = a->next) nm[na] = names[na], arg[na++] = a;
    const char *s = t->v.s->s, *e = s + t->v.s->len;
    struct str *lit = str_room(16);
#define FERR(...) syntax_error(t->line, t->col, "invalid format string: " __VA_ARGS__)
#define FLUSH(p)  (p)->lit = lit->s, (p)->nlit = (int)lit->len, lit = str_room(16)
    for (; s < e; s++) {
        if (*s == '{' && s[1] == '{') s++, str_add(lit, "{", 1);
        else if (*s == '}' && s[1] == '}') s++, str_add(lit, "}", 1);
        else if (*s == '}') FERR("unmatched `}` found");
        else if (*s != '{') str_add(lit, s, 1);
        else {
            if (np == LEN(ps) - 1) FERR("too many arguments");
            struct fpiece *p = &ps[np++];
            *p = (struct fpiece){ .arg = -1, .warg = -1, .parg = -1, .s = { .width = -1, .prec = -1 } };
            FLUSH(p);
            s++;
            while (*s == ' ') s++;
            const char *a = s, *c;
#define ARG_OF(from, len)                                                            \
    ({                                                                               \
        int k = -1;                                                                  \
        if (isdigit((u8) * (from))) k = atoi(from);                                  \
        else {                                                                       \
            struct sym *y = intern(from, len);                                       \
            for (int i = 0; i < na; i++)                                             \
                if (nm[i] == y) k = i;                                               \
            if (k < 0) {                                                             \
                struct node *v = var_node(y, POS(t));                                \
                if (!v) {                                                            \
                    struct rpath *rp = mem(sizeof *rp);                              \
                    rp->m = M, rp->g = G, rp->pos = POS(t), rp->s[0] = y, rp->n = 1; \
                    v = y->id == N_self ? mknode(E_THIS, POS(t)) : path_node(rp);    \
                }                                                                    \
                if (na == LEN(arg)) FERR("too many arguments");                      \
                nm[na] = y, arg[k = na++] = v;                                       \
            }                                                                        \
        }                                                                            \
        if (k < LEN(used)) used[k] = true;                                           \
        k;                                                                           \
    })
            while (*s && *s != ':' && *s != '}' && s < e) s++;
            if (s >= e) FERR("expected `}` but string was terminated");
            int l = (int)(s - a);
            while (l && a[l - 1] == ' ') l--;
            for (int i = 0; i < l; i++)
                if (!isalnum((u8)a[i]) && a[i] != '_' && !(a[i] & 0x80)) {
                    if (a[i] == '.') FERR("field access isn't supported");
                    FERR("expected `}`, found `%c`", a[i]);
                }
            int explicit = l ? ARG_OF(a, l) : -1;
            if (*s == ':') {
                s++;
                c = s;
                u32 f = utf8_get(&c, e);
                if (*c == '<' || *c == '^' || *c == '>') p->s.fill = f, p->s.align = *c, s = c + 1;
                else if (*s == '<' || *s == '^' || *s == '>') p->s.align = *s++;
                if (*s == '+') p->s.plus = 1, s++;
                else if (*s == '-') s++;
                if (*s == '#') p->s.alt = 1, s++;
                if (*s == '0' && s[1] != '$') p->s.zero = 1, s++;
                for (c = s; isalnum((u8)*c) || *c == '_' || (*c & 0x80); c++) {}
                if (*c == '$') p->warg = ARG_OF(s, (int)(c - s)), s = c + 1;
                else if (isdigit((u8)*s)) p->s.width = (int)strtol(s, (char **)&s, 10);
                if (*s == '.') {
                    s++;
                    for (c = s; isalnum((u8)*c) || *c == '_' || (*c & 0x80); c++) {}
                    if (*s == '*') {
                        p->parg = next++, s++, places++;
                        if (p->parg < LEN(used)) used[p->parg] = true;
                    } else if (*c == '$') p->parg = ARG_OF(s, (int)(c - s)), s = c + 1;
                    else p->s.prec = (int)strtol(s, (char **)&s, 10);
                }
                if ((*s == 'x' || *s == 'X') && s[1] == '?') p->s.ty = '?', p->s.hex = *s, s += 2;
                else if (*s == '#' && s[1] == '?') p->s.alt = 1, p->s.ty = '?', s += 2;
                else if (*s != '}') {
                    if (!strchr("?xXobeEp", *s)) FERR("unknown format trait `%.*s`", (int)strcspn(s, "}"), s);
                    p->s.ty = *s++;
                }
                while (*s == ' ') s++;
                if (*s != '}') FERR("expected `}`, found `%c`", *s ? *s : '?');
            }
            if (explicit < 0) {
                explicit = next++, places++;
                if (explicit < LEN(used)) used[explicit] = true;
            }
            p->arg = explicit;
        }
    }
    if (q == F_PRINTLN || q == F_EPRINTLN || q == F_WRITELN) str_add(lit, "\n", 1);
    ps[np] = (struct fpiece){ .arg = -1, .warg = -1, .parg = -1 };
    FLUSH(&ps[np]);
    np++;
    for (int i = 0; i < np; i++)
        if (ps[i].arg >= na || ps[i].warg >= na || ps[i].parg >= na) {
            if (!given)
                syntax_error(t->line, t->col, "%d positional argument%s in format string, but no arguments were given",
                    places, places == 1 ? "" : "s");
            syntax_error(t->line, t->col, "%d positional argument%s in format string, but there %s %d argument%s",
                places, places == 1 ? "" : "s", given == 1 ? "is" : "are", given, given == 1 ? "" : "s");
        }
    for (int i = 0; i < given; i++)
        if (!used[i]) {
            if (q == F_PANIC && !np) break;
            syntax_error(arg[i]->line & 0xFFFFF, arg[i]->line >> 20,
                nm[i] ? "named argument never used" : "argument never used");
        }
    r->p = mem(np * sizeof *r->p), r->n = np;
    memcpy(r->p, ps, np * sizeof *r->p);
    struct node **tail = &n->b;
    for (int i = 0; i < na; i++) arg[i]->next = NULL, *tail = arg[i], tail = &arg[i]->next;
    n->p = r, n->q = (u8)q, n->slot = na;
    return n;
#undef FERR
#undef FLUSH
#undef ARG_OF
}

static struct str *tokens_text(int from, int to)  // the source of these tokens, for assert! and stringify!

{
    struct str *o = str_room(40);
    for (int i = from; i < to; i++) {
        if (T[i].t == TK_OP && (T[i].id == OPEN || T[i].id == SHUT)) continue;
        if (o->len && i > from && T[i].spc) str_add(o, " ", 1);
        str_add(o, T[i].p, T[i].len);
    }
    return o;
}

static struct tok *literal_text(int *upto)  // a string, also from concat! and stringify!; NULL: none

{
    static struct tok k;
    int i = at;
    while (isopat(i, OPEN)) i++;
    if (T[i].t == TK_STR) {
        k = T[i++];
        while (isopat(i, SHUT)) i++;
        *upto = i;
        return &k;
    }
    if (T[i].t == TK_NAME && isopat(i + 1, '!') && (T[i].id == N_concat || T[i].id == N_stringify)) {
        struct str *o = str_room(40);
        int end = (int)T[i + 2].v.i;
        k = T[i];
        if (T[i].id == N_stringify) o = tokens_text(i + 3, end);
        else
            for (int j = i + 3; j < end; j++) {
                if (isopat(j, ',') || isopat(j, OPEN) || isopat(j, SHUT)) continue;
                int save = at, e;
                if (T[j].t == TK_NUM || T[j].t == TK_CHAR || isnameat(j, N_true) || isnameat(j, N_false))
                    T[j].t == TK_NAME ? str_add(o, T[j].p, T[j].len) : to_text(o, T[j].v);
                else {
                    at = j;
                    struct tok kk = k, *s = literal_text(&e);
                    if (!s) unexpected("literal");
                    str_add(o, s->v.s->s, (int)s->v.s->len);
                    k = kk, j = e - 1;
                }
                at = save;
            }
        k.t = TK_STR, k.v = vS(o);
        *upto = end + 1;
        while (isopat(*upto, SHUT)) ++*upto;
        return &k;
    }
    return NULL;
}

static struct node *fmt_args(int q, int end, struct tok *mac)  // T[at…end): "text", arguments

{
    struct node *list = NULL, **tail = &list, *dest = NULL;
    struct sym *names[128];
    struct tok empty = *mac, *t;
    int n = 0, upto;
    if (q == F_WRITE || q == F_WRITELN) {
        dest = parse_expr();
        if (at < end) expect(',');
    }
    if (at >= end) empty.t = TK_STR, empty.v = vS(str_room(0)), t = &empty;
    else {
        t = literal_text(&upto);
        if (!t) {
            if (T[at].t == TK_NAME && isopat(at + 1, '!') && find_macro(T[at].s)) {  // a macro that gives a string
                struct macro *m = find_macro(T[at].s);
                at += 2;
                struct tokens x = expand(m);
                struct input old = enter(x.t, x.n);
                t = literal_text(&upto);
                leave_input(old);
                mdepth--;
                upto = at;
            }
            if (!t) syntax_error(T[at].line, T[at].col, "format argument must be a string literal");
        }
        empty = *t, empty.line = mac->line, empty.col = mac->col, t = &empty;
        at = upto;
    }
    while (at < end) {
        expect(',');
        if (at >= end) break;
        names[n] = NULL;
        if (T[at].t == TK_NAME && isopat(at + 1, '=')) names[n] = T[at].s, at += 2;
        if (++n > 100) unexpected("fewer arguments");
        *tail = parse_expr(), tail = &(*tail)->next;
    }
    struct node *r = fmt_node(q, t, list, names, n);
    r->a = dest;
    return r;
}

// ---- expressions --------------------------------------------------------------------------------
static struct node *call_info(struct type **ga, int nga) {
    struct node *n = mknode(E_NOP, 0);
    struct rcall *r = n->p = mem(sizeof *r);
    r->ga = ga, r->nga = nga;
    return n;
}

static struct node *list_until(struct node *n, int close)  // arguments: b = the list, slot = how many

{
    struct node **t = &n->b;
    bool old = nostruct;
    nostruct = false;
    while (!isop(close)) {
        attributes();
        *t = parse_expr(), t = &(*t)->next, n->slot++;
        if (!accept(',')) break;
    }
    expect(close);
    nostruct = old;
    return n;
}

const char *module_path(struct rmod *m)  // the name of the crate comes from the name of the file; NULL: only that

{
    struct str *o = str_room(40);
    if (m && m->block) return module_path(m->up);
    if (!m || !m->up) {
        const char *f = strrchr(file_name, '/') ? strrchr(file_name, '/') + 1 : file_name;
        for (; *f && *f != '.'; f++) str_ch(o, *f == '-' ? '_' : (u8)*f);
    } else str_fmt(o, "%s::%s", module_path(m->up), m->name->s);
    return o->s;
}

static struct node *parse_macro(struct sym *s, struct tok *t)  // T[at] is the opening bracket

{
    if (!isop('(') && !isop('[') && !isop('{')) unexpected("one of `(`, `[`, or `{`");
    int pos = POS(t), end = (int)T[at].v.i, close = T[end].id, start = at + 1, q = -1;
    struct node *n;
    struct macro *m = find_macro(s);
    struct tok mac = *t;
    bool old = nostruct;
    if (m) {
        struct tokens x = expand(m);
        struct input in = enter(x.t, x.n);
        nostruct = false;
        extern struct node *stmts_node(int pos);
        n = stmts_node(pos);
        leave_input(in);
        nostruct = old, mdepth--;
        return n;
    }
    nostruct = false;
    switch (s->id) {
    case N_println: q = F_PRINTLN; break;
    case N_print: q = F_PRINT; break;
    case N_eprintln: q = F_EPRINTLN; break;
    case N_eprint: q = F_EPRINT; break;
    case N_format_args:
    case N_format: q = F_FORMAT; break;
    case N_write: q = F_WRITE; break;
    case N_writeln: q = F_WRITELN; break;
    case N_panic: q = F_PANIC; break;
    case N_unreachable: q = F_UNREACHABLE; break;
    case N_todo: q = F_TODO; break;
    case N_unimplemented: q = F_UNIMPL; break;
    }
    at++;
    if (q >= 0) {
        n = fmt_args(q, end, &mac);
        if (at < end) unexpected("`,`");
        at = end + 1, nostruct = old;
        if (at - 1 == start && q >= F_PANIC) n->w = 1;  // without a text
        return n;
    }
    switch (s->id) {
    case N_vec:
        n = mknode(E_LIST, pos);
        if (at < end) {
            struct node *a = parse_expr();
            if (accept(';')) n->op = E_REPEAT, n->a = a, n->b = parse_expr();
            else {
                n->b = a, n->slot = 1;
                for (struct node **e = &a->next; at < end;) {
                    expect(',');
                    if (at >= end) break;
                    *e = parse_expr(), e = &(*e)->next, n->slot++;
                }
            }
        }
        n->q = 1;
        break;
    case N_assert:
    case N_debug_assert:
    case N_assert_eq:
    case N_debug_assert_eq:
    case N_assert_ne:
    case N_debug_assert_ne:
        n = mknode(E_ASSERT, pos);
        n->q = s->id == N_assert || s->id == N_debug_assert      ? AS_TRUE
            : s->id == N_assert_eq || s->id == N_debug_assert_eq ? AS_EQ
                                                                 : AS_NE;
        n->a = parse_expr();
        if (n->q == AS_TRUE) n->v = vS(tokens_text(start, at));
        else expect(','), n->b = parse_expr();
        if (accept(',') && at < end) n->c = fmt_args(F_FORMAT, end, &mac);
        break;
    case N_matches: {
        n = mknode(E_ASSERT, pos), n->q = AS_MATCHES;
        n->a = parse_expr();
        expect(',');
        struct scope sc = open_scope();
        int pb = patbase;
        patbase = C->nv;
        n->c = parse_pat();
        patbase = pb;
        if (acceptn(N_if)) n->b = parse_expr();
        accept(',');
        close_scope(sc);
        break;
    }
    case N_dbg:
        n = mknode(E_ASSERT, pos), n->q = AS_DBG;
        n->a = parse_expr(), n->v = vS(tokens_text(start, at));
        accept(',');
        break;
    case N_stringify: n = konst(vS(tokens_text(start, end)), pos), at = end; break;
    case N_concat: {
        int upto;
        at = start - 3;
        struct tok *k = literal_text(&upto);
        n = konst(k->v, pos), at = end;
        break;
    }
    case N_line: n = konst(mk(T_U32, mac.line), pos), at = end; break;
    case N_column: n = konst(mk(T_U32, mac.col), pos), at = end; break;
    case N_file: n = konst(vstr(file_name), pos), at = end; break;
    case N_module_path: n = konst(vstr(module_path(M)), pos), at = end; break;
    case N_cfg: n = konst(vbool(isname(N_debug_assertions)), pos), at = end; break;
    case N_env:
    case N_option_env: {
        const char *v = T[at].t == TK_STR ? getenv(T[at].v.s->s) : NULL;
        if (!v && s->id == N_env)
            syntax_error(mac.line, mac.col, "environment variable `%s` not defined at compile time",
                T[at].t == TK_STR ? T[at].v.s->s : "?");
        n = konst(s->id == N_env ? vstr(v) : opt(v != NULL, v ? vstr(v) : NILV), pos), at = end;
        break;
    }
    case N_include_str: {
        FILE *f = T[at].t == TK_STR ? fopen(T[at].v.s->s, "r") : NULL;
        if (!f) syntax_error(mac.line, mac.col, "couldn't read `%s`", T[at].t == TK_STR ? T[at].v.s->s : "?");
        struct str *o = str_room(4000);
        char b[4096];
        for (size_t k; (k = fread(b, 1, sizeof b, f)) > 0;) str_add(o, b, (int)k);
        fclose(f);
        n = konst(vS(o), pos), at = end;
        break;
    }
    default: syntax_error(mac.line, mac.col, "cannot find macro `%s` in this scope", s->s);
    }
    if (at < end) unexpected(close == ')' ? "`)`" : close == ']' ? "`]`" : "`}`");
    at = end + 1, nostruct = old;
    return n;
}

static struct node *parse_cond(void)  // of if, while and match

{
    bool old = nostruct;
    nostruct = true;
    struct node *n = parse_expr();
    nostruct = old;
    return n;
}

static struct node *parse_if(void) {
    struct node *n = mknode(E_IF, POS(&T[at]));
    struct scope s = open_scope();
    at++;
    n->a = parse_cond();
    n->b = parse_block();
    close_scope(s);
    if (acceptn(N_else)) {
        if (isname(N_if)) n->c = parse_if();
        else if (isop('{')) n->c = parse_block();
        else unexpected("`{`");
    }
    return n;
}

static struct node *parse_match(void) {
    struct node *n = mknode(E_MATCH, POS(&T[at])), **t = &n->b;
    at++;
    n->a = parse_cond();
    expect('{');
    bool old = nostruct;
    nostruct = false;
    while (!isop('}')) {
        struct attrs a = attributes();
        struct scope s = open_scope();
        struct node *r = mknode(E_ARM, POS(&T[at]));
        int pb = patbase;
        patbase = C->nv;
        r->c = parse_pat();
        patbase = pb;
        if (acceptn(N_if)) r->b = parse_expr();
        expect(FAT_OP);
        bool block = isop('{');
        r->a = block ? parse_block() : parse_expr();
        close_scope(s);
        if (!a.skip) *t = r, t = &r->next;
        if (!accept(',') && !isop('}') && !block) unexpected("one of `,` or `}`");
    }
    at++;
    nostruct = old;
    return n;
}

static struct node *parse_loop(struct sym *label)  // loop, while, for, or a block with a name

{
    struct node *n;
    int pos = POS(&T[at]);
    struct scope s = open_scope();
    if (acceptn(N_loop)) n = mknode(E_LOOP, pos), n->b = parse_block();
    else if (acceptn(N_while)) n = mknode(E_WHILE, pos), n->a = parse_cond(), n->b = parse_block();
    else if (acceptn(N_for)) {
        n = mknode(E_EACH, pos);
        int pb = patbase;
        patbase = C->nv;
        n->slot = C->slots;
        n->c = parse_pat();
        patbase = pb;
        if (n->c->op == E_PBIND && !n->c->a && !n->c->q) n->slot = n->c->slot;
        else n->slot = declare(intern("(each)", 6), NULL, false);
        if (!acceptn(N_in)) unexpected("`in`");
        struct hidden h;
        hide(&h, s.nv);
        n->a = parse_cond();
        show(&h);
        n->d = parse_block();
    } else if (isop('{')) n = mknode(E_LABEL, pos), n->b = parse_block();
    else unexpected("`while`, `for`, `loop` or `{` after a label");
    n->s = label;
    close_scope(s);
    return n;
}

static struct node *parse_closure(void) {
    int pos = POS(&T[at]);
    acceptn(N_static);
    if (isname(N_async))
        syntax_error(T[at].line, T[at].col, "`async` is not a part of Micro Rust: rustc, the full tool, knows it");
    bool mv = acceptn(N_move), old = nostruct;
    struct func *fn = new_func(intern("{{closure}}", 11), pos);
    fn->lib = in_lib;
    struct rfn *r = fn->lang = mem(sizeof *r);
    struct fctx *c = malloc(sizeof *c);
    struct param ps[24];
    int from[24], n = 0;
    r->g = G, r->m = M;
    if (!c) out_of_memory();
    fctx_push(c, fn);
    c->mode = !mv;
    if (!accept(OP2('|', '|'))) {
        expect('|');
        while (!isop('|')) {
            if (n == LEN(ps)) unexpected("fewer parameters");
            attributes();
            bool mut = isname(N_mut) && T[at + 1].t == TK_NAME;
            ps[n] = (struct param){ .mut = mut };
            from[n] = -1;
            if (T[at + mut].t == TK_NAME && T[at + mut].id != N_ref && T[at + mut].id != N__ &&
                (isopat(at + mut + 1, ',') || isopat(at + mut + 1, '|') || isopat(at + mut + 1, ':'))) {
                at += mut;
                ps[n].name = T[at++].s;
            } else {
                from[n] = at;
                ps[n].name = internf("(arg %d)", n);
                for (int d = 0; T[at].t != TK_END; at++) {  // read when all parameters have their place
                    if (!d && (isop(',') || isop('|') || isop(':'))) break;
                    if (isop('(') || isop('[') || isop('{')) at = (int)T[at].v.i;
                }
            }
            ps[n].slot = declare(ps[n].name, NULL, false);
            if (accept(':')) ps[n].ty = parse_type();
            n++;
            if (!accept(',')) break;
        }
        expect('|');
    }
    struct node *pre = NULL, **t = &pre;
    int here = at;
    for (int i = 0; i < n; i++)
        if (from[i] >= 0) {
            at = from[i];
            struct node *d = mknode(E_DECLN, POS(&T[at]));
            int pb = patbase;
            patbase = C->nv;
            d->c = parse_pat1();
            patbase = pb;
            d->a = mknode(E_LREF, d->line), d->a->slot = ps[i].slot;
            *t = d, t = &d->next;
        }
    at = here;
    fn->ps = mem((n + 1) * sizeof *fn->ps), fn->np = fn->nreq = n;
    if (n) memcpy(fn->ps, ps, n * sizeof *ps);
    nostruct = false;
    if (accept(ARROW_OP)) {
        r->ret = parse_type();
        fn->body = parse_block();
    } else {
        nostruct = old;
        fn->body = parse_expr();
        nostruct = false;
    }
    if (pre) {
        struct node *b = mknode(E_BLOCK, fn->body->line);
        b->a = pre, b->b = fn->body, fn->body = b;
    }
    fn->expr = 1;
    fctx_pop();
    free(c);
    nostruct = old;
    struct node *l = mknode(E_LAMBDA, pos);
    l->p = fn;
    return l;
}

static struct node *struct_literal(struct rpath *p) {
    struct node *n = mknode(E_STRUCT, p->pos), **t = &n->b;
    bool old = nostruct;
    nostruct = false;
    n->p2 = p;
    expect('{');
    while (!isop('}')) {
        attributes();
        if (accept(OP2('.', '.'))) {
            if (!isop('}')) n->c = parse_expr();
            break;
        }
        struct node *f = mknode(E_FIELD, POS(&T[at]));
        if (T[at].t == TK_NUM) f->s = internf("%d", (int)T[at++].v.i);
        else f->s = expect_name();
        if (accept(':')) f->a = parse_expr();
        else if (!(f->a = var_node(f->s, f->line))) {
            struct rpath *q = mem(sizeof *q);
            q->m = M, q->g = G, q->pos = f->line, q->s[0] = f->s, q->n = 1;
            f->a = path_node(q);
        }
        *t = f, t = &f->next, n->slot++;
        if (!accept(',')) break;
    }
    expect('}');
    nostruct = old;
    return n;
}

static bool expr_ends(void) {
    struct tok *t = &T[at];
    return t->t == TK_END ||
        (t->t == TK_OP &&
            (t->id == ';' || t->id == '}' || t->id == ')' || t->id == ']' || t->id == ',' || t->id == FAT_OP ||
                t->id == SHUT)) ||
        (nostruct && isop('{'));
}

static struct node *parse_primary(void) {
    struct tok *t = &T[at];
    int pos = POS(t);
    struct node *n;
    switch (t->t) {
    case TK_NUM:
    case TK_CHAR: at++; return konst(t->v, pos);
    case TK_STR:
        at++;
        t->v.s->h.ek = 1;  // &'static str and no String: only "dyn Any" wants to know
        if (!t->byte) return konst(t->v, pos);
        {
            struct arr *a = arr_new(A_ARRAY, T_U8, t->v.s->len);
            if (a->n) memcpy(adata(a), t->v.s->s, a->n);
            return konst(vA(a), pos);
        }
    case TK_LIFE:
        at++;
        expect(':');
        return parse_loop(t->s);
    case TK_OP:
        switch (t->id) {
        case OPEN: {
            at++;
            bool old = nostruct;
            nostruct = false;
            n = parse_expr();
            nostruct = old;
            expect(SHUT);
            return n;
        }
        case '(': {
            at++;
            n = list_until(mknode(E_TUPLE, pos), ')');
            if (n->slot != 1 || isopat(at - 2, ',')) return n->slot ? n : konst(NILV, pos);
            n->b->lin = n->b->op == E_RANGE ? 2 : n->b->lin;
            return n->b;
        }
        case '[': {
            at++;
            n = mknode(E_ARRAY, pos);
            bool old = nostruct;
            nostruct = false;
            if (!isop(']')) {
                struct node *a = parse_expr();
                if (accept(';')) {
                    n->op = E_REPEAT, n->a = a, n->b = parse_expr();
                    expect(']');
                    nostruct = old;
                    return n;
                }
                n->b = a, n->slot = 1;
                for (struct node **e = &a->next; accept(',') && !isop(']');)
                    *e = parse_expr(), e = &(*e)->next, n->slot++;
            }
            expect(']');
            nostruct = old;
            return n;
        }
        case '{': return parse_block();
        case '|':
        case OP2('|', '|'): return parse_closure();
        case '#': attributes(); return parse_primary();
        case '<':
        case SCOPE_OP: break;
        default: unexpected("");
        }
        break;
    case TK_NAME:
        switch (t->id) {
        case N_true: at++; return konst(vbool(true), pos);
        case N_false: at++; return konst(vbool(false), pos);
        case N_if: return parse_if();
        case N_match: return parse_match();
        case N_loop:
        case N_while:
        case N_for: return parse_loop(NULL);
        case N_unsafe: at++; return parse_block();
        case N_const:
            if (isopat(at + 1, '{')) return at++, parse_block();
            break;
        case N_move:
        case N_static: return parse_closure();
        case N_async:
            syntax_error(t->line, t->col, "`async` is not a part of Micro Rust: rustc, the full tool, knows it");
        case N_return:
        case N_break:
        case N_continue:
            at++;
            n = mknode(t->id == N_return ? E_RETURN : t->id == N_break ? E_BREAK : E_CONTINUE, pos);
            if (t->id != N_return && T[at].t == TK_LIFE) n->s = T[at++].s;
            if (t->id != N_continue && !expr_ends()) n->a = parse_expr();
            return n;
        case N_let: {
            at++;
            n = mknode(E_LET, pos);
            int pb = patbase, base = patbase = C->nv;
            n->c = parse_pat();
            patbase = pb;
            struct hidden h;
            hide(&h, base);
            expect('=');
            n->a = parse_bin(4);
            show(&h);
            return n;
        }
        case N_self:
            if (!isopat(at + 1, SCOPE_OP)) return at++, mknode(E_THIS, pos);
            break;
        case N__: at++; return mknode(E_PANY, pos);  // "_ = …"
        }
        break;
    default: unexpected("");
    }
    struct rpath *p = parse_path(false);
    if (isop('!') && !isopat(at + 1, '=') && p->n &&
        (isopat(at + 1, '(') || isopat(at + 1, '[') || isopat(at + 1, '{'))) {
        at++;
        return parse_macro(p->s[p->n - 1], t);
    }
    if (p->n == 1 && !p->ga[0] && !p->self && !p->root && (n = var_node(p->s[0], pos)) != NULL) return n;
    if (isop('{') && !nostruct && !p->self) return struct_literal(p);
    if (isop('{') && !p->self && p->n && isupper((u8)p->s[p->n - 1]->s[0]) && T[at + 1].t == TK_NAME &&
        isopat(at + 2, ':') && !isopat(at + 3, ':') && nostruct && isopat((int)T[at].v.i + 1, '{'))
        syntax_error(T[at].line, T[at].col, "struct literals are not allowed here");
    return path_node(p);
}

static int start_of(struct node *n)  // where an expression begins

{
    while ((n->op == E_FIELD || n->op == E_INDEX || n->op == E_METHOD || n->op == E_CALL || n->op == E_TRY) && n->a)
        n = n->a;
    return n->line;
}

static struct node *parse_postfix(struct node *n) {
    for (;;) {
        struct tok *t = &T[at];
        int pos = POS(t);
        if (accept('?')) n = bin(E_TRY, n, NULL, pos);
        else if (accept('(')) {
            struct node *c = mknode(E_CALL, n->line);
            c->a = n;
            n = list_until(c, ')');
        } else if (accept('[')) {
            struct node *i = mknode(E_INDEX, start_of(n));
            bool old = nostruct;
            i->col = pos;  // rustc blames the bracket, but for arrays and slices the whole expression
            nostruct = false;
            i->a = n, i->b = parse_expr();
            nostruct = old;
            expect(']');
            n = i;
        } else if (accept('.')) {
            t = &T[at], pos = POS(t);
            if (t->t == TK_NUM) {
                struct node *f = mknode(E_FIELD, pos);
                at++;
                f->a = n, f->s = internf("%d", (int)t->v.i), n = f;
                continue;
            }
            if (isname(N_await))
                syntax_error(t->line, t->col, "`await` is not a part of Micro Rust: rustc, the full tool, knows it");
            if (t->t != TK_NAME && T[at].t != TK_OP) unexpected("");
            struct sym *s = expect_name();
            struct type **ga = NULL;
            int nga = 0;
            if (isop(SCOPE_OP) && isopat(at + 1, '<')) at += 2, ga = parse_args(&nga);
            if (accept('(')) {
                struct node *m = mknode(E_METHOD, pos);
                m->a = n, m->s = s;
                if (ga) m->d = call_info(ga, nga);
                n = list_until(m, ')');
            } else {
                struct node *f = mknode(E_FIELD, pos);
                f->a = n, f->s = s, n = f;
            }
        } else return n;
    }
}

static struct node *parse_unary(void) {
    struct tok *t = &T[at];
    int pos = POS(t);
    struct node *n, *a;
    if (accept('-')) {
        a = parse_unary();
        if (a->op == E_CONST && IS_NUM(a->v) && a->v.t != T_CHAR) {
            a->v = IS_FLT(a->v) ? (val){ .t = a->v.t, .d = -a->v.d } : mk(a->v.t, (i64)(0 - a->v.u)), a->line = pos;
            return a;
        }
        return bin(E_NEG, a, NULL, pos);
    }
    if (accept('!')) return bin(E_NOT, parse_unary(), NULL, pos);
    if (accept('*')) return bin(E_DEREF, parse_unary(), NULL, pos);
    if (isop('&') || isop(OP2('&', '&'))) {
        bool two = T[at++].id != '&';
        if (isname(N_raw) && (isnameat(at + 1, N_const) || isnameat(at + 1, N_mut))) at++, acceptn(N_const);
        bool mut = acceptn(N_mut);
        n = bin(E_ADDR, parse_unary(), NULL, pos);
        n->q = mut;
        return two ? bin(E_ADDR, n, NULL, pos) : n;
    }
    n = parse_postfix(parse_primary());
    return n;
}

static struct node *parse_cast(void) {
    struct node *n = parse_unary();
    while (isname(N_as)) {
        int pos = n->line;
        at++;
        n = bin(E_CAST, n, NULL, pos);
        n->ty = parse_type();
    }
    return n;
}

static int binary(int *prec, int *len)  // the operator at T[at]

{
    struct tok *t = &T[at];
    *len = 1;
    if (t->t != TK_OP) return 0;
    switch (t->id) {
    case '*': *prec = 10; return E_MUL;
    case '/': *prec = 10; return E_DIV;
    case '%': *prec = 10; return E_MOD;
    case '+': *prec = 9; return E_ADD;
    case '-': *prec = 9; return E_SUB;
    case OP2('<', '<'): *prec = 8; return E_SHL;
    case '>':
        if (isopat(at + 1, '>') && !T[at + 1].spc) return *prec = 8, *len = 2, E_SHR;
        if (isopat(at + 1, OP2('>', '=')) && !T[at + 1].spc) return 0;  // ">>="
        *prec = 4;
        return E_GT;
    case '&': *prec = 7; return E_BAND;
    case '^': *prec = 6; return E_BXOR;
    case '|': *prec = 5; return E_BOR;
    case '<': *prec = 4; return E_LT;
    case OP2('<', '='): *prec = 4; return E_LE;
    case OP2('>', '='): *prec = 4; return E_GE;
    case OP2('=', '='): *prec = 4; return E_EQ;
    case OP2('!', '='): *prec = 4; return E_NE;
    case OP2('&', '&'): *prec = 3; return E_AND;
    case OP2('|', '|'): *prec = 2; return E_OR;
    }
    return 0;
}

static struct node *parse_bin(int min) {
    struct node *n = parse_cast();
    int op, prec, len;
    while ((op = binary(&prec, &len)) != 0 && prec >= min) {
        int line = T[at].line, col = T[at].col;
        at += len;
        struct node *b = parse_bin(prec + 1);
        if (prec == 4 && n->op >= E_LT && n->op <= E_NE && !n->lin)
            syntax_error(line, col, "comparison operators cannot be chained");
        if (n->op == E_CONST && b->op == E_CONST && IS_NUM(n->v) && IS_NUM(b->v) && op == E_DIV && b->v.i == 0 &&
            IS_INT(b->v)) {}
        n = bin(op, n, b, n->line);
    }
    return n;
}

static struct node *parse_range(void) {
    int pos = POS(&T[at]);
    struct node *a = NULL, *n;
    if (!isop(OP2('.', '.')) && !isop(OP3('.', '.', '='))) {
        a = parse_bin(2);
        if (!isop(OP2('.', '.')) && !isop(OP3('.', '.', '='))) return a;
        pos = a->line;
    }
    n = mknode(E_RANGE, pos);
    bool incl = T[at++].id != OP2('.', '.');
    n->a = a;
    if (!expr_ends() && !isop('=')) n->b = parse_bin(2);
    if (incl && !n->b) syntax_error(T[at].line, T[at].col, "inclusive range with no end");
    n->q = (u8)((a ? 1 : 0) | (n->b ? 2 : 0) | (incl ? 4 : 0));
    return n;
}

static struct node *parse_expr(void) {
    struct node *a = parse_range();
    struct tok *t = &T[at];
    int op = 0, len = 1;
    if (t->t != TK_OP) return a;
    if (accept('=')) {
        struct node *n = bin(a->op == E_TUPLE || a->op == E_ARRAY || a->op == E_STRUCT ||
                    (a->op == E_CALL && a->a->op == E_NAME) || a->op == E_PANY
                ? E_SETN
                : E_SET,
            a, NULL, a->line);
        n->b = parse_expr();
        return n;
    }
    switch (t->id) {
    case OP2('+', '='): op = E_ADD; break;
    case OP2('-', '='): op = E_SUB; break;
    case OP2('*', '='): op = E_MUL; break;
    case OP2('/', '='): op = E_DIV; break;
    case OP2('%', '='): op = E_MOD; break;
    case OP2('&', '='): op = E_BAND; break;
    case OP2('|', '='): op = E_BOR; break;
    case OP2('^', '='): op = E_BXOR; break;
    case OP3('<', '<', '='): op = E_SHL; break;
    case '>':
        if (isopat(at + 1, OP2('>', '=')) && !T[at + 1].spc) op = E_SHR, len = 2;
    }
    if (!op) return a;
    at += len;
    struct node *n = bin(E_OPSET, a, parse_expr(), a->line);
    n->q = (u8)op;
    return n;
}

// ---- statements ---------------------------------------------------------------------------------
static struct node *parse_let(void) {
    int pos = POS(&T[at]), pb = patbase, base = C->nv;
    at++;
    patbase = base;
    struct node *p = parse_pat(), *n, *init = NULL, *other = NULL;
    struct type *ty = accept(':') ? parse_type() : NULL;
    struct hidden h;
    patbase = pb;
    hide(&h, base);
    if (accept('=')) {
        init = parse_expr();
        if (acceptn(N_else)) other = parse_block();
    }
    show(&h);
    if (!accept(';')) unexpected(init ? "`;`" : "one of `:`, `;`, or `=`");
    if (p->op == E_PBIND && !p->a && !p->q && !other)
        n = mknode(E_DECL, pos), n->slot = p->slot, n->s = p->s, n->w = p->w;
    else n = mknode(E_DECLN, pos), n->c = p, n->b = other;
    n->a = init, n->ty = ty;
    return n;
}

static bool item_start(void) {
    struct tok *t = &T[at], *k = t + 1;
    if (t->t != TK_NAME) return false;
    switch (t->id) {
    case N_pub:
    case N_fn:
    case N_struct:
    case N_enum:
    case N_trait:
    case N_impl:
    case N_mod:
    case N_use:
    case N_type:
    case N_extern: return true;
    case N_const: return !isopat(at + 1, '{');
    case N_static: return k->t == TK_NAME && k->id != N_move;
    case N_unsafe:
        return k->t == TK_NAME && (k->id == N_fn || k->id == N_impl || k->id == N_trait || k->id == N_extern);
    case N_async: return k->t == TK_NAME && k->id == N_fn;
    case N_macro_rules: return isopat(at + 1, '!');
    case N_thread_local: return isopat(at + 1, '!');
    case N_union: return k->t == TK_NAME && isopat(at + 2, '{');
    }
    return false;
}

static void parse_item(struct attrs a);

struct stmts {
    struct node *n, **tail;
};

static void add_stmt(struct stmts *s, struct node *n) { *s->tail = n, s->tail = &n->next; }
static void parse_stmts(struct stmts *s)  // up to "}" or the end; a last expression without ";" becomes n->b

{
    while (!isop('}') && T[at].t != TK_END) {
        if (accept(';')) continue;
        struct attrs a = attributes();
        if (item_start()) {
            parse_item(a);
            continue;
        }
        if (isname(N_let)) {
            add_stmt(s, parse_let());
            continue;
        }
        struct tok *t = &T[at];
        if (t->t == TK_NAME && isopat(at + 1, '!') &&
            (isopat(at + 2, '(') || isopat(at + 2, '{') || isopat(at + 2, '['))) {
            struct macro *m = find_macro(t->s);
            int after = (int)T[at + 2].v.i + 1;
            // its statements belong to this block
            if (m && (isopat(after, ';') || isopat(after, '}') || T[after].t == TK_END || T[after].bol) &&
                !isopat(after, '.') && !isopat(after, '?')) {
                at += 2;
                struct tokens x = expand(m);
                struct input old = enter(x.t, x.n);
                parse_stmts(s);
                if (T[at].t != TK_END) unexpected("");
                leave_input(old), mdepth--;
                bool semi = accept(';');
                if (s->n->b && (semi || !(isop('}') || T[at].t == TK_END))) add_stmt(s, s->n->b), s->n->b = NULL;
                continue;
            }
        }
        struct node *e;
        bool brace = t->t == TK_LIFE || isop('{') ||
            (t->t == TK_NAME &&
                (t->id == N_if || t->id == N_match || t->id == N_loop || t->id == N_while || t->id == N_for ||
                    t->id == N_unsafe));
        if (brace) {
            e = parse_primary();
            if (isop('.') || isop('?')) {  // "match … { }.method()"
                e = parse_postfix(e);
                brace = false;
            } else if (accept(';')) {
                add_stmt(s, e);
                continue;
            }
        } else if (t->t == TK_NAME && isopat(at + 1, '!') && isopat(at + 2, '{')) e = parse_primary(), brace = true;
        else e = parse_expr();
        if (isop('}') || T[at].t == TK_END) {
            s->n->b = e;
            return;
        }
        if (!brace && !accept(';')) {
            struct tok *k = &T[at], *p = &T[at - 1];
            if (k->bol)
                syntax_error(p->line, p->col + p->len, "expected `;`, found `%.*s`", k->t == TK_END ? 5 : k->len,
                    k->t == TK_END ? "<eof>" : k->p);
            unexpected("one of `.`, `;`, `?`, `}`, or an operator");
        }
        add_stmt(s, e);
    }
}

struct node *stmts_node(int pos)  // what a macro gave, as an expression

{
    struct scope sc = open_scope();
    struct stmts s = { mknode(E_BLOCK, pos), NULL };
    s.tail = &s.n->a;
    parse_stmts(&s);
    if (T[at].t != TK_END) unexpected("");
    close_scope(sc);
    if (!s.n->a && s.n->b) return s.n->b;
    return s.n;
}

static struct node *parse_block(void) {
    struct tok *t = &T[at];
    if (accept(OPEN)) {
        struct node *n = parse_block();
        expect(SHUT);
        return n;
    }
    struct stmts s = { mknode(E_BLOCK, POS(t)), NULL };
    struct scope sc = open_scope();
    struct rmod *old = M;
    struct macro *ms = macros;
    bool ns = nostruct;
    s.tail = &s.n->a, nostruct = false;
    if (!accept('{')) unexpected("`{`");
    if (t->byte) M = mem(sizeof *M), M->up = old, M->block = true;
    parse_stmts(&s);
    expect('}');
    M = old, macros = ms, nostruct = ns;
    close_scope(sc);
    return s.n;
}

// ---- items --------------------------------------------------------------------------------------
static struct func *parse_fn(void)  // behind "fn"

{
    int pos = POS(&T[at]);
    struct sym *s = expect_name();
    struct func *fn = new_func(s, pos);
    struct rfn *r = fn->lang = mem(sizeof *r);
    fn->lib = in_lib;
    struct generics *up = G, *g = parse_generics();
    struct fctx *c = malloc(sizeof *c);
    struct param ps[40];
    int from[40], n = 0;
    if (!c) out_of_memory();
    fctx_push(c, fn);
    c->closed = true;
    r->g = g, r->m = M, r->nga = g->n;
    fn->tp = g->tp, fn->ntp = g->n, fn->stat = fn->noself = 1;
    expect('(');
    attributes();
    int i = at;
    bool ref = isopat(i, '&');
    if (ref) i++;
    if (ref && T[i].t == TK_LIFE) i++;
    bool mut = isnameat(i, N_mut);
    if (mut) i++;
    if (isnameat(i, N_self) && !isopat(i + 1, SCOPE_OP)) {
        at = i + 1;
        fn->stat = fn->noself = 0;
        fn->selfref = ref ? mut ? 2 : 1 : 0, r->selfmut = mut && !ref;
        if (accept(':')) {
            r->self = parse_type();
            if (r->self->k == TY_REF) fn->selfref = r->self->mut ? 2 : 1;
        }
        accept(',');
    }
    while (!isop(')')) {
        if (n == LEN(ps)) unexpected("fewer parameters");
        attributes();
        mut = isname(N_mut) && T[at + 1].t == TK_NAME;
        ps[n] = (struct param){ .mut = mut }, from[n] = -1;
        if (T[at + mut].t == TK_NAME && isopat(at + mut + 1, ':') && T[at + mut].id != N__)
            at += mut, ps[n].name = T[at++].s;
        else {
            from[n] = at, ps[n].name = internf("(arg %d)", n);
            while (!isop(':') && T[at].t != TK_END) isop('(') || isop('[') || isop('{') ? skip_group() : (void)at++;
        }
        if (!isop(':')) unexpected("one of `:`, `@`, or `|`");
        at++;
        ps[n].ty = parse_type();
        ps[n].slot = declare(ps[n].name, ps[n].ty, false);
        n++;
        if (!accept(',')) break;
    }
    expect(')');
    if (accept(ARROW_OP)) r->ret = parse_type();
    parse_where();
    fn->np = fn->nreq = n, fn->ps = mem((n + 1) * sizeof *fn->ps), r->pty = mem((n + 1) * sizeof *r->pty);
    for (int k = 0; k < n; k++) fn->ps[k] = ps[k], r->pty[k] = ps[k].ty;
    if (isop('{')) {
        struct node *pre = NULL, **t = &pre;
        int here = at;
        for (int k = 0; k < n; k++)
            if (from[k] >= 0) {
                at = from[k];
                struct node *d = mknode(E_DECLN, POS(&T[at]));
                int pb = patbase;
                patbase = C->nv;
                d->c = parse_pat();
                patbase = pb;
                d->a = mknode(E_LREF, d->line), d->a->slot = ps[k].slot;
                *t = d, t = &d->next;
            }
        at = here;
        bool ns = nostruct;
        nostruct = false;
        fn->body = parse_block();
        nostruct = ns;
        if (pre) {
            struct node *b = mknode(E_BLOCK, fn->body->line);
            b->a = pre, b->b = fn->body, fn->body = b;
        }
        fn->expr = 1;
        static int cap;
        if (nrfns == cap) rfns = realloc(rfns, (cap = cap * 2 + 128) * sizeof *rfns);
        rfns[nrfns++] = fn;
    } else {
        if (!accept(';')) unexpected("one of `->`, `where`, `{`, or `;`");
        fn->abstr = 1;
    }
    fctx_pop();
    free(c);
    G = up;
    return fn;
}

// behind the "=": the value is worked out when it is needed
static struct field *parse_const(struct sym *s, struct type *ty, int pos, bool isconst) {
    struct field *f = mem(sizeof *f);
    struct func *fn = new_func(s, pos);
    struct rfn *r = fn->lang = mem(sizeof *r);
    fn->lib = in_lib;
    struct fctx *c = malloc(sizeof *c);
    if (!c) out_of_memory();
    fctx_push(c, fn);
    c->closed = true;
    r->g = G, r->m = M, r->ret = ty;
    fn->stat = fn->expr = 1;
    fn->body = parse_expr();
    fctx_pop();
    free(c);
    static int cap;
    if (nrfns == cap) rfns = realloc(rfns, (cap = cap * 2 + 128) * sizeof *rfns);
    rfns[nrfns++] = fn;
    f->name = s, f->ty = ty, f->isconst = isconst, f->line = pos, f->stat = 1;
    f->init = mknode(E_CALL, pos), f->init->p = fn, f->init->q = 1;
    return f;
}

static void parse_fields(struct cls *c)  // T[at] is "(" or "{"

{
    struct rcls *r = RC(c);
    if (accept('(')) {
        r->shape = 1;
        while (!isop(')')) {
            attributes(), visibility();
            struct type *t = parse_type();
            add_field(c, internf("%d", c->nf), t, false, T[at].line);
            if (!accept(',')) break;
        }
        expect(')');
    } else {
        expect('{');
        r->shape = 2;
        while (!isop('}')) {
            attributes(), visibility();
            struct sym *s = expect_name();
            int line = POS(&T[at - 1]);
            for (int i = 0; i < c->nf; i++)
                if (c->f[i].name == s)
                    syntax_error(T[at - 1].line, T[at - 1].col, "field `%s` is already declared", s->s);
            expect(':');
            struct type *t = parse_type();
            add_field(c, s, t, false, line);
            if (!accept(',')) break;
        }
        expect('}');
    }
}

static void own_type(struct cls *c, struct generics *g)  // what Self is: the name with its own parameters

{
    if (!g->n) {
        g->self = c->self;
        return;
    }
    struct type *a[24];
    for (int i = 0; i < g->n; i++) {
        struct rpath *p = mem(sizeof *p);
        p->m = M, p->g = g, p->n = 1, p->s[0] = g->tp[i].name;
        a[i] = path_type(p);
    }
    struct type *t = mktype(TY_NAME);
    t->name = c->name, t->c = c, t->narg = g->n, t->arg = mem(g->n * sizeof *t->arg);
    memcpy(t->arg, a, g->n * sizeof *a);
    g->self = add_type(t);
}

static void parse_file(struct sym *s, struct tok *t);

static void parse_use(struct rpath *pre) {
    struct rpath *p = mem(sizeof *p);
    if (pre) *p = *pre;
    else p->m = M, p->pos = POS(&T[at]), p->root = accept(SCOPE_OP);
    p->pos = POS(&T[at]);
    for (;;) {
        if (accept('*')) {
            struct item *i = add_item(M, intern("*", 1), D_USE, NULL);
            i->path = p, i->glob = 1;
            return;
        }
        if (accept('{')) {
            while (!isop('}')) {
                parse_use(p);
                if (!accept(',')) break;
            }
            expect('}');
            return;
        }
        if (p->n == LEN(p->s)) unexpected("a shorter path");
        p->pos = POS(&T[at]);
        p->s[p->n++] = expect_name();
        if (!accept(SCOPE_OP)) break;
    }
    if (p->n > 1 && p->s[p->n - 1]->id == N_self) p->n--;  // use a::{self, b}
    struct sym *s = p->s[p->n - 1];
    if (acceptn(N_as)) {
        if (acceptn(N__)) s = intern("(trait)", 7);
        else s = expect_name();
    } else if (p->n == 1 && !p->root) return;  // "use name;" adds nothing
    add_item(M, s, D_USE, NULL)->path = p;
}

static bool has_item(struct sym *s, int kind) {
    for (struct item *i = M->items; i; i = i->next)
        if (i->name == s && i->kind == kind) return true;
    return false;
}

static void parse_item(struct attrs a) {
    visibility();
    struct tok *t = &T[at];
    int pos = POS(t), i = at;
    if (a.skip) {  // tests are not run
        while (!isop('{') && !isop(';') && T[at].t != TK_END) isop('(') || isop('[') ? skip_group() : (void)at++;
        isop('{') ? skip_group() : (void)at++;
        return;
    }
    while (T[i].t == TK_NAME &&
        (T[i].id == N_const || T[i].id == N_unsafe || T[i].id == N_async || T[i].id == N_extern) &&
        T[i + 1].t != TK_OP) {
        if (T[i].id == N_async && isnameat(i + 1, N_fn))
            syntax_error(T[i].line, T[i].col, "`async` is not a part of Micro Rust: rustc, the full tool, knows it");
        i++;
        if (T[i].t == TK_STR) i++;
        if (isnameat(i, N_fn) || isnameat(i, N_trait) || isnameat(i, N_impl)) {
            at = i;
            break;
        }
    }
    if (acceptn(N_fn)) {
        struct tok *nt = &T[at];
        if (has_item(nt->s, D_FN)) syntax_error(nt->line, nt->col, "the name `%s` is defined multiple times", nt->s->s);
        struct func *fn = parse_fn();
        if (fn->abstr) syntax_error(nt->line, nt->col, "free function without a body");
        add_item(M, fn->name, D_FN, fn);
        return;
    }
    if (acceptn(N_struct) || acceptn(N_union)) {
        struct sym *s = expect_name();
        if (has_item(s, D_CLS))
            syntax_error(T[at - 1].line, T[at - 1].col, "the name `%s` is defined multiple times", s->s);
        struct cls *c = rclass(s, C_CLASS);
        struct generics *up = G, *g = parse_generics();
        c->line = pos, c->derive = a.derive;
        add_item(M, s, D_CLS, c);
        RC(c)->g = g, c->tp = g->tp, c->ntp = g->n;
        own_type(c, g);
        parse_where();
        if (isop('(')) parse_fields(c), parse_where(), expect(';');
        else if (isop('{')) parse_fields(c);
        else if (!accept(';')) unexpected("`where`, `{`, `(`, or `;` after struct name");
        G = up;
        return;
    }
    if (acceptn(N_enum)) {
        struct sym *s = expect_name();
        struct cls *c = rclass(s, C_ENUM);
        struct generics *up = G, *g = parse_generics();
        c->line = pos, c->derive = a.derive;
        add_item(M, s, D_CLS, c);
        RC(c)->g = g, c->tp = g->tp, c->ntp = g->n;
        own_type(c, g);
        parse_where();
        expect('{');
        while (!isop('}')) {
            struct attrs va = attributes();
            struct cls *v = rclass(expect_name(), C_VARIANT);
            v->super = c, v->derive = a.derive, v->line = POS(&T[at - 1]), v->tp = g->tp, v->ntp = g->n;
            RC(v)->g = g, RC(v)->dflt = va.dflt;
            if (isop('(') || isop('{')) parse_fields(v);
            if (accept('=')) {
                struct field *f = parse_const(v->name, NULL, POS(&T[at]), true);
                RC(v)->discx = f->init;
            }
            c->nconsts++;
            if (!accept(',')) break;
        }
        expect('}');
        G = up;
        return;
    }
    if (acceptn(N_trait)) {
        struct sym *s = expect_name();
        struct cls *c = rclass(s, C_IFACE);
        struct generics *up = G, *g = parse_generics();
        c->line = pos;
        add_item(M, s, D_CLS, c);
        RC(c)->g = g, c->tp = g->tp, c->ntp = g->n;
        g->trait = c, g->self = NULL;
        if (accept(':')) {
            parse_bounds();
            RC(c)->nb = nbounds, RC(c)->bounds = mem((nbounds + 1) * sizeof(struct type *));
            memcpy(RC(c)->bounds, bounds, nbounds * sizeof *bounds);
        }
        parse_where();
        expect('{');
        while (!isop('}')) {
            attributes(), visibility();
            while (isname(N_unsafe) || (isname(N_const) && isnameat(at + 1, N_fn)) || isname(N_async)) at++;
            if (acceptn(N_fn)) {
                struct func *fn = parse_fn();
                fn->trait = s;
                add_method(c, fn);
            } else if (acceptn(N_const)) {
                struct sym *k = expect_name();
                int kp = POS(&T[at - 1]);
                expect(':');
                struct type *ty = parse_type();
                struct item *it = mem(sizeof *it);
                *it = (struct item){ .next = RC(c)->assoc, .name = k, .kind = D_CONST, .ty = ty, .in = M };
                if (accept('=')) it->p = parse_const(k, ty, kp, true);
                RC(c)->assoc = it;
                expect(';');
            } else if (acceptn(N_type)) {
                struct sym *k = expect_name();
                struct generics *u = G;
                parse_generics();
                if (accept(':')) parse_bounds();
                parse_where();
                struct item *it = mem(sizeof *it);
                *it = (struct item){ .next = RC(c)->assoc, .name = k, .kind = D_TYPE, .in = M };
                if (accept('=')) it->ty = parse_type();
                RC(c)->assoc = it;
                G = u;
                expect(';');
            } else unexpected("one of `const`, `fn`, `type`, or `}`");
        }
        at++;
        G = up;
        return;
    }
    if (acceptn(N_impl)) {
        struct impl *im = mem(sizeof *im);
        struct generics *up = G, *g = parse_generics();
        bool no = accept('!');
        im->pos = POS(&T[at]);
        im->target = parse_type();
        if (acceptn(N_for)) im->trait = im->target, im->target = parse_type();
        im->g = g, im->m = M, g->self = im->target, g->trait = NULL;
        parse_where();
        expect('{');
        struct func **e = &im->fns;
        while (!isop('}')) {
            struct attrs fa = attributes();
            visibility();
            while (isname(N_unsafe) || (isname(N_const) && (isnameat(at + 1, N_fn) || isnameat(at + 1, N_unsafe))) ||
                isname(N_default))
                at++;
            if (isname(N_async))
                syntax_error(
                    T[at].line, T[at].col, "`async` is not a part of Micro Rust: rustc, the full tool, knows it");
            if (acceptn(N_fn)) {
                struct tok *nt = &T[at];
                struct func *fn = parse_fn();
                if (fn->abstr) syntax_error(nt->line, nt->col, "associated function in `impl` without body");
                for (struct func *f = im->fns; f; f = f->next)
                    if (f->name == fn->name)
                        syntax_error(nt->line, nt->col, "duplicate definitions with name `%s`", fn->name->s);
                if (!fa.skip) *e = fn, e = &fn->next;
            } else if (acceptn(N_const)) {
                struct sym *k = expect_name();
                int kp = POS(&T[at - 1]);
                expect(':');
                struct type *ty = parse_type();
                expect('=');
                struct item *it = mem(sizeof *it);
                *it = (struct item){
                    .next = im->assoc, .name = k, .kind = D_CONST, .p = parse_const(k, ty, kp, true), .ty = ty, .in = M
                };
                im->assoc = it;
                expect(';');
            } else if (acceptn(N_type)) {
                struct sym *k = expect_name();
                struct generics *u = G;
                parse_generics();
                expect('=');
                struct item *it = mem(sizeof *it);
                *it = (struct item){ .next = im->assoc, .name = k, .kind = D_TYPE, .ty = parse_type(), .in = M };
                im->assoc = it;
                G = u;
                parse_where();
                expect(';');
            } else if (T[at].t == TK_NAME && isopat(at + 1, '!') && find_macro(T[at].s))
                syntax_error(
                    T[at].line, T[at].col, "macros between the functions of an `impl` are not a part of Micro Rust");
            else unexpected("one of `const`, `fn`, `type`, or `}`");
        }
        at++;
        G = up;
        if (!no) *impl_end = im, impl_end = &im->next;
        return;
    }
    if (acceptn(N_mod)) {
        struct tok *nt = &T[at];
        struct sym *s = expect_name();
        struct rmod *m = mem(sizeof *m), *old = M;
        m->name = s, m->up = M;
        add_item(M, s, D_MOD, m);
        M = m;
        if (accept('{')) {
            struct macro *ms = macros;
            parse_items(false);
            expect('}');
            macros = ms;
        } else {
            expect(';');
            parse_file(s, nt);
        }
        M = old;
        return;
    }
    if (acceptn(N_use)) {
        parse_use(NULL);
        expect(';');
        return;
    }
    if (acceptn(N_const) || acceptn(N_static)) {
        bool con = t->id == N_const;
        acceptn(N_mut);
        struct sym *s = T[at].t == TK_NAME ? T[at].s : NULL;
        int kp = POS(&T[at]);
        expect_name();
        if (!accept(':')) syntax_error(T[at].line, T[at].col, "missing type for `%s` item", con ? "const" : "static");
        struct type *ty = parse_type();
        if (!accept('=')) syntax_error(T[at].line, T[at].col, "free %s item without body", con ? "constant" : "static");
        add_item(M, s, D_CONST, parse_const(s, ty, kp, con));
        expect(';');
        return;
    }
    if (acceptn(N_type)) {
        struct sym *s = expect_name();
        struct generics *up = G, *g = parse_generics();
        parse_where();
        expect('=');
        struct item *it = add_item(M, s, D_TYPE, NULL);
        it->g = g, it->ty = parse_type();
        G = up;
        expect(';');
        return;
    }
    if (acceptn(N_extern)) {
        if (acceptn(N_crate)) {
            while (!isop(';')) at++;
            at++;
            return;
        }
        syntax_error(t->line, t->col, "`extern` blocks are not a part of Micro Rust: rustc, the full tool, knows them");
    }
    if (isname(N_macro_rules)) {
        parse_macro_rules(a);
        return;
    }
    if (isname(N_thread_local) && isopat(at + 1, '!')) {
        at += 2;
        int end = (int)T[at].v.i;
        for (at++; at < end;) {
            attributes(), visibility();
            if (!acceptn(N_static)) unexpected("`static`");
            struct sym *s = expect_name();
            int kp = POS(&T[at - 1]);
            expect(':');
            struct type *ty = parse_type();
            expect('=');
            acceptn(N_const);
            add_item(M, s, D_CONST, parse_const(s, ty, kp, false));
            if (!accept(';')) break;
        }
        at = end + 1;
        accept(';');
        return;
    }
    if (t->t == TK_NAME && isopat(at + 1, '!') && find_macro(t->s)) {  // a macro that gives items
        struct macro *m = find_macro(t->s);
        at += 2;
        struct tokens x = expand(m);
        struct input old = enter(x.t, x.n);
        parse_items(false);
        leave_input(old), mdepth--;
        accept(';');
        return;
    }
    if (t->t == TK_NAME && t->id == N_let) syntax_error(t->line, t->col, "expected item, found keyword `let`");
    syntax_error(t->line, t->col, "expected item, found `%.*s`", t->len, t->p);
}

static void parse_items(bool file) {
    while (T[at].t != TK_END && !isop('}')) {
        if (accept(';')) continue;
        struct attrs a = attributes();
        if (T[at].t == TK_END || isop('}')) break;
        parse_item(a);
    }
    if (file && T[at].t != TK_END) unexpected("item");
}

static void lex_apart(const char *text)  // new tokens in T; the caller keeps the old ones

{
    extern void lex_reset(void);
    lex_reset();
    lex(text);
    prepare();
}

static void parse_file(struct sym *s, struct tok *t)  // mod name;

{
    char dir[600], path[1000];
    struct rmod *m = M->up;
    int line = t->line, col = t->col;
    snprintf(dir, sizeof dir, "%s", file_name);
    char *sl = strrchr(dir, '/');
    if (sl) sl[1] = 0;
    else dir[0] = 0;
    (void)m;
    FILE *f = NULL;
    for (int i = 0; i < 2 && !f; i++) {
        snprintf(path, sizeof path, i ? "%s%s/mod.rs" : "%s%s.rs", dir, s->s);
        f = fopen(path, "r");
    }
    if (!f) syntax_error(line, col, "file not found for module `%s`", s->s);
    struct str *o = str_room(8000);
    char b[4096];
    for (size_t k; (k = fread(b, 1, sizeof b, f)) > 0;) str_add(o, b, (int)k);
    fclose(f);
    struct input old = { T, at, ntok };
    const char *fn = file_name, *src = source;
    char *keep = mem(strlen(path) + 1);
    strcpy(keep, path);
    char *text = mem(o->len + 1);
    memcpy(text, o->s, o->len);
    file_name = keep, source = text;
    lex_apart(text);
    parse_items(true);
    file_name = fn, source = src;
    leave_input(old);
}

// ---- all of it ----------------------------------------------------------------------------------
__asm__(
    ".section .rodata\n.globl rust_prelude\nrust_prelude:\n\t.incbin \"user/micro/prelude.rs\"\n\t.byte 0\n.previous\n");
extern const char rust_prelude[];
void rust_builtins(void);
extern u8 tag_size[];

void rust_parse(void) {
    tag_size[T_CHAR] = 4;
    for (int i = 0; i < ntok; i++)  // does the program look at the end of life of its values?
        if (T[i].t == TK_NAME) {
            switch (T[i].id) {
            case N_Drop:
            case N_strong_count:
            case N_weak_count:
            case N_Weak:
            case N_upgrade:
            case N_Mutex:
            case N_RwLock:
            case N_try_borrow:
            case N_try_borrow_mut:
            case N_try_unwrap:
            case N_make_mut: raii = true; break;
            case N_get_mut:
                if (i > 1 && isopat(i - 1, SCOPE_OP) && (isnameat(i - 2, N_Rc) || isnameat(i - 2, N_Arc))) raii = true;
            }
        }
    struct input prog = { T, 0, ntok };
    const char *src = source, *name = file_name;
    static struct fctx outside;  // sizes and constants outside of functions
    static struct func nobody;
    fctx_push(&outside, &nobody);
    outside.closed = true;
    root = mem(sizeof *root), stdmod = mem(sizeof *stdmod);
    root->name = intern("crate", 5), stdmod->name = intern("std", 3);
    rust_builtins();
    M = stdmod, source = rust_prelude, file_name = "the library";
    lex_apart(rust_prelude);
    parse_items(true);
    C_reverse = lib_cls("Reverse"), C_cow = lib_cls("Cow");
    for (struct item *i = stdmod->items; i; i = i->next)
        if (i->kind == D_MOD && i->name == intern("fmt", 3))
            C_fmterr = find_item(i->p, intern("Error", 5), false, false)->p;
    M = root, source = src, file_name = name, in_lib = false;
    leave_input(prog);
    prepare();
    parse_items(true);
    link_all();
}
