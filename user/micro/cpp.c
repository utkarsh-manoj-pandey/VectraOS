// SPDX-License-Identifier: GPL-3.0-or-later
// Micro C++, part 1: reads declarations and statements. Names are looked up while reading, as the language wants it;
// the bodies of member functions are read behind their class. Templates stay as they are and get their types when they
// are used (cpprun.c).
#include "cpp.h"

struct cls *CUR, *cpp_global, *cpp_std;
struct tps *TP;
struct dcl *LOC;
int no_gt, pack_seen;
struct node *last_pack;
struct sym *last_tpack;
struct type *t_auto;
static struct tps *own_tp;  // the template<…> in front of what is being read
struct node *own_where;     // the constraint of the template that is being read

// ---- names in namespaces and classes ------------------------------------------------------------
static struct dcl *dtab[4096];

static u32 dhash(const struct cls *in, const struct sym *s) {
    return ((u32)((u64)in >> 4) * 31 ^ (u32)((u64)s >> 4)) % LEN(dtab);
}

struct dcl *find_in(struct cls *in, struct sym *s) {
    for (struct dcl *d = dtab[dhash(in, s)]; d; d = d->next)
        if (d->s == s && d->in == in) return d;
    return NULL;
}

struct dcl *new_dcl(int kind, struct cls *in, struct sym *s) {
    struct dcl *d = mem(sizeof *d), **h = &dtab[dhash(in, s)];
    d->kind = (u8)kind, d->s = s, d->in = in, d->next = *h, *h = d;
    return d;
}

// in the function, or in the class or namespace at hand
static struct dcl *declare_name(int kind, struct sym *s, bool local) {
    if (!local) return new_dcl(kind, CUR, s);
    struct dcl *d = mem(sizeof *d);
    d->kind = (u8)kind, d->s = s, d->lnext = LOC, LOC = d;
    return d;
}

struct dcl *find_member(struct cls *c, struct sym *s) {
    struct dcl *d = find_in(c, s);
    for (int i = 0; i < CC(c)->nbases && !d; i++)
        if (CC(c)->bases[i].c) d = find_member(CC(c)->bases[i].c, s);
    return d;
}

struct dcl *find_space(struct cls *c, struct sym *s, int depth) {
    struct dcl *d = find_in(c, s);
    if (!d && CC(c)->space) d = std_dcl(c, s);
    for (int i = 0; i < CC(c)->nuses && !d && depth < 6; i++) d = find_space(CC(c)->uses[i], s, depth + 1);
    return d;
}

struct dcl *look_name(struct sym *s) {
    for (struct dcl *d = LOC; d; d = d->lnext)
        if (d->s == s) return d;
    for (struct cls *c = CUR; c; c = c->outer) {
        struct dcl *d = c->kind == C_SPACE ? find_space(c, s, 0) : find_member(c, s);
        if (!d && CC(c)->general)
            d = find_member(CC(c)->general, s) && c->name == s ? find_member(CC(c)->general, s) : NULL;
        if (d) return d;
    }
    return std_dcl(NULL, s);  // what the headers of C declare for everybody
}

bool var_visible(struct sym *s) {
    for (struct fctx *c = C; c; c = c->up) {
        for (int i = c->nv - 1; i >= 0; i--)
            if (c->v[i].s == s) return true;
        for (int i = c->ncv - 1; i >= 0; i--)
            if (c->cv[i].s == s) return true;
        if (c->closed) break;
    }
    return false;
}

struct cls *new_cls(struct sym *s, int kind, struct cls *outer) {
    struct cls *c = new_class(s, kind);
    c->lang = mem(sizeof(struct ccls));
    c->outer = outer;
    return c;
}

struct cls *std_space(int sp) {
    static struct cls *t[SP_OTHER + 1];
    static const char *const names[] = { "", "std", "chrono", "ranges", "views", "this_thread", "filesystem", "numbers",
        "placeholders", "literals", "regex_constants", "other" };
    if (!t[sp]) {
        t[sp] = new_cls(intern(names[sp], (int)strlen(names[sp])), C_SPACE,
            sp == SP_STD         ? NULL
                : sp == SP_VIEWS ? std_space(SP_RANGES)
                                 : std_space(SP_STD));
        CC(t[sp])->space = sp;
    }
    return t[sp];
}

struct func *func_new(struct sym *s, int line) {
    struct func *f = new_func(s, line);
    struct cfn *x = mem(sizeof *x);
    f->lang = x, x->scope = CUR, x->tps = TP, x->loc = LOC;
    return f;
}

static struct {
    struct sym *s;
    struct func *fn;
} pools[2048];

struct func *pool_of(struct sym *s) {
    for (u32 h = (u32)((u64)s >> 4) % LEN(pools);; h = (h + 1) % LEN(pools))
        if (pools[h].s == s || !pools[h].s) return pools[h].fn;
}

static void pool_add(struct func *fn) {
    u32 h = (u32)((u64)fn->name >> 4) % LEN(pools);
    while (pools[h].s && pools[h].s != fn->name) h = (h + 1) % LEN(pools);
    pools[h].s = fn->name;
    struct func **p = &pools[h].fn;
    while (*p) p = &FN(*p)->pool;
    *p = fn;
}

// ---- types --------------------------------------------------------------------------------------
static struct type *wrap(int k, struct type *t) {
    struct type *p = mktype(k);
    p->arg = mem(sizeof *p->arg), p->arg[0] = t, p->narg = 1, p->dep = t && t->dep;
    return p;
}

struct type *mk_ptr(struct type *t) { return wrap(TY_PTR, t); }

struct type *mk_ref(struct type *t, bool rval) {
    struct type *p = wrap(TY_REF, t);
    p->rval = rval;
    return p;
}

struct type *mk_arr(struct type *t, struct node *size, i64 n) {
    struct type *p = wrap(TY_ARR, t);
    p->num = n;
    if (size && size->op == E_CONST) p->num = to_i(size->v);
    else if (size) p->size = size, p->dep = 1;
    return p;
}

struct type *mk_num(val v) {
    struct type *p = mktype(TY_NUM);
    v = follow(v);
    p->tag = v.t, p->num = v.i, p->mut = 0;
    if (v.x) p->c = classes[v.x - 1];
    return p;
}

struct type *mk_const(struct type *t) {
    if (t->mut) return t;
    struct type *p = mktype(t->k);
    *p = *t, p->mut = 1, p->hash = 0;
    return p;
}

void typed_nums(struct sym *s, struct cls *c, struct type **a, int n) {
    for (int i = 0; i < n && !(c && i >= c->ntp && !(c->ntp && c->tp[c->ntp - 1].pack)); i++) {
        if (a[i]->k != TY_NUM || a[i]->dep || a[i]->c) continue;
        int tag = 0;
        if (c && c->ntp) {
            struct param *p = &c->tp[MIN(i, c->ntp - 1)];
            if (p->tag == 1 && p->ty && p->ty->k == TY_PRIM) tag = p->ty->tag;
        } else if (!c && s && ((s->id == N_array && i == 1) || s->id == N_bitset || (s->id == N_span && i == 1)))
            tag = T_U64;
        if (tag && a[i]->tag != tag) a[i] = hashed(mk_num(cast_num(num_val(a[i]), tag)));
    }
}

struct type *mk_name(struct sym *s, struct cls *c, struct type **a, int n) {
    struct type *t = named(s);
    t->c = c, t->narg = n;
    if (n) t->arg = mem(n * sizeof *a), memcpy(t->arg, a, n * sizeof *a), typed_nums(s, c, t->arg, n);
    for (int i = 0; i < n; i++) t->dep |= a[i]->dep;
    if (!c && is_type_fn(s->id)) t->dep = 1;
    return t;
}

struct type *mk_member(struct type *t, struct sym *s)  // t::s

{
    struct type *m = mk_name(s, NULL, &t, 1);
    m->boxed = 1, m->dep = 1;
    return m;
}

int skip_bracket(int i)  // behind the bracket that closes the one at i

{
    int d = 0;
    for (; T[i].t != TK_END; i++) {
        if (T[i].t != TK_OP) continue;
        int o = T[i].id;
        if (o == '(' || o == '[' || o == '{') d++;
        else if ((o == ')' || o == ']' || o == '}') && --d == 0) return i + 1;
    }
    return i;
}

static int skip_angle(int i)  // behind the ">" of the "<" at i; i: there is none

{
    int d = 0;
    for (int j = i; T[j].t != TK_END; j++) {
        if (T[j].t != TK_OP) continue;
        int o = T[j].id;
        if (o == '<') d++;
        else if (o == '>') {
            if (!--d) return j + 1;
        } else if (o == '(' || o == '[' || o == '{') j = skip_bracket(j) - 1;
        else if (o == ';' || o == ')' || o == ']' || o == '}' || o == OP2('|', '|')) return i;
    }
    return i;
}

bool targs_follow(int i)  // a "<" behind a name: arguments and not "less than"?

{
    int e = skip_angle(i);
    return e > i &&
        (isopat(e, '(') || isopat(e, DCOLON) || isopat(e, '{') || isopat(e, ')') || isopat(e, ',') || isopat(e, ';') ||
            isopat(e, '>') || isopat(e, OP2('&', '&')));
}

static struct type *tparam(struct sym *s)  // a template parameter that is a type

{
    for (struct tps *e = TP; e; e = e->up)
        for (int i = 0; i < e->n; i++)
            if (e->tp[i].name == s) {
                if (e->tp[i].tag == 1) return NULL;
                struct type *t = named(e->as ? e->as[i] : s);
                t->dep = 1, t->pack = e->tp[i].pack;
                if (t->pack) pack_seen++, last_tpack = t->name;
                return t;
            }
    return NULL;
}

struct type **targs(int *n) {
    struct type *a[64];
    int k = 0, old = no_gt;
    expect('<');
    no_gt = 1;
    while (!isop('>')) {
        struct type *t = NULL;
        if (type_start(at)) {
            int save = at;
            t = type_id();
            if (!isop(',') && !isop('>') && !isop(ELLIPSIS)) at = save, t = NULL;
        }
        if (!t) {
            struct node *e = cond_expr();
            if (e->op == E_CONST && e->v.t != T_PTR) t = mk_num(e->v);
            else t = mktype(TY_NUM), t->size = e, t->dep = 1;
        }
        if (accept(ELLIPSIS)) {
            struct type *p = mktype(t->k);
            *p = *t, p->pack = 1, t = p;
        }
        if (k == LEN(a)) syntax_error(T[at].line, T[at].col, "too many template arguments");
        a[k++] = t;
        if (!accept(',')) break;
    }
    no_gt = old;
    expect('>');
    struct type **r = mem((k + 1) * sizeof *r);
    memcpy(r, a, k * sizeof *a);
    *n = k;
    return r;
}

bool inside_of(struct cls *c)  // is the text at hand in this class?

{
    for (struct cls *o = CUR; o; o = o->outer)
        if (o == c || CC(o)->general == c) return true;
    return false;
}

static struct type *class_ref(struct cls *c)  // behind the name of a class

{
    if (isop('<') && (CC(c)->nown || CC(c)->specs)) {
        int n;
        struct type **a = targs(&n), *t = mk_name(c->name, c, a, n);
        if (c->ntp > CC(c)->nown && n) {  // a template inside of a template
            struct type *b[64];
            memcpy(b, a, n * sizeof *a);
            for (int i = CC(c)->nown; i < c->ntp && n < 60; i++) b[n++] = named(c->tp[i].name), b[n - 1]->dep = 1;
            t = mk_name(c->name, c, b, n);
        }
        return t;
    }
    // the arguments follow from what it is made of
    if (CC(c)->nown && !inside_of(c)) return mk_name(c->name, c, NULL, 0);
    for (struct cls *o = CUR; o; o = o->outer)
        if (CC(o)->general == c) return o->self;
    return c->self;
}

// T of a template replaced by arguments
static struct type *subst(struct type *t, struct param *tp, int ntp, struct type **a, int n) {
    if (!t->dep) return t;
    struct type *b[64];
    for (int i = 0; i < ntp; i++) {
        if (tp[i].pack) {
            struct type *p = mktype(TY_TUPLE);
            p->narg = MAX(n - i, 0), p->arg = p->narg ? a + i : NULL;
            for (int j = 0; j < p->narg; j++) p->dep |= p->arg[j]->dep;
            b[i] = p;
        } else if (i < n) b[i] = a[i];
        else if (tp[i].tag == 1 && tp[i].def) {
            b[i] = mktype(TY_NUM), b[i]->size = tp[i].def, b[i]->dep = 1;
            if (tp[i].def->op == E_CONST) b[i] = mk_num(tp[i].def->v);
        } else b[i] = tp[i].ty && tp[i].tag != 1 ? subst(tp[i].ty, tp, i, b, i) : t_auto;
    }
    return cpp_resolve(t, tenv_get(NULL, NULL, tp, b, ntp));
}

// Reads the name of a type: std::vector<int>, Outer::Inner, T::value_type. want 0: NULL and nothing is read when it is
// no type; 1: T::x is one even without "typename"; 2: only the types in front of the last "::".
static struct type *type_path(int want) {
    int save = at;
    struct cls *in = NULL;
    struct type *t = NULL;
    bool said = acceptn(N_typename), first = true;
    if (accept(DCOLON)) in = cpp_global;
    for (;;) {
        acceptn(N_template);
        if (T[at].t != TK_NAME) goto no;
        struct sym *s = T[at].s;
        struct dcl *d = NULL;
        if (first && !in) {
            if (var_visible(s) && !said) goto no;
            if ((t = tparam(s)) != NULL) {
                at++;
                if (isop('<')) {  // a parameter that is a template
                    int n;
                    struct type **a = targs(&n);
                    t = mk_name(t->name, NULL, a, n), t->dep = 1;
                }
                goto more;
            }
            d = look_name(s);
        } else d = in->kind == C_SPACE ? find_space(in, s, 0) : find_member(in, s);
        if (!d) goto no;
        switch (d->kind) {
        case D_SPACE:
            at++;
            if (!accept(DCOLON)) goto no;
            in = d->c, first = false;
            continue;
        case D_CLASS: at++, t = class_ref(d->c); break;
        case D_TYPE:
            at++, t = d->ty;
            if (d->ntp) {
                int n = 0;
                struct type **a = isop('<') ? targs(&n) : NULL;
                if (a) t = subst(d->ty, d->tp, d->ntp, a, n);
            }
            break;
        case D_NTYPE: {
            int n = 0;
            struct type **a = NULL;
            at++;
            if (isop('<')) a = targs(&n);
            t = mk_name(d->s, NULL, a, n);
            break;
        }
        default: goto no;
        }
    more:
        first = false;
        while (isop(DCOLON)) {
            if (T[at + 1].t != TK_NAME || T[at + 1].id == N_operator) {
                if (want != 2) goto no;
                at++;
                return t;
            }
            int here = at++;
            bool tmpl = acceptn(N_template);
            struct sym *m = T[at].s;
            struct dcl *x = t->c ? find_member(t->c, m) : NULL;
            if (x && (x->kind == D_CLASS || x->kind == D_TYPE)) {
                at++;
                struct type *u = x->kind == D_TYPE ? x->ty : x->c->self;
                int n = 0;
                struct type **a = isop('<') && (x->ntp || (x->kind == D_CLASS && CC(x->c)->nown)) ? targs(&n) : NULL;
                if (x->kind == D_TYPE && x->ntp && a) u = subst(u, x->tp, x->ntp, a, n);
                if (x->kind == D_CLASS && a) {
                    struct type *b[64];
                    memcpy(b, a, n * sizeof *a);
                    for (int i = CC(x->c)->nown; i < x->c->ntp && n < 60; i++)
                        b[n++] = named(x->c->tp[i].name), b[n - 1]->dep = 1;
                    u = mk_name(x->c->name, x->c, b, n);
                }
                if (t->narg) u = subst(u, t->c->tp, t->c->ntp, t->arg, t->narg);
                t = u;
                continue;
            }
            bool typeish = x       ? false
                : !t->c && !t->dep ? t->k == TY_NAME && std_member_type(t, m, NULL) != NULL
                                   : said || want == 1 || (!t->c && T[at + 1].t == TK_NAME) || tmpl;
            if (t->k == TY_NAME && t->c && !x && t->dep) typeish = said || want == 1;
            if (!typeish || (want == 2 && !isopat(at + 1, DCOLON))) {
                at = here;
                if (want != 2) goto no;
                at++;
                return t;
            }
            at++;
            t = mk_member(t, m);
        }
        if (want == 2) goto no;
        return t;
    }

no:
    at = save;
    return NULL;
}

struct type *type_name(bool want) { return type_path(want ? 1 : 0); }
struct type *type_prefix(void) { return type_path(2); }

static bool type_word(int id) {
    switch (id) {
    case N_int:
    case N_char:
    case N_bool:
    case N_float:
    case N_double:
    case N_void:
    case N_long:
    case N_short:
    case N_unsigned:
    case N_signed:
    case N_auto:
    case N_const:
    case N_volatile:
    case N_struct:
    case N_class:
    case N_union:
    case N_enum:
    case N_typename:
    case N_decltype:
    case N_wchar_t:
    case N_char8_t:
    case N_char16_t:
    case N_char32_t:
    case N___int128:
    case N_constexpr: return true;
    }
    return false;
}

bool type_start(int i) {
    if (T[i].t == TK_NAME ? type_word(T[i].id) : !isopat(i, DCOLON)) return T[i].t == TK_NAME;
    int save = at, seen = pack_seen;
    struct node *last = last_pack;
    at = i;
    struct type *t = type_name(no_gt);
    if (!t && T[i].t == TK_NAME) {  // a concept in front of "auto"
        struct dcl *d = var_visible(T[i].s) ? NULL : look_name(T[i].s);
        for (at = i; d && d->kind == D_SPACE && isopat(at + 1, DCOLON);) at += 2, d = find_space(d->c, T[at].s, 0);
        at++;
        if (d && (d->kind == D_CONCEPT || (d->kind == D_NFUNC && is_trait(d->s->id)))) {
            if (isop('<')) at = skip_angle(at);
            if (isname(N_auto)) t = t_auto;
        }
    }
    at = save, pack_seen = seen, last_pack = last;
    return t != NULL;
}

static int want_align, want_packed;  // alignas(16), __attribute__((packed))

static void attributes(void) {
    want_align = 0;
    for (;;) {
        if (isop('[') && isopat(at + 1, '[')) at = skip_bracket(at);
        else if (isname(N_alignas) || isname(N___attribute__) || isname(N___declspec)) {
            int to = skip_bracket(at + 1), i = at + 1;
            while (i < to && !(T[i].t == TK_NAME && T[i].id == N_aligned)) i++;
            if (isname(N_alignas)) i = at;
            if (i < to && T[i + 2].t == TK_NUM) want_align = (int)T[i + 2].v.i;
            for (int j = at; j < to; j++)
                if (isnameat(j, N_packed) || isnameat(j, N___packed__)) want_packed = 1;
            at = to;
        } else return;
    }
}

// xa: for these arguments
struct declr {
    struct sym *name;
    struct cls *in;
    struct type *inty, *conv, **xa;
    struct func *fn;
    int line, col, xn;
    bool pack, dtor;
};

static struct cls *enum_def(void);
static struct type *declarator(struct type *t, struct declr *d, int mode);

void read_spec(struct spec *p) {
    int uns = 0, sgn = 0, lng = 0, sht = 0, base = -1;
    bool any = false, big = false;
    for (;; at++) {
        attributes();
        if (T[at].t != TK_NAME && !(isop(DCOLON) && !p->ty && !any)) break;
        switch (T[at].t == TK_NAME ? T[at].id : 0) {
        case N_const: p->konst = 1; continue;
        case N_volatile:
        case N_register: continue;
        case N_inline: p->inl = 1; continue;
        case N_constexpr:
        case N_consteval:
        case N_constinit: p->cexpr = 1, p->konst |= T[at].id == N_constexpr; continue;
        case N_static: p->stat = 1; continue;
        case N_thread_local: p->tl = 1; continue;
        case N_extern: p->ext = 1; continue;
        case N_mutable: p->mut = 1; continue;
        case N_virtual: p->virt = 1; continue;
        case N_explicit:
            p->expl = 1;
            if (isopat(at + 1, '(')) at = skip_bracket(at + 1) - 1;
            continue;
        case N_friend: p->frnd = 1; continue;
        case N_typedef: p->tdef = 1; continue;
        case N_unsigned: uns = 1, any = true; continue;
        case N_signed: sgn = 1, any = true; continue;
        case N_long: lng++, any = true; continue;
        case N_short: sht = 1, any = true; continue;
        case N_int: any = true; continue;
        case N_char:
        case N_char8_t: base = T_CHAR, any = true; continue;
        case N_bool: base = T_BOOL, any = true; continue;
        case N_float: base = T_F32, any = true; continue;
        case N_double: base = T_F64, any = true; continue;
        case N_wchar_t:
        case N_char32_t: base = T_I32, any = true; continue;
        case N_char16_t: base = T_U16, any = true; continue;
        case N___int128: big = any = true; continue;
        }
        if (any || p->ty) break;
        switch (T[at].t == TK_NAME ? T[at].id : 0) {
        case N_void: p->ty = mktype(TY_VOID); continue;
        case N_auto: p->ty = t_auto; continue;
        case N_decltype: {
            at++, expect('(');
            struct type *t = mktype(TY_AUTO);
            if (isname(N_auto) && isopat(at + 1, ')')) at++, t->rval = 1;  // decltype(auto)
            else t->num = isop('('), t->size = expr(), t->dep = 1;         // decltype((x)) is a reference
            if (!isop(')')) unexpected("')'");
            if (isopat(at + 1, DCOLON)) {  // decltype(x)::type
                for (at++; accept(DCOLON);) t = mk_member(t, expect_name());
                at--;
            }
            p->ty = t;
            continue;
        }
        case N_struct:
        case N_class:
        case N_union: {
            int key = T[at++].id;
            struct cls *c = class_def(key, p);
            if (!p->ty) p->ty = CC(c)->nown && isop('<') ? class_ref(c) : c->self;
            at--;
            continue;
        }
        case N_enum: {
            at++;
            struct cls *c = enum_def();
            p->ty = c->self, at--;
            continue;
        }
        }
        if (CUR->kind != C_SPACE && !p->ty && T[at].s == CUR->name && !C) {  // a constructor
            int j = at + 1;
            if (isopat(j, '<')) j = skip_angle(j);
            if (isopat(j, '(') && !(isopat(j + 1, '*') || isopat(j + 1, '&'))) break;
        }
        struct type *t = type_name(true);
        if (!t) {
            int save = at;  // std::integral auto x
            struct dcl *d = T[at].t == TK_NAME ? look_name(T[at].s) : NULL;
            while (d && d->kind == D_SPACE && isopat(at + 1, DCOLON)) at += 2, d = find_space(d->c, T[at].s, 0);
            if (d && (d->kind == D_CONCEPT || (d->kind == D_NFUNC && is_trait(d->s->id)))) {
                struct node *n = nd(E_TRAIT);
                n->s = d->s, n->p2 = d->kind == D_CONCEPT ? d : NULL;
                at++;
                int k = 0;
                struct type **a = isop('<') ? targs(&k) : NULL;
                if (acceptn(N_auto)) {
                    n->p = a, n->slot = k, n->w = 1;  // w: the type to check comes from the argument
                    p->con = n, p->ty = t_auto, at--;
                    continue;
                }
            }
            at = save;
            break;
        }
        p->ty = t, at--;
    }
    (void)sgn;
    if (any) {
        int tag = base >= 0 ? base : T_I32;
        if (base < 0 || base == T_I64)
            tag = lng ? uns ? T_U64 : T_I64 : sht ? uns ? T_U16 : T_I16 : uns ? T_U32 : T_I32;
        if (base == T_CHAR && (uns || sgn)) tag = uns ? T_U8 : T_I8;
        p->ty = big ? std_typedef(uns ? N___uint128_t : N___int128_t, SP_STD) : prim(tag);
    }
    if (p->konst && p->ty && p->ty->k != TY_VOID) p->ty = mk_const(p->ty);
    if (p->konst && p->ty && p->ty->k == TY_VOID) p->ty = mk_const(p->ty);
}

struct type *type_id(void) {
    struct spec s = { 0 };
    struct declr d = { 0 };
    read_spec(&s);
    if (!s.ty) unexpected("type-specifier");
    return declarator(s.ty, &d, 2);
}

struct type *pointers(struct type *t) {
    for (;;) {
        if (accept('*')) t = mk_ptr(t);
        else if (accept('&')) t = mk_ref(t, false);
        else if (accept(OP2('&', '&'))) t = mk_ref(t, true);
        else if (acceptn(N_const)) t = mk_const(t);
        else if (isname(N_volatile) || isname(N___restrict) || isname(N___restrict__)) at++;
        else if (T[at].t == TK_NAME && isopat(at + 1, DCOLON) && isopat(at + 2, '*'))
            at += 3, t = wrap(TY_FN, t), t->boxed = 1;  // int C::*
        else return t;
    }
}

static struct type *fn_type(struct type *ret)  // (int, double) behind a type

{
    struct type *a[40] = { ret };
    int n = 1;
    expect('(');
    while (!isop(')') && n < LEN(a)) {
        if (accept(ELLIPSIS)) break;
        struct spec s = { 0 };
        struct declr d = { 0 };
        read_spec(&s);
        if (!s.ty) unexpected("type-specifier");
        a[n] = declarator(s.ty, &d, 2);
        if (a[n]->k == TY_VOID && n == 1 && isop(')')) break;
        if (a[n]->k == TY_ARR) a[n] = mk_ptr(a[n]->arg[0]);
        if (accept(ELLIPSIS) || d.pack) {
            struct type *p = mktype(a[n]->k);
            *p = *a[n], p->pack = 1, a[n] = p;
        }
        n++;
        if (!accept(',')) break;
    }
    expect(')');
    while (isname(N_const) || isname(N_noexcept) || isop('&') || isop(OP2('&', '&'))) at++;
    struct type *t = mktype(TY_FN);
    t->arg = mem(n * sizeof *a), t->narg = n;
    memcpy(t->arg, a, n * sizeof *a);
    for (int i = 0; i < n; i++) t->dep |= a[i] && a[i]->dep;
    if (accept(OP2('-', '>'))) t->arg[0] = type_id();
    return t;
}

static bool params_follow(int i)  // "(" of a list of parameters, and not of values?

{
    if (isopat(i + 1, ')') || isopat(i + 1, ELLIPSIS)) return true;
    if (T[i + 1].t != TK_NAME && !isopat(i + 1, DCOLON)) return false;
    if (!type_start(i + 1)) return false;
    if (type_word(T[i + 1].id) && T[i + 1].id != N_typename && !isopat(i + 2, '(') && !isopat(i + 2, '{')) return true;
    int save = at, seen = pack_seen;
    struct node *last = last_pack;
    at = i + 1;
    if (!type_name(true)) at = i + 2;
    int j = at;
    at = save, pack_seen = seen, last_pack = last;
    while (isopat(j, '*') || isopat(j, '&') || isopat(j, OP2('&', '&')) || isnameat(j, N_const)) j++;
    return T[j].t == TK_NAME || isopat(j, ',') || isopat(j, ')') || isopat(j, ELLIPSIS) || isopat(j, '=') ||
        (isopat(j, '(') && isopat(j + 1, '*'));
}

// mode 0: a variable or function; 1: a parameter; 2: only a type
static struct type *declarator(struct type *t, struct declr *d, int mode) {
    t = pointers(t);
    attributes();
    if (accept(ELLIPSIS)) d->pack = true;
    d->line = T[at].line, d->col = T[at].col;
    int inner = -1;
    if (isop('(') &&
        (isopat(at + 1, '*') || isopat(at + 1, '&') || isopat(at + 1, OP2('&', '&')) ||
            (T[at + 1].t == TK_NAME && isopat(at + 2, DCOLON) && isopat(at + 3, '*')) ||
            (mode < 2 && T[at + 1].t == TK_NAME && isopat(at + 2, ')') && !type_start(at + 1) && mode == 0))) {
        inner = at + 1;
        at = skip_bracket(at);
    } else if (mode < 2) {
        if (mode == 0)  // Class<T>::name
            while (T[at].t == TK_NAME || isop(DCOLON)) {
                int j = isop(DCOLON) ? at : at + 1;
                if (isopat(j, '<')) j = skip_angle(j);
                if (!isopat(j, DCOLON)) break;
                if (isop(DCOLON)) {
                    at++, d->in = cpp_global;
                    continue;
                }
                struct dcl *x = d->in
                    ? d->in->kind == C_SPACE ? find_space(d->in, T[at].s, 0) : find_member(d->in, T[at].s)
                    : look_name(T[at].s);
                if (x && x->kind == D_CLASS) {
                    at++;
                    int n = 0;
                    struct type **a = isop('<') ? targs(&n) : NULL;
                    d->in = x->c;
                    // a specialisation has members of its own
                    for (struct cls *s = CC(x->c)->specs; s && a; s = CC(s)->nextspec) {
                        int i = 0;
                        while (i < n && i < CC(s)->nsargs && hashed(a[i]) == hashed(CC(s)->sargs[i])) i++;
                        if (i == n && n == CC(s)->nsargs) d->in = s;
                    }
                } else if (x && x->kind == D_SPACE) at++, d->in = x->c;
                else if (x && x->kind == D_TYPE && x->ty->c) at++, d->in = x->ty->c;
                else syntax_error(T[at].line, T[at].col, "'%s' has not been declared", T[at].s->s);
                expect(DCOLON);
            }
        if (isname(N_operator)) d->name = operator_name(&d->conv);
        else if (isop('~') && T[at + 1].t == TK_NAME) at++, d->name = internf("~%s", T[at++].s->s), d->dtor = true;
        else if (T[at].t == TK_NAME && T[at].id != N_override && T[at].id != N_requires) d->name = T[at++].s;
        else if (mode == 0) unexpected("unqualified-id");
        if (d->name && isop('<') && mode == 0) {  // a specialisation of a function: f<int>(…)
            int n;
            struct type **a = targs(&n);
            if (isop('=') || isop('{') || isop(';')) d->xa = a, d->xn = n;  // … of a variable
            else {
                d->fn = func_new(d->name, d->line);
                FN(d->fn)->xargs = a, FN(d->fn)->nx = n ? n : -1;
            }
        }
    }
    if (isop('[') && !isopat(at + 1, '[')) {
        struct node *size[8];
        int n = 0;
        while (accept('[')) {
            int old = no_gt;
            no_gt = 0;
            if (n == LEN(size)) syntax_error(T[at].line, T[at].col, "too many dimensions");
            size[n++] = isop(']') ? NULL : cond_expr();
            no_gt = old;
            expect(']');
        }
        while (n--) t = mk_arr(t, size[n], -1);
    } else if (isop('(') && (inner >= 0 || (mode == 2 && params_follow(at)))) t = fn_type(t);
    else if (isop('(') && mode == 1 && d->name) t = fn_type(t);  // int f(int cb(int))
    else if (isop('(') && mode == 0 && d->name &&
        (!t || (!C && !d->in && CUR->kind != C_SPACE) ||
            (d->in && d->in->kind != C_SPACE && find_in(d->in, d->name) && find_in(d->in, d->name)->kind == D_FUNC) ||
            params_follow(at))) {
        if (!d->fn) d->fn = func_new(d->name, d->line);
        FN(d->fn)->scope = d->in ? d->in : CUR;
        struct cls *cur = CUR;
        if (d->in) CUR = d->in;  // the names of the class are known in the parameters
        params(d->fn);
        CUR = cur;
    }
    if (inner >= 0) {
        int end = at;
        at = inner;
        t = declarator(t, d, mode);
        expect(')');
        at = end;
    }
    return t;
}

// ---- variables of functions ---------------------------------------------------------------------
static int uids, cap_other, nrets;
static u8 *other;  // by number of a variable: something else is returned while it lives

static struct {
    struct node *n;
    int uid;
} *rets;

struct var *cdeclare(struct sym *s, struct type *ty, bool byref) {
    int i = C->nv;
    declare(s, ty, byref);
    if (++uids >= cap_other) {
        int n = cap_other * 2 + 1000;
        other = realloc(other, n), rets = realloc(rets, n * sizeof *rets);
        if (!other || !rets) out_of_memory();
        memset(other + cap_other, 0, n - cap_other), cap_other = n;
    }
    C->v[i].uid = uids, C->v[i].isconst = ty && (ty->mut || (ty->k == TY_REF && ty->arg[0] && ty->arg[0]->mut));
    other[uids] = byref;
    return &C->v[i];
}

static void returned(struct node *n)  // "return x" can hand out x itself when nothing else is returned

{
    int uid = 0;
    if (n->a && n->a->op == E_LOCAL)
        for (int i = C->nv - 1; i >= 0 && !uid; i--)
            if (C->v[i].s == n->a->s) uid = C->v[i].uid;
    for (int i = 0; i < C->nv; i++)
        if (C->v[i].uid != uid) other[C->v[i].uid] = 1;
    if (uid && nrets < cap_other) rets[nrets].n = n, rets[nrets++].uid = uid;
}

static void close_returns(int from) {
    while (nrets > from) nrets--, rets[nrets].n->w = !other[rets[nrets].uid];
}

int returns_open(void) { return nrets; }
void returns_close(int from) { close_returns(from); }

// ---- functions ----------------------------------------------------------------------------------
void params(struct func *fn) {
    struct param p[80];
    int n = 0, req = 0, old = no_gt;
    no_gt = 0;
    expect('(');
    while (!isop(')')) {
        if (n == LEN(p)) syntax_error(T[at].line, T[at].col, "too many parameters");
        if (accept(ELLIPSIS)) {
            p[n++] = (struct param){ .name = intern("...", 3), .pack = 1 }, fn->vari = 1;
            break;
        }
        struct spec s = { 0 };
        struct declr d = { 0 };
        attributes();
        acceptn(N_this);  // "deducing this" of C++23
        read_spec(&s);
        if (!s.ty)
            syntax_error(T[at].line, T[at].col,
                T[at].t == TK_NAME ? "'%.*s' has not been declared" : "expected type before '%.*s'", T[at].len,
                T[at].p);
        struct type *t = declarator(s.ty, &d, 1);
        if (t->k == TY_VOID && !d.name && isop(')')) break;
        if (t->k == TY_ARR) t = mk_ptr(t->arg[0]);
        else if (t->k == TY_FN && !t->boxed) t = mk_ptr(t);
        p[n] = (struct param){
            .name = d.name, .ty = t, .byref = t->k == TY_REF, .pack = d.pack, .tag = t->k == TY_PRIM ? t->tag : 0
        };
        if (t->k == TY_AUTO && !t->size) p[n].ty = NULL, p[n].mut = t->mut;
        if (accept('=')) p[n].def = isop('{') ? brace_list() : assign_expr();
        if (s.con) {
            s.con->col = n + 1;  // the parameter whose type is checked
            fn->where = and_node(fn->where, s.con);
        }
        if (d.pack) fn->vari = 1;
        else if (!p[n].def) req = n + 1;
        n++;
        if (!accept(',')) break;
    }
    no_gt = old;
    expect(')');
    fn->np = n, fn->nreq = req;
    fn->ps = mem((n + 1) * sizeof *p);
    memcpy(fn->ps, p, n * sizeof *p);
}

static void set_ret(struct func *fn, struct type *t) {
    fn->ret = !t || t->k == TY_VOID || (t->k == TY_AUTO && !t->size && !t->rval) ? NULL : t;
    fn->retref = t && (t->k == TY_REF || (t->k == TY_AUTO && t->rval));
    if (t && t->k == TY_AUTO && t->size) fn->retref = 0;
}

void func_tail(struct func *fn, struct type *ret)  // what stands between ")" and the body

{
    struct cfn *x = FN(fn);
    for (;; at++) {
        attributes();
        if (isname(N_const)) fn->isconst = 1;
        else if (isname(N_volatile) || isname(N_mutable) || isname(N_constexpr) || isname(N_static) ||
            isname(N_consteval)) {
        } else if (isname(N_override)) fn->virt = x->override = 1;
        else if (isname(N_final)) fn->virt = x->isfinal = 1;
        else if (isop('&')) x->lref = 1;
        else if (isop(OP2('&', '&'))) x->rref = 1;
        else if (isname(N_noexcept) || isname(N_throw)) {
            x->noexc = 1;
            if (isopat(at + 1, '(')) {
                if (isnameat(at + 2, N_false)) x->noexc = 0;
                at = skip_bracket(at + 1) - 1;
            }
        } else if (isop(OP2('-', '>'))) {
            struct cls *cur = CUR;
            struct fctx c;
            CUR = x->scope;
            at++;
            fctx_push(&c, fn);  // -> decltype(a + b) knows the parameters
            C->closed = true;
            for (int i = 0; i < fn->np; i++)
                cdeclare(fn->ps[i].name ? fn->ps[i].name : internf("$%d", i), fn->ps[i].ty, fn->ps[i].byref)->pack =
                    fn->ps[i].pack;
            ret = type_id(), at--;
            C = C->up;
            CUR = cur;
        } else if (isname(N_requires)) {
            struct fctx c;
            fctx_push(&c, fn);
            C->closed = true;
            for (int i = 0; i < fn->np; i++)
                cdeclare(fn->ps[i].name ? fn->ps[i].name : internf("$%d", i), fn->ps[i].ty, fn->ps[i].byref)->pack =
                    fn->ps[i].pack;
            at++, fn->where = and_node(fn->where, constraint()), at--;
            C = C->up;
        } else break;
    }
    set_ret(fn, ret);
}

static struct node *enabled(struct type *t)  // enable_if in a type: the condition

{
    if (!t) return NULL;
    if (t->k == TY_NAME && t->name && (t->name->id == N_enable_if_t || t->name->id == N_enable_if) && t->narg) {
        struct node *n = mknode(E_TRAIT, 0);
        n->s = intern("$num", 4), n->p = t->arg, n->slot = 1;
        return n;
    }
    for (int i = 0; i < t->narg; i++) {
        struct node *n = enabled(t->arg[i]);
        if (n) return n;
    }
    return NULL;
}

static bool same_type(struct type *a, struct type *b) {
    if (!a || !b) return a == b;
    if (a->k == TY_REF && b->k == TY_REF &&
        (a->rval != b->rval || (a->arg[0] && b->arg[0] && a->arg[0]->mut != b->arg[0]->mut)))
        return false;
    if (a->k == TY_PTR && b->k == TY_PTR && a->arg[0] && b->arg[0] && a->arg[0]->mut != b->arg[0]->mut) return false;
    if (a->size || b->size) return a->k == b->k;
    return hashed(a) == hashed(b);
}

static bool same_params(struct func *a, struct func *b) {
    if (a->np != b->np || a->isconst != b->isconst || FN(a)->rref != FN(b)->rref || FN(a)->lref != FN(b)->lref ||
        FN(a)->nx != FN(b)->nx || a->ntp != b->ntp)
        return false;
    // the same but for "requires": two functions
    if ((a->where != NULL) != (b->where != NULL) || (a->where && a->ntp)) return false;
    for (int i = 0; i < FN(a)->nx; i++)
        if (!same_type(FN(a)->xargs[i], FN(b)->xargs[i])) return false;
    for (int i = 0; i < a->np; i++)
        if (!same_type(a->ps[i].ty, b->ps[i].ty)) return false;
    if (FN(a)->cty || FN(b)->cty) return same_type(FN(a)->cty, FN(b)->cty);
    return true;
}

static struct func *with_name(struct func *f, struct sym *s) {
    while (f && f->name != s) f = f->next;
    return f;
}

// adds it to its namespace or class; the one from before, when there is one
static struct func *enter_func(struct cls *in, struct func *fn, bool defined) {
    struct func *first = with_name(in->m, fn->name), *old = NULL, *only = NULL;
    int n = 0;
    for (struct func *f = first; f && !old; f = with_name(f->next, fn->name)) {
        if (same_params(f, fn)) old = f;
        else if (f->np == fn->np && f->isconst == fn->isconst && !f->body && !FN(f)->at &&
            (f->ntp != 0) == (fn->ntp != 0) && f->vari == fn->vari && !FN(fn)->nx)
            only = f, n++;
    }
    // written a little differently: Class<T>& and Class&
    if (!old && n == 1 && in->kind != C_SPACE && defined && fn->line && !(in == CUR)) old = only;
    if (old) {
        if (!defined) return old;
        if (old->body || FN(old)->at) {
            if (old->c != cpp_std) syntax_error(fn->line, 1, "redefinition of '%s'", fn->name->s);
            return old;
        }
        for (int i = 0; i < fn->np; i++)
            if (!fn->ps[i].def) fn->ps[i].def = old->ps[i].def;
        old->ps = fn->ps, old->nreq = MIN(old->nreq, fn->nreq), old->line = fn->line;
        if (fn->ntp && in->kind == C_SPACE) old->tp = fn->tp;
        if (!old->ret && fn->ret) old->ret = fn->ret, old->retref = fn->retref;
        if (fn->ntp && in->kind == C_SPACE) old->ret = fn->ret;
        FN(old)->tps = FN(fn)->tps, FN(old)->loc = FN(fn)->loc;
        return old;
    }
    if (defined && in != CUR && in->kind != C_SPACE) {
        if (!first) syntax_error(fn->line, 1, "no declaration matches '%s::%s'", in->name->s, fn->name->s);
    }
    add_method(in, fn);
    if (in->kind == C_SPACE) {
        fn->stat = 1;
        if (!find_in(in, fn->name)) new_dcl(D_FUNC, in, fn->name)->fn = fn;
        pool_add(fn);
    } else if (!find_in(in, fn->name)) {  // the name of a class means the class, also in the classes below it
        struct dcl *d = new_dcl(fn->ctor ? D_CLASS : D_FUNC, in, fn->name);
        if (fn->ctor) d->c = in;
        else d->fn = fn;
    }
    return fn;
}

static struct node *ctor_inits(struct func *fn)  // : a(1), Base(2)

{
    struct node *n = nd(E_CTOR), **tail = &n->b;
    n->p = fn->c, n->line = fn->line;
    if (!accept(':')) return n;
    do {
        struct node *i = nd(E_SETN);
        struct dcl *d = T[at].t == TK_NAME ? find_in(fn->c, T[at].s) : NULL;
        if (d && d->kind == D_FIELD) i->s = T[at++].s;
        else {
            i->ty = type_name(true);
            if (!i->ty)
                syntax_error(T[at].line, T[at].col, "class '%s' does not have any field named '%.*s'", fn->c->name->s,
                    T[at].len, T[at].p);
        }
        i->q = isop('{');
        if (!isop('{') && !isop('(')) unexpected("'('");
        int k;
        i->b = call_args(T[at++].id == '{' ? '}' : ')', &k, &i->lin), i->slot = k;
        accept(ELLIPSIS);
        *tail = i, tail = &i->next;
    } while (accept(','));
    return n;
}

void read_body(struct func *fn)  // at "{", or at ":" of a constructor

{
    struct fctx c;
    int from = nrets, old = no_gt;
    no_gt = 0;
    fctx_push(&c, fn);
    C->closed = true;
    for (int i = 0; i < fn->np; i++) {
        struct var *v = cdeclare(fn->ps[i].name ? fn->ps[i].name : internf("$%d", i), fn->ps[i].ty, fn->ps[i].byref);
        v->pack = fn->ps[i].pack, other[v->uid] = 1;
    }
    bool guarded = acceptn(N_try);
    if (fn->ctor) fn->inits = ctor_inits(fn);
    if (guarded) {  // a function that is one try block
        at--, T[at].t = TK_NAME, T[at].id = N_try, T[at].s = intern("try", 3);
        fn->body = mknode(E_BLOCK, T[at].line);
        struct node *t = fn->body->a = statement();
        if (fn->ctor && fn->inits) {  // the list in front of the body belongs to it, and no handler can save the object
            struct node *s = mknode(E_SEQ, t->line);
            s->a = fn->inits, fn->inits->next = t->a, t->a = s, fn->inits = NULL;
            for (struct node *c = t->b; c; c = c->next) {
                s = mknode(E_SEQ, c->line);
                s->a = c->a, c->a->next = mknode(E_THROW, c->line), c->a = s;
            }
        }
    } else fn->body = block();
    close_returns(from);
    fctx_pop();
    no_gt = old;
}

static void body_later(struct func *fn);
static bool special(struct func *fn, struct cls *c)  // "= default", "= delete", "= 0"

{
    struct cfn *x = FN(fn);
    if (!isop('=') || !(isnameat(at + 1, N_default) || isnameat(at + 1, N_delete) || T[at + 1].t == TK_NUM))
        return false;
    at++;
    if (acceptn(N_default)) fn->dflt = 1;
    else if (acceptn(N_delete)) {
        fn->deleted = 1;
        if (accept('(')) at++, expect(')');
    } else at++, fn->abstr = 1, fn->virt = 1, c ? (void)(c->abstr = 1) : (void)0;
    (void)x;
    return true;
}

// behind the parameters
static struct func *finish_func(struct func *fn, struct type *ret, struct cls *in, struct spec *s, bool member) {
    struct cfn *x = FN(fn);
    func_tail(fn, ret);
    if (own_tp && own_tp->n) fn->ntp = own_tp->n, fn->tp = own_tp->tp;
    fn->where = and_node(own_where, fn->where);
    fn->where = and_node(fn->where, enabled(ret));
    for (int i = 0; i < fn->ntp; i++) fn->where = and_node(fn->where, enabled(fn->tp[i].ty));
    for (int i = 0; i < fn->np; i++) fn->where = and_node(fn->where, enabled(fn->ps[i].ty));
    own_where = NULL;
    fn->isexpl = s->expl, fn->virt |= s->virt;
    x->friend_ = s->frnd;
    if (s->stat && member) fn->stat = 1;
    if (fn->ntp || (in->ntp && in->kind != C_SPACE && fn->stat)) fn->gen = 1;

    bool sp = special(fn, in->kind == C_SPACE ? NULL : in),
         defined = isop('{') || isop(':') || isname(N_try) || (sp && (fn->dflt || fn->deleted));
    struct func *f = enter_func(in, fn, defined);
    if (f != fn) {
        f->dflt |= fn->dflt, f->deleted |= fn->deleted;
        if (!f->where) f->where = fn->where;
        fn = f;
    }
    if (isop('{') || isop(':') || isname(N_try)) {
        FN(fn)->scope = in;
        if (member || in->kind != C_SPACE) {
            if (member && CUR->kind != C_SPACE) {
                body_later(fn);
                return fn;
            }
        }
        struct cls *cur = CUR;
        CUR = in;
        struct tps *own = own_tp;
        own_tp = NULL;
        read_body(fn);
        own_tp = own;
        CUR = cur;
    } else {
        FN(fn)->declared = 1;
        expect(';');
    }
    return fn;
}

// ---- classes ------------------------------------------------------------------------------------
struct later {
    int at;
    struct func *fn;
    struct field *f;
    struct cls *cur;
    struct tps *tp;
    struct dcl *loc;
};

static struct later *later;
static int nlater, caplater, class_depth;

static struct later *put_off(void) {
    if (nlater == caplater && !(later = realloc(later, (caplater = caplater * 2 + 64) * sizeof *later)))
        out_of_memory();
    later[nlater] = (struct later){ .at = at, .cur = CUR, .tp = TP, .loc = LOC };
    return &later[nlater++];
}

static void body_later(struct func *fn) {
    put_off()->fn = fn;
    FN(fn)->at = at;
    acceptn(N_try);
    if (accept(':'))
        for (;;) {  // the initialisers in front of the body
            while (!isop('(') && !isop('{') && T[at].t != TK_END) {
                if (isop('<')) {
                    int e = skip_angle(at);
                    at = e > at ? e : at + 1;
                } else at++;
            }
            at = skip_bracket(at);
            accept(ELLIPSIS);
            if (!accept(',')) break;
        }
    if (!isop('{')) unexpected("'{'");
    at = skip_bracket(at);
    while (isname(N_catch)) at = skip_bracket(skip_bracket(at + 1));
}

static void skip_value(void)  // a first value, up to "," or ";"

{
    while (T[at].t != TK_END && !isop(',') && !isop(';')) {
        if (isop('(') || isop('[') || isop('{')) at = skip_bracket(at);
        else if (isop('<') && at && T[at - 1].t == TK_NAME) {
            int e = skip_angle(at);
            at = e > at ? e : at + 1;
        } else at++;
    }
}

struct type *own_type(struct cls *c)  // the class with its own parameters

{
    struct type *a[64];
    for (int i = 0; i < c->ntp && i < 64; i++) a[i] = named(c->tp[i].name), a[i]->dep = 1, a[i]->pack = c->tp[i].pack;
    for (int i = 0; i < c->ntp; i++)
        if (c->tp[i].tag == 1)
            a[i] = mktype(TY_NUM), a[i]->name = c->tp[i].name, a[i]->dep = 1, a[i]->pack = c->tp[i].pack;
    return mk_name(c->name, c, a, c->ntp);
}

static void all_params(struct cls *c)  // its own template parameters, and all of the scopes around

{
    struct param p[64];
    int n = 0;
    for (struct tps *e = TP; e; e = e->up)
        for (int i = 0; i < e->n && n < 64; i++) {
            int k = 0;
            while (k < n && p[k].name != e->tp[i].name) k++;
            if (k == n) p[n++] = e->tp[i];
        }
    CC(c)->nown = own_tp ? own_tp->n : 0;
    c->ntp = n;
    if (n) c->tp = mem(n * sizeof *p), memcpy(c->tp, p, n * sizeof *p);
}

// b: the class or the specialisation that is meant
static void add_base(struct cls *c, struct type *t, struct cls *b, bool virt) {
    struct ccls *x = CC(c);
    if ((x->nbases & (x->nbases - 1)) == 0) {
        void *b = mem((x->nbases * 2 + 1) * sizeof *x->bases);
        if (x->nbases) memcpy(b, x->bases, x->nbases * sizeof *x->bases);
        x->bases = b;
    }
    x->bases[x->nbases].ty = t, x->bases[x->nbases].c = b, x->bases[x->nbases++].virt = virt;
}

static void lay_out(struct cls *c)  // the fields of all bases in front, then its own

{
    struct ccls *x = CC(c);
    int own = c->nf, n = own, np = 1;
    for (int i = 0; i < x->nbases; i++)
        if (x->bases[i].c) n += x->bases[i].c->nf, np += CC(x->bases[i].c)->nparts;
    struct field *f = mem((n + 1) * sizeof *f);
    x->parts = mem(np * sizeof *x->parts), x->nparts = 0;
    n = 0;
    for (int i = 0; i < x->nbases; i++) {
        struct cls *b = x->bases[i].c;
        if (!b) continue;
        struct ccls *y = CC(b);
        for (int j = 0; j < y->nparts; j++) {  // a virtual base is there only once
            struct cls *q = y->parts[j].c;
            int cnt = 0;
            for (int k = 0; k < b->nf; k++) cnt += b->f[k].c == q;
            bool have = false;
            for (int k = 0; k < x->nparts; k++) have |= x->parts[k].c == q;
            if (have) continue;
            x->parts[x->nparts].c = q, x->parts[x->nparts++].off = n;
            memcpy(f + n, b->f + y->parts[j].off, cnt * sizeof *f);
            n += cnt;
        }
        x->poly |= y->poly, x->loud |= y->loud, x->ends |= y->ends;
        c->abstr |= b->abstr;
    }
    x->parts[x->nparts].c = c, x->parts[x->nparts++].off = n;
    if (own) memcpy(f + n, c->f, own * sizeof *f);
    c->f = f, c->nf = n + own, c->own = n;
    for (int i = 0; i < x->nparts; i++) {  // whose methods find their fields somewhere else here?
        struct cls *q = x->parts[i].c;
        for (int j = 0; j < CC(q)->nparts && q != c; j++)
            if (CC(q)->parts[j].off != part_off(c, CC(q)->parts[j].c)) CC(q)->moved = 1;
    }
    c->proto = mem((c->nf + 1) * sizeof *c->proto);
    for (int i = 0; i < c->nf; i++) {
        struct type *t = c->f[i].ty;
        if (t && t->k == TY_PRIM) c->proto[i] = defval(t, NULL);
        else c->heavy = 1;
    }
    c->ready = 1;
}

static void find_specials(struct cls *c)  // copy and move functions, what is virtual

{
    struct ccls *x = CC(c);
    struct sym *asg = intern("operator=", 9);
    for (struct func *f = c->m; f; f = f->next) {
        struct type *t = f->np && f->ps[0].ty && f->ps[0].ty->k == TY_REF ? f->ps[0].ty : NULL;
        bool self = t && t->arg[0]->k == TY_NAME && t->arg[0]->c && (t->arg[0]->c == c || t->arg[0]->c == x->general) &&
            f->nreq <= 1;
        if (f->ctor) {
            if (self && t->rval) x->move = f;
            else if (self) x->copy = f;
            else x->hasctor = 1;
            if (self && f->deleted && !t->rval) x->deleted = 1;
        } else if (f->name == asg) {
            if (self && t->rval) x->massign = f;
            else if (self || (f->np == 1 && f->ps[0].ty && f->ps[0].ty->k == TY_NAME && f->ps[0].ty->c == c))
                x->assign = f;
        } else if (f->dtor) x->dtor = f;
        else if (f->name == intern("operator==", 10) && f->dflt) x->eq = 1;
        else if (f->name == intern("operator<=>", 11) && f->dflt) x->cmp3 = x->eq = 1;
        if (!f->ctor && !f->stat && !f->virt)
            for (int i = 0; i < x->nbases && !f->virt; i++) {
                struct cls *stack[32] = { x->bases[i].c };
                for (int k = 1; k > 0 && !f->virt;) {
                    struct cls *b = stack[--k];
                    if (!b) continue;
                    if (f->dtor && CC(b)->dtor && CC(b)->dtor->virt) f->virt = 1;
                    for (struct func *g = with_name(b->m, f->name); g && !f->dtor; g = with_name(g->next, f->name))
                        if (g->virt && g->np == f->np && g->isconst == f->isconst) f->virt = 1;
                    for (int j = 0; j < CC(b)->nbases && k < 32; j++) stack[k++] = CC(b)->bases[j].c;
                }
            }
        if (FN(f)->override) {
            bool found = false;
            struct cls *stack[32];
            int k = 0;
            for (int i = 0; i < x->nbases && k < 32; i++) stack[k++] = x->bases[i].c;
            while (k > 0 && !found) {
                struct cls *b = stack[--k];
                if (!b || b->ntp) {
                    found = true;
                    break;
                }
                for (struct func *g = with_name(b->m, f->name); g; g = with_name(g->next, f->name))
                    found |= g->virt && g->np == f->np && g->isconst == f->isconst;
                found |= f->dtor && CC(b)->dtor && CC(b)->dtor->virt;
                for (int j = 0; j < CC(b)->nbases && k < 32; j++) stack[k++] = CC(b)->bases[j].c;
            }
            if (!found)
                syntax_error(f->line, 1, "'%s::%s' marked 'override', but does not override", c->name->s, f->name->s);
        }
        x->poly |= f->virt;
    }
    if (x->copy && !x->copy->deleted && x->copy->dflt) x->copy = NULL;
    if (x->move && x->move->dflt) x->move = NULL;
    else if (!x->move && (x->copy || x->assign || (x->dtor && !x->dtor->dflt)) && x->copy)
        x->move = NULL;  // then moving copies
    if (x->assign && x->assign->dflt) x->assign = NULL;
    if (x->massign && x->massign->dflt) x->massign = NULL;
    if (x->dtor && x->dtor->dflt) x->dtor = NULL;
    if (x->copy || x->move || x->assign || x->massign || x->dtor) x->loud = 1;
    if (x->dtor) x->ends = 1, c->dtor = 1;
    if (x->ends) c->dtor = 1;
}

static void read_later(int from) {
    int save = at, nl = nlater;
    struct cls *cur = CUR;
    struct tps *tp = TP, *own = own_tp;
    struct dcl *loc = LOC;
    own_tp = NULL;
    for (int i = from; i < nl; i++) {
        struct later l = later[i];
        at = l.at, CUR = l.cur, TP = l.tp, LOC = l.loc;
        if (l.fn) {
            FN(l.fn)->at = 0;
            read_body(l.fn);
        } else {  // the first value of a field
            struct func *fn = func_new(l.f->name, T[at].line);
            struct fctx c;
            fn->c = l.cur;
            fctx_push(&c, fn);
            C->closed = true;
            l.f->init = isop('{') ? brace_list() : (at++, isop('{') ? brace_list() : assign_expr());
            fctx_pop();
            if (fn->nslots || l.f->init->op == E_LAMBDA) {
                struct node *n = mknode(E_BODY, l.f->init->line);
                n->a = l.f->init, n->p = fn, l.f->init = n;
            }
        }
    }
    nlater = from;
    at = save, CUR = cur, TP = tp, LOC = loc, own_tp = own;
}

static void using_decl(bool local);
static void template_decl(bool member);

static struct field *new_static(struct cls *c, struct sym *s, struct type *ty, int line) {
    struct field *f = mem(sizeof *f);
    *f = (struct field){ .name = s, .ty = ty, .stat = 1, .c = c, .line = line };
    return f;
}

static void static_var(struct field *f, struct spec *s, struct node *init);
static struct node *var_init(struct type *t);

static void typedef_names(struct spec *s, bool local) {
    do {
        struct declr d = { 0 };
        struct type *t = declarator(s->ty, &d, 1);
        if (!d.name) unexpected("unqualified-id");
        declare_name(D_TYPE, d.name, local)->ty = t;
    } while (accept(','));
    expect(';');
}

static bool uses_locals(struct node *n)  // variables of a function have no value yet while the program is read

{
    for (; n; n = n->next) {
        if (n->op == E_LOCAL || n->op == E_LREF || n->op == E_CAP || n->op == E_THIS || n->op == E_TFIELD) return true;
        if (n->op == E_LAMBDA && n->p && ((struct func *)n->p)->ncap) return true;
        if (uses_locals(n->a) || uses_locals(n->b) || uses_locals(n->c) || uses_locals(n->d)) return true;
    }
    return false;
}

static val const_trial(struct node *n, bool *ok)  // the value of an expression, when it can be known now

{
    struct node one = *n;
    one.next = NULL;
    if (uses_locals(&one)) return *ok = false, NILV;
    return cpp_trial(n, F, ok);
}

static void static_assertion(void) {
    struct node *n = nd(E_ASSERT);
    at++, expect('(');
    n->a = cond_expr();
    if (accept(',')) n->b = expr();
    expect(')'), expect(';');
    if (TP || (CUR && CUR->ntp)) return;  // only known for an instance
    bool ok;
    val v = const_trial(n->a, &ok);
    if (ok && !truthy(v)) {
        val m = n->b && n->b->op == E_CONST ? n->b->v : NILV;
        syntax_error(n->line, n->col, is_text(m) ? "static assertion failed: %s" : "static assertion failed",
            is_text(m) ? to_str(m)->s : "");
    }
}

static void member(struct cls *c, bool *priv) {
    attributes();
    if (accept(';')) return;
    if (T[at].t == TK_NAME && isopat(at + 1, ':') &&
        (T[at].id == N_public || T[at].id == N_private || T[at].id == N_protected)) {
        *priv = T[at].id != N_public;
        at += 2;
        return;
    }
    if (isname(N_using)) {
        using_decl(false);
        return;
    }
    if (isname(N_static_assert)) {
        static_assertion();
        return;
    }
    if (isname(N_template)) {
        template_decl(true);
        return;
    }
    if (isname(N_friend) &&
        (isnameat(at + 1, N_class) || isnameat(at + 1, N_struct) || (T[at + 1].t == TK_NAME && isopat(at + 2, ';')))) {
        while (!accept(';')) at++;
        CC(c)->ptr = 1;  // it has friends: no complaints about private members
        return;
    }
    struct spec s = { 0 };
    int line = T[at].line;
    if (isname(N_enum) && !own_tp) {
        read_spec(&s);
        if (accept(';')) return;
    } else read_spec(&s);
    if (s.tdef) {
        typedef_names(&s, false);
        return;
    }
    if (accept(';')) {  // a nested class, or an anonymous union or struct: its fields belong to this class
        if (s.ty && s.ty->c && s.ty->c->unnamed && s.ty->c->kind == C_CLASS) {
            struct cls *u = s.ty->c;
            for (int i = 0; i < u->nf; i++) {
                struct field *f = add_field(c, u->f[i].name, u->f[i].ty, false, line);
                f->init = u->f[i].init, f->priv = *priv;
                new_dcl(D_FIELD, c, f->name);
            }
        }
        return;
    }
    if (!s.ty) {
        struct declr d = { 0 };
        bool ctor = T[at].t == TK_NAME && T[at].s == c->name;
        if (!ctor && !isop('~') && !isname(N_operator))
            syntax_error(T[at].line, T[at].col,
                T[at].t == TK_NAME ? "'%.*s' does not name a type" : "expected unqualified-id before '%.*s' token",
                T[at].len, T[at].p);
        if (ctor && isopat(at + 1, '<')) T[skip_angle(at + 1) - 1] = T[at], at = skip_angle(at + 1) - 1;  // Class<T>(…)
        struct type *t = declarator(NULL, &d, 0);
        if (!d.fn) unexpected("'('");
        d.fn->ctor = ctor, d.fn->dtor = d.dtor, FN(d.fn)->priv = *priv;
        if (d.conv) t = FN(d.fn)->cty = d.conv;
        if (ctor) CC(c)->ctor = c->name;
        finish_func(d.fn, t, c, &s, true);
        return;
    }
    for (bool first = true;; first = false) {
        struct declr d = { 0 };
        struct type *t = isop(':') ? s.ty : declarator(s.ty, &d, 0);
        if (d.fn) {
            struct cls *in = c;
            if (s.frnd)
                for (in = c->outer; in && in->kind != C_SPACE; in = in->outer) {}
            FN(d.fn)->priv = *priv;
            // a friend that is defined here knows the parameters of the class
            if (s.frnd && c->ntp && !(own_tp && own_tp->n)) {
                struct tps *e = mem(sizeof *e);
                e->tp = c->tp, e->n = c->ntp;
                struct tps *own = own_tp;
                bool def = false;
                for (int j = at; T[j].t != TK_END && !isopat(j, ';'); j++)
                    if (isopat(j, '{')) {
                        def = true;
                        break;
                    }
                own_tp = e;
                if (def) finish_func(d.fn, t, in, &s, true);
                else {
                    func_tail(d.fn, t);
                    expect(';');
                }
                own_tp = own;
            } else finish_func(d.fn, t, in, &s, true);
            return;
        }
        if (s.stat) {
            struct field *f = new_static(c, d.name, t, d.line);
            new_dcl(D_VAR, c, d.name)->f = f;
            f->priv = *priv, f->isconst = s.konst, f->dep = c->ntp > 0;
            if (isop('=') || isop('{')) {
                if (f->dep) put_off()->f = f, skip_value();
                else static_var(f, &s, var_init(t));
            } else if (t->k != TY_REF && !f->dep && (s.inl || s.cexpr)) static_var(f, &s, NULL);
            else f->busy = 2;  // declared; the definition stands outside of the class
        } else {
            if (d.name && find_in(c, d.name) && find_in(c, d.name)->kind == D_FIELD)
                syntax_error(d.line, d.col, "redeclaration of '%s::%s'", c->name->s, d.name->s);
            struct field *f = add_field(c, d.name ? d.name : internf("$%d", c->nf), t, false, d.line);
            f->priv = *priv, f->isconst = t->mut && !s.mut;
            if (d.name) new_dcl(D_FIELD, c, d.name);
            if (accept(':')) {
                struct node *w = cond_expr();
                f->bits = w->op != E_CONST ? 0 : w->v.i ? (u8)w->v.i : NEW_UNIT;
            }
            if (isop('=') || isop('{')) {
                put_off();
                later[nlater - 1].f = (struct field *)(size_t)(c->nf - 1);  // the table of fields may still move
                later[nlater - 1].fn = NULL, later[nlater - 1].cur = c;
                f->busy = 1;
                skip_value();
            }
            CC(c)->noagg |= *priv;
        }
        if (!accept(',')) break;
        (void)first;
    }
    expect(';');
}

static struct type *again;                       // a class is read again for these arguments
struct cls *class_def(int key, struct spec *sp)  // behind "class", "struct" or "union"

{
    want_packed = 0;
    attributes();
    int start = at, wide = want_align, dense = want_packed;
    struct sym *name = NULL;
    struct type **sargs = NULL;
    struct cls *c = NULL, *general = NULL, *in = CUR;
    int ns = 0, line = T[at].line;
    bool local = C != NULL;
    if (T[at].t == TK_NAME) {
        for (;;) {  // struct Outer::Inner { … }
            int j = at + 1;
            if (isopat(j, '<')) j = skip_angle(j);
            if (!isopat(j, DCOLON)) break;
            struct dcl *d = look_name(T[at].s);
            if (!d || (d->kind != D_CLASS && d->kind != D_SPACE))
                syntax_error(T[at].line, T[at].col, "'%s' has not been declared", T[at].s->s);
            in = d->c, at = j + 1, local = false;
        }
        name = T[at++].s;
        if (isop('<')) sargs = targs(&ns);
        acceptn(N_final);
    }
    if (again) sargs = again->arg, ns = again->narg, again = NULL;
    bool def = isop('{') || isop(':');
    struct dcl *d = name ? local ? look_name(name) : find_in(in, name) : NULL;
    if (!def && !d && name && !isop(';')) d = look_name(name);
    if (!def && d && !(d->kind == D_CLASS && isop(';') && own_tp)) {
        if (d->kind == D_CLASS) {
            if (sargs) sp->ty = mk_name(name, d->c, sargs, ns);
            return d->c;
        }
        if (d->kind == D_TYPE && d->ty->c) return d->ty->c;
    }
    if (d && d->kind != D_CLASS) d = d->kind == D_NTYPE && sargs ? d : NULL;
    if (d && local && def && !sargs && (CC(d->c)->done || !d->lnext)) d = CC(d->c)->done ? NULL : d;
    if (sargs) {
        if (!d && !local) d = find_space(in, name, 0);  // struct std::hash<Point>
        if (!d) d = look_name(name);
        if (d && d->kind == D_CLASS) general = d->c;
        else if (d && d->kind == D_NTYPE) {  // hash<T>, formatter<T>, … of the library for a class of the program
            general = find_in(cpp_std, internf("$%s", name->s)) ? find_in(cpp_std, internf("$%s", name->s))->c : NULL;
            if (!general)
                general = new_cls(name, C_CLASS, cpp_std),
                new_dcl(D_CLASS, cpp_std, internf("$%s", name->s))->c = general;
        } else syntax_error(line, 1, "'%s' is not a class template", name->s);
        c = new_cls(name, C_CLASS, in);
        CC(c)->general = general, CC(c)->sargs = sargs, CC(c)->nsargs = ns, CC(c)->where = own_where, own_where = NULL;
        CC(c)->nextspec = CC(general)->specs, CC(general)->specs = c;
        all_params(c);
        CC(c)->stp = c->tp, CC(c)->nstp = c->ntp;
        c->self = mk_name(name, general, sargs, ns);
    } else if (d && !(CC(d->c)->done && def)) c = d->c;
    else if (d && def) syntax_error(line, 1, "redefinition of 'class %s'", name->s);
    else {
        c = new_cls(name ? name
                         : internf("<unnamed %s>",
                               key == N_union        ? "union"
                                   : key == N_struct ? "struct"
                                                     : "class"),
            C_CLASS, in);
        c->unnamed = !name;
        if (name) {
            if (local) declare_name(D_CLASS, name, true)->c = c;
            else new_dcl(D_CLASS, in, name)->c = c;
        }
    }
    if (!sargs && (!c->ntp || def)) {
        all_params(c);
        if (c->ntp) c->self = own_type(c);
        CC(c)->where = own_where, own_where = NULL;
    }
    c->line = line;
    if (!def) return c;
    CC(c)->from = start, CC(c)->key = key;
    CC(c)->isunion = key == N_union, CC(c)->local = local;
    struct cls *cur = CUR;
    struct tps *own = own_tp;
    own_tp = NULL;
    if (accept(':')) do {
            bool virt = false;
            while (isname(N_public) || isname(N_private) || isname(N_protected) || isname(N_virtual))
                virt |= T[at++].id == N_virtual;
            int bl = T[at].line, bc = T[at].col;
            struct type *t = type_name(true);
            if (!t) syntax_error(bl, bc, "expected class-name before '%.*s' token", T[at].len, T[at].p);
            struct cls *b = t->c && !t->dep && (CC(t->c)->specs || CC(t->c)->mixin) ? cls_for(t, NULL) : t->c;
            if (b && !CC(b)->done && !t->dep)
                syntax_error(bl, bc, "invalid use of incomplete type 'class %s'", t->c->name->s);
            if (accept(ELLIPSIS) && t->k == TY_NAME && !t->c) {
                if (!CC(c)->packed) add_field(c, intern("$bases", 6), t_auto, false, bl);
                CC(c)->packed = 1;
            } else {
                if (!t->c && !t->dep)
                    syntax_error(bl, bc, "'%s' as a base class is not supported by Micro C++; use the full C++ (g++)",
                        type_str(t));
                if (!t->c) CC(c)->mixin = true;
                add_base(c, t, b, virt);
            }
        } while (accept(','));
    int from = nlater, open = T[at].line;
    CUR = c, class_depth++;
    expect('{');
    bool priv = key == N_class;
    struct fctx *ctx = C;
    C = NULL;
    while (!isop('}')) {
        if (T[at].t == TK_END) syntax_error(open, 1, "expected '}' at end of input");
        member(c, &priv);
    }
    at++;
    want_packed = 0, attributes();
    CC(c)->wide = MAX(wide, want_align), CC(c)->dense = dense || want_packed ? 1 : pack_at(line);
    C = ctx;
    CUR = cur, class_depth--;
    for (int i = from; i < nlater; i++)
        if (!later[i].fn && later[i].cur == c && (size_t)later[i].f < 100000) later[i].f = &c->f[(size_t)later[i].f];
    int ownf = c->nf;
    struct field *of = c->f;
    lay_out(c);
    for (int i = from; i < nlater; i++)
        if (!later[i].fn && later[i].f >= of && later[i].f < of + ownf) later[i].f = &c->f[c->own + (later[i].f - of)];
    find_specials(c);
    CC(c)->done = 1;
    if (!class_depth || ctx) {
        struct fctx *keep = C;
        C = ctx;
        read_later(from);
        C = keep;
    }
    own_tp = own;
    return c;
}

struct cls *class_again(struct cls *c, struct type *full) {
    static struct tps none;
    struct ccls *x = CC(c);
    struct {
        struct cls *cur;
        struct tps *tp, *own;
        struct dcl *loc;
        struct node *w, *lp;
        struct sym *lt;
        struct fctx *ctx;
        int at, gt, seen, depth;
    } old = { CUR, TP, own_tp, LOC, own_where, last_pack, last_tpack, C, at, no_gt, pack_seen, class_depth };
    if (!x->from || full->narg != c->ntp) return c;
    LOC = NULL;
    for (int i = 0; i < c->ntp; i++) {
        struct type *a = full->arg[i];
        struct dcl *d = mem(sizeof *d);
        if (c->tp[i].pack || (a->k == TY_NAME && !a->c && !a->narg && c->tp[i].def)) return LOC = old.loc, c;
        d->s = c->tp[i].name, d->lnext = LOC, LOC = d;
        if (a->k == TY_NUM) d->kind = D_VALUE, d->v = num_val(a);
        else if (a->k == TY_NAME && a->c && a->c->kind != C_ENUM && CC(a->c)->nown && !a->narg)
            d->kind = D_CLASS, d->c = a->c;
        else d->kind = D_TYPE, d->ty = a;
    }
    at = x->from, CUR = c->outer, TP = NULL, own_tp = &none, own_where = NULL, C = NULL, no_gt = 0, class_depth = 0,
    again = full;
    struct spec sp = { 0 };
    struct cls *r = class_def(x->key, &sp);
    if (all_read) late_names();
    CUR = old.cur, TP = old.tp, own_tp = old.own, LOC = old.loc, own_where = old.w, last_pack = old.lp,
    last_tpack = old.lt, C = old.ctx, at = old.at, no_gt = old.gt, pack_seen = old.seen, class_depth = old.depth;
    return r;
}

static struct cls *enum_def(void) {
    bool scoped = acceptn(N_class) || acceptn(N_struct), local = C != NULL;
    attributes();
    struct sym *name = T[at].t == TK_NAME ? T[at++].s : NULL;
    struct cls *in = CUR;
    while (accept(DCOLON)) {
        struct dcl *d = look_name(name);
        if (d && d->c) in = d->c;
        name = expect_name();
    }
    struct dcl *d = name ? local ? look_name(name) : find_in(in, name) : NULL;
    struct cls *c = d && d->kind == D_CLASS && (!isop('{') || !CC(d->c)->done) ? d->c : NULL;
    // enum Color x;
    if (!c && name && !isop('{') && !isop(':') && !isop(';') && (d = look_name(name)) && d->kind == D_CLASS)
        return d->c;
    if (!c) {
        c = new_cls(name ? name : internf("<unnamed enum>"), C_ENUM, in);
        c->unnamed = !name;
        if (name && local) declare_name(D_CLASS, name, true)->c = c;
        else if (name) new_dcl(D_CLASS, in, name)->c = c;
    }
    CC(c)->scoped = scoped;
    if (!CC(c)->etag) CC(c)->etag = T_I32;
    if (accept(':')) {
        struct spec s = { 0 };
        read_spec(&s);
        if (s.ty && s.ty->k == TY_PRIM) CC(c)->etag = s.ty->tag;
    }
    if (!accept('{')) return c;
    CC(c)->done = 1;
    i64 next = 0;
    struct cls *cur = CUR;
    CUR = c;
    while (!isop('}')) {
        int line = T[at].line, col = T[at].col;
        struct sym *s = expect_name();
        attributes();
        if (accept('=')) {
            struct node *e = cond_expr();
            bool ok;
            val v = const_trial(e, &ok);
            if (!ok || !(IS_INT(v) || v.t == T_BOOL))
                syntax_error(line, col, "enumerator value for '%s' is not an integer constant", s->s);
            next = v.i;
        }
        val v = mk(next == (i32)next ? T_I32 : T_I64, next);
        v.x = (u16)(c->id + 1);
        next++;
        new_dcl(D_VALUE, c, s)->v = v;
        if (!scoped) {
            CUR = cur;
            declare_name(D_VALUE, s, local)->v = v;
            CUR = c;
        }
        if (!accept(',')) break;
    }
    CUR = cur;
    expect('}');
    return c;
}

// ---- declarations everywhere --------------------------------------------------------------------
struct tps *read_template(void)  // template <typename T, int N = 3> requires …

{
    struct tps *e = mem(sizeof *e);
    e->tp = mem(32 * sizeof *e->tp), e->up = TP, TP = e;
    at++;
    expect('<');
    struct node *where = NULL;
    int old = no_gt;
    no_gt = 1;
    while (!isop('>')) {
        struct param *p = &e->tp[e->n];
        if (e->n == 31) syntax_error(T[at].line, T[at].col, "too many template parameters");
        if (isname(N_template)) {
            int up = 0;
            for (at++; T[at].t != TK_END; at++) {
                if (isop('<')) up++;
                if (isop('>') && !--up) break;
            }
            at++;
            if (!acceptn(N_class)) acceptn(N_typename);
            p->tag = 2, p->pack = accept(ELLIPSIS), p->name = T[at].t == TK_NAME ? T[at++].s : internf("$t%d", e->n);
            e->n++;
            if (accept('=')) p->ty = type_name(true);
        } else if ((isname(N_typename) || isname(N_class)) &&
            (T[at + 1].t == TK_NAME ? !isopat(at + 2, DCOLON) : true)) {
            at++;
            p->pack = accept(ELLIPSIS), p->name = T[at].t == TK_NAME ? T[at++].s : internf("$t%d", e->n);
            if (accept('=')) p->ty = type_id();
            e->n++;
        } else {
            struct dcl *d = T[at].t == TK_NAME ? look_name(T[at].s) : NULL;
            int save = at;
            while (d && d->kind == D_SPACE && isopat(at + 1, DCOLON)) at += 2, d = find_space(d->c, T[at].s, 0);
            // template <std::integral T>
            if (d && (d->kind == D_CONCEPT || (d->kind == D_NFUNC && is_trait(d->s->id)))) {
                struct node *n = nd(E_TRAIT);
                n->s = d->s, n->p2 = d->kind == D_CONCEPT ? d : NULL;
                at++;
                int k = 0;
                struct type **a = isop('<') ? targs(&k) : NULL, **b = mem((k + 1) * sizeof *b);
                p->pack = accept(ELLIPSIS), p->name = T[at].t == TK_NAME ? T[at++].s : internf("$t%d", e->n);
                b[0] = named(p->name), b[0]->dep = 1, b[0]->pack = p->pack;
                if (k) memcpy(b + 1, a, k * sizeof *b);
                n->p = b, n->slot = k + 1;
                if (accept('=')) p->ty = type_id();
                e->n++;
                if (p->pack) {  // template <std::integral... T>: every one of them
                    struct node *all = nd(E_FOLD);
                    all->q = E_AND, all->w = 1, all->a = n, all->s = p->name, n = all;
                }
                where = and_node(where, n);
            } else {
                at = save;
                struct spec s = { 0 };
                struct declr dd = { 0 };
                read_spec(&s);
                if (!s.ty) unexpected("'typename' or type-specifier");
                p->ty = declarator(s.ty, &dd, 1), p->tag = 1, p->pack = dd.pack,
                p->name = dd.name ? dd.name : internf("$t%d", e->n);
                e->n++;
                if (accept('=')) p->def = cond_expr();
            }
        }
        if (!accept(',')) break;
    }
    no_gt = old;
    expect('>');
    if (acceptn(N_requires)) where = and_node(where, constraint());
    own_where = where;
    return e;
}

static void renamed(struct tps *e)  // a member outside of its class may give the parameters other names

{
    for (int j = at; T[j].t != TK_END && !isopat(j, '(') && !isopat(j, '{') && !isopat(j, ';') && !isopat(j, '=');
        j++) {
        if (T[j].t != TK_NAME || !isopat(j + 1, '<')) continue;
        int k = skip_angle(j + 1);
        struct dcl *d = isopat(k, DCOLON) ? look_name(T[j].s) : NULL;
        if (!d || d->kind != D_CLASS || CC(d->c)->nown != e->n) continue;
        bool same = true;
        for (int i = 0; i < e->n; i++) same &= e->tp[i].name == d->c->tp[i].name;
        if (same) return;
        e->as = mem(e->n * sizeof *e->as);
        for (int i = 0; i < e->n; i++) e->as[i] = d->c->tp[i].name;
        return;
    }
}

static void declaration(bool member);
static void template_decl(bool memb) {
    struct tps *tp = TP, *own = own_tp;
    struct node *w = own_where;
    struct tps *e = read_template();
    if (isname(N_template)) {  // template <class T> template <class U> void C<T>::f(U)
        renamed(e);
        struct tps *in = read_template();
        own_tp = in;
        declaration(false);
        TP = tp, own_tp = own, own_where = w;
        return;
    }
    if (!memb) renamed(e);
    own_tp = e;
    if (acceptn(N_concept)) {
        struct sym *s = expect_name();
        struct dcl *d = new_dcl(D_CONCEPT, CUR, s);
        d->tp = e->tp, d->ntp = (u8)e->n;
        expect('=');
        d->x = cond_expr();
        expect(';');
    } else if (isname(N_using)) {
        at++;
        struct sym *s = expect_name();
        attributes();
        expect('=');
        struct dcl *d = new_dcl(D_TYPE, CUR, s);
        d->tp = e->tp, d->ntp = (u8)e->n, d->ty = type_id();
        expect(';');
    } else if (memb) {
        bool priv = false;
        if (isname(N_friend)) {
            int j = at;
            while (!isopat(j, ';') && !isopat(j, '{') && T[j].t != TK_END) j++;
            if (isopat(j, ';')) {
                at = j + 1;
                goto done;
            }
        }
        member(CUR, &priv);
    } else declaration(false);

done:
    TP = tp, own_tp = own, own_where = w;
}

static void use_space(struct cls *c, struct cls *u) {
    struct ccls *x = CC(c);
    if ((x->nuses & (x->nuses - 1)) == 0) {
        struct cls **b = mem((x->nuses * 2 + 1) * sizeof *b);
        if (x->nuses) memcpy(b, x->uses, x->nuses * sizeof *b);
        x->uses = b;
    }
    x->uses[x->nuses++] = u;
}

static struct cls *space_path(void)  // a::b as a namespace

{
    struct cls *in = NULL;
    if (accept(DCOLON)) in = cpp_global;
    do {
        int line = T[at].line, col = T[at].col;
        struct sym *s = expect_name();
        struct dcl *d = in ? find_space(in, s, 0) : look_name(s);
        if (!d || d->kind != D_SPACE) syntax_error(line, col, "'%s' is not a namespace-name", s->s);
        in = d->c;
    } while (accept(DCOLON));
    return in;
}

static void using_decl(bool local) {
    at++;
    if (acceptn(N_namespace)) {
        struct cls *u = space_path();
        expect(';');
        use_space(CUR->kind == C_SPACE || !local ? CUR : cpp_global, u);
        return;
    }
    if (acceptn(N_enum)) {  // using enum Color;
        struct type *t = type_name(true);
        if (t && t->c)
            for (int i = 0; i < LEN(dtab); i++)
                for (struct dcl *d = dtab[i], *next; d; d = next) {
                    next = d->next;
                    if (d->in == t->c && d->kind == D_VALUE) declare_name(D_VALUE, d->s, local)->v = d->v;
                }
        expect(';');
        return;
    }
    if (T[at].t == TK_NAME && isopat(at + 1, '=')) {
        struct sym *s = T[at].s;
        at += 2;
        struct type *t = type_id();
        declare_name(D_TYPE, s, local)->ty = t;
        expect(';');
        return;
    }
    do {
        int start = at, line = T[at].line, col = T[at].col;
        acceptn(N_typename);
        // using Ts::operator()...;
        if (CUR->kind != C_SPACE && T[at].t == TK_NAME && (isopat(at + 1, DCOLON) || isopat(at + 1, '<')) &&
            !look_name(T[at].s) && (CC(CUR)->packed || tparam(T[at].s))) {
            while (!isop(';')) at++;
            break;
        }
        struct cls *in = accept(DCOLON) ? cpp_global : NULL;
        struct type *t = NULL;
        struct sym *prev = NULL;
        for (;;) {  // the last name
            int j = at + 1;
            if (isopat(j, '<')) j = skip_angle(j);
            if (!isopat(j, DCOLON)) break;
            struct dcl *d =
                in ? in->kind == C_SPACE ? find_space(in, T[at].s, 0) : find_member(in, T[at].s) : look_name(T[at].s);
            if (!d || !(d->c || d->ty)) syntax_error(T[at].line, T[at].col, "'%s' has not been declared", T[at].s->s);
            prev = T[at].s;
            in = d->c ? d->c : d->ty->c, at = j + 1;
            t = d->kind == D_CLASS ? d->c->self : NULL;
            if (d->kind == D_TYPE && in && in->kind != C_ENUM && !d->ty->dep && (CC(in)->specs || CC(in)->mixin))
                in = cls_for(d->ty, NULL);
        }
        struct sym *s = isname(N_operator) ? operator_name(&t) : expect_name();
        (void)start;
        if (CUR->kind != C_SPACE && in && in->kind != C_SPACE) {  // using Base::Base, using Base::f
            struct cls *b = in;
            // the constructors of the parents work here, too
            if (s == b->name || s == prev || (in->ntp && s == in->name)) CC(CUR)->bits = 1;
            else if (find_member(b, s)) {
                struct dcl *d = find_member(b, s);
                if (d->kind == D_FUNC) CC(CUR)->scoped = 1, new_dcl(D_VALUE, CUR, internf("using %s", s->s))->c = b;
                else {
                    struct dcl *x = new_dcl(d->kind, CUR, s), *next = x->next;
                    struct cls *w = x->in;
                    *x = *d, x->next = next, x->in = w;
                }
            }
        } else {
            struct dcl *d = in ? in->kind == C_SPACE ? find_space(in, s, 0) : find_member(in, s) : look_name(s);
            if (!d) syntax_error(line, col, "'%s' has not been declared", s->s);
            struct dcl *x = declare_name(d->kind, s, local), *next = x->next, *ln = x->lnext;
            struct cls *w = x->in;
            *x = *d, x->next = next, x->lnext = ln, x->in = w;
        }
    } while (accept(','));
    expect(';');
}

static struct node *var_init(struct type *t)  // "= x", "(x, y)" or "{x, y}" behind the name of a variable

{
    struct node *n;
    int k;
    if (accept('=')) {
        if (!isop('{')) return assign_expr();
        if (t->k == TY_AUTO || t->k == TY_REF) return brace_list();
        n = nd(E_MAKE);
        at++;
        n->ty = t, n->q = 1, n->w = 1, n->b = call_args('}', &k, &n->lin), n->slot = k;
        return n;
    }
    if (isop('{') || isop('(')) {
        n = nd(E_MAKE);
        n->ty = t, n->q = isop('{');
        at++;
        n->b = call_args(n->q ? '}' : ')', &k, &n->lin), n->slot = k;
        if (t->k == TY_AUTO || t->k == TY_REF) {  // auto x{5}, int &r(x)
            if (k != 1)
                syntax_error(n->line, n->col, "direct-list-initialization of 'auto' requires exactly one element");
            return n->b;
        }
        return n;
    }
    return NULL;
}

static struct node **init_tail;
struct node *global_inits;
static void static_var(struct field *f, struct spec *s, struct node *init)  // of a namespace or a class

{
    f->init = init, f->busy = 0;
    // its value may already be needed to go on reading
    if (s->cexpr || (f->isconst && (!f->ty || f->ty->k == TY_PRIM))) {
        bool ok;
        struct node *n = mknode(E_STATIC, f->line);
        n->p = f;
        cpp_trial(n, F, &ok);
        if (ok) return;
        f->sv = NILV;
    }
    struct node *n = mknode(E_STATIC, f->line);
    n->p = f;
    if (f->ty && f->ty->k == TY_PRIM) f->sv = defval(f->ty, NULL);
    if (!init_tail) init_tail = &global_inits;
    *init_tail = n, init_tail = &n->next;
}

static void declaration(bool memb)  // of a namespace

{
    struct spec s = { 0 };
    int line = T[at].line, col = T[at].col, j = at + isname(N_explicit);
    // a deduction guide: Name(A, B) -> Name<A>;
    if (T[j].t == TK_NAME && isopat(j + 1, '(') && isopat(skip_bracket(j + 1), OP2('-', '>'))) {
        struct dcl *d = look_name(T[j].s);
        struct func *fn = func_new(T[j].s, line);
        if (!d || d->kind != D_CLASS) syntax_error(line, col, "'%s' does not name a type", T[j].s->s);
        at = j + 1;
        fn->tp = own_tp ? own_tp->tp : NULL, fn->ntp = own_tp ? own_tp->n : 0, own_tp = NULL;
        params(fn);
        expect(OP2('-', '>'));
        fn->ret = type_id(), FN(fn)->pool = CC(d->c)->guides, CC(d->c)->guides = fn;
        expect(';');
        return;
    }
    read_spec(&s);
    if (s.tdef) {
        typedef_names(&s, false);
        return;
    }
    if (accept(';')) return;  // struct X { … };
    if (!s.ty) {              // Class::Class(…), Class::~Class(), Class::operator bool()
        struct declr d = { 0 };
        if (T[at].t != TK_NAME && !isop(DCOLON)) unexpected("unqualified-id");
        if (T[at].t == TK_NAME && !isopat(at + 1, DCOLON) && !isopat(at + 1, '<') && T[at].id != N_operator)
            syntax_error(line, col, "'%s' does not name a type", T[at].s->s);
        struct type *t = declarator(NULL, &d, 0);
        if (!d.fn) syntax_error(line, col, "'%s' does not name a type", d.name ? d.name->s : "?");
        if (!d.in && !d.conv) syntax_error(line, col, "ISO C++ forbids declaration of '%s' with no type", d.name->s);
        d.fn->ctor = d.in && d.name == d.in->name, d.fn->dtor = d.dtor;
        if (d.conv) t = FN(d.fn)->cty = d.conv;
        finish_func(d.fn, t, d.in ? d.in : CUR, &s, false);
        return;
    }
    for (;;) {
        struct declr d = { 0 };
        if (s.ty->k == TY_AUTO && (isop('[') || (isop('&') && isopat(at + 1, '['))))
            syntax_error(line, col, "structured bindings outside of functions are not supported by Micro C++");
        struct type *t = declarator(s.ty, &d, 0);
        if (d.fn) {
            struct cls *in = d.in ? d.in : CUR;
            if (d.fn->name->id == N_main && in == cpp_global) {
                func_tail(d.fn, t);
                if (accept(';')) return;
                enter_func(in, d.fn, true);
                cpp_main = d.fn;
                read_body(d.fn);
                return;
            }
            struct dcl *x = d.in ? find_in(d.in, d.name) : NULL;
            if (d.in && d.in->kind != C_SPACE && x && x->fn && x->fn->stat) d.fn->stat = 1;
            finish_func(d.fn, t, in, &s, memb);
            return;
        }
        struct cls *in = d.in ? d.in : CUR;
        struct dcl *x = find_in(in, d.name);
        struct cls *cur = CUR;
        if (d.in) {
            if (!x || x->kind != D_VAR)
                syntax_error(d.line, d.col, "'%s' is not a static data member of '%s'", d.name->s, d.in->name->s);
            CUR = d.in;
            struct node *init = var_init(t);
            CUR = cur;
            if (x->f->dep) x->f->init = init, x->f->ty = t, x->f->busy = 0;  // each instance has its own
            else if (!(x->f->init && !init)) x->f->ty = t, static_var(x->f, &s, init);
        } else if (d.xa) {  // template <class T> constexpr bool is_pointer<T *> = true
            if (!x || x->kind != D_TVAR) syntax_error(d.line, d.col, "'%s' is not a template variable", d.name->s);
            if (!x->c) {  // classes find out which one fits
                x->c = new_cls(d.name, C_CLASS, in);
                x->c->tp = x->tp, x->c->ntp = x->ntp, CC(x->c)->nown = x->ntp, CC(x->c)->done = true;
            }
            struct cls *c = new_cls(d.name, C_CLASS, in);
            struct ccls *k = CC(c);
            k->general = x->c, k->sargs = d.xa, k->nsargs = d.xn, k->where = own_where, own_where = NULL,
            k->done = true;
            k->nextspec = CC(x->c)->specs, CC(x->c)->specs = c;
            if (own_tp) k->stp = own_tp->tp, k->nstp = own_tp->n;
            k->var = new_static(in, d.name, t, d.line);
            k->var->dep = 1, k->var->init = var_init(t);
        } else if (own_tp && own_tp->n) {  // template <class T> constexpr T pi = …
            struct field *f = new_static(in, d.name, t, d.line);
            x = new_dcl(D_TVAR, in, d.name);
            x->f = f, x->tp = own_tp->tp, x->ntp = (u8)own_tp->n;
            f->dep = 1, f->init = var_init(t);
        } else {
            if (x && x->kind == D_VAR && !(x->f->busy == 2))
                syntax_error(d.line, d.col, "redefinition of '%s'", d.name->s);
            struct field *f = x && x->kind == D_VAR ? x->f : new_static(in, d.name, t, d.line);
            if (!x || x->kind != D_VAR) new_dcl(D_VAR, in, d.name)->f = f;
            f->ty = t, f->isconst = s.konst;
            struct node *init = var_init(t);
            if (s.ext && !init) f->busy = 2;
            else static_var(f, &s, init);
        }
        if (!accept(',')) break;
    }
    if (!isop(';')) unexpected("',' or ';'");
    at++;
}

static void top(void);

static void in_space(struct cls *c) {
    struct cls *cur = CUR;
    int line = T[at].line;
    CUR = c;
    expect('{');
    while (!isop('}')) {
        if (T[at].t == TK_END) syntax_error(line, 1, "expected '}' at end of input");
        top();
    }
    at++;
    CUR = cur;
}

static void space_decl(bool inl) {
    at++;
    attributes();
    if (isop('{')) {  // without a name
        in_space(CUR);
        return;
    }
    struct cls *cur = CUR;
    for (;;) {
        if (acceptn(N_inline)) inl = true;
        struct sym *s = expect_name();
        if (accept('=')) {
            struct cls *u = space_path();
            new_dcl(D_SPACE, CUR, s)->c = u;
            expect(';');
            return;
        }
        struct dcl *d = CUR == cpp_std ? find_space(CUR, s, 0) : find_in(CUR, s);
        if (d && d->kind != D_SPACE) d = NULL;
        if (!d && s->id == N_std && CUR == cpp_global) d = find_in(cpp_global, s);
        if (!d) {
            d = new_dcl(D_SPACE, CUR, s);
            d->c = new_cls(s, C_SPACE, CUR);
            if (inl) use_space(CUR, d->c);
        }
        if (!accept(DCOLON)) {
            in_space(d->c);
            break;
        }
        CUR = d->c;
    }
    CUR = cur;
}

static void top(void) {
    if (accept(';')) return;
    attributes();
    if (isname(N_namespace)) space_decl(false);
    else if (isname(N_inline) && isnameat(at + 1, N_namespace)) at++, space_decl(true);
    else if (isname(N_using)) using_decl(false);
    else if (isname(N_static_assert)) static_assertion();
    else if (isname(N_template)) {
        if (isopat(at + 1, '<')) template_decl(false);
        else
            while (!accept(';')) at++;  // template class X<int>;
    } else if (isname(N_extern) && T[at + 1].t == TK_STR) {
        at += 2;
        if (!accept('{')) {
            top();
            return;
        }
        while (!accept('}')) top();
    } else if (isname(N_asm)) {
        while (!accept(';')) at++;
    } else if (isname(N_import) || isname(N_module) || isname(N_export))
        syntax_error(T[at].line, T[at].col, "modules are not supported by Micro C++; use the full C++ (g++)");
    else declaration(false);
}

// ---- statements ---------------------------------------------------------------------------------
static bool inner_name(int i)  // behind a type: (*name)(…), (*name[3])(…), (&name)[3], (Class::*name)(…)

{
    if (!isopat(i, '(')) return false;
    int j = i + 1;
    if (T[j].t == TK_NAME && isopat(j + 1, DCOLON) && isopat(j + 2, '*')) j += 2;
    if (!isopat(j, '*') && !isopat(j, '&') && !isopat(j, OP2('&', '&'))) return false;
    while (isopat(j, '*') || isopat(j, '&') || isopat(j, OP2('&', '&')) || isnameat(j, N_const)) j++;
    if (T[j].t != TK_NAME) return false;
    if (isopat(j + 1, '[')) return true;
    return isopat(j + 1, ')') && (isopat(j + 2, '(') || isopat(j + 2, '[') || isopat(j + 2, '=') || isopat(j + 2, ';'));
}

static bool decl_follows(void) {
    struct tok *k = &T[at];
    if (isop('[') && isopat(at + 1, '[')) return true;
    if (k->t != TK_NAME && !isop(DCOLON)) return false;
    if (k->t == TK_NAME) switch (k->id) {
        case N_static:
        case N_constinit:
        case N_consteval:
        case N_typedef:
        case N_extern:
        case N_thread_local:
        case N_register:
        case N_struct:
        case N_class:
        case N_union:
        case N_enum:
        case N_typename:
        case N_inline:
        case N_alignas: return true;
        case N_this:
        case N_new:
        case N_delete:
        case N_sizeof:
        case N_throw:
        case N_operator: return false;
        }
    if (k->t == TK_NAME && type_word(k->id)) {
        if (k->id == N_decltype) {
            int e = skip_bracket(at + 1);
            return T[e].t == TK_NAME || isopat(e, '*') || isopat(e, '&') || isopat(e, OP2('&', '&'));
        }
        int e = at + 1;
        while (T[e].t == TK_NAME && type_word(T[e].id)) e++;
        return (!isopat(e, '(') && !isopat(at + 1, '{')) || inner_name(e);
    }
    int save = at, seen = pack_seen;
    struct node *last = last_pack;
    struct type *t = type_name(false);
    int e = at;
    at = save, pack_seen = seen, last_pack = last;
    if (!t) return type_start(at);  // std::integral auto x
    while (isnameat(e, N_const)) e++;
    if (T[e].t == TK_NAME) return true;
    if (isopat(e, '*') || isopat(e, '&') || isopat(e, OP2('&', '&'))) return true;
    return inner_name(e);
}

static struct node *bindings(struct spec *s)  // auto [a, b] = …

{
    struct node *n = nd(E_DECLN), *p = nd(E_PTUPLE), **tail = &p->b;
    n->q = accept('&') ? 1 : accept(OP2('&', '&')) ? 2 : 0;
    expect('[');
    n->c = p;
    do {
        struct node *b = nd(E_PBIND);
        b->s = expect_name();
        *tail = b, tail = &b->next, p->slot++;
    } while (accept(','));
    expect(']');
    (void)s;
    return n;
}

static void bind_names(struct node *n)  // they can only be seen behind the value

{
    n->slot = cdeclare(intern("$hidden", 7), NULL, false)->slot;
    for (struct node *b = n->c->b; b; b = b->next) b->slot = cdeclare(b->s, NULL, true)->slot;
}

static struct node *local_vars(struct spec *s)  // behind the type, without the ";"

{
    struct node *list = NULL, **tail = &list;
    if (s->ty->k == TY_AUTO && (isop('[') || ((isop('&') || isop(OP2('&', '&'))) && isopat(at + 1, '[')))) {
        struct node *n = bindings(s);
        if (isop(':')) return n;
        n->a = var_init(t_auto);
        if (!n->a) unexpected("initializer");
        bind_names(n);
        return n;
    }
    do {
        struct declr d = { 0 };
        struct type *t = declarator(s->ty, &d, 0);
        if (d.fn) {  // the declaration of a function
            func_tail(d.fn, t);
            continue;
        }
        if (s->stat || s->tl) {
            struct field *f = new_static(CUR, d.name, t, d.line);
            struct dcl *x = declare_name(D_VAR, d.name, true);
            x->f = f;
            f->dep = TP != NULL;
            struct node *n = nd(E_STATIC);
            n->p = f, f->init = var_init(t), n->q = 1;
            f->busy = 0;
            *tail = n, tail = &n->next;
            continue;
        }
        struct node *n = nd(E_DECL);
        n->line = d.line, n->col = d.col;
        struct var *v = NULL;
        bool self = t->k != TY_AUTO;  // auto x = x + 1 means the outer x
        for (int i = C->nv - 1; i >= 0 && self; i--)
            if (C->v[i].s == d.name) self = false;
        if (self) v = cdeclare(d.name, t, t->k == TY_REF);
        n->a = var_init(t);
        if (!v) v = cdeclare(d.name, t, t->k == TY_REF);
        n->slot = v->slot, n->ty = t->k == TY_AUTO && !t->size ? NULL : t, n->s = d.name;
        if (!n->a && t->k == TY_REF)
            syntax_error(d.line, d.col, "'%s' declared as reference but not initialized", d.name->s);
        if (!n->a && t->k == TY_AUTO && !t->size)
            syntax_error(d.line, d.col, "declaration of 'auto %s' has no initializer", d.name->s);
        if (n->a && n->a->op == E_MAKE && n->a->ty == t) n->ty = NULL, n->w = 1;
        if (s->cexpr && n->a) {  // a constant: the sizes of arrays and templates can use it
            bool ok;
            val c = n->a->op == E_CONST ? n->a->v : const_trial(n->a, &ok);
            if ((n->a->op == E_CONST || ok) && c.t <= T_FLT && c.t != T_NIL) {
                if (n->ty && n->ty->k == TY_PRIM) c = conv(c, n->ty, NULL);
                declare_name(D_VALUE, d.name, true)->v = c;
                C->v[C->nv - 1].changed = 9;
            }
        }
        *tail = n, tail = &n->next;
    } while (accept(','));
    if (list && !list->next) return list;
    struct node *n = nd(E_SEQ);
    n->a = list;
    return n;
}

static struct node *simple_decl(void)  // a declaration without its ";"

{
    struct spec s = { 0 };
    read_spec(&s);
    if (s.tdef) {
        do {
            struct declr d = { 0 };
            struct type *t = declarator(s.ty, &d, 1);
            if (!d.name) unexpected("unqualified-id");
            declare_name(D_TYPE, d.name, true)->ty = t;
        } while (accept(','));
        return nd(E_NOP);
    }
    if (isop(';')) return nd(E_NOP);
    if (!s.ty) unexpected("type-specifier");
    return local_vars(&s);
}

struct scope {
    int nv, slots;
    struct dcl *loc;
};

static struct scope open_scope(void) { return (struct scope){ C->nv, C->slots, LOC }; }
static void close_scope(struct scope s) { C->nv = s.nv, C->slots = s.slots, LOC = s.loc; }
static struct node *condition(void)  // of if, while, switch: may declare a variable

{
    if (!decl_follows()) return temp(expr());
    struct node *d = simple_decl(), *n = nd(E_IFC);
    n->a = d;
    while (d->op == E_SEQ) d = d->a;
    if (d->op == E_DECLN) n->b = d->c->b, n->q = 1, n->slot = d->slot;
    else {
        struct node *l = mknode(E_LOCAL, d->line);
        l->slot = d->slot, l->s = d->s, n->b = l;
    }
    return n;
}

static struct node *in_block(struct node *first, struct node *n)  // { first; n }

{
    struct node *b = mknode(E_BLOCK, n->line);
    b->a = first, first->next = n;
    return b;
}

static struct node *scoped(void)  // a statement with a scope of its own

{
    struct scope s = open_scope();
    struct node *n = statement();
    close_scope(s);
    if (n->op == E_DECL || n->op == E_SEQ || n->op == E_DECLN) {
        struct node *b = mknode(E_BLOCK, n->line);
        b->a = n;
        return b;
    }
    return n;
}

static struct node *if_stmt(void) {
    struct node *n = nd(E_IF), *init = NULL;
    struct scope s = open_scope();
    at++;
    bool cx = acceptn(N_constexpr);
    if (isop('!') && isnameat(at + 1, N_consteval)) at++;
    if (acceptn(N_consteval)) n->a = konst(vbool(false), n->line);
    else {
        expect('(');
        if (isop(';')) at++;
        else {
            int j = at, d = 0;
            for (; T[j].t != TK_END; j++) {  // if (init; condition)
                if (T[j].t != TK_OP) continue;
                if (T[j].id == '(' || T[j].id == '{' || T[j].id == '[') d++;
                else if ((T[j].id == ')' || T[j].id == '}' || T[j].id == ']') && --d < 0) break;
                else if (T[j].id == ';' && !d) break;
            }
            if (isopat(j, ';')) {
                init = isname(N_using) || isname(N_typedef) ? (using_decl(true), at--, nd(E_NOP))
                    : decl_follows()                        ? simple_decl()
                                                            : expr();
                expect(';');
            }
        }
        n->a = condition();
        expect(')');
    }
    n->w = cx;
    n->b = scoped();
    if (acceptn(N_else)) n->c = scoped();
    close_scope(s);
    if (n->a->op == E_IFC && !init) init = mknode(E_NOP, n->line);
    return init ? in_block(init, n) : n;
}

static struct node *for_stmt(void) {
    struct node *n;
    struct scope s = open_scope();
    int line = T[at].line, d = 0;
    at++;
    expect('(');
    int j = at, semi = 0, ask = 0;
    for (; T[j].t != TK_END; j++) {  // is there a ":" behind a declaration?
        if (T[j].t != TK_OP) continue;
        int o = T[j].id;
        if (o == '(' || o == '{' || o == '[') d++;
        else if ((o == ')' || o == '}' || o == ']') && --d < 0) break;
        else if (d) continue;
        else if (o == ';') semi++;
        else if (o == '?') ask++;
        else if (o == ':' && !ask--) break;
    }
    if (isopat(j, ':') && semi <= 1) {
        struct node *init = NULL;
        if (semi) init = decl_follows() ? simple_decl() : expr(), expect(';');
        n = mknode(E_EACH, line);
        struct spec sp = { 0 };
        read_spec(&sp);
        if (!sp.ty) unexpected("type-specifier");
        if (sp.ty->k == TY_AUTO && (isop('[') || ((isop('&') || isop(OP2('&', '&'))) && isopat(at + 1, '[')))) {
            n->c = bindings(&sp), n->q = n->c->q != 0;
            expect(':');
            n->a = isop('{') ? brace_list() : expr();
            bind_names(n->c);
            n->slot = n->c->slot;
        } else {
            struct declr dd = { 0 };
            struct type *t = declarator(sp.ty, &dd, 0);
            expect(':');
            n->a = isop('{') ? brace_list() : expr();
            struct var *v = cdeclare(dd.name, t, t->k == TY_REF);
            n->slot = v->slot, n->q = t->k == TY_REF;
            struct type *u = n->q ? t->arg[0] : t;
            n->ty = u->k == TY_AUTO && !u->size && u->mut == 0 && !(n->q && t->rval) ? n->q ? t : NULL : t;
            if (u->k == TY_AUTO && !n->q) n->ty = NULL;
        }
        expect(')');
        n->d = scoped();
        close_scope(s);
        return init ? in_block(init, n) : n;
    }
    n = mknode(E_FOR, line);
    if (!isop(';')) n->a = decl_follows() ? simple_decl() : expr();
    expect(';');
    if (!isop(';')) n->b = condition();
    expect(';');
    if (!isop(')')) n->c = temp(expr());
    expect(')');
    n->d = scoped();
    close_scope(s);
    return n;
}

static struct node *try_stmt(void) {
    struct node *n = nd(E_CATCH), **tail = &n->b;
    at++;
    n->a = block();
    if (!isname(N_catch)) unexpected("'catch'");
    while (isname(N_catch)) {
        struct node *c = nd(E_ARM);
        struct scope s = open_scope();
        at++;
        expect('(');
        c->slot = -1;
        if (!accept(ELLIPSIS)) {
            struct spec sp = { 0 };
            struct declr d = { 0 };
            read_spec(&sp);
            if (!sp.ty) unexpected("type-specifier");
            struct type *t = declarator(sp.ty, &d, 1), **ty = mem(sizeof *ty);
            c->w = t->k == TY_REF, ty[0] = c->w ? t->arg[0] : t;
            c->p = ty, c->q = 1;
            if (d.name) c->slot = cdeclare(d.name, t, c->w)->slot;
        }
        expect(')');
        c->a = block();
        close_scope(s);
        *tail = c, tail = &c->next;
    }
    return n;
}

struct node *statement(void) {
    struct node *n;
    attributes();
    if (isop('{')) return block();
    if (accept(';')) return nd(E_NOP);
    if (T[at].t == TK_NAME) {
        // a label for goto
        if (isopat(at + 1, ':') && T[at].id != N_default && T[at].id != N_public && T[at].id != N_private) {
            n = nd(E_LABEL);
            n->s = T[at].s, at += 2;
            return n;
        }
        switch (T[at].id) {
        case N_if: return if_stmt();
        case N_for: return for_stmt();
        case N_while: {
            struct scope s = open_scope();
            n = nd(E_WHILE);
            at++, expect('(');
            n->a = condition();
            expect(')');
            n->b = scoped();
            close_scope(s);
            return n;
        }
        case N_do:
            n = nd(E_DO);
            at++;
            n->b = scoped();
            if (!acceptn(N_while)) unexpected("'while'");
            expect('(');
            n->a = temp(expr());
            expect(')'), expect(';');
            return n;
        case N_switch: {
            struct node *init = NULL;
            struct scope s = open_scope();
            n = nd(E_SWITCH);
            at++, expect('(');
            int j = at;
            while (!isopat(j, ';') && !isopat(j, '{') && T[j].t != TK_END) j++;
            if (isopat(j, ';')) init = decl_follows() ? simple_decl() : expr(), expect(';');
            n->a = condition();
            expect(')');
            n->b = isop('{') ? block() : statement();
            close_scope(s);
            return init ? in_block(init, n) : n;
        }
        case N_case:
            n = nd(E_CASE);
            at++;
            n->a = cond_expr();
            if (accept(ELLIPSIS)) n->b = cond_expr();
            expect(':');
            return n;
        case N_default:
            n = nd(E_CASE);
            at++, expect(':');
            return n;
        case N_return:
            n = nd(E_RETURN);
            at++;
            if (!isop(';')) n->a = isop('{') ? brace_list() : expr();
            expect(';');
            if (n->a) returned(n);
            if (n->a && n->a->op == E_LOCAL && C->fn->ctor) n->w = 0;
            return n;
        case N_co_return:
        case N_co_yield:
        case N_co_await:
            syntax_error(T[at].line, T[at].col, "coroutines are not supported by Micro C++; use the full C++ (g++)");
        case N_break:
        case N_continue:
            n = nd(T[at].id == N_break ? E_BREAK : E_CONTINUE);
            at++, expect(';');
            return n;
        case N_goto:
            n = nd(E_BREAK);
            at++, n->s = expect_name();
            expect(';');
            return n;
        case N_try: return try_stmt();
        case N_using: using_decl(true); return nd(E_NOP);
        case N_static_assert: static_assertion(); return nd(E_NOP);
        case N_asm:
            while (!accept(';')) at++;
            return nd(E_NOP);
        case N_namespace: {
            at++;
            struct sym *s = expect_name();
            expect('=');
            declare_name(D_SPACE, s, true)->c = space_path();
            expect(';');
            return nd(E_NOP);
        }
        }
    }
    if (decl_follows()) {
        n = simple_decl();
        expect(';');
        return n;
    }
    n = expr();
    expect(';');
    if (raii && n->op != E_CONST) {
        struct node *x = mknode(E_EXPR, n->line);
        x->a = n;
        return x;
    }
    return n;
}

struct node *block(void) {
    struct node *n = nd(E_BLOCK), **tail = &n->a;
    struct scope s = open_scope();
    int line = T[at].line;
    expect('{');
    while (!isop('}')) {
        if (T[at].t == TK_END) syntax_error(line, 1, "expected '}' at end of input");
        struct node *x = statement();
        if (x->op == E_NOP) continue;
        if (x->op == E_LABEL) n->op = E_LABELS;
        *tail = x;
        while (*tail) tail = &(*tail)->next;
    }
    at++;
    close_scope(s);
    return n;
}

// ---- the whole program --------------------------------------------------------------------------
static bool two_args(int i)  // (a, b) or {a, b}

{
    int d = 0;
    for (; T[i].t != TK_END; i++) {
        if (T[i].t != TK_OP) continue;
        int o = T[i].id;
        if (o == '(' || o == '{' || o == '[') d++;
        else if (o == ')' || o == '}' || o == ']') {
            if (!--d) return false;
        } else if (o == ',' && d == 1) return true;
    }
    return false;
}

static void ends_matter(void)  // only then the end of every object is followed

{
    for (int i = 0; i < ntok && !raii; i++) {
        if (isopat(i, '~') && T[i + 1].t == TK_NAME && isopat(i + 2, '(') && i &&
            !(T[i - 1].t == TK_NAME && T[i - 1].id == N_return) &&
            (T[i - 1].t == TK_OP ? strchr(";{}:", T[i - 1].id & 255) != NULL : true)) {
            int e = skip_bracket(i + 2);
            while (isnameat(e, N_noexcept) || isnameat(e, N_override)) e++;
            if (!(isopat(e, '=') && isnameat(e + 1, N_default))) raii = true;
        }
        if (T[i].t != TK_NAME) continue;
        switch (T[i].id) {
        case N_use_count:
        case N_weak_ptr:
        case N_lock_guard:
        case N_unique_lock:
        case N_scoped_lock:
        case N_shared_lock:
        case N_jthread:
        case N_expired:
        case N_unique:
        case N_ofstream:
        case N_fstream: raii = T[i].id != N_unique || isopat(i - 1, '.'); break;
        case N_unique_ptr:
        case N_shared_ptr:
            if (isopat(i + 1, '<')) {
                int e = skip_angle(i + 1), d = 0;
                for (int j = i + 1; j < e; j++) {
                    if (isopat(j, '<') || isopat(j, '(')) d++;
                    else if (isopat(j, '>') || isopat(j, ')')) d--;
                    else if (isopat(j, ',') && d == 1) raii |= T[i].id == N_unique_ptr;
                }
                if (T[e].t == TK_NAME) e++;
                if (T[i].id == N_shared_ptr && (isopat(e, '(') || isopat(e, '{')) && two_args(e)) raii = true;
            }
            break;
        }
    }
}

__asm__(
    ".section .rodata\n.globl cpp_prelude\ncpp_prelude:\n\t.incbin \"user/micro/prelude.cpp\"\n.globl cpp_prelude_end\ncpp_prelude_end:\n\t.byte 0\n.previous\n");

// does the program use one of these names?
static bool wanted(const char *p, const char *e, const struct tok *k, int n) {
    for (const char *q; p < e; p = q) {
        while (p < e && *p == ' ') p++;
        for (q = p; q < e && *q != ' ';) q++;
        struct sym *s = q > p ? intern(p, (int)(q - p)) : NULL;
        for (int i = 0; s && i < n; i++)
            if (k[i].t == TK_NAME && k[i].s == s) return true;
    }
    return false;
}

static void one_file(const char *from, const char *to)  // the part of the library that is written in C++

{
    int n = (int)(to - from);
    char *b = mem((size_t)n + 1);
    memcpy(b, from, n);
    extern void lex_reset(void);
    const char *f = file_name, *s = source;
    file_name = "prelude.cpp", source = b;
    lex_reset();
    lex(b), preprocess();
    CUR = cpp_std;
    for (at = 0; T[at].t != TK_END;) top();
    file_name = f, source = s;
}

void cpp_parse(void) {
    tag_size[T_CHAR] = 1;
    gc_off = true;
    struct tok *k = T;
    int n = ntok;
    t_auto = mktype(TY_AUTO);
    t_auto->hash = 1;
    std_init_tables();
    cpp_std = std_space(SP_STD);
    cpp_global = new_cls(intern("", 0), C_SPACE, NULL);
    cpp_std->outer = cpp_global;
    new_dcl(D_SPACE, cpp_global, intern("std", 3))->c = cpp_std;
    cpp_run_init();
    T = NULL;
    // a line "//: a b" starts a part that is only read when a or b is used
    for (const char *p = cpp_prelude, *q; p < cpp_prelude_end; p = q) {
        q = memmem(p + 1, (size_t)(cpp_prelude_end - p) - 1, "\n//: ", 5);
        q = q ? q + 1 : cpp_prelude_end;
        if (strncmp(p, "//: ", 4) || wanted(p + 4, strchr(p, '\n'), k, n)) one_file(p, q);
    }
    static const char *const also[] = { "tm", "div_t", "ldiv_t", "lldiv_t" };  // these are also there without std::
    for (int i = 0; i < LEN(also); i++) {
        struct dcl *d = find_in(cpp_std, intern(also[i], (int)strlen(also[i])));
        struct dcl *g = d ? new_dcl(d->kind, cpp_global, d->s) : NULL;
        if (g) g->c = d->c, g->ty = d->ty;
    }
    T = k, ntok = n, at = 0;
    CUR = cpp_global;
    preprocess();
    at = 0;
    ends_matter();
    while (T[at].t != TK_END) top();
    late_names();
    // a class that lies in the middle of others: its methods look for their fields
    for (int i = 0; i < nclasses; i++) {
        struct ccls *x = classes[i]->lang;
        for (int j = 0; j < x->ntf && x->moved; j++) x->tfields[j]->op = E_MFIELD;
    }
    if (!cpp_main) {
        err_out("undefined reference to `main'\n", 30);
        leave(1);
    }
    gc_off = false;
}
