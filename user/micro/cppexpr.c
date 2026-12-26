// SPDX-License-Identifier: GPL-3.0-or-later
// Micro C++, part 2: reads expressions.
#include "cpp.h"

struct node *nd(int op) {
    struct node *n = mknode(op, T[at].line);
    n->col = T[at].col;
    return n;
}

struct node *and_node(struct node *a, struct node *b) { return a && b ? bin(E_AND, a, b, a->line) : a ? a : b; }
static bool plain(struct node *n)  // makes no objects

{
    if (!n) return true;
    switch (n->op) {
    case E_CONST:
    case E_LOCAL:
    case E_CAP:
    case E_TFIELD:
    case E_SFIELD:
    case E_THIS: return true;
    case E_ADD:
    case E_SUB:
    case E_MUL:
    case E_DIV:
    case E_MOD:
    case E_LT:
    case E_LE:
    case E_GT:
    case E_GE:
    case E_EQ:
    case E_NE:
    case E_AND:
    case E_OR:
    case E_NOT:
    case E_NEG:
    case E_INCPRE:
    case E_DECPRE:
    case E_INCPOST:
    case E_DECPOST:
    case E_SET:
    case E_OPSET:
    case E_INDEX:
    case E_FIELD:
    case E_DEREF: return plain(n->a) && plain(n->b);
    }
    return false;
}

struct node *temp(struct node *n)  // what an expression makes along the way ends with it

{
    if (!raii || plain(n)) return n;
    struct node *t = mknode(E_TEMP, n->line);
    t->a = n;
    return t;
}

struct node *make_node(struct type *t, struct node *args, int n, bool braces, int line) {
    struct node *m = mknode(E_MAKE, line);
    m->ty = t, m->b = args, m->slot = n, m->q = braces;
    return m;
}

static struct node *binary(int prec);
static struct node *unary_expr(void);

// ---- names that are declared later --------------------------------------------------------------
static struct {
    struct node *n;
    struct cls *cur;
    struct tps *tp;
    int line, col;
} *late;

static int nlate, caplate;

static struct node *too_early(struct node *n, int line, int col) {
    if (nlate == caplate && !(late = realloc(late, (caplate = caplate * 2 + 64) * sizeof *late))) out_of_memory();
    late[nlate].n = n, late[nlate].cur = CUR, late[nlate].tp = TP, late[nlate].line = line, late[nlate++].col = col;
    return n;
}

bool all_read;

void late_names(void) {
    for (int i = 0; i < nlate; i++) {
        struct node *n = late[i].n;
        CUR = late[i].cur, TP = late[i].tp;
        struct dcl *d = look_name(n->s);
        if (n->op == E_CALL) {
            if (d && d->kind == D_FUNC && d->in && d->in->kind == C_SPACE) n->p = d->fn;
            else if ((n->p = pool_of(n->s)) != NULL)
                n->w = 1;  // found through the arguments (the friends of a class, other namespaces)
            else if (std_fn(n->s)) n->op = E_SCALL, n->v = vint(n->s->id), n->q = SP_STD;
            else if (!late[i].tp)
                syntax_error(late[i].line, late[i].col, "'%s' was not declared in this scope", n->s->s);
        } else if (d && d->kind == D_VAR) n->op = d->f->dep ? E_TSTATIC : E_SFIELD, n->p = d->f;
        else if (d && d->kind == D_VALUE) n->op = E_CONST, n->v = d->v;
        else syntax_error(late[i].line, late[i].col, "'%s' was not declared in this scope", n->s->s);
    }
    CUR = cpp_global, TP = NULL;
    nlate = 0, all_read = true;
}

// ---- names --------------------------------------------------------------------------------------
struct node *call_args(int close, int *n, u8 *lin)  // behind the bracket that opens

{
    struct node *list = NULL, **tail = &list;
    int k = 0, old = no_gt;
    no_gt = 0, *lin = 0;
    while (!isop(close)) {
        struct node *x, *lp = last_pack;
        struct sym *lt = last_tpack;
        last_pack = NULL, last_tpack = NULL;
        if (isop('{')) x = brace_list();
        else if (isop('.') && close == '}' && T[at + 1].t == TK_NAME) {  // .name = value
            x = nd(E_SETN);
            at++, x->s = expect_name();
            if (isop('{')) x->a = brace_list();
            else expect('='), x->a = isop('{') ? brace_list() : assign_expr();
        } else x = assign_expr();
        if (isop(ELLIPSIS)) {
            struct node *e = nd(E_EXPAND);
            at++;
            e->a = x, e->p = last_pack, e->s = last_pack ? NULL : last_tpack, x = e, *lin = 1;
            last_pack = NULL, last_tpack = NULL;
        }
        if (!last_pack) last_pack = lp;
        if (!last_tpack) last_tpack = lt;
        *tail = x, tail = &x->next, k++;
        if (!accept(',')) break;
    }
    no_gt = old;
    if (!isop(close)) unexpected(close == ')' ? "')'" : close == '}' ? "'}'" : "']'");
    at++;
    *n = k;
    return list;
}

struct node *brace_list(void) {
    struct node *n = nd(E_LIST);
    int k;
    expect('{');
    n->b = call_args('}', &k, &n->lin), n->slot = k;
    return n;
}

static struct node *call_node(struct node *n)  // at "("

{
    int k;
    at++;
    n->b = call_args(')', &k, &n->lin), n->slot = k;
    return n;
}

static struct node *type_args(void)  // f<int>

{
    struct node *n = nd(E_TYPEREF);
    int k;
    n->p = targs(&k), n->slot = k;
    return n;
}

static struct func *method_fn(struct cls **c)  // the member function around, also around lambdas

{
    for (struct fctx *x = C; x; x = x->up)
        if (x->fn && x->fn->c && x->fn->c->kind != C_SPACE) return *c = x->fn->c, x->fn;
    return *c = NULL, NULL;
}

static bool derives(struct cls *c, struct cls *b) {
    if (c == b || CC(c)->general == b) return true;
    for (int i = 0; i < CC(c)->nbases; i++)
        if (CC(c)->bases[i].c && derives(CC(c)->bases[i].c, b)) return true;
    return false;
}

static struct node *this_node(int line) {
    struct node *n = mknode(E_THIS, line);
    n->q = 1;
    return n;
}

static struct node *field_use(struct sym *s, struct cls *of, int line)  // a field of the object at hand

{
    struct cls *c;
    struct func *fn = method_fn(&c);
    struct node *n = mknode(E_TFIELD, line);
    if (!fn || fn->stat) syntax_error(line, T[at].col, "invalid use of member '%s' in static member function", s->s);
    n->s = s, n->p = c, n->slot = -1;
    for (int i = c->nf - 1; i >= 0 && n->slot < 0; i--)
        if (c->f[i].name == s && (!of || of == c || c->f[i].c == of || derives(of, c->f[i].c)))
            n->slot = i, n->ty = c->f[i].ty;
    if (n->slot < 0) syntax_error(line, 1, "'%s' was not declared in this scope", s->s);
    struct ccls *x = CC(c);
    if ((x->ntf & (x->ntf - 1)) == 0) {
        struct node **b = mem((x->ntf * 2 + 1) * sizeof *b);
        if (x->ntf) memcpy(b, x->tfields, x->ntf * sizeof *b);
        x->tfields = b;
    }
    x->tfields[x->ntf++] = n;
    return n;
}

// behind a name whose meaning is known
static struct node *entity(struct dcl *d, struct cls *qual, struct type *qt, int line, int col) {
    struct node *n, *ta = NULL;
    struct cls *c;
    switch (d->kind) {
    case D_VALUE: return d->v.t == T_TAGS ? field_use(d->s, NULL, line) : konst(d->v, line);
    case D_FIELD: return field_use(d->s, qual, line);
    case D_VAR:
        n = mknode(d->f->dep ? E_TSTATIC : E_SFIELD, line);
        n->p = d->f, n->s = d->s, n->ty = d->f->dep ? qt : d->f->ty;
        return n;
    case D_TVAR:
        n = mknode(E_TSTATIC, line);
        n->p = d->f, n->s = d->s, n->p2 = d;
        if (isop('<')) n->d = type_args();
        return n;
    case D_CONCEPT:
        n = mknode(E_TRAIT, line);
        n->s = d->s, n->p2 = d;
        if (isop('<')) {
            int k;
            n->p = targs(&k), n->slot = k;
        }
        return n;
    case D_NFUNC:
        if (is_trait(d->s->id) && isop('<')) {
            int k;
            n = mknode(E_TRAIT, line);
            n->s = d->s, n->p = targs(&k), n->slot = k;
            return n;
        }
        if (isop('<') && targs_follow(at)) ta = type_args();
        if (isop('(')) {
            n = mknode(E_SCALL, line);
            n->s = d->s, n->col = col, n->v = vint(d->s->id), n->q = (u8)(d->in ? CC(d->in)->space : SP_STD), n->d = ta;
            call_node(n);
            if ((d->s->id == N_move && n->slot == 1 && !n->lin) || (d->s->id == N_forward && ta)) {
                struct node *m = mknode(E_MOVE, line);
                m->a = n->b;
                if (d->s->id == N_forward) m->q = 1, m->ty = ((struct type **)ta->p)[0];
                return m;
            }
            return n;
        }
        n = mknode(E_FUNCREF, line);
        n->s = d->s, n->v = vint(d->s->id), n->q = 1, n->d = ta, n->slot = d->in ? CC(d->in)->space : SP_STD;
        return n;
    case D_FUNC:
        if (isop('<') && targs_follow(at)) ta = type_args();
        if (d->fn->c && d->fn->c->kind != C_SPACE) {  // of a class
            struct func *me = method_fn(&c);
            bool mine = me && !me->stat && derives(c, d->fn->c) && !d->fn->ctor;
            if (!isop('(')) {
                if (mine && !qual) syntax_error(line, col, "invalid use of non-static member function '%s'", d->s->s);
                n = mknode(E_FUNCREF, line);
                n->p = d->fn, n->s = d->s, n->d = ta, n->ty = qt;
                return n;
            }
            n = mknode(mine ? qual ? E_SUPER : E_METHOD : E_CALL, line);
            n->s = d->s, n->col = col, n->d = ta, n->ty = qt;
            if (mine) n->a = this_node(line);
            if (!mine || qual) n->p = d->fn;
            return call_node(n);
        }
        if (isop('(')) {
            n = mknode(E_CALL, line);
            n->p = d->fn, n->s = d->s, n->col = col, n->d = ta;
            return call_node(n);
        }
        n = mknode(E_FUNCREF, line);
        n->p = d->fn, n->s = d->s, n->d = ta;
        return n;
    }
    syntax_error(line, col, "expected primary-expression before '%.*s' token", T[at].len, T[at].p);
}

static struct node *type_use(struct type *t, int line, int col)  // behind a type: T(…) or T{…}

{
    int k;
    bool br = isop('{');
    if (!br && !isop('('))
        syntax_error(line, col, "expected primary-expression before '%.*s' token", T[at].len, T[at].p);
    struct node *n = make_node(t, NULL, 0, br, line);
    n->col = col, at++;
    n->b = call_args(br ? '}' : ')', &k, &n->lin), n->slot = k;
    return n;
}

static struct node *name_use(void) {
    int line = T[at].line, col = T[at].col, start = at;
    struct sym *s = T[at].t == TK_NAME ? T[at].s : NULL;
    if (s && !isopat(at + 1, DCOLON) && var_visible(s)) {  // a variable
        bool cap;
        for (struct dcl *d = LOC; d; d = d->lnext)  // or a constant that takes no place
            if (d->s == s && d->kind == D_VALUE) {
                int i = C->nv - 1;
                while (i >= 0 && C->v[i].s != s) i--;
                if (i >= 0 && C->v[i].changed != 9) break;
                at++;
                return konst(d->v, line);
            }
        struct var *v = lookup(s, &cap);
        bool pack = v->pack;
        struct node *n = var_node(s, line);
        n->col = col;
        at++;
        if (pack) {
            struct node *p = mknode(E_PACK, line);
            p->a = n, last_pack = p, pack_seen++;
            return p;
        }
        return n;
    }
    if (s)
        for (struct tps *e = TP; e; e = e->up)  // template <int N>
            for (int i = 0; i < e->n; i++)
                if (e->tp[i].name == s && e->tp[i].tag == 1) {
                    struct node *n = nd(E_TPARAM);
                    n->s = e->as ? e->as[i] : s, n->ty = e->tp[i].ty;
                    if (e->tp[i].pack) pack_seen++, last_tpack = n->s;
                    at++;
                    return n;
                }
    if (isname(N_operator)) {
        struct type *conv = NULL;
        struct node *n = nd(E_CALL);
        n->s = operator_name(&conv);
        struct dcl *d = look_name(n->s);
        if (d && d->kind == D_FUNC) return entity(d, NULL, NULL, line, col);
        if (!isop('(')) unexpected("'('");
        call_node(n);
        n->p = pool_of(n->s), n->w = 1;
        return n->p ? n : too_early(n, line, col);
    }
    struct type *t = type_name(false);
    if (t) return type_use(t, line, col);
    at = start;
    if ((t = type_prefix()) != NULL) {  // Class::member, T::value, std::string::npos
        struct sym *m =
            T[at].t == TK_NAME && T[at].id == N_operator ? operator_name(&(struct type *){ NULL }) : expect_name();
        struct dcl *d = t->c ? find_member(t->c, m) : NULL;
        // there can be a specialisation, perhaps only further down
        bool other = t->c && t->narg && (CC(t->c)->specs || (t->dep && hashed(t) != hashed(t->c->self)));
        if (d && !(t->dep && d->kind == D_FUNC && t->c->ntp && !inside_of(t->c)) && !other)
            return entity(d, t->c, t->narg ? t : NULL, line, col);
        if (t->c && !t->dep && !CC(t->c)->specs)
            syntax_error(line, col, "'%s' is not a member of '%s'", m->s, t->c->name->s);
        struct node *n = mknode(E_SVAL, line);
        n->ty = t, n->s = m, n->col = col;
        if (isop('<') && targs_follow(at)) n->d = type_args();
        if (isop('(')) call_node(n), n->q = 1;
        return n;
    }
    at = start;
    struct cls *in = accept(DCOLON) ? cpp_global : NULL;
    for (;;) {
        int l = T[at].line, cc = T[at].col;
        s = expect_name();
        struct dcl *d = in ? find_space(in, s, 0) : look_name(s);
        if (d && d->kind == D_SPACE && accept(DCOLON)) {
            in = d->c;
            continue;
        }
        if (d && d->kind != D_CLASS && d->kind != D_TYPE && d->kind != D_NTYPE && d->kind != D_SPACE)
            return entity(d, NULL, NULL, line, cc);
        if (d) syntax_error(l, cc, "expected primary-expression before '%.*s' token", T[at].len, T[at].p);
        if (in)
            syntax_error(l, cc, in == cpp_global ? "'::%s' has not been declared" : "'%s' is not a member of '%s'",
                s->s, in->name->s);
        struct node *n = mknode(isop('(') || (isop('<') && targs_follow(at)) ? E_CALL : E_NAME, l);
        n->s = s, n->col = cc;
        if (isop('<') && n->op == E_CALL) n->d = type_args();
        if (n->op == E_CALL) call_node(n);
        return too_early(n, l, cc);
    }
}

struct sym *operator_name(struct type **conv)  // at "operator"

{
    at++;
    if (T[at].t == TK_STR) {  // operator""_km
        at++;
        struct sym *s = expect_name();
        return internf("\"\"%s", s->s);
    }
    if (isop('(') && isopat(at + 1, ')')) return at += 2, intern("operator()", 10);
    if (isop('[') && isopat(at + 1, ']')) return at += 2, intern("operator[]", 10);
    if (isname(N_new) || isname(N_delete)) {
        struct sym *s = T[at++].s;
        if (accept('[')) return expect(']'), internf("operator %s[]", s->s);
        return internf("operator %s", s->s);
    }
    if (T[at].t == TK_OP && T[at].id != DCOLON) {
        struct tok *k = &T[at++];
        if (k->id == '>' && (isop('>') || isop(OP2('>', '='))) && !T[at].spc)
            return at++, intern(T[at - 1].len == 2 ? "operator>>=" : "operator>>", T[at - 1].len == 2 ? 11 : 10);
        return internf("operator%.*s", k->len, k->p);
    }
    struct spec s = { 0 };
    read_spec(&s);
    if (!s.ty) unexpected("type-specifier");
    *conv = pointers(s.ty);
    return intern("operator", 8);
}

// ---- lambdas and requirements -------------------------------------------------------------------
static struct node *lambda(void) {
    struct node *n = nd(E_LAMBDA);
    struct {
        struct sym *s;
        struct node *init;
        bool ref, pack;
        int line;
    } c[64];
    int nc = 0, dflt = -1, from = returns_open(), oldgt = no_gt;
    struct func *fn = func_new(intern("<lambda>", 8), T[at].line);
    no_gt = 0;
    at++;
    while (!isop(']')) {
        if (isop('&') && (isopat(at + 1, ']') || isopat(at + 1, ','))) at++, dflt = 1;
        else if (isop('=') && (isopat(at + 1, ']') || isopat(at + 1, ','))) at++, dflt = 0;
        else if (acceptn(N_this)) {
        } else if (isop('*') && isnameat(at + 1, N_this)) at += 2, fn->selfref = 1;  // a copy of the object
        else {
            if (nc == LEN(c)) syntax_error(T[at].line, T[at].col, "too many captures");
            c[nc].ref = accept('&'), c[nc].pack = accept(ELLIPSIS), c[nc].line = T[at].line;
            c[nc].s = expect_name(), c[nc].init = NULL;
            if (accept('=')) c[nc].init = isop('{') ? brace_list() : assign_expr();
            else if (isop('{')) c[nc].init = brace_list();
            else if (!var_visible(c[nc].s))
                syntax_error(T[at - 1].line, T[at - 1].col, "'%s' was not declared in this scope", c[nc].s->s);
            c[nc].pack |= accept(ELLIPSIS);
            nc++;
        }
        if (!accept(',')) break;
    }
    expect(']');
    struct fctx x;
    struct tps *tp = TP;
    fctx_push(&x, fn);
    for (int i = 0; i < nc; i++) {
        if (c[i].init) {
            if (C->ncv == LEN(C->cv)) syntax_error(c[i].line, 1, "too many captures");
            C->caps[C->ncv] = (struct capture){ .to = C->ncv, .byref = c[i].ref, .s = c[i].s, .init = c[i].init };
            C->cv[C->ncv] = (struct var){ .s = c[i].s, .slot = C->ncv, .byref = c[i].ref, .pack = c[i].pack };
            C->ncv++;
        } else {
            bool cap;
            C->mode = c[i].ref;
            lookup(c[i].s, &cap);
        }
    }
    C->mode = dflt > 0;
    if (isop('<')) {
        at--;  // read_template steps over the word "template"
        extern struct tps *read_template(void);
        extern struct node *own_where;
        struct node *old = own_where;
        own_where = NULL;
        struct tps *e = read_template();
        fn->tp = e->tp, fn->ntp = e->n, fn->gen = 1, fn->where = own_where, own_where = old;
    }
    if (isop('(')) {
        params(fn);
        for (int i = 0; i < fn->np; i++)
            cdeclare(fn->ps[i].name ? fn->ps[i].name : internf("$%d", i), fn->ps[i].ty, fn->ps[i].byref)->pack =
                fn->ps[i].pack;
    }
    struct type *ret = NULL;
    for (;; at++) {
        if (isname(N_mutable) || isname(N_constexpr) || isname(N_consteval) || isname(N_static)) continue;
        if (isname(N_noexcept) || isname(N_throw)) {
            if (isopat(at + 1, '(')) at = skip_bracket(at + 1) - 1;
            continue;
        }
        if (isop('[') && isopat(at + 1, '[')) {
            at = skip_bracket(at) - 1;
            continue;
        }
        if (isop(OP2('-', '>'))) {
            at++, ret = type_id(), at--;
            continue;
        }
        if (isname(N_requires)) {
            at++, fn->where = and_node(fn->where, constraint()), at--;
            continue;
        }
        break;
    }
    fn->ret = !ret || ret->k == TY_VOID || (ret->k == TY_AUTO && !ret->size && !ret->rval) ? NULL : ret;
    fn->retref = ret && (ret->k == TY_REF || (ret->k == TY_AUTO && ret->rval));
    fn->body = block();
    returns_close(from);
    fctx_pop();
    TP = tp, no_gt = oldgt;
    n->p = fn;
    return n;
}

struct node *constraint(void)  // A<T> && (sizeof(T) > 1) || …

{
    struct node *n = unary_expr();
    while (isop(OP2('&', '&')) || isop(OP2('|', '|'))) {
        int op = T[at++].id == OP2('&', '&') ? E_AND : E_OR, line = T[at].line;
        n = bin(op, n, unary_expr(), line);
    }
    return n;
}

static struct node *requires_expr(void)  // requires (T a) { a + 1; { f(a) } -> std::same_as<int>; }

{
    struct node *n = nd(E_REQ), **tail = &n->b;
    struct func *fn = func_new(intern("requires", 8), T[at].line);
    struct fctx c, *up = C;
    at++;
    fctx_push(&c, fn);
    if (up && up->fn && up->fn->c) fn->c = up->fn->c;
    if (isop('(')) {
        params(fn);
        for (int i = 0; i < fn->np; i++)
            cdeclare(fn->ps[i].name ? fn->ps[i].name : internf("$%d", i), fn->ps[i].ty, fn->ps[i].byref)->pack =
                fn->ps[i].pack;
    }
    int old = no_gt;
    no_gt = 0;
    expect('{');
    while (!isop('}')) {
        struct node *r;
        if (isname(N_typename)) {
            r = nd(E_TYPEREF);
            r->ty = type_name(true);
        } else if (isname(N_requires) && !isopat(at + 1, '(') && !isopat(at + 1, '{')) {
            r = nd(E_ASSERT);
            at++, r->a = constraint();
        } else if (accept('{')) {
            r = nd(E_EXPR);
            r->a = expr();
            expect('}');
            acceptn(N_noexcept);
            if (accept(OP2('-', '>'))) {
                struct dcl *d = T[at].t == TK_NAME ? look_name(T[at].s) : NULL;
                while (d && d->kind == D_SPACE && isopat(at + 1, DCOLON)) at += 2, d = find_space(d->c, T[at].s, 0);
                if (!d) unexpected("type-constraint");
                struct node *t = nd(E_TRAIT);
                t->s = d->s, t->p2 = d->kind == D_CONCEPT ? d : NULL, t->w = 1;
                at++;
                if (isop('<')) {
                    int k;
                    t->p = targs(&k), t->slot = k;
                }
                r->p = t;
            }
        } else {
            r = nd(E_EXPR);
            r->a = expr();
        }
        expect(';');
        *tail = r, tail = &r->next;
    }
    at++;
    no_gt = old;
    fctx_pop();
    n->p = fn;
    return n;
}

// ---- expressions --------------------------------------------------------------------------------
static struct node *literal(val v, struct sym *s, struct node *n)  // 5_km, 10ms, "text"s

{
    struct sym *f = internf("\"\"%s", s->s);
    struct dcl *d = look_name(f);
    at++;
    struct node *c = mknode(E_CALL, n->line);
    if (d && d->kind == D_FUNC) {
        c->p = d->fn, c->s = f, c->col = n->col, c->slot = 1;
        if (is_cstr(v)) c->b = konst(v, n->line), c->b->next = konst(vsize(to_str(v)->len), n->line), c->slot = 2;
        else if (v.t == T_CHAR) c->b = konst(v, n->line);
        else {
            bool flt = IS_FLT(v), wants = false;
            for (struct func *g = d->fn; g; g = g->next) wants |= g->name == f && g->np == 1 && g->ps[0].tag >= T_F32;
            c->b = konst(
                cast_num(v, flt || (wants && !d->fn->next && d->fn->ps[0].tag >= T_F32) ? T_F64 : T_U64), n->line);
        }
        return c;
    }
    c->op = E_SCALL, c->s = intern("udl", 3), c->v = vint(N_udl), c->q = SP_LITERALS;
    c->b = konst(v, n->line), c->b->next = konst(cstr(str_new(s->s, s->len), 0), n->line), c->slot = 2;
    return c;
}

static struct node *new_expr(void) {
    struct node *n = nd(E_NEW);
    at++;
    if (isop('(') && !type_start(at + 1)) {  // new (place) T
        at++;
        n->a = expr();
        while (accept(',')) assign_expr();
        expect(')');
    }
    bool par = accept('(');
    struct spec s = { 0 };
    read_spec(&s);
    if (!s.ty) unexpected("type-specifier");
    struct type *t = pointers(s.ty);
    if (par) expect(')');
    if (accept('[')) {
        int old = no_gt;
        no_gt = 0;
        n->c = isop(']') ? konst(vint(-1), n->line) : expr();
        expect(']');
        struct node *more[6];
        int k = 0;
        while (accept('[')) more[k++] = expr(), expect(']');
        while (k--) t = mk_arr(t, more[k], -1);
        no_gt = old;
    }
    n->ty = t;
    if (isop('(') || isop('{')) {
        int k;
        n->q = isop('{'), n->w = 1, at++;
        n->b = call_args(n->q ? '}' : ')', &k, &n->lin), n->slot = k;
    }
    return n;
}

static bool operand_follows(int i)  // could what stands at i be cast?

{
    if (T[i].t == TK_NUM || T[i].t == TK_STR || T[i].t == TK_CHAR) return true;
    if (T[i].t == TK_NAME)
        return !(T[i].id == N_and || T[i].id == N_or || T[i].id == N_xor || T[i].id == N_not_eq ||
            T[i].id == N_bitand || T[i].id == N_bitor);
    return T[i].t == TK_OP &&
        (strchr("(~!-+*&{", T[i].id & 255) != NULL || T[i].id == DCOLON || T[i].id == OP2('+', '+') ||
            T[i].id == OP2('-', '-')) &&
        T[i].id != OP2('-', '=') && T[i].id != OP2('+', '=') && T[i].id != OP2('&', '&') && T[i].id != OP2('!', '=') &&
        T[i].id != OP2('-', '>') && T[i].id != OP2('*', '=') && T[i].id != OP2('&', '=');
}

static int bin_op(int *op, int *len);
static struct node *paren(void)  // at "(": also casts and folds

{
    struct node *n;
    int line = T[at].line, col = T[at].col, old = no_gt;
    if (type_start(at + 1)) {
        int save = at++;
        no_gt = 0;
        struct type *t = type_id();
        no_gt = old;
        if (isop(')') && operand_follows(at + 1)) {
            at++;
            n = mknode(E_CAST, line);
            n->col = col, n->ty = t;
            if (isop('{')) return make_node(t, NULL, 0, true, line)->q ? type_use(t, line, col) : n;
            n->a = unary_expr();
            return n;
        }
        at = save;
    }
    at++;
    no_gt = 0;
    struct node *lp = last_pack;
    struct sym *lt = last_tpack;
    last_pack = NULL, last_tpack = NULL;
    if (accept(ELLIPSIS)) {  // (... + args)
        int op, len;
        if (!bin_op(&op, &len) && isop(',')) op = E_COMMA, len = 1;
        at += len;
        n = mknode(E_FOLD, line);
        n->q = (u8)op, n->w = 1, n->a = unary_expr();
        n->p = last_pack, n->s = last_pack ? NULL : last_tpack;
        expect(')');
        no_gt = old, last_pack = lp, last_tpack = lt;
        return n;
    }
    int seen = pack_seen;
    n = expr();
    int op = 0, len = 0;
    if (!bin_op(&op, &len) && isop(',')) op = E_COMMA, len = 1;
    if (op && isopat(at + len, ELLIPSIS)) {
        bool first = pack_seen > seen;
        struct node *f = mknode(E_FOLD, line);
        at += len + 1;
        f->q = (u8)op, f->a = n;
        if (!isop(')')) {  // (start + ... + args)
            struct node *p1 = last_pack;
            struct sym *t1 = last_tpack;
            at += len;
            last_pack = NULL, last_tpack = NULL;
            f->b = unary_expr();
            if (first) last_pack = p1, last_tpack = t1;  // (args + ... + end)
            else f->a = f->b, f->b = n, f->w = 1;
        }
        f->p = last_pack, f->s = last_pack ? NULL : last_tpack;
        last_pack = lp, last_tpack = lt;
        n = f;
    }
    if (!last_pack) last_pack = lp;
    if (!last_tpack) last_tpack = lt;
    no_gt = old;
    expect(')');
    if (n->op == E_LOCAL || n->op == E_FIELD || n->op == E_TFIELD) n->col = -1;  // decltype(auto): (x) is a reference
    return n;
}

static struct node *cast_word(int kind)  // static_cast<T>(x)

{
    struct node *n = nd(E_CAST);
    int old = no_gt;
    at++, expect('<');
    no_gt = 1;
    n->ty = type_id(), n->q = (u8)kind;
    no_gt = 0;
    expect('>'), expect('(');
    n->a = expr();
    expect(')');
    no_gt = old;
    return n;
}

static struct str *pooled(struct str *s)  // the same text is the same object, as for g++

{
    static struct one {
        struct one *next;
        struct str *s;
    } *tab[256];
    u32 h = s->len;
    for (u32 i = 0; i < s->len; i++) h = h * 31 + (u8)s->s[i];
    struct one **t = &tab[h % LEN(tab)], *o = *t;
    while (o && (o->s->len != s->len || memcmp(o->s->s, s->s, s->len))) o = o->next;
    if (o) return o->s;
    o = mem(sizeof *o);
    *o = (struct one){ *t, s }, *t = o;
    return s;
}

static struct node *primary(void) {
    struct node *n;
    struct tok *k = &T[at];
    int old = no_gt;
    switch (k->t) {
    case TK_NUM:
        n = konst(k->v, k->line);
        n->col = k->col, at++;
        if (T[at].t == TK_NAME && !T[at].spc) return literal(k->v, T[at].s, n);
        return n;
    case TK_CHAR:
        n = konst(k->v, k->line);
        at++;
        return n;
    case TK_STR:
        n = konst(cstr(pooled(k->v.s), 0), k->line);
        n->col = k->col, at++;
        if (T[at].t == TK_NAME && !T[at].spc) return literal(n->v, T[at].s, n);
        return n;
    case TK_OP:
        if (k->id == '(') return paren();
        if (k->id == '[') return lambda();
        if (k->id == '{') return brace_list();
        if (k->id == DCOLON &&
            (isnameat(at + 1, N_new) || isnameat(at + 1, N_delete) ||
                (isnameat(at + 1, N_operator) && (isnameat(at + 2, N_new) || isnameat(at + 2, N_delete)))))
            return at++, primary();
        if (k->id == DCOLON) return name_use();
        unexpected("");
    case TK_NAME: break;
    default: unexpected("");
    }
    switch (k->id) {
    case N_errno:
    case N___errno_location:
        if (var_visible(k->s) || look_name(k->s)) break;
        n = nd(E_SFIELD);
        n->p = &cpp_errno, n->s = k->s, n->ty = cpp_errno.ty = prim(T_I32), cpp_errno.name = k->s,
        cpp_errno.sv.t = T_I32;
        at++;
        return n;
    case N___func__:
    case N___FUNCTION__:
    case N___PRETTY_FUNCTION__: {
        if (!C || !C->fn) break;
        struct func *fn = C->fn;
        struct str *s = str_room(40);
        if (k->id == N___PRETTY_FUNCTION__ && fn->name->s[0] != '<') {
            if (fn->ret) str_fmt(s, "%s ", type_str(fn->ret));
            if (fn->c && fn->c->kind != C_SPACE) str_fmt(s, "%s::", fn->c->name->s);
            str_fmt(s, "%s(", fn->name->s);
            for (int i = 0; i < fn->np; i++)
                str_fmt(s, "%s%s", i ? ", " : "", fn->ps[i].ty ? type_str(fn->ps[i].ty) : "...");
            str_fmt(s, ")");
        } else str_fmt(s, "%s", fn->name->s[0] == '<' ? "operator()" : fn->name->s);
        at++;
        return konst(cstr(pooled(s), 0), k->line);
    }
    case N_true: return at++, konst(vbool(true), k->line);
    case N_false: return at++, konst(vbool(false), k->line);
    case N_nullptr: return at++, konst((val){ .t = T_PTR, .k = AT_SLOT }, k->line);
    case N_this:
        n = nd(E_THIS);
        at++;
        return n;
    case N_sizeof:
        n = nd(E_SIZEOF);
        at++;
        if (accept(ELLIPSIS)) {
            expect('(');
            n->q = 2, n->s = expect_name();
            if (var_visible(n->s)) {
                at--, last_pack = NULL;
                n->a = name_use(), n->a = n->a->op == E_PACK ? n->a->a : n->a;
            }
            expect(')');
            return n;
        }
        if (isop('(') && type_start(at + 1)) {
            int save = at++;
            no_gt = 0;
            n->ty = type_id();
            no_gt = old;
            if (accept(')')) return n;
            at = save, n->ty = NULL;
        }
        n->a = unary_expr();
        return n;
    case N_alignof:
        n = nd(E_SIZEOF);
        at++, n->q = 1;
        expect('('), n->ty = type_id(), expect(')');
        return n;
    case N_offsetof:
        if (!isopat(at + 1, '(')) break;
        n = nd(E_SIZEOF);
        at += 2, n->q = 4, no_gt = 0;
        n->ty = type_id(), no_gt = old;
        expect(','), n->s = expect_name(), expect(')');
        return n;
    case N_noexcept:
        n = nd(E_SIZEOF);
        at++, n->q = 3;
        expect('('), n->a = expr(), expect(')');
        return n;
    case N_typeid:
        n = nd(E_TYPEID);
        at++, expect('(');
        no_gt = 0;
        if (type_start(at)) {
            int save = at;
            n->ty = type_id();
            if (!isop(')')) at = save, n->ty = NULL;
        }
        if (!n->ty) n->a = expr();
        no_gt = old;
        expect(')');
        return n;
    case N_new: return new_expr();
    case N_delete:
        n = nd(E_DELETE);
        at++;
        if (accept('[')) expect(']'), n->q = 1;
        n->a = unary_expr();
        return n;
    case N_static_cast: return cast_word(1);
    case N_dynamic_cast: return cast_word(2);
    case N_const_cast: return cast_word(3);
    case N_reinterpret_cast: return cast_word(4);
    case N_requires: return requires_expr();
    case N_throw:
        n = nd(E_THROW);
        at++;
        if (!isop(';') && !isop(')') && !isop(':') && !isop(',')) n->a = assign_expr();
        return n;
    case N_typename:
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
    case N_decltype:
    case N_wchar_t:
    case N_char8_t:
    case N_char16_t:
    case N_char32_t:
    case N_const: {
        struct spec s = { 0 };
        int line = k->line, col = k->col;
        read_spec(&s);
        if (!s.ty) unexpected("");
        if (isop(DCOLON) && s.ty->size) {  // decltype(x)::value
            at++;
            n = nd(E_SVAL);
            n->ty = s.ty, n->s = expect_name();
            if (isop('(')) call_node(n), n->q = 1;
            return n;
        }
        return type_use(s.ty, line, col);
    }
    case N_va_arg:
    case N_va_start: {
        if (!isopat(at + 1, '(')) break;
        at += 2, no_gt = 0;
        struct node *c = mknode(E_SCALL, k->line);
        c->s = k->s, c->col = k->col, c->v = vint(k->id), c->q = SP_STD, c->b = assign_expr(), c->slot = 1;
        if (k->id == N_va_arg) {
            expect(',');
            n = mknode(E_CAST, k->line);
            n->ty = type_id(), n->a = c;
            no_gt = old;
            expect(')');
            return n;
        }
        while (!isop(')') && T[at].t != TK_END) at++;  // the last parameter: its name is not needed
        struct sym *rest = intern("...", 3);
        if (!var_visible(rest)) syntax_error(k->line, k->col, "'va_start' used in function with fixed arguments");
        struct tok close = T[at];
        struct node *lp = last_pack;
        T[at].t = TK_NAME, T[at].s = rest, T[at].id = rest->id;
        n = name_use();
        T[at - 1] = close, last_pack = lp, no_gt = old;
        c->b->next = n->op == E_PACK ? n->a : n, c->slot = 2;
        return c;
    }
    case N_operator:  // operator new(size), operator delete(p)
        if (isnameat(at + 1, N_new) || isnameat(at + 1, N_delete)) {
            int save = at;
            struct sym *s = operator_name(&(struct type *){ NULL });
            struct dcl *d = look_name(s);
            bool make = !strncmp(s->s, "operator new", 12);
            if (d && d->kind == D_FUNC) {  // of the program
                at = save;
                break;
            }
            if (!isop('(')) unexpected("'('");
            n = mknode(E_SCALL, k->line);
            n->s = make ? intern("operator_new", 12) : intern("free", 4), n->col = k->col,
            n->v = vint(make ? N_operator_new : N_free), n->q = SP_STD;
            call_node(n);
            return n;
        }
        break;
    case N_co_await:
    case N_co_yield: syntax_error(k->line, k->col, "coroutines are not supported by Micro C++; use the full C++ (g++)");
    }
    return name_use();
}

static struct node *dot(struct node *o, bool arrow)  // behind "." or "->"

{
    int line = T[at].line, col = T[at].col;
    struct node *n;
    if (arrow) {
        n = mknode(E_DEREF, line);
        n->a = o, n->q = 1, o = n;
    }
    acceptn(N_template);
    if (accept('~')) {  // p->~T()
        n = mknode(E_DELETE, line);
        expect_name();
        if (isop('<')) at--, at = at + 1, (void)targs(&(int){ 0 });
        expect('('), expect(')');
        n->a = o, n->q = 2;
        return n;
    }
    struct type *conv = NULL, *qt = NULL;
    if (T[at].t == TK_NAME && T[at].id != N_operator) {  // x.Base::f()
        int save = at;
        if (isopat(at + 1, DCOLON) || isopat(at + 1, '<')) qt = type_prefix();
        if (!qt) at = save;
    }
    struct sym *s = isname(N_operator) ? operator_name(&conv) : expect_name();
    struct node *ta = isop('<') && targs_follow(at) && !isopat(at + 1, '<') ? type_args() : NULL;
    if (isop('(')) {
        n = mknode(qt ? E_SUPER : E_METHOD, line);
        if (qt) {
            struct dcl *d = qt->c ? find_member(qt->c, s) : NULL;
            if (!d || d->kind != D_FUNC) syntax_error(line, col, "'%s' has not been declared", s->s);
            n->p = d->fn;
        }
        n->a = o, n->s = s, n->col = col, n->d = ta;
        if (conv) n->ty = conv;
        return call_node(n);
    }
    n = mknode(E_FIELD, line);
    n->a = o, n->s = s, n->col = col;
    if (qt) n->ty = qt;
    return n;
}

static struct node *postfix(void) {
    struct node *n = primary(), *c;
    for (;;) {
        if (T[at].t != TK_OP) return n;
        int line = T[at].line, old = no_gt, k;
        switch (T[at].id) {
        case '(':
            c = nd(E_CALL);
            c->a = n, n = call_node(c);
            break;
        case '[':
            if (isopat(at + 1, '[')) return n;
            c = nd(E_INDEX);
            at++, no_gt = 0;
            c->a = n;
            if (isop('{')) c->b = brace_list();
            else c->b = assign_expr();
            if (isop(',')) {  // C++23: m[1, 2]
                struct node *first = c->b;
                at++;
                u8 lin;
                first->next = call_args(']', &k, &lin);
                c->op = E_METHOD, c->s = intern("operator[]", 10), c->b = first, c->slot = k + 1, c->lin = lin;
                no_gt = old;
                n = c;
                break;
            }
            expect(']');
            no_gt = old;
            n = c;
            break;
        case '.':
            if (isopat(at + 1, '*') && !T[at + 1].spc) return n;
            at++, n = dot(n, false);
            break;
        case OP2('-', '>'): at++, n = dot(n, true); break;
        case OP2('+', '+'):
        case OP2('-', '-'):
            c = nd(T[at].id == OP2('+', '+') ? E_INCPOST : E_DECPOST);
            at++;
            c->a = n, n = c;
            break;
        default: return n;
        }
        n->line = n->line ? n->line : line;
    }
}

static struct node *unary_expr(void) {
    struct tok *k = &T[at];
    int op = 0;
    if (k->t == TK_NAME) op = k->id == N_not ? E_NOT : k->id == N_compl ? E_BNOT : 0;
    else if (k->t == TK_OP) switch (k->id) {
        case '-': op = E_NEG; break;
        case '+': op = E_POS; break;
        case '!': op = E_NOT; break;
        case '~': op = E_BNOT; break;
        case '*': op = E_DEREF; break;
        case '&': op = E_ADDR; break;
        case OP2('+', '+'): op = E_INCPRE; break;
        case OP2('-', '-'): op = E_DECPRE; break;
        }
    if (!op) return postfix();
    struct node *n = nd(op);
    at++;
    // &Class::member
    if (op == E_ADDR && T[at].t == TK_NAME && !var_visible(T[at].s) &&
        (isopat(at + 1, DCOLON) || isopat(at + 1, '<'))) {
        int save = at;
        struct type *t = type_prefix();
        if (t && t->c && T[at].t == TK_NAME) {
            struct sym *s = T[at].id == N_operator ? operator_name(&(struct type *){ NULL }) : T[at++].s;
            struct dcl *d = find_member(t->c, s);
            if (d && (d->kind == D_FIELD || (d->kind == D_FUNC && !d->fn->stat))) {
                n->op = E_MPTR, n->ty = t, n->s = s, n->p = d->kind == D_FUNC ? d->fn : NULL;
                return n;
            }
        }
        // &std::string::size
        if (t && !t->c && t->k == TY_NAME && !t->dep && T[at].t == TK_NAME && !isopat(at + 1, '(') &&
            !isopat(at + 1, DCOLON)) {
            struct dcl *d = look_name(t->name);
            if (!d || d->kind != D_SPACE) {
                n->op = E_MPTR, n->ty = t, n->s = T[at++].s, n->q = 1;
                return n;
            }
        }
        at = save;
    }
    n->a = unary_expr();
    if (n->a->op == E_CONST && IS_NUM(n->a->v) && (op == E_NEG || op == E_POS))
        return konst(unary(op, n->a->v), n->line);
    return n;
}

static int bin_op(int *op, int *len)  // how strongly the operator at hand binds; 0: there is none

{
    struct tok *k = &T[at];
    *len = 1;
    if (k->t == TK_NAME) switch (k->id) {
        case N_or: *op = E_OR; return 1;
        case N_and: *op = E_AND; return 2;
        case N_bitor: *op = E_BOR; return 3;
        case N_xor: *op = E_BXOR; return 4;
        case N_bitand: *op = E_BAND; return 5;
        case N_not_eq: *op = E_NE; return 6;
        default: return 0;
        }
    if (k->t != TK_OP) return 0;
    switch (k->id) {
    case OP2('|', '|'): *op = E_OR; return 1;
    case OP2('&', '&'): *op = E_AND; return 2;
    case '|': *op = E_BOR; return 3;
    case '^': *op = E_BXOR; return 4;
    case '&': *op = E_BAND; return 5;
    case OP2('=', '='): *op = E_EQ; return 6;
    case OP2('!', '='): *op = E_NE; return 6;
    case '<': *op = E_LT; return 7;
    case OP2('<', '='): *op = E_LE; return 7;
    case OP2('>', '='):
        if (no_gt) return 0;
        *op = E_GE;
        return 7;
    case '>':
        if (no_gt) return 0;
        if (isopat(at + 1, '>') && !T[at + 1].spc) return *op = E_SHR, *len = 2, 9;
        if (isopat(at + 1, OP2('>', '=')) && !T[at + 1].spc) return 0;  // >>=
        *op = E_GT;
        return 7;
    case OP3('<', '=', '>'): *op = E_CMP3; return 8;
    case OP2('<', '<'): *op = E_SHL; return 9;
    case '+': *op = E_ADD; return 10;
    case '-': *op = E_SUB; return 10;
    case '*': *op = E_MUL; return 11;
    case '/': *op = E_DIV; return 11;
    case '%': *op = E_MOD; return 11;
    case '.':
        if (!isopat(at + 1, '*')) return 0;
        *op = E_MACCESS, *len = 2;
        return 12;
    case OP3('-', '>', '*'): *op = E_MACCESS; return 12;
    }
    return 0;
}

static struct node *binary(int prec) {
    struct node *a = unary_expr();
    for (;;) {
        int op, len, p = bin_op(&op, &len), line = T[at].line, col = T[at].col;
        if (!p || p <= prec || isopat(at + len, ELLIPSIS)) return a;
        bool arrow = op == E_MACCESS && T[at].id != '.';
        at += len;
        struct node *b = binary(p);
        if (arrow) {
            struct node *d = mknode(E_DEREF, line);
            d->a = a, d->q = 1, a = d;
        }
        // 60 * 60
        if (a->op == E_CONST && b->op == E_CONST && a->v.t == T_I32 && b->v.t == T_I32 && !a->v.x && !b->v.x &&
            (op == E_ADD || op == E_SUB || op == E_MUL)) {
            a = konst(arith(op, a->v, b->v), line);
            continue;
        }
        a = bin(op, a, b, line);
        a->col = col;
    }
}

struct node *cond_expr(void) {
    struct node *a = binary(0);
    if (!isop('?')) return a;
    struct node *n = nd(E_COND);
    int old = no_gt;
    at++;
    no_gt = 0;
    n->a = a, n->b = expr();
    expect(':');
    no_gt = old;
    n->c = assign_expr();
    return n;
}

struct node *assign_expr(void) {
    struct node *a = cond_expr();
    struct tok *k = &T[at];
    int op = 0, len = 1;
    if (k->t == TK_NAME && k->id == N_and_eq) op = E_BAND;
    else if (k->t == TK_NAME && k->id == N_or_eq) op = E_BOR;
    else if (k->t == TK_NAME && k->id == N_xor_eq) op = E_BXOR;
    if (k->t != TK_OP && !op) return a;
    if (!op) switch (k->id) {
        case '=': op = E_SET; break;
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
            if (isopat(at + 1, OP2('>', '=')) && !T[at + 1].spc && !no_gt) op = E_SHR, len = 2;
            break;
        }
    if (!op) return a;
    struct node *n = nd(op == E_SET ? E_SET : E_OPSET);
    if ((a->op == E_LOCAL || a->op == E_SFIELD || a->op == E_TFIELD) && a->ty && a->ty->mut && a->ty->k != TY_REF)
        syntax_error(k->line, k->col,
            a->op == E_TFIELD ? "assignment of read-only member '%s'" : "assignment of read-only variable '%s'",
            a->s->s);
    if (a->op == E_CONST)
        syntax_error(k->line, k->col,
            a->v.t == T_PTR ? "assignment of read-only location" : "lvalue required as left operand of assignment");
    at += len;
    n->a = a, n->b = isop('{') ? brace_list() : assign_expr();
    if (op != E_SET) n->q = (u8)op;
    return n;
}

struct node *expr(void) {
    struct node *a = assign_expr();
    while (isop(',') && !no_gt && !isopat(at + 1, ELLIPSIS)) {
        int line = T[at].line;
        at++;
        a = bin(E_COMMA, a, assign_expr(), line);
    }
    return a;
}
