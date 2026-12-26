// SPDX-License-Identifier: GPL-3.0-or-later
// Micro Java: reads the source, finds what every name stands for, and runs the parts of the tree that only Java has.
#include "micro.h"
#include "names.h"
#include "java.h"

enum { M_STATIC = 1, M_FINAL = 2, M_ABSTRACT = 4, M_DEFAULT = 8, M_SEALED = 16, M_SYNC = 32 };
static struct cls *K;  // the class that is being read
struct cls *java_main;
static struct sym *tvars[300], *pkg;
static int ntv, nlocal;
static bool inlib, compact;
static struct cls *local[200];  // classes declared in the functions around
static struct type **todo;
static int ntodo, captodo;
struct sym *S_init, *S_name, *S_ordinal, *S_super;

static struct node *expr(void), *unary_expr(void), *block(void), *statement(void), *parse_switch(bool isexpr),
    *ternary(void);
static struct cls *class_decl(int mods, bool loc);
static void link_node(struct node **pn);
static struct cls *link_cls;
static struct func *link_fn;

// ---- types --------------------------------------------------------------------------------------
static int prim_tag(int id) {
    switch (id) {
    case N_int: return T_I32;
    case N_long: return T_I64;
    case N_double: return T_F64;
    case N_boolean: return T_BOOL;
    case N_char: return T_CHAR;
    case N_byte: return T_I8;
    case N_short: return T_I16;
    case N_float: return T_F32;
    }
    return 0;
}

int java_box_tag(int id) {
    switch (id) {
    case N_Integer: return T_I32;
    case N_Long: return T_I64;
    case N_Double: return T_F64;
    case N_Boolean: return T_BOOL;
    case N_Character: return T_CHAR;
    case N_Byte: return T_I8;
    case N_Short: return T_I16;
    case N_Float: return T_F32;
    }
    return 0;
}

static bool is_keyword(int id) {
    switch (id) {
    case N_abstract:
    case N_assert:
    case N_boolean:
    case N_break:
    case N_byte:
    case N_case:
    case N_catch:
    case N_char:
    case N_class:
    case N_const:
    case N_continue:
    case N_default:
    case N_do:
    case N_double:
    case N_else:
    case N_enum:
    case N_extends:
    case N_final:
    case N_finally:
    case N_float:
    case N_for:
    case N_if:
    case N_goto:
    case N_implements:
    case N_import:
    case N_instanceof:
    case N_int:
    case N_interface:
    case N_long:
    case N_native:
    case N_new:
    case N_package:
    case N_private:
    case N_protected:
    case N_public:
    case N_return:
    case N_short:
    case N_static:
    case N_super:
    case N_switch:
    case N_synchronized:
    case N_this:
    case N_throw:
    case N_throws:
    case N_transient:
    case N_try:
    case N_void:
    case N_volatile:
    case N_while:
    case N_true:
    case N_false:
    case N_null: return true;
    }
    return false;
}

static int skip_annotation(int i) {
    if (!isopat(i, '@') || isnameat(i + 1, N_interface)) return i;
    for (i += 2; isopat(i, '.'); i += 2) {}
    if (isopat(i, '(')) {
        int d = 0;
        do d += isopat(i, '(') - isopat(i, ')'), i++;
        while (d && T[i].t != TK_END);
    }
    return i;
}

static int skip_type(int i)  // index behind a type, or -1

{
    while (isopat(i, '@')) i = skip_annotation(i);
    if (T[i].t != TK_NAME) return -1;
    if (prim_tag(T[i].id)) i++;
    else {
        for (;;) {
            if (T[i].t != TK_NAME || is_keyword(T[i].id)) return -1;
            i++;
            if (isopat(i, '<')) {
                int d = 0;
                do {
                    if (isopat(i, '<')) d++;
                    else if (isopat(i, '>')) d--;
                    else if (!(isopat(i, ',') || isopat(i, '?') || isopat(i, '.') || isopat(i, '&') || isopat(i, '[') ||
                                 isopat(i, ']') || isopat(i, '@') ||
                                 (T[i].t == TK_NAME &&
                                     (!is_keyword(T[i].id) || prim_tag(T[i].id) || T[i].id == N_extends ||
                                         T[i].id == N_super))))
                        return -1;
                    i++;
                } while (d);
            }
            if (!isopat(i, '.') || T[i + 1].t != TK_NAME) break;
            i++;
        }
    }
    while (isopat(i, '[') && isopat(i + 1, ']')) i += 2;
    return i;
}

static struct type *array_of(struct type *e) {
    struct type *t = mktype(TY_ARR);
    t->narg = 1, t->arg = mem(sizeof *t->arg), t->arg[0] = e;
    return t;
}

static struct type *boxed(int tag) {
    static struct type *t[T_TAGS];
    if (!t[tag]) t[tag] = mktype(TY_PRIM), t[tag]->tag = (u8)tag, t[tag]->boxed = 1;
    return t[tag];
}

static struct type *type_named(struct sym *s, int line) {
    if (java_box_tag(s->id)) return boxed(java_box_tag(s->id));
    struct type *t = named(s);
    for (int i = ntv - 1; i >= 0; i--)
        if (tvars[i] == s) {
            t->name = intern("Object", 6);
            return t;
        }
    t->num = line, t->from = K;
    for (int i = nlocal - 1; i >= 0; i--)
        if (local[i]->name == s) t->c = local[i];
    if (!t->c) {
        if (ntodo == captodo) todo = realloc(todo, (captodo = captodo * 2 + 256) * sizeof *todo);
        todo[ntodo++] = t;
    }
    return t;
}

static struct type *dims(struct type *t) {
    while (isop('[') && isopat(at + 1, ']')) at += 2, t = array_of(t);
    return t;
}

static struct type *parse_type(void) {
    while (isop('@')) at = skip_annotation(at);
    struct type *t;
    if (T[at].t != TK_NAME) unexpected("<identifier>");
    if (prim_tag(T[at].id)) t = prim(prim_tag(T[at++].id));
    else if (acceptn(N_void)) return NULL;
    else {
        int line = T[at].line;
        struct sym *s = expect_name();
        if (is_keyword(s->id)) at--, unexpected("<identifier>");
        struct type *arg[8];
        int n = 0;
        for (;;) {
            if (accept('<')) {
                n = 0;
                while (!isop('>')) {
                    while (isop('@')) at = skip_annotation(at);
                    struct type *a = NULL;
                    if (accept('?')) {
                        if (acceptn(N_extends) || acceptn(N_super)) a = parse_type();
                    } else a = parse_type();
                    if (n < 8) arg[n++] = a;
                    if (!accept(',')) break;
                }
                expect('>');
            }
            if (!(isop('.') && T[at + 1].t == TK_NAME)) break;
            at++;
            s = expect_name();  // java.util.List, Map.Entry: the last name counts
        }
        t = type_named(s, line);
        if (n) t->narg = n, t->arg = mem(n * sizeof *t->arg), memcpy(t->arg, arg, n * sizeof *t->arg);
    }
    return dims(t);
}

static void type_params(void)  // <T, U extends Comparable<U>>

{
    if (!accept('<')) return;
    int from = at;
    for (int pass = 0; pass < 2; pass++) {  // names first: they may be used in each other's bounds
        at = from;
        while (!isop('>')) {
            struct sym *s = expect_name();
            if (!pass && ntv < LEN(tvars)) tvars[ntv++] = s;
            if (acceptn(N_extends)) do
                    parse_type();
                while (accept('&'));
            if (!accept(',')) break;
        }
    }
    expect('>');
}

struct cls *java_find_class(struct cls *from, struct sym *s) {
    for (struct cls *k = from; k; k = k->outer) {
        if (k->name == s) return k;
        for (struct cls *b = k; b; b = b->super)
            for (int i = nclasses - 1; i >= 0; i--)
                if (classes[i]->name == s && classes[i]->outer == b && !classes[i]->local) return classes[i];
    }
    for (int i = nclasses - 1; i >= 0; i--)
        if (classes[i]->name == s && !classes[i]->local && (!classes[i]->outer || classes[i]->outer == java_main))
            return classes[i];
    for (int i = nclasses - 1; i >= 0; i--)
        if (classes[i]->name == s && !classes[i]->local) return classes[i];
    return NULL;
}

// ---- expressions --------------------------------------------------------------------------------
static struct node *node1(int op, struct node *a, int line) { return bin(op, a, NULL, line); }
val java_literal(struct str *s)  // equal literals are the same object

{
    struct sym *y = intern(s->s, s->len);
    if (!y->lit) y->lit = mem(sizeof(val)), *y->lit = vS(s), str_ascii(s);
    return *y->lit;
}

static struct node *fold(struct node *n) {
    struct node *a = n->a, *b = n->b;
    if (a->op != E_CONST || b->op != E_CONST || a->v.t == T_NIL || b->v.t == T_NIL) return n;
    bool str = a->v.t == T_STR || b->v.t == T_STR;
    if (n->op >= E_LT && n->op <= E_NE)
        return str || a->v.t == T_BOOL || b->v.t == T_BOOL ? n : konst(compare(n->op, a->v, b->v), n->line);
    if (n->op < E_ADD || n->op > E_USHR || (str && n->op != E_ADD)) return n;
    if (!str && (!IS_NUM(a->v) || !IS_NUM(b->v))) return n;
    if (n->op >= E_BAND && !str && (!IS_INT(a->v) || !IS_INT(b->v))) return n;
    if ((n->op == E_DIV || n->op == E_MOD) && IS_INT(a->v) && IS_INT(b->v) && !b->v.i) return n;
    val v = arith(n->op, a->v, b->v);
    return konst(v.t == T_STR ? java_literal(v.s) : v, n->line);
}

static int arguments(struct node **list) {
    int n = 0;
    expect('(');
    while (!isop(')')) {
        *list = expr();
        list = &(*list)->next, n++;
        if (!accept(',')) break;
    }
    if (!isop(')')) unexpected("')' or ','");
    at++;
    return n;
}

static int scope_open(int *slots) {
    *slots = C->slots;
    return C->nv;
}

static void scope_close(int nv, int slots) {
    for (int i = nv; i < C->nv; i++)
        if (C->v[i].captured && C->v[i].changed)
            syntax_error(C->v[i].line, 1,
                "local variables referenced from a lambda expression must be final or effectively final");
    C->nv = nv, C->slots = slots;
}

static bool inlabel;  // in "case X ->", which is not a lambda

static struct node *lambda(void) {
    static struct sym *name;
    int line = T[at].line;
    if (!name) name = intern("lambda", 6);
    struct func *fn = new_func(name, line);
    struct fctx *c = malloc(sizeof *c);
    fctx_push(c, fn);
    struct param ps[40];
    int n = 0;
    if (T[at].t == TK_NAME) {
        ps[n++] = (struct param){ .name = T[at].s, .slot = declare(T[at].s, NULL, false) };
        at++;
    } else {
        expect('(');
        while (!isop(')')) {
            acceptn(N_final);
            while (isop('@')) at = skip_annotation(at);
            struct type *t = NULL;
            if (!(T[at].t == TK_NAME && (isopat(at + 1, ',') || isopat(at + 1, ')')))) {
                if (!acceptn(N_var)) t = parse_type();
            }
            if (n == 40) syntax_error(line, 1, "too many parameters");
            struct sym *s = expect_name();
            ps[n++] = (struct param){
                .name = s, .ty = t, .tag = t && t->k == TY_PRIM && !t->boxed ? t->tag : 0, .slot = declare(s, t, false)
            };
            if (!accept(',')) break;
        }
        expect(')');
    }
    fn->ps = mem((n + 1) * sizeof *fn->ps), memcpy(fn->ps, ps, n * sizeof *ps);
    fn->np = fn->nreq = n;
    expect(OP2('-', '>'));
    if (isop('{')) fn->body = block();
    else fn->body = expr(), fn->expr = 1;
    fctx_pop();
    free(c);
    struct node *r = mknode(E_LAMBDA, line);
    r->p = fn, r->p2 = K;
    return r;
}

static struct node *array_literal(struct type *t, int line)  // { 1, 2, 3 } of type t

{
    struct node *n = mknode(E_ARRAY, line), **list = &n->a;
    n->ty = t;
    struct type *e = t && t->k == TY_ARR ? t->arg[0] : NULL;
    expect('{');
    while (!isop('}')) {
        *list = isop('{') ? array_literal(e, T[at].line) : expr();
        list = &(*list)->next, n->slot++;
        if (!accept(',')) break;
    }
    expect('}');
    return n;
}

static void captured(struct node *n, struct cls *c)  // the values of outer variables that a local class needs

{
    struct node **l = &n->c;
    for (int i = 0; i < c->ncaps; i++) {
        *l = var_node(c->caps[i].s, n->line);
        if (!*l) {
            *l = mknode(E_FIELD, n->line);  // from within the class itself
            (*l)->a = mknode(E_THIS, n->line), (*l)->s = internf("val$%s", c->caps[i].s->s);
        }
        l = &(*l)->next;
    }
}

static struct node *creator(int line)  // behind "new"

{
    struct node *n = mknode(E_NEW, line);
    n->col = T[at - 1].col;
    if (isop('<')) {  // type arguments of a constructor
        int d = 0;
        do d += isop('<') - isop('>'), at++;
        while (d);
    }
    int save = at, pt = T[at].t == TK_NAME ? prim_tag(T[at].id) : 0;
    struct type *t;
    if (pt) at++, t = prim(pt);
    else {
        while (T[at].t == TK_NAME && isopat(at + 1, '.')) at += 2;
        int l = T[at].line;
        struct sym *s = expect_name();
        t = type_named(s, l);
        if (isop('<')) {
            struct type *arg[8];
            int na = 0;
            at++;
            while (!isop('>')) {
                struct type *x = accept('?') ? NULL : parse_type();
                if (na < 8) arg[na++] = x;
                if (!accept(',')) break;
            }
            expect('>');
            if (na) t->narg = na, t->arg = mem(na * sizeof *t->arg), memcpy(t->arg, arg, na * sizeof *t->arg);
            if (accept('.')) t = type_named(expect_name(), l);
        }
    }
    (void)save;
    if (isop('[')) {
        n->op = E_NEWARR;
        struct node **list = &n->a;
        while (accept('[')) {
            if (accept(']')) {
                t = array_of(t);
                continue;
            }
            *list = expr();
            list = &(*list)->next, n->slot++;
            t = array_of(t);
            expect(']');
        }
        n->ty = t;
        return isop('{') ? array_literal(t, line) : n;
    }
    n->ty = t;
    n->slot = arguments(&n->b);
    if (isop('{')) {  // an anonymous class
        struct cls *c = new_class(intern("", 0), C_CLASS);
        c->outer = K, c->local = c->unnamed = 1, c->superty = t, c->ctx = C;
        c->stat = !C || (C->fn->stat && !K->ctx);
        c->line = line;
        extern void java_class_body(struct cls * c);
        java_class_body(c);
        n->p = c;
        captured(n, c);
    } else if (t->c && t->c->local) captured(n, t->c);
    return n;
}

static struct node *name_node(struct sym *s, int line) {
    struct node *n = C ? var_node(s, line) : NULL;
    if (n) return n;
    for (struct cls *k = K; k; k = k->outer) {  // a variable of the function around a local class?
        bool own = false;
        for (struct cls *b = k; b && !own; b = b->super) own = field_index(b, s) >= 0 || find_static(b, s);
        if (own) break;
        if (!k->ctx) continue;
        struct fctx *save = C;
        C = k->ctx;
        bool cap;
        struct var *v = lookup(s, &cap);
        C = save;
        if (!v) continue;
        int i = 0;
        while (i < k->ncaps && k->caps[i].s != s) i++;
        struct sym *hidden = internf("val$%s", s->s);
        if (i == k->ncaps) {
            if ((k->ncaps & (k->ncaps - 1)) == 0) {
                struct capture *b = mem(MAX(k->ncaps * 2, 1) * sizeof *b);
                if (k->ncaps) memcpy(b, k->caps, k->ncaps * sizeof *b);
                k->caps = b;
            }
            k->caps[k->ncaps++] = (struct capture){ .s = s };
            add_field(k, hidden, v->ty, false, line);
        }
        s = hidden;
        break;
    }
    n = mknode(E_NAME, line);
    n->s = s, n->p = K;
    return n;
}

static struct node *primary(void) {
    struct tok *t = &T[at];
    int line = t->line, col = t->col;
    struct node *n;
    switch (t->t) {
    case TK_NUM:
    case TK_CHAR: at++; return konst(t->v, line);
    case TK_STR: at++; return konst(java_literal(t->v.s), line);
    case TK_OP:
        if (t->id == '(') {
            int d = 0, i = at;
            do d += isopat(i, '(') - isopat(i, ')'), i++;
            while (d && T[i].t != TK_END);
            if (isopat(i, OP2('-', '>')) && !inlabel) return lambda();
            at++;
            n = expr();
            expect(')');
            return n;
        }
        if (t->id == '{') syntax_error(line, col, "illegal start of expression");
        break;
    case TK_NAME:
        if (isopat(at + 1, OP2('-', '>')) && !is_keyword(t->id) && !inlabel) return lambda();
        switch (t->id) {
        case N_true: at++; return konst(vbool(true), line);
        case N_false: at++; return konst(vbool(false), line);
        case N_null: at++; return konst(NILV, line);
        case N_this:
            at++;
            if (isop('(')) {
                n = mknode(E_SUPER, line), n->q = 2;
                n->slot = arguments(&n->b);
                return n;
            }
            n = mknode(E_THIS, line), n->p = K;
            return n;
        case N_super:
            at++;
            n = mknode(E_SUPER, line), n->p2 = K;
            if (isop('(')) {
                n->q = 1, n->slot = arguments(&n->b);
                return n;
            }
            if (accept(OP2(':', ':'))) {
                n->op = E_MREF, n->a = mknode(E_THIS, line), n->s = expect_name(), n->q = 1;
                return n;
            }
            expect('.');
            n->s = expect_name();
            if (isop('(')) n->slot = arguments(&n->b);
            else n->op = E_FIELD, n->a = mknode(E_THIS, line), n->q = 1;
            return n;
        case N_new: at++; return creator(line);
        case N_switch: return parse_switch(true);
        }
        if (prim_tag(t->id) || t->id == N_void) {  // int.class, int[]::new
            struct type *ty = parse_type();
            n = mknode(E_TYPEREF, line), n->ty = ty;
            return n;
        }
        if (is_keyword(t->id)) break;
        {  // String[]::new, List<String>::new
            int j = skip_type(at);
            if (j > at + 1 && (isopat(at + 1, '<') || isopat(j - 1, ']')) &&
                (isopat(j, OP2(':', ':')) || (isopat(j, '.') && isnameat(j + 1, N_class)))) {
                n = mknode(E_TYPEREF, line), n->ty = parse_type();
                return n;
            }
        }
        at++;
        if (isop('(')) {
            n = mknode(E_CALL, line), n->s = t->s, n->col = col, n->p2 = K;
            n->slot = arguments(&n->b);
            return n;
        }
        n = name_node(t->s, line);
        n->col = col;
        return n;
    }
    unexpected("");
}

static struct node *postfix(struct node *a) {
    for (;;) {
        int line = T[at].line, col = T[at].col;
        struct node *n;
        if (accept('.')) {
            if (acceptn(N_new)) {
                n = creator(line), n->a = a, a = n;
                continue;
            }
            if (acceptn(N_class)) {
                n = node1(E_NOP, a, line), n->op = E_SCALL, n->q = 1, a = n;  // the class object
                continue;
            }
            if (acceptn(N_this)) {
                n = node1(E_OUTER, a, line), n->p = K, a = n;
                continue;
            }
            if (isname(N_super)) {  // Interface.super.method()
                at++, expect('.');
                n = mknode(E_SUPER, line), n->a = a, n->s = expect_name(), n->p2 = K;
                n->slot = arguments(&n->b);
                a = n;
                continue;
            }
            if (isop('<')) {
                int d = 0;
                do d += isop('<') - isop('>'), at++;
                while (d);
            }
            struct sym *s = expect_name();
            if (isop('(')) n = node1(E_METHOD, a, line), n->slot = arguments(&n->b);
            else n = node1(E_FIELD, a, line);
            n->s = s, n->col = col + 1, a = n;
        } else if (isop('[')) {
            at++;
            n = bin(E_INDEX, a, expr(), line), a = n;
            expect(']');
        } else if (isop(OP2('+', '+')) || isop(OP2('-', '-'))) {
            n = node1(isop(OP2('+', '+')) ? E_INCPOST : E_DECPOST, a, line), a = n;
            at++;
            goto changed;
        } else if (accept(OP2(':', ':'))) {
            if (isop('<')) {
                int d = 0;
                do d += isop('<') - isop('>'), at++;
                while (d);
            }
            n = node1(E_MREF, a, line), n->s = expect_name(), n->p2 = K, a = n;
        } else return a;
        continue;
    changed:
        if (n->a->op == E_LOCAL)
            for (int i = C->nv - 1; i >= 0; i--)
                if (C->v[i].slot == n->a->slot && C->v[i].s == n->a->s) {
                    C->v[i].changed = 1;
                    break;
                }
    }
}

static void changes(struct node *a, int line, int col)  // a variable gets a new value

{
    if (a->op == E_CAP)
        syntax_error(
            line, col, "local variables referenced from a lambda expression must be final or effectively final");
    if (a->op == E_NAME && !strncmp(a->s->s, "val$", 4))
        syntax_error(line, col, "local variables referenced from an inner class must be final or effectively final");
    if (a->op == E_LOCAL) {
        for (int i = C->nv - 1; i >= 0; i--)
            if (C->v[i].slot == a->slot && C->v[i].s == a->s) {
                if (C->v[i].isconst == 1)
                    syntax_error(line, col, "cannot assign a value to final variable %s", a->s->s);
                if (C->v[i].isconst == 2) break;  // "final int x;" gets its value later
                if (!C->v[i].line || C->v[i].captured) C->v[i].changed = 1;
                break;
            }
    } else if (a->op != E_NAME && a->op != E_FIELD && a->op != E_INDEX && a->op != E_TFIELD)
        syntax_error(line, col, "unexpected type\n  required: variable\n  found:    value");
}

static bool cast_follows(int i)  // what stands behind "(Type)"

{
    struct tok *t = &T[i];
    if (t->t == TK_NUM || t->t == TK_STR || t->t == TK_CHAR) return true;
    if (t->t == TK_NAME) return t->id != N_instanceof;
    return t->t == TK_OP && (t->id == '(' || t->id == '!' || t->id == '~');
}

static struct node *unary_expr(void) {
    struct tok *t = &T[at];
    int line = t->line, col = t->col;
    if (t->t == TK_OP) {
        struct node *n;
        switch (t->id) {
        case '-':
            at++;
            n = unary_expr();
            if (n->op == E_CONST && IS_NUM(n->v)) return konst(unary(E_NEG, n->v), line);
            return node1(E_NEG, n, line);
        case '+': at++; return node1(E_POS, unary_expr(), line);
        case '!': at++; return node1(E_NOT, unary_expr(), line);
        case '~': at++; return node1(E_BNOT, unary_expr(), line);
        case OP2('+', '+'):
        case OP2('-', '-'):
            at++;
            n = node1(t->id == OP2('+', '+') ? E_INCPRE : E_DECPRE, unary_expr(), line);
            changes(n->a, line, col);
            return n;
        case '(': {
            int j = skip_type(at + 1);
            if (j < 0) break;
            while (isopat(j, '&') && skip_type(j + 1) > 0 && T[j + 1].t == TK_NAME) j = skip_type(j + 1);
            bool pr = prim_tag(T[at + 1].id) && T[at + 1].t == TK_NAME;
            if (!isopat(j, ')') || isopat(j + 1, OP2('-', '>')) || !(pr || cast_follows(j + 1))) break;
            at++;
            struct type *ty = parse_type();
            while (accept('&')) parse_type();
            expect(')');
            n = node1(E_CAST, unary_expr(), line), n->ty = ty, n->col = col;
            if (n->a->op == E_CONST && IS_NUM(n->a->v) && ty->k == TY_PRIM && !ty->boxed && ty->tag != T_BOOL)
                return konst(cast_num(n->a->v, ty->tag), line);
            return n;
        }
        }
    }
    return postfix(primary());
}

static struct node *pattern(void)  // Type name | Type(patterns) | var name

{
    int line = T[at].line;
    struct node *n = mknode(E_PTYPE, line);
    acceptn(N_final);
    if (!acceptn(N_var)) n->ty = parse_type();
    n->slot = -1;
    if (accept('(')) {
        n->op = E_PSTRUCT;
        struct node **l = &n->a;
        while (!isop(')')) {
            *l = pattern(), l = &(*l)->next;
            if (!accept(',')) break;
        }
        expect(')');
    }
    if (T[at].t == TK_NAME && T[at].id != N_when) {
        struct sym *s = expect_name();
        if (strcmp(s->s, "_")) n->slot = declare(s, n->ty, false);
    }
    return n;
}

static int binop(int *op, int *len)  // the operator at this place: its strength

{
    *len = 1;
    if (T[at].t == TK_NAME) return T[at].id == N_instanceof ? *op = E_ISA, 7 : 0;
    if (T[at].t != TK_OP) return 0;
    switch (T[at].id) {
    case OP2('|', '|'): *op = E_OR; return 1;
    case OP2('&', '&'): *op = E_AND; return 2;
    case '|': *op = E_BOR; return 3;
    case '^': *op = E_BXOR; return 4;
    case '&': *op = E_BAND; return 5;
    case OP2('=', '='): *op = E_EQ; return 6;
    case OP2('!', '='): *op = E_NE; return 6;
    case '<': *op = E_LT; return 7;
    case OP2('<', '='): *op = E_LE; return 7;
    case OP2('>', '='): *op = E_GE; return 7;
    case OP2('<', '<'): *op = E_SHL; return 8;
    case '>': {
        int n = 1;
        while (n < 3 && isopat(at + n, '>') && !T[at + n].spc) n++;
        if (isopat(at + n, OP2('>', '=')) && !T[at + n].spc) return 0;  // >>= and >>>=
        *len = n, *op = n == 1 ? E_GT : n == 2 ? E_SHR : E_USHR;
        return n == 1 ? 7 : 8;
    }
    case '+': *op = E_ADD; return 9;
    case '-': *op = E_SUB; return 9;
    case '*': *op = E_MUL; return 10;
    case '/': *op = E_DIV; return 10;
    case '%': *op = E_MOD; return 10;
    }
    return 0;
}

static struct node *binary(int prec) {
    struct node *a = unary_expr();
    for (;;) {
        int op, len, line = T[at].line, col = T[at].col, p = binop(&op, &len);
        if (!p || p <= prec) return a;
        at += len;
        if (op == E_ISA) {
            struct node *n = node1(E_ISA, a, line);
            n->b = pattern(), n->col = col;
            a = n;
            continue;
        }
        struct node *n = bin(op, a, binary(p), line);
        n->col = col;
        a = fold(n);
    }
}

static struct node *ternary(void) {
    int slots, nv = scope_open(&slots);
    struct node *a = binary(0);
    if (isop('?')) {
        struct node *n = node1(E_COND, a, T[at++].line);
        n->b = T[at].t == TK_NAME && isopat(at + 1, OP2('-', '>')) ? lambda() : ternary();
        expect(':');
        n->c = ternary();
        // 1 : 2.0
        if (n->b->op == E_CONST && n->c->op == E_CONST && IS_NUM(n->b->v) && IS_NUM(n->c->v) &&
            n->b->v.t != n->c->v.t) {
            int t = MAX(n->b->v.t, n->c->v.t);
            if (t >= T_F32 || t == T_I64) n->b->v = cast_num(n->b->v, t), n->c->v = cast_num(n->c->v, t);
        }
        scope_close(nv, slots);  // the names of patterns end here
        return n;
    }
    return a;
}

static struct node *expr(void) {
    struct node *a = ternary();
    if (T[at].t != TK_OP) return a;
    int id = T[at].id, op = 0, len = 1, line = T[at].line, col = T[at].col;
    switch (id) {
    case '=': break;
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
        if (isopat(at + 1, OP2('>', '='))) op = E_SHR, len = 2;
        else if (isopat(at + 1, '>') && isopat(at + 2, OP2('>', '='))) op = E_USHR, len = 3;
        else return a;
        break;
    default: return a;
    }
    changes(a, line, col);
    at += len;
    struct node *n = bin(op ? E_OPSET : E_SET, a, NULL, line);
    n->b = expr();
    n->q = (u8)op, n->col = col;
    return n;
}

// ---- statements ---------------------------------------------------------------------------------
static struct node *var_decl(struct type *t, bool final)  // behind the type: a = 1, b[] = …

{
    struct node *seq = mknode(E_SEQ, T[at].line), **l = &seq->a;
    do {
        struct node *n = mknode(E_DECL, T[at].line);
        n->col = T[at].col;
        struct sym *s = expect_name();
        struct type *ty = dims(t);
        for (int i = C->nv - 1; i >= 0; i--)
            if (C->v[i].s == s && s->s[0] != '_')
                syntax_error(
                    T[at - 1].line, T[at - 1].col, "variable %s is already defined in method %s", s->s, C->fn->name->s);
        if (accept('=')) {
            int slots, nv = scope_open(&slots);
            n->a = isop('{') ? array_literal(ty, n->line) : expr();
            scope_close(nv, slots);
        } else if (!t) unexpected("'='");
        n->slot = declare(s, ty, false), n->ty = ty, n->s = s;
        C->v[C->nv - 1].isconst = final ? n->a ? 1 : 2 : 0;
        if (!n->a) C->v[C->nv - 1].line = -1;  // "int x;" may get its value later
        *l = n, l = &n->next;
    } while (accept(','));
    return seq->a->next ? seq : seq->a;
}

static bool is_decl(void) {
    if (T[at].t != TK_NAME && !isop('@')) return false;
    if (isname(N_var) && T[at + 1].t == TK_NAME) return true;
    int j = skip_type(at);
    return j > 0 && T[j].t == TK_NAME && !is_keyword(T[j].id) && !(isname(N_yield) && isopat(j, ';')) &&
        (isopat(j + 1, '=') || isopat(j + 1, ';') || isopat(j + 1, ',') || isopat(j + 1, ':') || isopat(j + 1, '[') ||
            T[j + 1].t == TK_END || T[j + 1].line > T[j].line);
}

static struct node *block(void) {
    struct node *n = mknode(E_BLOCK, T[at].line), **l = &n->a;
    int slots, nv = scope_open(&slots), nl = nlocal;
    expect('{');
    while (!isop('}')) {
        if (T[at].t == TK_END) unexpected("");
        *l = statement(), l = &(*l)->next;
    }
    n->lin = 0;
    at++;
    scope_close(nv, slots), nlocal = nl;
    return n;
}

static struct node *parse_switch(bool isexpr) {
    struct node *n = mknode(E_SWITCH, T[at].line), **l = &n->b;
    at++, expect('(');
    n->a = expr();
    expect(')'), expect('{');
    n->q = isexpr;
    int slots, nv = scope_open(&slots);
    while (!isop('}')) {
        struct node *c = mknode(E_CASE, T[at].line), **lab = &c->a;
        int s1, v1 = scope_open(&s1);
        if (acceptn(N_default)) c->q = 1;
        else {
            if (!acceptn(N_case)) unexpected("case, default, or '}'");
            do {
                struct node *p;
                if (acceptn(N_default)) {
                    c->q = 1;
                    continue;
                }
                int j = skip_type(at);
                if (j > 0 && !isname(N_null) &&
                    ((T[j].t == TK_NAME && !is_keyword(T[j].id) && T[j].id != N_when) ||
                        (isopat(j, '(') && isupper((u8)T[j - 1].p[0]))))
                    p = pattern();
                else {
                    inlabel = true, p = ternary(), inlabel = false;
                    if (p->op == E_FIELD) p->op = E_NAME;  // Color.RED: the last name counts
                }
                *lab = p, lab = &p->next;
            } while (accept(','));
            if (acceptn(N_when)) c->p = binary(0);
        }
        struct node *body = mknode(E_SEQ, T[at].line), **b = &body->a;
        if (accept(OP2('-', '>'))) {
            c->q |= 2;
            if (isop('{')) body = block();
            else if (isname(N_throw)) body = statement();
            else {
                body = expr();
                c->q |= 4;  // an expression
                expect(';');
            }
            scope_close(v1, s1);
        } else {
            expect(':');
            while (!isname(N_case) && !isop('}') &&
                !(isname(N_default) && (isopat(at + 1, ':') || isopat(at + 1, OP2('-', '>')))))
                *b = statement(), b = &(*b)->next;
        }
        c->b = body;
        *l = c, l = &c->next;
    }
    at++;
    scope_close(nv, slots);
    return n;
}

static struct node *parse_try(void) {
    int line = T[at++].line, slots, nv = scope_open(&slots);
    struct node *n = mknode(E_CATCH, line);
    if (accept('(')) {  // resources: closed at the end, the last one first
        struct node *outer = mknode(E_BLOCK, line), **l = &outer->a;
        while (!isop(')')) {
            struct node *d;
            acceptn(N_final);
            if (is_decl()) {
                struct type *t = acceptn(N_var) ? NULL : parse_type();
                d = mknode(E_DECL, T[at].line);
                struct sym *s = expect_name();
                expect('=');
                d->a = expr(), d->ty = t;
                d->slot = declare(s, t, false), d->s = s;
            } else {
                d = mknode(E_DECL, T[at].line);
                d->a = expr(), d->slot = declare(intern("$res", 4), NULL, false);
            }
            struct node *t = mknode(E_CATCH, line), *cl = mknode(E_METHOD, line), *var = mknode(E_LOCAL, line);
            var->slot = d->slot, cl->a = var, cl->s = intern("close", 5), cl->lin = 0;
            struct node *test = bin(E_NE, var, konst(NILV, line), line), *iff = mknode(E_IF, line);
            iff->a = test, iff->b = cl;
            t->a = mknode(E_BLOCK, line), t->c = iff, t->lin = 1;
            *l = d, d->next = t, l = &t->a->a;
            if (!accept(';')) break;
        }
        expect(')');
        *l = block();
        if (!isname(N_catch) && !isname(N_finally)) {
            scope_close(nv, slots);
            return outer;
        }
        n->a = outer;
    } else n->a = block();
    struct node **c = &n->b;
    while (acceptn(N_catch)) {
        struct node *k = mknode(E_CASE, T[at].line);
        struct type *t[20];
        int nt = 0, s1, v1 = scope_open(&s1);
        expect('(');
        acceptn(N_final);
        do {
            struct type *x = parse_type();
            if (nt < 20) t[nt++] = x;
        } while (accept('|'));
        k->q = (u8)nt, k->p = mem(nt * sizeof *t), memcpy(k->p, t, nt * sizeof *t);
        k->slot = declare(expect_name(), t[0], false);
        expect(')');
        k->a = block();
        scope_close(v1, s1);
        *c = k, c = &k->next;
    }
    if (acceptn(N_finally)) n->c = block();
    if (!n->b && !n->c) syntax_error(line, 1, "'try' without 'catch', 'finally' or resource declarations");
    scope_close(nv, slots);
    return n;
}

static val run_sync(struct node *n, struct frame *f);

static struct node *any_statement(void) {
    struct tok *t = &T[at];
    int line = t->line, slots, nv;
    struct node *n;
    while (isop('@') && !isnameat(at + 1, N_interface)) at = skip_annotation(at);
    t = &T[at];
    if (t->t == TK_OP) {
        if (t->id == '{') return block();
        if (t->id == ';') return at++, mknode(E_NOP, line);
    }
    if (t->t == TK_NAME) {
        if (isopat(at + 1, ':') && !is_keyword(t->id)) {  // a label
            at += 2;
            n = statement();
            if (n->op == E_BLOCK) {
                struct node *w = node1(E_LABEL, n, line);
                n = w;
            }
            n->s = t->s;
            return n;
        }
        switch (t->id) {
        case N_if:
            at++, n = mknode(E_IF, line), expect('(');
            n->a = expr(), expect(')');
            nv = scope_open(&slots);
            n->b = statement();
            if (acceptn(N_else)) n->c = statement();
            (void)nv;
            return n;
        case N_while:
            at++, n = mknode(E_WHILE, line), expect('(');
            n->a = expr(), expect(')'), n->b = statement();
            return n;
        case N_do:
            at++, n = mknode(E_DO, line), n->b = statement();
            if (!acceptn(N_while)) unexpected("while");
            expect('('), n->a = expr(), expect(')'), expect(';');
            return n;
        case N_for: {
            at++, expect('(');
            nv = scope_open(&slots);
            bool final = acceptn(N_final);
            if (is_decl()) {
                struct type *ty = acceptn(N_var) ? NULL : parse_type();
                if (T[at].t == TK_NAME && isopat(at + 1, ':')) {
                    n = mknode(E_EACH, line);
                    struct sym *s = expect_name();
                    at++;
                    n->a = expr(), expect(')');
                    n->slot = declare(s, ty, false), n->ty = ty;
                    n->d = statement();
                    scope_close(nv, slots);
                    return n;
                }
                n = mknode(E_FOR, line);
                n->a = var_decl(ty, final);
            } else {
                n = mknode(E_FOR, line);
                struct node *s = mknode(E_SEQ, line), **l = &s->a;
                while (!isop(';')) {
                    *l = expr(), l = &(*l)->next;
                    if (!accept(',')) break;
                }
                n->a = s->a ? s : NULL;
            }
            expect(';');
            if (!isop(';')) n->b = expr();
            expect(';');
            struct node *s = mknode(E_SEQ, line), **l = &s->a;
            while (!isop(')')) {
                *l = expr(), l = &(*l)->next;
                if (!accept(',')) break;
            }
            n->c = s->a ? s->a->next ? s : s->a : NULL;
            expect(')');
            n->d = statement();
            scope_close(nv, slots);
            return n;
        }
        case N_switch: {
            n = parse_switch(false);
            if (isop('.')) syntax_error(line, 1, "not a statement");
            accept(';');
            return n;
        }
        case N_return:
            at++, n = mknode(E_RETURN, line);
            if (!isop(';')) n->a = expr();
            expect(';');
            return n;
        case N_break:
        case N_continue:
            at++, n = mknode(t->id == N_break ? E_BREAK : E_CONTINUE, line);
            if (T[at].t == TK_NAME) n->s = expect_name();
            expect(';');
            return n;
        case N_yield:
            if (isopat(at + 1, '=') || isopat(at + 1, '.') || isopat(at + 1, '(')) break;
            at++, n = mknode(E_YIELD, line), n->a = expr();
            expect(';');
            return n;
        case N_throw:
            at++, n = node1(E_THROW, expr(), line);
            expect(';');
            return n;
        case N_try: return parse_try();
        case N_synchronized:
            at++, n = mknode(E_SYNC, line), expect('('), n->a = expr(), expect(')');
            n->b = block();
            return n;
        case N_assert:
            at++, expr();
            if (accept(':')) expr();
            expect(';');
            return mknode(E_NOP, line);
        case N_else: syntax_error(line, t->col, "illegal start of expression\n  'else' without 'if'");
        case N_case:
        case N_default: syntax_error(line, t->col, "orphaned %s", t->s->s);
        }
        int j = at, mods = 0;
        while (isnameat(j, N_final) || isnameat(j, N_abstract) || isnameat(j, N_static) || isnameat(j, N_sealed))
            mods |= T[j].id == N_final  ? M_FINAL
                : T[j].id == N_static   ? M_STATIC
                : T[j].id == N_abstract ? M_ABSTRACT
                                        : 0,
                j++;
        if (isnameat(j, N_class) || isnameat(j, N_interface) || isnameat(j, N_enum) ||
            (isnameat(j, N_record) && T[j + 1].t == TK_NAME && (isopat(j + 2, '(') || isopat(j + 2, '<')))) {
            at = j;
            class_decl(mods, true);
            return mknode(E_NOP, line);
        }
        bool final = acceptn(N_final);
        while (isop('@')) at = skip_annotation(at);
        if (is_decl()) {
            struct type *ty = acceptn(N_var) ? NULL : parse_type();
            n = var_decl(ty, final);
            expect(';');
            return n;
        }
    }
    int col = T[at].col;
    n = expr();
    if (n->op != E_SET && n->op != E_OPSET && n->op != E_CALL && n->op != E_METHOD && n->op != E_NEW &&
        n->op != E_SUPER && !(n->op >= E_INCPRE && n->op <= E_DECPOST))
        syntax_error(line, col, "not a statement");
    expect(';');
    return n;
}

static struct node *statement(void) {
    int slots, nv = scope_open(&slots);
    struct node *n = any_statement();
    if (n->op == E_DECL || (n->op == E_SEQ && n->a && n->a->op == E_DECL)) return n;
    // if (!(x instanceof T t)) return; … t
    if ((n->op == E_IF || n->op == E_WHILE) && (n->a->op == E_NOT || n->a->op == E_OR)) return n;
    scope_close(nv, slots);
    return n;
}

// ---- classes and their members ------------------------------------------------------------------
static int modifiers(void) {
    int m = 0;
    for (;;) {
        if (isop('@') && !isnameat(at + 1, N_interface)) {
            at = skip_annotation(at);
            continue;
        }
        if (T[at].t != TK_NAME) return m;
        switch (T[at].id) {
        case N_static: m |= M_STATIC; break;
        case N_final: m |= M_FINAL; break;
        case N_synchronized: m |= M_SYNC; break;
        case N_abstract: m |= M_ABSTRACT; break;
        case N_default: m |= M_DEFAULT; break;
        case N_public:
        case N_private:
        case N_protected:
        case N_native:
        case N_transient:
        case N_volatile:
        case N_strictfp: break;
        case N_sealed:
            if (T[at + 1].t != TK_NAME) return m;
            m |= M_SEALED;
            break;
        case N_non:
            if (!isopat(at + 1, '-')) return m;
            at += 2;
            break;
        default: return m;
        }
        at++;
    }
}

static void parameters(struct func *fn) {
    struct param ps[60];
    int n = 0;
    expect('(');
    while (!isop(')')) {
        modifiers();
        struct type *t = parse_type();
        if (accept(OP3('.', '.', '.'))) fn->vari = 1, t = array_of(t);
        if (isname(N_this)) {
            at++, accept(',');
            continue;
        }
        struct sym *s = expect_name();
        t = dims(t);
        if (n == 60) syntax_error(T[at].line, T[at].col, "too many parameters");
        ps[n++] = (struct param){
            .name = s, .ty = t, .tag = t && t->k == TY_PRIM && !t->boxed ? t->tag : 0, .slot = declare(s, t, false)
        };
        if (!accept(',')) break;
    }
    expect(')');
    fn->ps = mem((n + 1) * sizeof *fn->ps), memcpy(fn->ps, ps, n * sizeof *ps);
    fn->np = fn->nreq = n;
}

static void method_body(struct func *fn, struct type *ret) {
    fn->ret = dims(ret);
    if (acceptn(N_throws)) do
            parse_type();
        while (accept(','));
    if (isop('{')) fn->body = block();
    else {
        if (acceptn(N_default)) ternary();
        expect(';');
        fn->abstr = 1;
    }
}

static struct func *begin_func(struct cls *c, struct sym *s, bool stat, struct fctx **ctx) {
    struct func *fn = new_func(s, T[at].line);
    fn->c = c, fn->stat = stat, fn->lib = inlib;
    *ctx = malloc(sizeof **ctx);
    C = c->ctx;
    fctx_push(*ctx, fn);
    (*ctx)->edge = c;
    return fn;
}

static void end_func(struct fctx *c, struct fctx *old) {
    fctx_pop();
    C = old;
    free(c);
}

static struct func *init_func(struct cls *c, bool stat)  // initialisers of fields run in a function of their own

{
    struct func *fn = new_func(intern(stat ? "<clinit>" : "<init>", stat ? 8 : 6), T[at].line);
    fn->c = c, fn->stat = stat, fn->lib = inlib;
    return fn;
}

static void add_init(struct cls *c, bool stat, struct node *n, int slots) {
    struct node **p = stat ? &c->sinit : &c->iinit;
    if (!*p) {
        *p = mknode(E_SEQ, n->line);
        (*p)->p = init_func(c, stat);
    }
    struct func *fn = (*p)->p;
    fn->nslots = MAX(fn->nslots, slots);
    struct node **l = &(*p)->a;
    while (*l) l = &(*l)->next;
    *l = n;
}

static void member(struct cls *c) {
    if (accept(';')) return;
    int line = T[at].line, tv = ntv, mods = modifiers();
    bool iface = c->kind == C_IFACE;
    if (isname(N_class) || isname(N_interface) || isname(N_enum) || (isop('@') && isnameat(at + 1, N_interface)) ||
        (isname(N_record) && T[at + 1].t == TK_NAME && (isopat(at + 2, '(') || isopat(at + 2, '<')))) {
        class_decl(mods | (iface ? M_STATIC : 0), false);
        return;
    }
    struct fctx *ctx, *old = C;
    if (isop('{')) {
        struct func *fn = begin_func(
            c, intern(mods & M_STATIC ? "<clinit>" : "<init>", mods & M_STATIC ? 8 : 6), mods & M_STATIC, &ctx);
        struct node *b = block();
        int slots = ctx->max;
        end_func(ctx, old);
        (void)fn;
        add_init(c, mods & M_STATIC, b, slots);
        return;
    }
    if (isop('<')) type_params();
    struct sym *s = T[at].t == TK_NAME ? T[at].s : NULL;
    // a constructor
    if (s && s == c->name && (isopat(at + 1, '(') || (c->kind == C_RECORD && isopat(at + 1, '{'))) && !c->unnamed) {
        struct func *fn = begin_func(c, S_init, false, &ctx);
        at++, fn->ctor = 1;
        if (isop('(')) parameters(fn);
        else {
            fn->compact = 1, fn->np = fn->nreq = c->nconsts;
            fn->ps = mem((c->nconsts + 1) * sizeof *fn->ps);
            for (int i = 0; i < c->nconsts; i++) {
                struct type *t = c->f[i].ty;
                fn->ps[i] = (struct param){ .name = c->f[i].name,
                    .ty = t,
                    .tag = t && t->k == TY_PRIM && !t->boxed ? t->tag : 0,
                    .slot = declare(c->f[i].name, t, false) };
            }
        }
        method_body(fn, NULL);
        end_func(ctx, old);
        add_method(c, fn);
        ntv = tv;
        return;
    }
    struct type *t = parse_type();
    struct tok *name = &T[at];
    s = expect_name();
    if (isop('(')) {
        struct func *fn = begin_func(c, s, mods & M_STATIC, &ctx);
        fn->line = name->line;
        parameters(fn);
        method_body(fn, t);
        if ((mods & M_SYNC) && fn->body) {  // the whole method holds the lock of the object or class
            struct node *b = mknode(E_SYNC, fn->line);
            b->a = mods & M_STATIC ? konst((val){ .t = T_TYPE, .ty = c->self }, fn->line) : mknode(E_THIS, fn->line);
            b->b = fn->body, fn->body = b;
        }
        if (!fn->body && !(mods & M_ABSTRACT) && !iface && !inlib)
            syntax_error(name->line, name->col, "missing method body, or declare abstract");
        end_func(ctx, old);
        for (struct func *g = c->m; g; g = g->next) {  // the same method twice?
            bool same = g->name == s && g->np == fn->np && !inlib;
            for (int i = 0; i < fn->np && same; i++) {
                struct type *x = g->ps[i].ty, *y = fn->ps[i].ty;
                same = x && y && x->k == y->k && x->tag == y->tag && x->boxed == y->boxed && x->name == y->name &&
                    x->k != TY_ARR;
            }
            if (same) syntax_error(name->line, name->col, "method %s is already defined in class %s", s->s, c->name->s);
        }
        add_method(c, fn);
        ntv = tv;
        return;
    }
    if (!t) syntax_error(name->line, name->col, "'(' expected");
    at--;
    bool stat = (mods & M_STATIC) || iface;
    do {
        struct tok *k = &T[at];
        s = expect_name();
        struct type *ty = dims(t);
        struct field *f = add_field(c, s, ty, stat, k->line);
        f->isconst = (mods & M_FINAL) || iface;
        if (accept('=')) {
            struct func *fn = begin_func(c, intern(stat ? "<clinit>" : "<init>", stat ? 8 : 6), stat, &ctx);
            struct node *n = mknode(E_SET, k->line), *to = mknode(E_NAME, k->line);
            to->s = s, to->p = c, to->w = 1;  // w: the field of this class, nothing else
            n->a = to;
            n->b = isop('{') ? array_literal(ty, k->line) : expr();
            n->ty = ty, n->w = 1;
            int slots = ctx->max;
            end_func(ctx, old);
            (void)fn;
            add_init(c, stat, n, slots);
        }
    } while (accept(','));
    expect(';');
    (void)line;
}

static void enum_constants(struct cls *c) {
    while (T[at].t == TK_NAME || isop('@')) {
        while (isop('@')) at = skip_annotation(at);
        int line = T[at].line;
        struct sym *s = expect_name();
        struct fctx *ctx, *old = C;
        begin_func(c, intern("<clinit>", 8), true, &ctx);
        struct node *n = mknode(E_NEW, line);
        n->ty = c->self, n->s = s, n->q = 1, n->col = c->nconsts++;
        if (isop('(')) n->slot = arguments(&n->b);
        if (isop('{')) {
            struct cls *b = new_class(intern("", 0), C_CLASS);
            b->outer = c, b->unnamed = b->local = b->stat = 1, b->super = c, b->full = c->full;
            extern void java_class_body(struct cls * c);
            java_class_body(b);
            n->p = b;
        }
        int slots = ctx->max;
        end_func(ctx, old);
        struct field *f = add_field(c, s, c->self, true, line);
        f->isconst = 2;
        struct node *set = mknode(E_SET, line), *to = mknode(E_NAME, line);
        to->s = s, to->p = c, to->w = 1, set->a = to, set->b = n, set->w = 1;
        add_init(c, true, set, slots);
        if (!accept(',')) break;
    }
    if (!accept(';') && !isop('}')) unexpected("',', '}', or ';'");
}

void java_class_body(struct cls *c) {
    struct cls *ok = K;
    struct fctx *old = C;
    int nl = nlocal;
    K = c;
    if (!c->stat && c->outer) add_field(c, internf("this$%d", c->id), NULL, false, c->line);
    expect('{');
    if (c->kind == C_ENUM) enum_constants(c);
    while (!isop('}')) {
        if (T[at].t == TK_END) unexpected("");
        member(c);
    }
    at++;
    K = ok, C = old, nlocal = nl;
}

static void canonical(struct cls *c)  // a record with constructors of its own still has the usual one

{
    bool any = false;
    for (struct func *g = c->m; g; g = g->next) {
        if (g->name != S_init) continue;
        bool same = g->np == c->nconsts;
        for (int i = 0; i < g->np && same; i++) {
            struct type *x = g->ps[i].ty, *y = c->f[i].ty;
            same = x && y && x->k == y->k && x->tag == y->tag && x->boxed == y->boxed && x->name == y->name;
        }
        if (same) return;
        any = true;
    }
    if (!any) return;
    struct fctx *old = C, *ctx;
    struct func *fn = begin_func(c, S_init, false, &ctx);
    fn->ctor = 1, fn->compact = 1, fn->np = fn->nreq = c->nconsts, fn->line = c->line;
    fn->ps = mem((c->nconsts + 1) * sizeof *fn->ps);
    for (int i = 0; i < c->nconsts; i++) {
        struct type *t = c->f[i].ty;
        fn->ps[i] = (struct param){ .name = c->f[i].name,
            .ty = t,
            .tag = t && t->k == TY_PRIM && !t->boxed ? t->tag : 0,
            .slot = declare(c->f[i].name, t, false) };
    }
    fn->body = mknode(E_BLOCK, c->line);
    end_func(ctx, old);
    add_method(c, fn);
}

static struct cls *class_decl(int mods, bool loc) {
    int kind = isname(N_class) ? C_CLASS : isname(N_enum) ? C_ENUM : isname(N_record) ? C_RECORD : C_IFACE, tv = ntv;
    if (isop('@')) at++;
    at++;
    struct tok *k = &T[at];
    struct cls *c = new_class(expect_name(), kind);
    if (!loc && !inlib)
        for (int i = 0; i < nclasses - 1; i++)
            if (classes[i]->name == c->name && classes[i]->outer == K && !classes[i]->local && !classes[i]->lib)
                syntax_error(k->line, k->col, "duplicate class: %s", c->name->s);
    c->outer = K, c->abstr = (mods & M_ABSTRACT) || kind == C_IFACE, c->line = k->line, c->lib = inlib;
    c->stat = (mods & M_STATIC) || kind != C_CLASS || !K || (loc && C && C->fn->stat && !K->ctx) || inlib;
    if (pkg && !K) c->full = internf("%s.%s", pkg->s, c->name->s);
    else if (K) c->full = internf("%s$%s%s", K->full->s, loc ? "1" : "", c->name->s);
    if (loc) {
        c->local = 1;
        if (nlocal == LEN(local)) syntax_error(k->line, k->col, "too many local classes");
        local[nlocal++] = c;
        if (kind == C_CLASS) c->ctx = C;
    }
    struct cls *ok = K;
    K = c;
    type_params();
    if (kind == C_ENUM)
        add_field(c, S_name, NULL, false, c->line), add_field(c, S_ordinal, prim(T_I32), false, c->line);
    if (kind == C_RECORD) {
        expect('(');
        while (!isop(')')) {
            modifiers();
            struct type *t = parse_type();
            if (accept(OP3('.', '.', '.'))) t = array_of(t);
            int line = T[at].line;
            struct sym *s = expect_name();
            add_field(c, s, t, false, line)->isconst = 1;
            if (!accept(',')) break;
        }
        expect(')');
        c->nconsts = c->nf;  // how many fields belong to the record
    }
    struct type *ifs[40];
    int n = 0;
    if (acceptn(N_extends)) {
        if (kind != C_IFACE) c->superty = parse_type();
        else do
                ifs[n < 40 ? n++ : 0] = parse_type();
            while (accept(','));
    }
    if (acceptn(N_implements)) do
            ifs[n < 40 ? n++ : 0] = parse_type();
        while (accept(','));
    if (isname(N_permits)) {
        at++;
        do parse_type();
        while (accept(','));
    }
    c->nifs = n, c->ift = mem((n + 1) * sizeof *c->ift), c->ifs = mem((n + 1) * sizeof *c->ifs);
    memcpy(c->ift, ifs, n * sizeof *ifs);
    K = ok;
    java_class_body(c);
    if (kind == C_RECORD) canonical(c);
    ntv = tv;
    return c;
}

static void parse_unit(void) {
    while (T[at].t != TK_END) {
        if (accept(';')) continue;
        if (isname(N_package)) {
            struct str *s = str_room(40);
            for (at++; !isop(';') && T[at].t != TK_END; at++) str_add(s, T[at].p, T[at].len);
            expect(';');
            if (inlib) pkg = intern(s->s, s->len);
            continue;
        }
        if (isname(N_import)) {
            while (!isop(';') && T[at].t != TK_END) at++;
            expect(';');
            continue;
        }
        int save = at, mods = modifiers();
        bool type = isname(N_class) || isname(N_interface) || isname(N_enum) ||
            (isop('@') && isnameat(at + 1, N_interface)) ||
            (isname(N_record) && T[at + 1].t == TK_NAME && (isopat(at + 2, '(') || isopat(at + 2, '<')));
        if (type) {
            struct cls *k = K;
            if (compact) K = java_main;
            class_decl(mods, false);
            K = k;
            continue;
        }
        at = save;
        if (T[at].t != TK_NAME && !isop('<') && !isop('@'))
            syntax_error(T[at].line, T[at].col, "class, interface, enum, or record expected");
        K = java_main;  // a compact source file: methods without a class around them
        member(java_main);
        K = NULL;
    }
}

static bool has_loose_methods(void)  // does the file have methods outside of classes?

{
    int d = 0;
    for (int i = 0; i < ntok; i++) {
        if (T[i].t != TK_OP) {
            if (d == 0 && T[i].t == TK_NAME &&
                (T[i].id == N_class || T[i].id == N_interface || T[i].id == N_enum || T[i].id == N_record ||
                    T[i].id == N_import || T[i].id == N_package)) {
                bool rec = T[i].id != N_record || (T[i + 1].t == TK_NAME && (isopat(i + 2, '(') || isopat(i + 2, '<')));
                if (!rec) continue;
                while (T[i].t != TK_END && !isopat(i, '{') && !isopat(i, ';')) i++;
                if (isopat(i, '{')) d++;
            }
            continue;
        }
        if (T[i].id == '{') d++;
        else if (T[i].id == '}') d--;
        else if (T[i].id == '@' && d == 0) i = skip_annotation(i) - 1;
        else if (d == 0 && T[i].id == '(' && i && T[i - 1].t == TK_NAME) return true;
    }
    return false;
}

extern const char java_prelude[];

static void parse(void) {
    S_init = intern("<init>", 6), S_name = intern("$name", 5), S_ordinal = intern("$ordinal", 8),
    S_super = intern("$super", 6);
    struct tok *mine = T;
    int n = ntok;
    const char *src = source, *file = file_name;
    T = NULL, ntok = at = 0;
    extern void lex_reset(void);
    lex_reset();
    file_name = "library", source = java_prelude, inlib = true;
    lex(java_prelude);
    parse_unit();
    T = mine, ntok = n, at = 0, source = src, file_name = file, inlib = false, pkg = NULL;
    if (has_loose_methods()) {
        const char *b = strrchr(file_name, '/');
        b = b ? b + 1 : file_name;
        compact = true;
        java_main = new_class(intern(b, (int)strcspn(b, ".")), C_CLASS);
        java_main->stat = 1;
    }
    parse_unit();
}

// ---- what the names stand for -------------------------------------------------------------------
static _Noreturn void no_symbol(struct node *n, const char *kind, const char *name) {
    int col = n->col ? n->col : 1;
    syntax_error(n->line, col, "cannot find symbol\n  symbol:   %s %s\n  location: class %s", kind, name,
        link_cls ? link_cls->full->s : "?");
}

static struct node *this_of(struct cls *from, struct cls *want, int line, bool stat)  // the instance of an outer class

{
    struct node *n = mknode(E_THIS, line);
    for (struct cls *k = from; k; k = k->outer) {
        if (is_sub(k, want)) return stat ? NULL : n;
        if (k->stat) return NULL;
        struct node *o = mknode(E_FIELD, line);
        o->a = n, o->s = internf("this$%d", k->id), n = o;
        stat = false;
    }
    return NULL;
}

static bool needs_init(struct cls *c) { return c->sinit != NULL; }

static struct node *with_init(struct cls *c, struct node *n) {
    if (!needs_init(c) || is_sub(link_cls, c)) return n;
    struct node *i = mknode(E_INIT, n->line);
    i->p = c;
    struct node *s = bin(E_COMMA, i, n, n->line);
    s->next = n->next, n->next = NULL;
    return s;
}

static void static_field(struct node *n, struct field *f) { n->op = E_SFIELD, n->p = f, n->q = needs_init(f->c); }

static struct node *type_ref(struct node *n, struct cls *c) {
    n->op = E_TYPEREF, n->ty = c->self, n->a = NULL;
    return n;
}

static void link_name(struct node *n) {
    struct cls *from = n->p ? n->p : link_cls;
    bool stat = link_fn && link_fn->stat;
    if (n->w) {  // the field that is being set up
        int i = field_index(from, n->s);
        struct field *f = i < 0 ? find_static(from, n->s) : NULL;
        if (i >= 0) n->op = E_TFIELD, n->slot = i;
        else if (f) n->op = E_SFIELD, n->p = f, n->q = 0;
        return;
    }
    struct node *self = mknode(E_THIS, n->line);
    for (struct cls *k = from; k; k = k->outer) {
        int i = field_index(k, n->s);
        if (i >= 0) {
            if (stat)
                syntax_error(n->line, n->col ? n->col : 1,
                    "non-static variable %s cannot be referenced from a static context", n->s->s);
            if (self->op == E_THIS) n->op = E_TFIELD, n->slot = i;
            else n->op = E_FIELD, n->a = self, n->p = NULL;
            return;
        }
        struct field *f = find_static(k, n->s);
        if (f) {
            static_field(n, f);
            return;
        }
        struct node *o = mknode(E_FIELD, n->line);
        o->a = self, o->s = internf("this$%d", k->id), self = o;
        stat = k->stat;
    }
    struct cls *c = java_find_class(from, n->s);
    if (c) {
        type_ref(n, c);
        return;
    }
    if (java_box_tag(n->s->id) || java_known(n->s)) {
        n->op = E_TYPEREF, n->ty = named(n->s);
        return;
    }
    if (n->s->id == N_java || n->s->id == N_javax) return;  // a package: the rest follows in E_FIELD
    no_symbol(n, "variable", n->s->s);
}

static struct func *has_method(struct cls *c, struct sym *s) {
    for (; c; c = c->super) {
        for (struct func *f = c->m; f; f = f->next)
            if (f->name == s) return f;
        for (int i = 0; i < c->nifs; i++) {
            struct func *f = c->ifs[i] ? has_method(c->ifs[i], s) : NULL;
            if (f) return f;
        }
    }
    return NULL;
}

// the static methods with this name, best first
static struct func *only_static(struct cls *c, struct sym *s, struct node *n, bool *one) {
    struct func *first = NULL;
    int fit = 0;
    for (struct cls *k = c; k; k = k->super) {
        for (struct func *f = k->m; f; f = f->next)
            if (f->name == s) {
                if (!first) first = f;
                if (f->vari ? n->slot >= f->nreq - 1 : n->slot == f->np) fit++;
            }
        if (first) break;
        for (int i = 0; i < k->nifs && !first; i++)
            if (k->ifs[i]) first = only_static(k->ifs[i], s, n, one);
        if (first) return first;
    }
    if (first && !fit) {
        struct str *a = str_room(60);
        for (int i = 0; i < first->np; i++) str_fmt(a, "%s%s", i ? "," : "", type_str(first->ps[i].ty));
        syntax_error(n->line, n->col ? n->col : 1,
            "method %s in class %s cannot be applied to given types;\n  required: %s\n  found:    %d argument%s\n  reason: actual and formal argument lists differ in length",
            s->s, c->name->s, first->np ? a->s : "no arguments", n->slot, n->slot == 1 ? "" : "s");
    }
    *one = fit == 1;
    if (*one)
        for (struct func *f = first; f; f = f->next)
            if (f->name == s && (f->vari ? n->slot >= f->nreq - 1 : n->slot == f->np)) return f;
    return first;
}

static void link_list(struct node **l) {
    for (; *l; l = &(*l)->next) link_node(l);
}

static void link_call(struct node **pn) {
    struct node *n = *pn;
    struct cls *from = n->p2 ? n->p2 : link_cls;
    struct node *self = mknode(E_THIS, n->line);
    bool stat = link_fn && link_fn->stat;
    link_list(&n->b);
    for (struct cls *k = from; k; k = k->outer) {
        struct func *f = has_method(k, n->s);
        if (f) {
            bool one = false, allstat = true;
            for (struct func *g = f; g; g = g->next)
                if (g->name == n->s && !g->stat) allstat = false;
            if (f->stat && allstat) {
                n->p = only_static(k, n->s, n, &one), n->q = one;
                n->p2 = NULL;
                *pn = with_init(((struct func *)n->p)->c, n);
                return;
            }
            if (stat && !f->stat)
                syntax_error(n->line, n->col, "non-static method %s(%s) cannot be referenced from a static context",
                    n->s->s, "");
            bool dummy;
            only_static(k, n->s, n, &dummy);
            n->op = E_METHOD, n->a = self, n->p = n->p2 = NULL;
            link_node(&n->a);
            return;
        }
        if (k->kind == C_ENUM &&
            (n->s->id == N_values || n->s->id == N_valueOf || n->s->id == N_ordinal || n->s->id == N_name)) {
            if (n->s->id == N_values || n->s->id == N_valueOf) n->op = E_SCALL, n->ty = k->self;
            else n->op = E_METHOD, n->a = self, n->p = n->p2 = NULL;
            return;
        }
        if (k->lang || n->s->id == N_getClass || n->s->id == N_hashCode || n->s->id == N_toString ||
            n->s->id == N_equals || n->s->id == N_wait || n->s->id == N_notify || n->s->id == N_notifyAll) {
            if (!stat) {
                n->op = E_METHOD, n->a = self, n->p = n->p2 = NULL;
                return;
            }
        }
        struct node *o = mknode(E_FIELD, n->line);
        o->a = self, o->s = internf("this$%d", k->id), self = o;
        stat = k->stat;
    }
    struct str *a = str_room(20);
    for (struct node *x = n->b; x; x = x->next)
        str_fmt(a, "%s%s", x == n->b ? "" : ",",
            x->op == E_CONST                ? type_str(type_of(x->v))
                : x->ty && x->op == E_LOCAL ? type_str(x->ty)
                                            : "…");
    str_ch(a, ')');
    no_symbol(n, "method", internf("%s(%s", n->s->s, a->s)->s);
}

static void link_func(struct func *fn, struct cls *c) {
    struct cls *oc = link_cls;
    struct func *of = link_fn;
    if (fn->linked) return;
    fn->linked = 1, link_cls = c, link_fn = fn;
    if (fn->body) link_node(&fn->body);
    if (fn->ctor) {  // super(…) or this(…) first, then the fields, then the body
        struct node **first = &fn->body->a, *seq = mknode(E_SEQ, fn->line), **l = &seq->a;
        struct node *s = *first && (*first)->op == E_SUPER && (*first)->q ? *first : NULL;
        if (s) *first = s->next, s->next = NULL;
        else if (c->super || (c->lang && field_index(c, S_super) >= 0))
            s = mknode(E_SUPER, fn->line), s->q = 1, s->p2 = c;
        if (s) *l = s, l = &s->next;
        if (!s || s->q == 1) {
            struct node *b = mknode(E_BODY, fn->line);
            b->p = c;
            *l = b;
        }
        fn->inits = seq;
        if (fn->compact) {
            struct node *all = mknode(E_SEQ, fn->line), **p = &all->a;
            *p = fn->body, p = &fn->body->next;
            for (int i = 0; i < c->nconsts; i++) {
                struct node *a = mknode(E_TFIELD, fn->line), *v = mknode(E_LOCAL, fn->line);
                a->slot = field_index(c, c->f[i].name), v->slot = i;
                *p = bin(E_SET, a, v, fn->line), p = &(*p)->next;
            }
            fn->body = all;
        }
    }
    link_cls = oc, link_fn = of;
}

static void check_type(struct type *t) {
    if (t && t->k == TY_ARR) check_type(t->arg[0]);
}

static void check_init(struct type *t, struct node *v, int line, int col)  // int x = "text"

{
    if (!t || !v || v->op != E_CONST) return;
    val c = v->v;
    const char *from = NULL;
    if (t->k == TY_PRIM && !t->boxed) {
        if (c.t == T_NIL) from = "<null>";
        else if (c.t == T_STR || (c.t == T_BOOL) != (t->tag == T_BOOL)) from = type_str(type_of(c));
        else if (IS_NUM(c) && t->tag != T_BOOL && t->tag < c.t &&
            !(c.t == T_I32 && t->tag != T_CHAR && cast_num(c, t->tag).i == c.i) &&
            !(c.t == T_I32 && t->tag == T_CHAR && c.u < 65536))
            syntax_error(line, col, "incompatible types: possible lossy conversion from %s to %s", type_str(type_of(c)),
                type_str(t));
    } else if (t->k == TY_NAME && t->name && t->name->id == N_String && c.t != T_STR && c.t != T_NIL)
        from = type_str(type_of(c));
    else if (t->k == TY_PRIM && t->boxed && c.t != T_NIL && c.t != t->tag &&
        !(c.t == T_I32 && (t->tag == T_I8 || t->tag == T_I16 || t->tag == T_CHAR)))
        from = type_str(type_of(c));
    if (from)
        syntax_error(line, col, "incompatible types: %s cannot be converted to %s", from,
            t->boxed ? java_box_name(t->tag) : type_str(t));
}

static struct cls *class_of(struct node *a)  // the declared class of an expression, where it is easy to see

{
    struct type *t = NULL;
    struct cls *c;
    switch (a->op) {
    case E_THIS: return link_cls;
    case E_LOCAL:
    case E_CAP:
    case E_CAST:
    case E_NEW: t = a->ty; break;
    case E_SFIELD: t = ((struct field *)a->p)->ty; break;
    case E_TFIELD: t = link_cls->f[a->slot].ty; break;
    case E_FIELD:
        if (a->lin && (c = class_of(a->a)) != NULL) t = c->f[a->slot].ty;
        break;
    case E_INDEX:
        if (a->a->op == E_LOCAL && a->a->ty && a->a->ty->k == TY_ARR) t = a->a->ty->arg[0];
    }
    if (!t || t->k != TY_NAME || !t->name) return NULL;
    c = t->c ? t->c : java_find_class(link_cls, t->name);
    return c && c->kind != C_IFACE ? c : NULL;
}

struct type *java_static_type(struct node *a)  // the same while a program runs, also for types of the library

{
    struct type *t = NULL, *u;
    struct func *fn;
    struct cls *c;
    int k = 0;
    if (!a) return NULL;
    switch (a->op) {
    case E_THIS: return F->self.t == T_OBJ ? F->self.in->c->self : NULL;
    case E_CONST: return a->v.t == T_STR ? named(intern("String", 6)) : NULL;
    case E_LOCAL:
    case E_CAP:
    case E_CAST:
    case E_NEW: return a->ty;
    case E_SFIELD: return ((struct field *)a->p)->ty;
    case E_TFIELD: return F->fn && F->fn->c && a->slot < F->fn->c->nf ? F->fn->c->f[a->slot].ty : NULL;
    case E_FIELD:
        t = java_static_type(a->a);
        c = t && t->k == TY_NAME ? t->c ? t->c : java_find_class(F->fn ? F->fn->c : NULL, t->name) : NULL;
        k = c ? field_index(c, a->s) : -1;
        return k >= 0 ? c->f[k].ty : NULL;
    case E_INDEX: t = java_static_type(a->a); return t && t->k == TY_ARR ? t->arg[0] : NULL;
    case E_CALL: fn = a->q && a->p2 ? a->p2 : a->p; return fn ? fn->ret : NULL;
    case E_METHOD:
        for (struct node *x = a->b; x; x = x->next) k++;
        t = java_static_type(a->a);
        if (!t) return NULL;
        c = t->k == TY_NAME ? t->c ? t->c : java_find_class(F->fn ? F->fn->c : NULL, t->name) : NULL;
        for (fn = c ? find_method(c, a->s) : NULL; fn; fn = fn->next)
            if (fn->name == a->s && fn->np == k && fn->ret) {
                u = fn->ret;
                for (int i = 0; i < c->ntp && i < t->narg; i++)
                    if (u->k == TY_NAME && u->name == c->tp[i].name) return t->arg[i];
                return u;
            }
        if (t->k == TY_NAME && t->narg == 2 &&
            (a->s->id == N_get || a->s->id == N_getOrDefault || a->s->id == N_put || a->s->id == N_remove))
            return t->arg[1];
        if (t->k == TY_NAME && t->narg == 1 &&
            (a->s->id == N_get || a->s->id == N_next || a->s->id == N_poll || a->s->id == N_peek || a->s->id == N_pop ||
                a->s->id == N_remove))
            return t->arg[0];
    }
    return NULL;
}

static void link_node(struct node **pn) {
    struct node *n = *pn;
    if (!n) return;
    switch (n->op) {
    case E_NAME: link_name(n); return;
    case E_LAMBDA: {
        struct func *fn = n->p;
        struct cls *oc = link_cls;
        struct func *of = link_fn;
        fn->stat = of ? of->stat : 0, fn->c = link_cls, fn->lib = link_cls && link_cls->lib;
        link_fn = fn, fn->linked = 1;
        link_node(&fn->body);
        link_cls = oc, link_fn = of;
        return;
    }
    case E_FIELD: {
        link_node(&n->a);
        struct node *a = n->a;
        if (a->op == E_NAME) {  // java.util.Map: only the last names count
            struct cls *c = java_find_class(link_cls, n->s);
            if (c) type_ref(n, c);
            else if (java_known(n->s) || java_box_tag(n->s->id)) n->op = E_TYPEREF, n->ty = named(n->s), n->a = NULL;
            else n->op = E_NAME, n->s = intern("java", 4), n->a = NULL;
            return;
        }
        if (a->op == E_TYPEREF) {
            struct cls *c = a->ty->c;
            if (c) {
                struct field *f = find_static(c, n->s);
                if (f) {
                    static_field(n, f), n->a = NULL;
                    return;
                }
                for (int i = 0; i < nclasses; i++)
                    if (classes[i]->outer == c && classes[i]->name == n->s) {
                        type_ref(n, classes[i]);
                        return;
                    }
                if (!c->lib)
                    syntax_error(n->line, n->col ? n->col : 1,
                        "cannot find symbol\n  symbol:   variable %s\n  location: class %s", n->s->s, c->name->s);
            }
            val v = java_static_field(a->ty->name, n->s);
            if (v.t != T_TAGS) {
                n->op = E_CONST, n->v = v, n->a = NULL;
                return;
            }
            struct cls *in = java_find_class(link_cls, n->s);  // Map.Entry
            if (in) type_ref(n, in);
            else if (java_known(n->s)) n->op = E_TYPEREF, n->ty = named(n->s), n->a = NULL;
            else
                syntax_error(n->line, n->col ? n->col : 1,
                    "cannot find symbol\n  symbol:   variable %s\n  location: class %s", n->s->s, a->ty->name->s);
            return;
        }
        if (a->op == E_THIS && link_cls) {
            struct cls *c = n->q && link_cls->super ? link_cls->super : link_cls;  // super.name
            int i = field_index(c, n->s);
            struct field *f = i < 0 ? find_static(c, n->s) : NULL;
            if (i >= 0) n->op = E_TFIELD, n->slot = i;
            else if (f) static_field(n, f);
            else if (strncmp(n->s->s, "this$", 5)) no_symbol(n, "variable", n->s->s);
            return;
        }
        struct cls *c = class_of(a);
        int i = c ? field_index(c, n->s) : -1;
        if (i >= 0) n->lin = 1, n->slot = i;  // the declared class decides, not the one of the object
        return;
    }
    case E_CALL: link_call(pn); return;
    case E_METHOD: {
        link_node(&n->a);
        link_list(&n->b);
        struct node *a = n->a;
        if (a->op == E_TYPEREF) {
            struct cls *c = a->ty->c;
            struct func *f = c ? has_method(c, n->s) : NULL;
            if (f) {
                bool one = false;
                n->op = E_CALL, n->a = NULL, n->p = only_static(c, n->s, n, &one), n->q = one;
                if (!((struct func *)n->p)->stat)
                    syntax_error(
                        n->line, n->col, "non-static method %s() cannot be referenced from a static context", n->s->s);
                *pn = with_init(((struct func *)n->p)->c, n);
                return;
            }
            n->op = E_SCALL, n->ty = a->ty, n->a = NULL;
            return;
        }
        if (a->op == E_NAME) no_symbol(a, "variable", a->s->s);
        if (a->op == E_THIS && link_cls) {
            struct func *f = has_method(link_cls, n->s);
            if (f && !f->stat) {
                bool one;
                only_static(link_cls, n->s, n, &one);
            }
        }
        return;
    }
    case E_SUPER:
        link_node(&n->a);
        link_list(&n->b);
        if (!n->q) {
            struct cls *c = n->p2;
            if (n->a && n->a->op == E_TYPEREF && n->a->ty->c) n->p = n->a->ty->c;
            else n->p = c->super;
            if (!n->a)
                for (struct cls *k = c; k && !(n->p && has_method(n->p, n->s)); k = NULL)  // from an interface
                    for (int i = 0; i < k->nifs; i++)
                        if (k->ifs[i] && has_method(k->ifs[i], n->s)) n->p = k->ifs[i];
            n->a = NULL;
        }
        n->p2 = link_cls;
        return;
    case E_NEW: {
        struct cls *c = n->p ? n->p : n->ty->c;
        link_node(&n->a);
        link_list(&n->b);
        link_list(&n->c);
        n->p = c;
        if (c && !n->q) {
            if (c->abstr && !c->unnamed)
                syntax_error(n->line, n->col ? n->col : 1, "%s is abstract; cannot be instantiated", c->name->s);
            if (!c->stat && !n->a) {
                n->a = this_of(link_cls, c->outer, n->line, link_fn && link_fn->stat);
                if (!n->a) {
                    if (c->outer == java_main && !link_fn->stat) n->a = mknode(E_THIS, n->line);
                    else if (!c->local)
                        syntax_error(n->line, n->col ? n->col : 1,
                            "non-static variable this cannot be referenced from a static context");
                }
                link_node(&n->a);
            }
        } else if (!c && !java_known(n->ty->name))
            syntax_error(n->line, n->col ? n->col + 4 : 1,
                "cannot find symbol\n  symbol:   class %s\n  location: class %s", n->ty->name->s, link_cls->name->s);
        return;
    }
    case E_OUTER: {
        link_node(&n->a);
        struct node *o = n->a->op == E_TYPEREF && n->a->ty->c
            ? this_of(link_cls, n->a->ty->c, n->line, link_fn && link_fn->stat)
            : NULL;
        if (!o) syntax_error(n->line, 1, "not an enclosing class");
        o->next = n->next;
        link_node(&o);
        *pn = o;
        return;
    }
    case E_MREF:
        link_node(&n->a);
        n->p2 = link_cls;
        return;
    case E_SET:
        link_node(&n->a), link_node(&n->b);
        if (n->a->op == E_SFIELD && ((struct field *)n->a->p)->isconst && !n->w &&
            !(link_fn && link_fn->name->s[0] == '<'))
            syntax_error(n->line, n->col ? n->col : 1, "cannot assign a value to %sfinal variable %s",
                ((struct field *)n->a->p)->stat ? "static " : "", n->a->s->s);
        if (n->a->op == E_TFIELD && n->a->s && !n->w && link_cls && link_cls->f[n->a->slot].isconst &&
            !(link_fn && link_fn->name->s[0] == '<'))
            syntax_error(n->line, n->col ? n->col : 1, "cannot assign a value to final variable %s", n->a->s->s);
        if (n->ty) check_init(n->ty, n->b, n->line, 1);
        if (n->a->op == E_LOCAL && n->a->ty) check_init(n->a->ty, n->b, n->line, n->col);
        return;
    case E_DECL:
        link_node(&n->a);
        check_init(n->ty, n->a, n->line, n->col);
        return;
    case E_SWITCH:
        link_node(&n->a);
        for (struct node *c = n->b; c; c = c->next) {
            for (struct node **l = &c->a; *l; l = &(*l)->next) {
                struct node *x = *l;
                if (x->op == E_NAME) {  // a constant, or the name of an enumeration value
                    struct cls *from = x->p ? x->p : link_cls;
                    struct field *f = NULL;
                    for (struct cls *k = from; k && !f; k = k->outer) f = find_static(k, x->s);
                    if (f && f->isconst == 1) link_name(x);
                    else x->q = 1;
                } else link_node(l);
            }
            link_node((struct node **)&c->p);
            link_node(&c->b);
        }
        return;
    case E_CATCH:
        link_node(&n->a);
        for (struct node *c = n->b; c; c = c->next) link_node(&c->a);
        link_node(&n->c);
        return;
    case E_BLOCK:
    case E_SEQ:
    case E_ARRAY:
    case E_NEWARR:
        link_list(&n->a);
        link_node(&n->b);
        return;
    case E_CONST:
    case E_LOCAL:
    case E_CAP: return;
    case E_PSTRUCT: link_list(&n->a); return;
    case E_ISA:
        link_node(&n->a);
        link_node(&n->b);
        return;
    default: link_node(&n->a), link_node(&n->b), link_node(&n->c), link_node(&n->d);
    }
}

static void link_all(void) {
    for (int i = 0; i < ntodo; i++) {
        struct type *t = todo[i];
        if (!t->c) t->c = java_find_class(t->from, t->name);
        if (!t->c && !java_known(t->name)) {
            int line = (int)t->num;
            struct tok *k = NULL;
            for (int j = 0; j < ntok && !k; j++)
                if (T[j].line == line && T[j].t == TK_NAME && T[j].s == t->name) k = &T[j];
            syntax_error(line, k ? k->col : 1, "cannot find symbol\n  symbol:   class %s\n  location: class %s",
                t->name->s, t->from ? t->from->full->s : "?");
        }
    }
    static int anon[2000];
    for (int i = 0; i < nclasses; i++) {
        struct cls *c = classes[i];
        if (c->superty) {
            struct type *t = c->superty;
            if (t->c && (t->c->kind == C_IFACE) && c->kind != C_IFACE) {  // new Runnable() { … }
                c->nifs = 1, c->ifs = mem(2 * sizeof *c->ifs), c->ift = mem(2 * sizeof *c->ift), c->ift[0] = t;
            } else if (t->c) c->super = t->c;
            else if (t->name && t->name->id != N_Object) {
                c->lang = t->name;  // a class of the library that is not written in Java
                if (t->name->id != N_Number) add_field(c, S_super, NULL, false, c->line);
            }
        }
        for (int j = 0; j < c->nifs; j++) c->ifs[j] = c->ift[j]->c;
        if (c->unnamed && !(c->super && c->super->kind == C_ENUM)) {
            struct cls *o = c->outer;
            while (o && o->local && o->outer) o = o->outer;
            c->full = internf("%s$%d", o ? o->full->s : "", o && o->id < 2000 ? ++anon[o->id] : 1);
        }
    }
    for (int i = 0; i < nclasses; i++) {
        for (struct cls *s = classes[i]->super, *k = s; s; s = s->super, k = k && k->super ? k->super->super : NULL)
            if (k == s && s != classes[i]->super)
                syntax_error(classes[i]->line, 1, "cyclic inheritance involving %s", classes[i]->name->s);
        if (classes[i]->super && !classes[i]->lang) classes[i]->lang = classes[i]->super->lang;
    }
    for (int i = 0; i < nclasses; i++) finish_class(classes[i]);
    for (int i = 0; i < nclasses; i++) {
        struct cls *c = classes[i];
        link_cls = c;
        for (struct func *f = c->m; f; f = f->next) link_func(f, c);
        for (int k = 0; k < 2; k++) {
            struct node *in = k ? c->iinit : c->sinit;
            if (!in) continue;
            link_fn = in->p;
            link_list(&in->a);
            link_fn = NULL;
        }
        if (c->lib || c->abstr || c->kind == C_IFACE) continue;
        for (struct cls *b = c; b; b = b->super)  // everything abstract must be there
            for (int j = -1; j < b->nifs; j++) {
                struct cls *w = j < 0 ? b->super : b->ifs[j];
                for (struct func *f = w ? w->m : NULL; f; f = f->next) {
                    if (!f->abstr) continue;
                    struct func *g = find_method(c, f->name);
                    if ((!g || g->abstr) && !c->lang && c->kind != C_ENUM && f->name->id != N_equals &&
                        f->name->id != N_toString && f->name->id != N_hashCode &&
                        !(c->kind == C_RECORD && field_index(c, f->name) >= 0)) {
                        struct str *a = str_room(40);
                        for (int q = 0; q < f->np; q++)
                            str_fmt(a, "%s%s", q ? "," : "", f->ps[q].ty ? type_str(f->ps[q].ty) : "Object");
                        syntax_error(c->line, 1,
                            "%s is not abstract and does not override abstract method %s(%s) in %s",
                            c->unnamed ? "<anonymous class>" : c->name->s, f->name->s, a->s, w->name->s);
                    }
                }
            }
    }
    check_type(NULL);
}

// ---- running: objects and classes ---------------------------------------------------------------
void java_class_init(struct cls *c) {
    if (c->state) return;
    c->state = 1;
    if (c->super) java_class_init(c->super);
    for (int i = 0; i < c->ns; i++)
        if (c->s[i].sv.t == T_NIL) c->s[i].sv = defval(c->s[i].ty, NULL);
    if (c->kind == C_ENUM) c->consts = mem((c->nconsts + 1) * sizeof(val));
    if (c->sinit) call_body(c->sinit, c->sinit->p, NILV, NULL);
    c->state = 2;
}

static void construct(struct cls *c, val self, val *a, int n, struct node *site) {
    struct func *list = c->m;
    while (list && list->name != S_init) list = list->next;
    if (list) {
        if (site && (site->op == E_NEW || site->op == E_SUPER)) pick_args = site->b;
        struct func *fn = pick(list, a, n, NULL, NULL);
        if (!fn) {
            struct str *s = str_room(40);
            for (int i = 0; i < n; i++) str_fmt(s, "%s%s", i ? "," : "", type_str(type_of(a[i])));
            struct str *r = str_room(40);
            for (int i = 0; i < list->np; i++) str_fmt(r, "%s%s", i ? "," : "", type_str(list->ps[i].ty));
            syntax_error(site ? site->line : cur_line(), site && site->col ? site->col : 1,
                "constructor %s in class %s cannot be applied to given types;\n  required: %s\n  found:    %s",
                c->name->s, c->name->s, r->len ? r->s : "no arguments", s->len ? s->s : "no arguments");
        }
        call_func(fn, self, a, n, NULL, site);
        return;
    }
    if (c->kind == C_RECORD) {
        if (n != c->nconsts)
            syntax_error(site ? site->line : cur_line(), site && site->col ? site->col : 1,
                "constructor %s in record %s cannot be applied to given types;\n  required: %d arguments\n  found:    %d",
                c->name->s, c->name->s, c->nconsts, n);
        for (int i = 0; i < n; i++) self.in->f[i] = conv(a[i], c->f[i].ty, NULL);
        if (c->iinit) call_body(c->iinit, c->iinit->p, self, NULL);
        return;
    }
    if (n && !c->lib && !c->unnamed) {
        struct str *s = str_room(40);
        for (int i = 0; i < n; i++) str_fmt(s, "%s%s", i ? "," : "", type_str(type_of(a[i])));
        syntax_error(site ? site->line : cur_line(), site && site->col ? site->col : 1,
            "constructor %s in class %s cannot be applied to given types;\n  required: no arguments\n  found:    %s\n  reason: actual and formal argument lists differ in length",
            c->name->s, c->name->s, s->s);
    }
    if (c->super) construct(c->super, self, a, n, site);
    else if (c->lang && field_index(c, S_super) >= 0)
        self.in->f[field_index(c, S_super)] = java_make(c->lang, NULL, a, n, site);
    if (c->iinit) call_body(c->iinit, c->iinit->p, self, NULL);
}

val java_new(struct cls *c, val *a, int n, struct node *site) {
    if (UNLIKELY(c->state != 2)) java_class_init(c);
    val o = vobj(T_OBJ, new_inst(c, NULL));
    SP++[0] = o;
    construct(c, o, a, n, site);
    SP--;
    return o;
}

static NOINLINE val do_new(struct node *n, struct frame *f) {
    struct cls *c = n->p;
    val *a = SP, outer = n->a ? ev(n->a, f) : NILV;
    if (!c) {
        SP += n->slot;
        int i = 0;
        for (struct node *x = n->b; x; x = x->next) a[i++] = ev(x, f);
        f->line = n->line;
        val r = java_make(n->ty->name, n->ty, a, n->slot, n);
        SP = a;
        return r;
    }
    if (c->state != 2) java_class_init(c);
    if (n->a && outer.t == T_NIL) throw_new("NullPointerException", NULL);
    struct inst *in = new_inst(c, NULL);
    val o = vobj(T_OBJ, in);
    SP++[0] = o;
    if (n->a) in->f[field_index(c, internf("this$%d", c->id))] = outer;
    int i = 0;
    for (struct node *x = n->c; x && i < c->ncaps; x = x->next, i++)
        in->f[field_index(c, internf("val$%s", c->caps[i].s->s))] = ev(x, f);
    if (n->q) {  // a constant of an enumeration
        struct cls *e = n->ty->c;
        in->f[0] = java_literal(str_new(n->s->s, n->s->len)), in->f[1] = vint(n->col);
        e->consts[n->col] = o;
    }
    val *b = SP;
    SP += n->slot;
    i = 0;
    for (struct node *x = n->b; x; x = x->next) b[i++] = ev(x, f);
    f->line = n->line;
    construct(c, o, b, n->slot, n);
    SP = a;
    return o;
}

static val new_array(struct type *t, i64 *dim, int nd) {
    struct type *e = t->arg[0];
    if (dim[0] < 0) throw_new("NegativeArraySizeException", "%lld", (long long)dim[0]);
    struct arr *a = arr_new(A_ARRAY, e && e->k == TY_PRIM && !e->boxed ? e->tag : 0, (u32)dim[0]);
    a->ty = t;
    // store() looks at what comes in
    if (e && !a->h.ek &&
        ((e->k == TY_PRIM && e->boxed) ||
            (e->k == TY_NAME && (e->c ? e->c->kind != C_IFACE && !e->c->lib : e->name->id == N_String))))
        a->mod = 1;
    if (nd > 1) {
        SP++[0] = vA(a);
        for (u32 i = 0; i < a->n; i++) aset(a, i, new_array(e, dim + 1, nd - 1));
        SP--;
    }
    return vA(a);
}

val java_array(struct type *elem, int n) {
    i64 d = n;
    return new_array(array_of(elem), &d, 1);
}

void java_array_check(struct arr *a, val v) {
    if (v.t != T_NIL && !java_isa(v, a->ty->arg[0])) throw_new("ArrayStoreException", "%s", java_class_name(v));
}

// ---- patterns and switch ------------------------------------------------------------------------
static bool matches(struct node *p, val v, struct frame *f) {
    if (p->ty && !java_isa(v, p->ty)) {
        if (!(p->ty->k == TY_PRIM && v.t == p->ty->tag)) return false;
    }
    if (p->op == E_PSTRUCT) {
        if (v.t != T_OBJ) return false;
        int i = 0;
        for (struct node *x = p->a; x; x = x->next, i++) {
            val c = v.in->f[i];
            if (x->ty && x->op == E_PTYPE && c.t == T_NIL) {  // null fits when the type of the component fits
                if (x->slot >= 0) f->fp[x->slot] = c;
                continue;
            }
            if (!matches(x, c, f)) return false;
        }
    }
    if (p->slot >= 0) f->fp[p->slot] = v;
    return true;
}

struct swtab {
    i64 lo;
    int n;
    struct node *dflt, *t[];
};

static bool label_hits(struct node *x, val v, struct frame *f) {
    if (x->op == E_PTYPE || x->op == E_PSTRUCT) return v.t != T_NIL && matches(x, v, f);
    if (x->op == E_NAME && x->q)
        return v.t == T_OBJ && v.in->c->nf > 1 && v.in->f[0].t == T_STR && v.in->f[0].s->len == (u32)x->s->len &&
            !memcmp(v.in->f[0].s->s, x->s->s, x->s->len);
    val c = ev(x, f);
    if (c.t == T_NIL || v.t == T_NIL) return c.t == v.t;
    if (IS_NUM(c) && IS_NUM(v)) return c.i == v.i;
    return eq_val(c, v);
}

static NOINLINE val do_switch(struct node *n, struct frame *f) {
    val v = ev(n->a, f);
    struct node *c = NULL, *dflt = NULL;
    struct swtab *tab = n->p;
    if (!tab && !n->w) {  // whole numbers near each other: a table
        i64 lo = INT64_MAX, hi = INT64_MIN;
        bool ok = true;
        for (c = n->b; c && ok; c = c->next) {
            ok = !c->p;
            for (struct node *x = c->a; x && ok; x = x->next) {
                val k = x->op == E_SFIELD && ((struct field *)x->p)->isconst ? ev(x, f)
                    : x->op == E_CONST                                       ? x->v
                                                                             : NILV;
                if (!IS_INT(k)) ok = false;
                else x->op = E_CONST, x->v = k, lo = MIN(lo, k.i), hi = MAX(hi, k.i);
            }
        }
        if (ok && hi >= lo && hi - lo < 2000) {
            tab = mem(sizeof *tab + (hi - lo + 1) * sizeof tab->t[0]);
            tab->lo = lo, tab->n = (int)(hi - lo + 1);
            for (c = n->b; c; c = c->next) {
                if (c->q & 1) tab->dflt = c;
                for (struct node *x = c->a; x; x = x->next) tab->t[x->v.i - lo] = c;
            }
            n->p = tab;
        } else n->w = 1;
    }
    if (tab && IS_INT(v))
        c = v.i >= tab->lo && v.i < tab->lo + tab->n && tab->t[v.i - tab->lo] ? tab->t[v.i - tab->lo] : tab->dflt;
    else {
        bool null = false;
        for (c = n->b; c; c = c->next) {
            if (c->q & 1) dflt = c;
            for (struct node *x = c->a; x; x = x->next) {
                if (x->op == E_CONST && x->v.t == T_NIL) null = true;
                if (label_hits(x, v, f) && (!c->p || truthy(ev(c->p, f)))) goto hit;
            }
        }
        if (v.t == T_NIL && !null) {
            bool pat = false;
            for (c = n->b; c; c = c->next)
                for (struct node *x = c->a; x; x = x->next) pat |= x->op == E_PTYPE || x->op == E_PSTRUCT;
            if (pat) throw_new("NullPointerException", NULL);
            struct type *t = java_static_type(n->a);
            if (t && t->k == TY_NAME && (t->c || java_find_class(f->fn->c, t->name)))
                java_null(n->a, "Cannot invoke \"%s.ordinal()\"",
                    (t->c ? t->c : java_find_class(f->fn->c, t->name))->full->s);
            if (t && t->k == TY_PRIM)
                java_null(n->a, "Cannot invoke \"%s.%sValue()\"", java_box_full(t->tag), type_str(prim(t->tag)));
            java_null(n->a, "Cannot invoke \"String.hashCode()\"");
        }
        c = dflt;
    }

hit:
    if (!c) {
        if (n->q) throw_new("MatchException", NULL);
        return NILV;
    }
    if (c->q & 4) {
        val r = ev(c->b, f);
        return n->q ? r : NILV;
    }
    for (; c; c = c->next) {
        ev(c->b, f);
        if (f->ctl == CTL_YIELD) return f->ctl = 0, f->ret;
        if (f->ctl == CTL_BREAK && !f->label) return f->ctl = 0, NILV;
        if (f->ctl || (c->q & 2)) return NILV;
    }
    return NILV;
}

// ---- method references --------------------------------------------------------------------------
static val mref_call(struct fun *me, val *a, int n)  // cap: type or nothing, name of the method

{
    struct type *t = me->cap[0].ty;
    struct sym *m = (struct sym *)me->cap[1].p;
    if (!t) {
        if (me->m) {  // super::method
            struct func *fn = pick_method((struct cls *)me->cap[2].p, m, a, n, NULL, NULL);
            if (fn) return call_func(fn, me->self, a, n, NULL, NULL);
        }
        return call_method(me->self, m, a, n, NULL);
    }
    if (m->id == N_new) {
        if (t->k == TY_ARR) return java_array(t->arg[0], (int)to_i(a[0]));
        if (t->c) return java_new(t->c, a, n, NULL);
        return java_make(t->name, t, a, n, NULL);
    }
    if (t->c) {
        struct func *fn = pick_method(t->c, m, a, n, NULL, NULL);
        if (fn && fn->stat) return call_func(fn, NILV, a, n, NULL, NULL);
        if (!n) throw_new("IllegalArgumentException", "method reference without an object");
        return call_method(a[0], m, a + 1, n - 1, NULL);
    }
    val r = java_static(t->name, m, a, n, NULL);
    if (r.t != T_TAGS) return r;
    if (n && a[0].t == T_NIL) throw_new("NullPointerException", NULL);
    return call_method(a[0], m, a + 1, n - 1, NULL);
}

static val do_mref(struct node *n, struct frame *f) {
    val self = NILV;
    struct type *t = NULL;
    if (n->a->op == E_TYPEREF) t = n->a->ty;
    else {
        self = ev(n->a, f);
        if (self.t == T_NIL) throw_new("NullPointerException", NULL);
    }
    struct fun *c = gc_new(K_FUN, sizeof *c + 3 * sizeof(val));
    c->nat = mref_call, c->self = self, c->ncap = 3, c->m = n->q;
    c->cap[0] = (val){ .t = T_TYPE, .ty = t };
    c->cap[1] = (val){ .t = T_TYPE, .p = (val *)n->s };
    c->cap[2] = (val){ .t = T_TYPE, .p = (val *)(n->q && n->p2 ? ((struct cls *)n->p2)->super : NULL) };
    return vobj(T_FUN, c);
}

// ---- types of values, conversions ---------------------------------------------------------------
static val java_conv(val v, struct type *t, struct tenv *te) {
    (void)te;
    if (t->k == TY_PRIM) {
        if (t->boxed) {
            if (v.t == T_NIL) return v;
            if (v.t == t->tag) {
                v.k = 1;
                return v;
            }
            if (IS_NUM(v) && !v.k && t->tag != T_BOOL) {
                v = cast_num(v, t->tag), v.k = 1;
                return v;
            }
        } else {
            if (v.t == T_NIL) throw_new("NullPointerException", "Cannot unbox a null value to %s", type_str(t));
            if (IS_NUM(v) && t->tag != T_BOOL) {
                if (v.t < t->tag || v.t == T_I32) return cast_num(v, t->tag);  // constants may be narrowed: byte b = 5
                syntax_error(cur_line(), 1, "incompatible types: possible lossy conversion from %s to %s",
                    type_str(type_of(v)), type_str(t));
            }
        }
        syntax_error(cur_line(), 1, "incompatible types: %s cannot be converted to %s", type_str(type_of(v)),
            t->boxed ? java_box_name(t->tag) : type_str(t));
    }
    if (v.t <= T_FLT && v.t != T_NIL) {
        if (t->k == TY_NAME && t->name->id == N_String)
            syntax_error(cur_line(), 1, "incompatible types: %s cannot be converted to String", type_str(type_of(v)));
        v.k = 1;
        return v;
    }
    if (v.t == T_FUN && t->k == TY_NAME && t->c && t->c->kind == C_IFACE && !v.f->iface) v.f->iface = t->c;
    return v;
}

static val java_dflt(struct type *t, struct tenv *te) { return (void)t, (void)te, NILV; }

static int depth(struct cls *c, struct cls *to) {
    int d = 0;
    for (struct cls *k = c; k; k = k->super, d++) {
        if (k == to) return d;
        for (int i = 0; i < k->nifs; i++)
            if (k->ifs[i] && is_sub(k->ifs[i], to)) return d + 1 + (k->ifs[i] == to ? 0 : 1);
    }
    return 50;
}

static int lib_up(int from, int to)  // steps from a type of the library up to another one, −1: none

{
    static const struct {
        int id, up[2];
    } l[] = {
        { N_ArrayList, { N_List } },
        { N_LinkedList, { N_List, N_Deque } },
        { N_Vector, { N_List } },
        { N_Stack, { N_Vector } },
        { N_CopyOnWriteArrayList, { N_List } },
        { N_List, { N_Collection } },
        { N_Set, { N_Collection } },
        { N_Queue, { N_Collection } },
        { N_Collection, { N_Iterable } },
        { N_Deque, { N_Queue } },
        { N_ArrayDeque, { N_Deque } },
        { N_PriorityQueue, { N_Queue } },
        { N_HashSet, { N_Set } },
        { N_LinkedHashSet, { N_HashSet } },
        { N_SortedSet, { N_Set } },
        { N_NavigableSet, { N_SortedSet } },
        { N_TreeSet, { N_NavigableSet } },
        { N_HashMap, { N_Map } },
        { N_LinkedHashMap, { N_HashMap } },
        { N_SortedMap, { N_Map } },
        { N_NavigableMap, { N_SortedMap } },
        { N_TreeMap, { N_NavigableMap } },
        { N_ConcurrentHashMap, { N_Map } },
        { N_BigInteger, { N_Number, N_Comparable } },
        { N_String, { N_CharSequence, N_Comparable } },
        { N_StringBuilder, { N_CharSequence } },
        { N_StringBuffer, { N_CharSequence } },
    };
    if (from == to) return 0;
    for (u32 i = 0; i < LEN(l); i++)
        if (l[i].id == from)
            for (int j = 0; j < 2; j++) {
                int d = l[i].up[j] ? lib_up(l[i].up[j], to) : -1;
                if (d >= 0) return d + 1;
            }
    return -1;
}

static int java_fit(val v, struct type *t, struct tenv *te);

int java_fit_as(struct type *s, val v, struct type *t) {
    if (!t || s->k == TY_ARR || (s->k == TY_PRIM && !s->boxed)) return java_fit(v, t, NULL);
    if (t->k == TY_NAME && !t->c && t->name->id == N_Object) return 55;
    if (s->k == TY_PRIM) return v.t == T_NIL ? t->k == TY_PRIM && t->tag != s->tag ? -1 : 1 : java_fit(v, t, NULL);
    if (s->k != TY_NAME || t->k != TY_NAME) return -1;
    struct cls *c = s->c;
    if (c && t->c) return is_sub(c, t->c) ? depth(c, t->c) : -1;
    if (c) return java_fit(v, t, NULL);
    int d = lib_up(s->name->id, t->name->id);
    if (d >= 0 || s->name->id == N_Object || !java_known(s->name) || lib_up(t->name->id, s->name->id) > 0) return d;
    return java_fit(v, t, NULL);
}

struct type *java_arg_type(struct node *x)  // the declared type of an argument, as far as it is certain

{
    if (x->op == E_CALL && !x->q) return NULL;
    struct type *t = java_static_type(x);
    if (t && (x->op == E_CALL || x->op == E_METHOD) && t->k == TY_NAME && t->name->id == N_Object) return NULL;
    if (!t || t->k != TY_NAME || t->c || java_known(t->name)) return t;
    // a type variable
    return x->op == E_LOCAL || x->op == E_CAP || x->op == E_CAST || x->op == E_INDEX || x->op == E_TFIELD ||
            x->op == E_SFIELD
        ? t
        : NULL;
}

static int java_fit(val v, struct type *t, struct tenv *te) {
    (void)te;
    if (!t) return 5;
    if (t->k == TY_PRIM) {
        // 1000: needs boxing, only when nothing fits without
        if (t->boxed) return v.t == t->tag ? v.k ? 0 : 1000 : v.t == T_NIL ? 1 : -1;
        if (v.t == t->tag) return v.k ? 1000 : 0;
        if (!IS_NUM(v) || t->tag == T_BOOL || t->tag == T_CHAR || (v.t == T_CHAR && t->tag < T_I32) || v.t > t->tag)
            return -1;
        return (v.k ? 1000 : 0) + (t->tag - v.t);
    }
    if (t->k == TY_NAME && !t->c && t->name->id == N_Object) return v.t <= T_FLT && v.t != T_NIL && !v.k ? 1060 : 55;
    if (v.t == T_NIL) return 1;
    if (t->k == TY_ARR) {
        if (v.t != T_ARR || v.a->h.flag != A_ARRAY) return -1;
        struct type *e = t->arg[0];
        int ek = e && e->k == TY_PRIM && !e->boxed ? e->tag : 0;
        if (ek != v.a->h.ek) return -1;
        if (v.a->ty && v.a->ty->arg[0] && e && e->k != v.a->ty->arg[0]->k)
            return e->k == TY_NAME && e->name->id == N_Object ? 5 : -1;
        return 0;
    }
    if (v.t == T_OBJ && t->c) return is_sub(v.in->c, t->c) ? depth(v.in->c, t->c) : -1;
    if (v.t <= T_FLT && !v.k) return java_isa((val){ .t = v.t, .k = 1, .i = v.i }, t) ? 1030 : -1;
    if (v.t == T_FUN && t->c && t->c->kind == C_IFACE) {
        if (v.f->iface) return is_sub(v.f->iface, t->c) ? 0 : 3;
        int np = v.f->fn ? v.f->fn->np : -1;  // a lambda: the number of parameters must agree
        for (struct func *m = t->c->m; m; m = m->next)
            if (m->abstr) return np >= 0 && m->np != np ? -1 : v.f->fn && v.f->fn->expr ? m->ret ? 1 : 2 : 1;
        return 2;
    }
    return java_isa(v, t) ? t->name->id == N_String ? 0 : 3 : -1;
}

// ---- the nodes of Java --------------------------------------------------------------------------
static val java_ev(struct node *n, struct frame *f) {
    switch (n->op) {
    case E_THIS: return f->self;
    case E_NEW: return do_new(n, f);
    case E_NEWARR: {
        i64 dim[16];
        int nd = 0;
        for (struct node *x = n->a; x && nd < 16; x = x->next) dim[nd++] = to_i(ev(x, f));
        f->line = n->line;
        return new_array(n->ty, dim, nd);
    }
    case E_ARRAY: {
        val a = java_array(n->ty && n->ty->k == TY_ARR ? n->ty->arg[0] : NULL, n->slot);
        u32 i = 0;
        SP++[0] = a;
        struct type *e = n->ty && n->ty->k == TY_ARR ? n->ty->arg[0] : NULL;
        for (struct node *x = n->a; x; x = x->next) aset(a.a, i++, conv(ev(x, f), e, NULL));
        SP--;
        return a;
    }
    case E_CAST: {
        val v = ev(n->a, f);
        struct type *t = n->ty;
        f->line = n->line;
        if (t->k == TY_PRIM && !t->boxed) {
            if (v.t == T_NIL) java_null_number(n->a, t->tag);
            if (IS_NUM(v) && t->tag != T_BOOL) return cast_num(v, t->tag);
            if (v.t == t->tag) return vbool(v.i);
        }
        if (v.t == T_NIL) return v;
        if (v.t <= T_FLT) v.k = 1;
        if (v.t == T_FUN && t->c && t->c->kind == C_IFACE && !v.f->iface) v.f->iface = t->c;
        if (!java_isa(v, t)) java_bad_cast(v, t);
        return v;
    }
    case E_ISA: {
        val v = ev(n->a, f);
        if (v.t == T_NIL) return vbool(false);
        if (v.t <= T_FLT) v.k = 1;
        return vbool(matches(n->b, v, f));
    }
    case E_SWITCH: return do_switch(n, f);
    case E_SYNC: return run_sync(n, f);
    case E_MREF: return do_mref(n, f);
    case E_THROW: {
        val v = ev(n->a, f);
        f->line = n->line;
        if (v.t == T_NIL) java_null(n->a, "Cannot throw exception");
        throw_val(v);
    }
    case E_SCALL: {
        if (n->q) {  // String.class
            struct type *t = n->a->ty;
            return (val){ .t = T_TYPE, .ty = t };
        }
        val *a = SP;
        SP += n->slot;
        int i = 0;
        for (struct node *x = n->b; x; x = x->next) a[i++] = ev(x, f);
        f->line = n->line;
        val r;
        if (n->ty->c && n->ty->c->kind == C_ENUM) r = java_enum_static(n->ty->c, n->s, a, n->slot);
        else r = java_static(n->ty->name, n->s, a, n->slot, n);
        SP = a;
        if (r.t == T_TAGS) {
            struct str *s = str_room(40);
            for (i = 0; i < n->slot; i++) str_fmt(s, "%s%s", i ? "," : "", type_str(type_of(a[i])));
            syntax_error(n->line, n->col ? n->col : 1,
                "cannot find symbol\n  symbol:   method %s(%s)\n  location: class %s", n->s->s, s->s, n->ty->name->s);
        }
        return r;
    }
    case E_SUPER: {
        val *a = SP;
        SP += n->slot;
        int i = 0;
        for (struct node *x = n->b; x; x = x->next) a[i++] = ev(x, f);
        f->line = n->line;
        struct cls *c = n->p2;
        val r = NILV;
        if (n->q == 2) construct(f->fn->c, f->self, a, n->slot, n);
        else if (n->q == 1) {
            c = f->fn->c;
            if (c->super) construct(c->super, f->self, a, n->slot, n);
            else if (c->lang && field_index(c, S_super) >= 0)
                f->self.in->f[field_index(c, S_super)] = java_make(c->lang, NULL, a, n->slot, n);
        } else {
            struct func *fn = n->p ? pick_method(n->p, n->s, a, n->slot, NULL, NULL) : NULL;
            if (fn && !fn->abstr) r = call_func(fn, f->self, a, n->slot, NULL, n);
            else r = java_object_method(f->self, n->s, a, n->slot, n, true);
        }
        SP = a;
        return r;
    }
    case E_BODY: {  // the fields of an object get their first values
        struct cls *c = n->p;
        if (c->iinit) call_body(c->iinit, c->iinit->p, f->self, NULL);
        return NILV;
    }
    case E_INIT: java_class_init(n->p); return NILV;
    case E_SFIELD: {
        struct cls *c = ((struct field *)n->p)->c;
        if (!c->state) java_class_init(c);
        if (c->state == 2) n->q = 0;
        return NILV;
    }
    case E_LABEL:
        ev(n->a, f);
        if (f->ctl == CTL_BREAK && f->label == n->s) f->ctl = 0, f->label = NULL;
        return NILV;
    case E_NAME: no_symbol(n, "variable", n->s->s);
    case E_TYPEREF: return (val){ .t = T_TYPE, .ty = n->ty };
    }
    die("%s:%d: this is not supported by Micro Java (node %d)", file_name, n->line, n->op);
}

static NOINLINE val run_sync(struct node *n, struct frame *f) {
    val o = ev(n->a, f);
    f->line = n->line;
    if (o.t == T_NIL) java_null(n->a, "Cannot enter synchronized block");
    const void *lock = java_lock(o);
    SP++[0] = o;
    lock_enter(lock);
    struct handler h;
    h.up = H, h.f = f, h.sp = SP, h.nclean = nclean;
    if (setjmp(h.jb)) {
        F = f, SP = h.sp;
        lock_leave(lock);
        throw_val(h.exc);
    }
    H = &h;
    val r = ev(n->b, f);
    H = h.up;
    lock_leave(lock);
    SP--;
    return r;
}

static val java_place(struct node *n, struct frame *f) { return ev(n, f); }

static int run(void) {
    link_all();
    struct cls *c = java_main;
    struct sym *m = intern("main", 4);
    if (!c)
        for (int i = 0; i < nclasses && !c; i++)  // the first class with a main method
            for (struct func *f = classes[i]->m; f && !classes[i]->lib; f = f->next)
                if (f->name == m && f->body && !classes[i]->outer) c = classes[i];
    if (!c)
        for (int i = 0; i < nclasses && !c; i++)
            if (!classes[i]->lib && classes[i]->kind != C_IFACE && find_method(classes[i], m)) c = classes[i];
    struct func *fn = c ? find_method(c, m) : NULL;
    if (!fn) die("error: no class found in %s that has a main method: void main() { … }", file_name);
    for (struct func *f = fn; f; f = f->next)  // the one with (String[] args) comes first
        if (f->name == m && f->np == 1 && fn->np != 1) fn = f;
    gc_off = false;
    java_class_init(c);
    val self = fn->stat ? NILV : java_new(c, NULL, 0, NULL), a = NILV;
    if (fn->np) {
        a = java_array(type_named(intern("String", 6), 0), prog_argc);
        for (int i = 0; i < prog_argc; i++) aset(a.a, (u32)i, vstr(prog_argv[i]));
    }
    call_func(fn, self, &a, fn->np, NULL, NULL);
    thr_finish();
    return 0;
}

static void overflow(void) {
    extern void stack_ok(void);
    val e = java_exception("StackOverflowError", NULL);
    stack_ok();
    throw_val(e);
}

static bool java_truth(val v) {
    if (v.t == T_NIL) throw_new("NullPointerException", NULL);
    syntax_error(cur_line(), 1, "incompatible types: %s cannot be converted to boolean", type_str(type_of(v)));
}

const struct language java = {
    .name = "microjava",
    .title = "Micro Java",
    .ext = "java",
    .parse = parse,
    .run = run,
    .ev = java_ev,
    .place = java_place,
    .method = java_method,
    .attr = java_attr,
    .conv = java_conv,
    .dflt = java_dflt,
    .fit = java_fit,
    .oper = java_oper,
    .truth = java_truth,
    .text = java_text,
    .cmp = java_cmp,
    .eq = java_eq,
    .hash = java_hash,
    .type_of = java_type_of,
    .uncaught = java_uncaught,
    .overflow = overflow,
    .help = "The language and the most used classes of java.lang, java.util, java.util.function and java.util.stream.",
};
