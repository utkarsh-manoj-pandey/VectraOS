// SPDX-License-Identifier: GPL-3.0-or-later
// Micro C++, part 3: what a program does. Types and templates, copying and moving, building and destroying objects,
// choosing between overloaded functions, operators, and the nodes of the tree that only C++ has.
//
// A value of a class, a string or a container is an object in the heap that belongs to one variable, element or field.
// Whoever evaluates an expression with pv() gets either a reference (T_REF: the object belongs to somebody, copy it to
// keep it, or move it when the flag RV is set) or the object itself: a temporary value, which may be kept as it is.
#include "cpp.h"

val cpp_exc;
int pack_i = -1;
struct node *call_site;
struct func *cpp_main;
struct tenv *bind_te;  // the environment of the closure that is called
bool sampling;         // only types are asked for: functions are not run, nothing is changed
extern bool unwinding;
struct sym *op_sym(int op);
static struct func nobody = { .nslots = 0 };  // the function that expressions outside of functions belong to
static struct frame outside;
static struct cls *ordering[3];
val cpp_call(struct node *n, struct frame *f), cpp_mcall(struct node *n, struct frame *f),
    cpp_set(struct node *n, struct frame *f), cpp_return(struct node *n, struct frame *f);
val cpp_copy(val v), cpp_field(struct node *n, val at), cpp_index(struct node *n, struct frame *f),
    cpp_choose(struct node *n, struct frame *f);
bool cpp_where(struct func *f, val *a, int n, struct tenv *te), cpp_catches(val e, struct type *t, struct tenv *te);
int cpp_args(struct node *n, struct frame *f, val **base);

#define PV(x) \
    ((x)->op == E_CONST ? (x)->v : (x)->op == E_LOCAL && f->fp[(x)->slot].t < T_STR ? f->fp[(x)->slot] : pv(x, f))

static inline val EV(struct node *x, struct frame *f) {
    if (x->op == E_CONST) return x->v;
    if (x->op == E_LOCAL && LIKELY(f->fp[x->slot].t != T_REF)) return f->fp[x->slot];
    return ev(x, f);
}

static inline bool is_null(val v) { return v.t == T_NIL || (v.t == T_PTR && !v.o); }

void bad_type(const char *f, ...) {
    char b[900];
    va_list ap;
    va_start(ap, f);
    vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    syntax_error(cur_line(), 1, "%s", b);
}

static struct frame *frame_now(void) { return F ? F : &outside; }

// ---- types --------------------------------------------------------------------------------------
static struct type *ptr_type(struct type *t) {
    struct type p = { .k = TY_PTR, .narg = 1, .arg = &t };
    return hashed(&p);
}

struct type *decayed(struct type *t) {
    if (!t) return t;
    if (t->k == TY_REF) t = t->arg[0];
    if (t->k == TY_ARR) return ptr_type(hashed(t->arg[0]));
    if (t->k == TY_FN) return ptr_type(hashed(t));
    return hashed(t);
}

val num_val(struct type *t) {
    val v = mk(t->tag ? t->tag : T_I32, t->num);
    if (t->c) v.x = (u16)(t->c->id + 1);
    return v;
}

static struct type *find_type(struct tenv *te, struct sym *s) {
    for (; te; te = te->up)
        for (int i = 0; i < te->n; i++)
            if (te->e[i].name == s && te->e[i].ty) return te->e[i].ty;
    return NULL;
}

static val eval_in(struct node *n, struct tenv *te)  // an expression inside of a type

{
    if (n->op == E_CONST) return n->v;
    struct frame g = *frame_now();
    g.te = te ? te : g.te, g.up = F;
    F = &g;
    val v = follow(ev(n, &g));
    F = g.up;
    return v;
}

static struct type *with_defaults(struct cls *c, struct type **a, int n)  // Foo<int> and Foo<int, 10> can be the same

{
    struct type *b[64];
    int k = 0;
    for (; k < n && k < 60; k++) b[k] = a[k];
    typed_nums(c->name, c, b, k);
    if (n < c->ntp && !(c->ntp && c->tp[MIN(n, c->ntp - 1)].pack))
        for (; k < c->ntp && k < 60; k++) {
            if (c->tp[k].pack) break;
            struct tenv *te = tenv_get(NULL, NULL, c->tp, b, k);
            if (c->tp[k].tag == 1 && c->tp[k].def) b[k] = mk_num(eval_in(c->tp[k].def, te));
            else if (c->tp[k].ty && c->tp[k].tag != 1) b[k] = cpp_resolve(c->tp[k].ty, te);
            else return NULL;
            b[k] = hashed(b[k]);
        }
    struct type t = { .k = TY_NAME, .name = c->name, .c = c, .arg = b, .narg = k };
    for (int i = 0; i < k; i++) t.dep |= b[i]->dep;
    return hashed(&t);
}

static struct type *resolve1(struct type *t, struct tenv *te) {
    struct type *a[64], c, *x, meant;
    int n = 0;
    switch (t->k) {
    case TY_NAME:
        if (t->boxed) {  // T::member
            struct type *o = cpp_resolve(t->arg[0], te);
            if (o->k == TY_REF) o = o->arg[0];
            if (o->dep) {
                if (o == t->arg[0]) return t;
                return mk_member(o, t->name);
            }
            if (o->c) {
                struct tenv *te2 = NULL;
                struct cls *k = o->k == TY_NAME && o->c->kind != C_ENUM ? cls_for(o, &te2) : o->c;
                struct dcl *d = find_member(k, t->name);
                if (d && d->kind == D_TYPE) return cpp_resolve(d->ty, te_part(te2, k, d->in));
                if (d && d->kind == D_CLASS) return cpp_resolve(d->c->self, te2);
                bad_type("no type named '%s' in '%s'", t->name->s, type_str(o));
            }
            if ((x = std_member_type(o, t->name, te)) != NULL) return x;
            bad_type("no type named '%s' in '%s'", t->name->s, type_str(o));
        }
        if (!t->c && (x = find_type(te, t->name)) != NULL) {
            if (x->k == TY_TUPLE && pack_i >= 0 && !t->pack) x = pack_i < x->narg ? x->arg[pack_i] : x;
            if (!t->narg) return t->mut ? mk_const(x) : x;
            // the parameter is a template
            meant = *t, meant.name = x->name, meant.c = x->c, meant.hash = 0, t = &meant;
        } else if (!t->c && !t->narg && t->dep && !is_type_fn(t->name->id)) return t;
        for (int i = 0; i < t->narg && n < 60; i++) {
            struct type *u = t->arg[i];
            if (u->pack) {  // Args...
                int keep = pack_i, cnt = 1;
                struct type *p = u->k == TY_NAME && !u->narg ? find_type(te, u->name) : NULL;
                if (p && p->k == TY_TUPLE) {
                    for (int j = 0; j < p->narg && n < 60; j++) a[n++] = p->arg[j];
                    continue;
                }
                if (u->k == TY_NUM && u->name && (p = find_type(te, u->name)) && p->k == TY_TUPLE) {
                    for (int j = 0; j < p->narg && n < 60; j++) a[n++] = p->arg[j];
                    continue;
                }
                struct type *q[8] = { u };  // a pattern around the pack: vector<Args>...
                for (int k = 1; k > 0;) {
                    struct type *w = q[--k];
                    struct sym *nm = w->name ? w->name : w->size && w->size->op == E_TPARAM ? w->size->s : NULL;
                    if (nm && (p = find_type(te, nm)) && p->k == TY_TUPLE) {
                        cnt = p->narg;
                        break;
                    }
                    for (int j = 0; j < w->narg && k < 8; j++) q[k++] = w->arg[j];
                }
                struct type *v = mktype(u->k);
                *v = *u, v->pack = 0, v->hash = 0;
                for (pack_i = 0; pack_i < cnt && n < 60; pack_i++) a[n++] = hashed(cpp_resolve(v, te));
                pack_i = keep;
                continue;
            }
            u = cpp_resolve(u, te);
            a[n++] = u->k == TY_REF ? u : u->mut && u->k != TY_NUM ? u : hashed(u);
        }
        if (!t->c && is_type_fn(t->name->id)) {
            for (int i = 0; i < n; i++)
                if (a[i]->dep) return hashed(mk_name(t->name, NULL, a, n));
            x = std_type_fn(t->name->id, a, n);
            if (!x) bad_type("no type named 'type' in '%s'", type_str(t));
            return x;
        }
        for (int i = 0; i < n; i++)
            if (a[i]->k != TY_REF) a[i] = hashed(a[i]);
        if (t->c && t->c->ntp && n && t->c->kind != C_ENUM) {
            x = with_defaults(t->c, a, n);
            if (!x) bad_type("wrong number of template arguments for '%s'", t->c->name->s);
        } else {
            typed_nums(t->name, t->c, a, n);
            c = *t, c.arg = a, c.narg = n, c.hash = 0, c.dep = 0, c.mut = 0;
            for (int i = 0; i < n; i++) c.dep |= a[i]->dep;
            x = hashed(&c);
        }
        return t->mut ? mk_const(x) : x;
    case TY_PTR:
        x = cpp_resolve(t->arg[0], te);
        if (x->k == TY_REF) x = x->arg[0];
        x = mk_ptr(x);
        return t->mut ? mk_const(x) : x;
    case TY_REF:
        x = cpp_resolve(t->arg[0], te);
        if (x->k == TY_REF) return mk_ref(x->arg[0], t->rval && x->rval);  // T& && is T&
        return mk_ref(t->arg[0]->mut ? mk_const(x) : x, t->rval);
    case TY_ARR:
        x = mk_arr(cpp_resolve(t->arg[0], te), NULL, t->num);
        if (t->size) {
            val v = eval_in(t->size, te);
            x->num = to_i(v);
            if (x->num < 0) bad_type("size of array is negative");
        }
        return x;
    case TY_NUM:
        if (t->name && (x = find_type(te, t->name)) != NULL)
            return x->k == TY_TUPLE && pack_i >= 0 && pack_i < x->narg ? x->arg[pack_i] : x;
        if (t->size) {
            if (t->size->op == E_TPARAM && !find_type(te, t->size->s)) return t;
            val v = eval_in(t->size, te);
            if (v.t > T_FLT) bad_type("template argument is not a constant");
            return hashed(mk_num(v));
        }
        return t;
    case TY_AUTO: {  // decltype(x)
        if (!t->size) return t;
        struct frame g = *frame_now();
        g.te = te ? te : g.te;
        x = static_type(t->size, &g);
        if (x->k != TY_REF && t->num && x->k != TY_VOID && t->size->op != E_CONST &&
            (t->size->op == E_LOCAL || t->size->op == E_FIELD || t->size->op == E_TFIELD))
            x = mk_ref(x, false);
        return x;
    }
    default:
        c = *t, c.arg = a, c.narg = t->narg, c.hash = 0, c.dep = 0;
        for (int i = 0; i < t->narg && i < 60; i++)
            if (t->arg[i]) {
                struct type *u = t->arg[i], *p = u->pack && u->k == TY_NAME ? find_type(te, u->name) : NULL;
                if (p && p->k == TY_TUPLE) {
                    for (int j = 0; j < p->narg && n < 60; j++) a[n++] = p->arg[j];
                    continue;
                }
                a[n++] = cpp_resolve(u, te);
            } else a[n++] = NULL;
        c.narg = n;
        for (int i = 0; i < n; i++) c.dep |= a[i] && a[i]->dep;
        x = mktype(t->k);
        *x = c, x->arg = mem((n + 1) * sizeof *a);
        memcpy(x->arg, a, n * sizeof *a);
        return x;
    }
}

struct type *cpp_resolve(struct type *t, struct tenv *te) {
    static struct seen {
        struct seen *next;
        struct type *t, *r;
        struct tenv *te;
        int i;
    } **tab;
    if (!t || !t->dep) return t;
    if (!tab) tab = mem(2048 * sizeof *tab);
    // sizes and decltype can change
    bool keep = t->k != TY_AUTO && !(t->k == TY_ARR && t->size && t->size->op != E_TPARAM && t->size->op != E_CONST);
    u32 h = ((u32)((u64)t >> 4) * 7 ^ (u32)((u64)te >> 4) * 5 ^ (u32)pack_i) % 2048;
    for (struct seen *s = keep ? tab[h] : NULL; s; s = s->next)
        if (s->t == t && s->te == te && s->i == pack_i) return s->r;
    struct type *r = resolve1(t, te);
    if (keep && !r->dep && !quiet) {
        struct seen *s = mem(sizeof *s);
        *s = (struct seen){ tab[h], t, r, te, pack_i };
        tab[h] = s;
    }
    return r;
}

int part_off(struct cls *c, struct cls *of)  // where the own fields of a class are in another one; -1: nowhere

{
    if (c == of) return c->own;
    for (int i = 0; i < CC(c)->nparts; i++)
        if (CC(c)->parts[i].c == of) return CC(c)->parts[i].off;
    return -1;
}

static bool derived(struct cls *c, struct cls *b) { return c == b || part_off(c, b) >= 0 || CC(c)->general == b; }

static int distance(struct cls *c, struct cls *b) {
    if (c == b) return 0;
    for (int i = 0; i < CC(c)->nbases; i++)
        if (CC(c)->bases[i].c) {
            int d = distance(CC(c)->bases[i].c, b);
            if (d >= 0) return d + 1;
        }
    return -1;
}

// the type of the base c, as the class in names it
static struct type *base_type(struct cls *in, struct tenv *te, struct cls *c) {
    for (int i = 0; i < CC(in)->nbases; i++) {
        struct cls *b = CC(in)->bases[i].c;
        if (!b) continue;
        struct type *t = cpp_resolve(CC(in)->bases[i].ty, te);
        if (b == c) return t;
        if (part_off(b, c) >= 0) {
            struct tenv *up = NULL;
            if (t->k == TY_NAME && t->c) cls_for(t, &up);
            return base_type(b, up, c);
        }
    }
    return NULL;
}

struct tenv *te_part(struct tenv *te, struct cls *in, struct cls *c) {
    if (in == c || !c->ntp) return in == c ? te : NULL;
    struct type *t = base_type(in, te, c);
    struct tenv *r = NULL;
    if (t && t->k == TY_NAME && t->c && !t->dep) cls_for(t, &r);
    return r;
}

struct tenv *te_find(struct tenv *te, struct cls *c)  // the part of an environment that belongs to a class

{
    for (; te; te = te->up)
        if (te->self && te->self->c && (te->self->c == c || CC(c)->general == te->self->c)) return te;
    return NULL;
}

static struct tenv *unify_te;  // the class around a template function: its parameters are known

// finds out what T is, when p with it has to be a
static bool unify(struct type *p, struct type *a, struct param *tp, int n, struct type **out) {
    if (!p || !a) return true;
    if (p->k == TY_REF) p = p->arg[0];
    if (a->k == TY_REF && p->k != TY_REF) a = a->arg[0];
    if (p->k == TY_NAME && !p->c && !p->boxed) {
        for (int i = 0; i < n; i++)
            if (tp[i].name == p->name && tp[i].tag != 1) {
                if (p->narg) {  // C<T>: a parameter that is a template
                    if (a->k != TY_NAME) return false;
                    if (!out[i]) out[i] = hashed(mk_name(a->name, a->c, NULL, 0));
                    for (int j = 0; j < p->narg; j++) {
                        if (p->arg[j]->pack) {  // C<A...>
                            struct type r = { .k = TY_TUPLE, .narg = MAX(a->narg - j, 0), .arg = a->arg + j };
                            for (int k = 0; k < n; k++)
                                if (tp[k].name == p->arg[j]->name && !out[k]) out[k] = hashed(&r);
                            break;
                        }
                        if (j < a->narg && !unify(p->arg[j], a->arg[j], tp, n, out)) return false;
                    }
                    return true;
                }
                if (!out[i]) out[i] = hashed(a);
                return true;
            }
        struct type *t = p->narg ? NULL : find_type(unify_te, p->name);
        if (t) return t->k == TY_NUM ? a->k == TY_NUM && t->num == a->num : hashed(t) == hashed(a);
    }
    if (p->k == TY_NUM && (p->name || (p->size && p->size->op == E_TPARAM))) {
        struct sym *s = p->name ? p->name : p->size->s;
        for (int i = 0; i < n; i++)
            if (tp[i].name == s) {
                if (a->k != TY_NUM) return false;
                if (!out[i]) out[i] = a;
                return true;
            }
        struct type *t = find_type(unify_te, s);
        if (t) return t->k == TY_NUM && a->k == TY_NUM && t->num == a->num;
    }
    if (!p->dep) return hashed(p) == hashed(a);
    if (p->boxed) return true;
    if (p->k != a->k) return false;
    if (p->k == TY_NAME && (p->c != a->c || p->name != a->name)) {
        if (!p->c || !a->c || p->c == a->c) return false;
        struct tenv *te = NULL;  // a class made from Base<T>
        struct cls *k = cls_for(a, &te);
        struct type *b = base_type(k, te, p->c);
        return b && unify(p, b, tp, n, out);
    }
    if (p->k == TY_ARR && p->size && p->size->op == E_TPARAM)
        for (int i = 0; i < n; i++)
            if (tp[i].name == p->size->s && !out[i]) out[i] = hashed(mk_num(vsize(a->num)));
    for (int i = 0; i < p->narg; i++) {
        if (p->arg[i] && p->arg[i]->pack) {
            struct sym *s = p->arg[i]->name                          ? p->arg[i]->name
                : p->arg[i]->size && p->arg[i]->size->op == E_TPARAM ? p->arg[i]->size->s
                                                                     : NULL;
            for (int j = 0; j < n; j++)
                if (tp[j].name == s && !out[j]) {
                    struct type r = { .k = TY_TUPLE, .narg = MAX(a->narg - i, 0), .arg = a->arg + i };
                    out[j] = hashed(&r);
                }
            return true;
        }
        if (i >= a->narg) return p->k == TY_NAME;  // the rest are defaults of the library
        if (!unify(p->arg[i], a->arg[i], tp, n, out)) return false;
    }
    return true;
}

static struct type *type_trial(struct type *t, struct tenv *te)  // NULL: there is no such type

{
    struct handler h;
    jmp_buf jb, *old = trying;
    struct frame *fr = F;
    val *sp = SP;
    int nc = nclean, q = quiet, pk = pack_i;
    bool was = sampling;
    struct type *volatile r = NULL;
    if (!setjmp(jb)) {
        h.up = H, h.f = F, h.sp = SP, h.nclean = nclean;
        if (!setjmp(h.jb)) H = &h, trying = &jb, sampling = true, quiet++, r = cpp_resolve(t, te);
        H = h.up;
    }
    trying = old, F = fr, SP = sp, nclean = nc, quiet = q, pack_i = pk, sampling = was;
    return r;
}

// T cannot be found out from it
static bool computed(struct type *p) {
    return p->dep && (p->boxed || p->k == TY_AUTO || (p->k == TY_NAME && !p->c && is_type_fn(p->name->id)));
}

struct cls *cls_for(struct type *t, struct tenv **te) {
    t = hashed(t);
    if (t->dep && F) t = hashed(cpp_resolve(t, F->te));
    if (!t->inst) {
        struct cls *c = t->c;
        struct type *full = t;
        if (c->kind != C_ENUM && c->ntp && t->narg < c->ntp) {
            full = with_defaults(c, t->arg, t->narg);
            if (!full) bad_type("wrong number of template arguments for '%s'", c->name->s);
        }
        struct cls *best = c;
        struct type *out[64], *bestout[64];
        int low = 1000;
        // the specialisation with the fewest open parameters
        for (struct cls *s = CC(c)->specs; s; s = CC(s)->nextspec) {
            struct ccls *x = CC(s);
            memset(out, 0, sizeof out);
            bool ok = x->nsargs <= full->narg || (x->nsargs && x->sargs[x->nsargs - 1]->pack);
            int open = x->nstp * 4;
            for (int i = 0; i < x->nsargs && ok; i++) {
                if (x->sargs[i]->pack) {
                    for (int j = 0; j < x->nstp; j++)
                        if (x->stp[j].name == (x->sargs[i]->name ? x->sargs[i]->name : NULL)) {
                            struct type r = { .k = TY_TUPLE, .narg = MAX(full->narg - i, 0), .arg = full->arg + i };
                            out[j] = hashed(&r);
                        }
                    open += 2;
                    break;
                }
                struct type *seen[64];
                memcpy(seen, out, sizeof seen);
                if (computed(x->sargs[i]) && i < full->narg) {
                    open--;
                    continue;
                }
                ok = i < full->narg && unify(x->sargs[i], full->arg[i], x->stp, x->nstp, out);
                for (int j = 0; j < x->nstp && ok; j++)  // Same<T, T>
                    if (seen[j] && x->sargs[i]->k == TY_NAME && x->sargs[i]->name == x->stp[j].name &&
                        seen[j] != hashed(full->arg[i]))
                        ok = false;
                if (x->sargs[i]->dep && !(x->sargs[i]->k == TY_NAME && !x->sargs[i]->c && !x->sargs[i]->narg)) open--;
            }
            if (ok && !x->sargs[MAX(x->nsargs - 1, 0)]->pack && x->nsargs != full->narg && s->ntp == 0 &&
                x->nsargs > full->narg)
                ok = false;
            // std::void_t<decltype(…)>: what comes out has to be the same
            for (int i = 0; i < MIN(x->nsargs, full->narg) && ok; i++)
                if (computed(x->sargs[i])) {
                    struct type *r = type_trial(x->sargs[i], tenv_get(NULL, NULL, x->stp, out, x->nstp));
                    ok = r && hashed(r) == hashed(full->arg[i]);
                }
            if (ok && x->where) ok = truthy(eval_in(x->where, tenv_get(NULL, NULL, x->stp, out, x->nstp))), open--;
            if (ok && open < low) low = open, best = s, memcpy(bestout, out, sizeof out);
        }
        if (best == c && c->kind != C_ENUM && CC(c)->mixin && CC(c)->done && !full->dep) best = class_again(c, full);
        if (best == c && !CC(c)->done && c->kind != C_ENUM && c->lang && !quiet)
            bad_type("invalid use of incomplete type 'class %s'", type_str(t));
        t->inst = best;
        if (best != c) t->te = tenv_get(NULL, full, CC(best)->stp, bestout, CC(best)->nstp);
        else if (c->ntp) {
            struct type *b[64];
            for (int i = 0; i < c->ntp; i++) {
                if (c->tp[i].pack) {
                    struct type r = { .k = TY_TUPLE, .narg = MAX(full->narg - i, 0), .arg = full->arg + i };
                    b[i] = hashed(&r);
                } else b[i] = i < full->narg ? full->arg[i] : NULL;
            }
            t->te = tenv_get(NULL, full, c->tp, b, c->ntp);
        }
    }
    if (te) *te = t->te;
    return t->inst;
}

struct type *cpp_type_of(val v) {
    v = follow(v);
    if (v.t == T_I32 && v.x) return classes[v.x - 1]->self;
    if (v.t <= T_FLT) {
        if (v.t == T_NIL) {
            static struct type *none;
            if (!none) none = mktype(TY_VOID);
            return none;
        }
        return v.x && v.t == T_I64 ? classes[v.x - 1]->self : prim(v.t);
    }
    if (v.t == T_OBJ)
        return v.in->te && v.in->te->self ? v.in->te->self
            : CC(v.in->c)->general        ? hashed(v.in->c->self)
                                          : v.in->c->self;
    if (v.t == T_PTR) {
        if (!v.o) {
            if (v.x & CLSID) return ptr_type(classes[(v.x & CLSID) - 1]->self);
            return hashed(named(intern("nullptr_t", 9)));
        }
        if (v.k == AT_OBJ && v.o->kind == K_INST && (v.x & CLSID) && classes[(v.x & CLSID) - 1] != v.in->c) {
            struct cls *c = classes[(v.x & CLSID) - 1];
            struct type *t = c->ntp ? base_type(v.in->c, v.in->te, c) : c->self;
            return ptr_type(t ? hashed(t) : c->self);
        }
        if (v.k == AT_ENT || (v.k == AT_OBJ && v.o->kind == K_ENT)) return iter_type(v.e);
        if (v.k == AT_ELEM && v.o->kind == K_STR) return ptr_type(prim(T_CHAR));
        if (v.k == AT_ELEM && v.n >= v.a->n) return ptr_type(cpp_elem_type(v.a) ? cpp_elem_type(v.a) : prim(T_I32));
        val x = v;
        x.t = T_REF;
        return ptr_type(cpp_type_of(x));
    }
    if (v.t == T_FUN && v.f->fn) {
        struct func *fn = v.f->fn;
        struct type *a[40];
        int n = 0;
        a[n++] = fn->ret ? hashed(cpp_resolve(fn->ret, v.f->te)) : cpp_type_of(NILV);
        for (int i = 0; i < fn->np && n < 40; i++)
            a[n++] = fn->ps[i].ty ? hashed(cpp_resolve(fn->ps[i].ty, v.f->te)) : t_auto;
        struct type t = { .k = TY_FN, .narg = n, .arg = a, .num = fn->ncap || fn->name->s[0] == '<' ? fn->id : 0 };
        return hashed(&t);
    }
    return std_type_of(v);
}

bool is_a(struct type *t, int id) { return t && t->k == TY_NAME && !t->c && t->name && t->name->id == id; }

bool type_ends(struct type *t) {
    if (!t || t->k <= TY_PRIM || t->k == TY_PTR || t->k == TY_REF || t->k == TY_FN || t->k == TY_VOID || t->k == TY_NUM)
        return false;
    if (t->k == TY_ARR || t->k == TY_TUPLE) {
        for (int i = 0; i < t->narg; i++)
            if (type_ends(t->arg[i])) return true;
        return false;
    }
    t = hashed(t->dep && F ? cpp_resolve(t, F->te) : t);
    if (t->ends) return t->ends == 2;
    t->ends = 1;
    bool r = false;
    if (t->c) {
        if (t->c->kind == C_ENUM) return false;
        struct tenv *te = NULL;
        struct cls *c = cls_for(t, &te);
        r = CC(c)->ends;
        for (int i = 0; i < c->nf && !r; i++)
            if (c->f[i].ty && c->f[i].ty->k != TY_PRIM)
                r = type_ends(cpp_resolve(c->f[i].ty, te_part(te, c, c->f[i].c)));
        for (int i = 0; i < CC(c)->nbases && !r; i++)
            if (CC(c)->bases[i].c) r = type_ends(cpp_resolve(CC(c)->bases[i].ty, te));
    } else switch (t->name ? t->name->id : 0) {
        case N_unique_ptr:
        case N_shared_ptr:
        case N_weak_ptr:
        case N_lock_guard:
        case N_unique_lock:
        case N_scoped_lock:
        case N_shared_lock:
        case N_thread:
        case N_jthread:
        case N_ofstream:
        case N_fstream:
        case N_future:
        case N_function:
        case N_any: r = true; break;
        default:
            for (int i = 0; i < t->narg && !r; i++) r = type_ends(t->arg[i]);
        }
    t->ends = r ? 2 : 1;
    return r;
}

bool cpp_ends(val v) {
    switch (v.t) {
    case T_OBJ:
        return !v.in->h.flag && (CC(v.in->c)->ends || ((v.in->c->heavy || v.in->te) && type_ends(cpp_type_of(v))));
    case T_ARR:
        if (v.a->h.flag == A_SPAN) return false;
        if (v.a->h.ek || !v.a->n) return !v.a->h.ek && v.a->h.flag != A_BRACE && v.a->ty && type_ends(v.a->ty);
        if (v.a->ty && v.a->h.flag != A_BRACE && v.a->h.flag != A_PACK) return type_ends(v.a->ty);
        return false;
    case T_MAP: return v.m->ty && type_ends(v.m->ty);
    case T_NAT:
        switch (v.na->type) {
        case R_UNIQUE:
        case R_SHARED:
        case R_WEAK:
        case R_LOCK:
        case R_THREAD:
        case R_FUTURE: return true;
        case R_STREAM: return v.na->c.t == T_I32;  // a file
        case R_OPT:
        case R_VARIANT:
        case R_ANY:
        case R_EXPECT:
        case R_NODE: return cpp_ends(v.na->a);
        case R_EXC: return true;
        }
        return false;
    case T_FUN:
        if (v.f->h.flag == 7) return v.f->self.t >= T_STR && v.f->self.t != T_REF && cpp_ends(v.f->self);
        for (int i = 0; i < v.f->ncap && !v.f->nat; i++)
            if (v.f->cap[i].t >= T_STR && v.f->cap[i].t != T_REF && v.f->cap[i].t != T_PTR && cpp_ends(v.f->cap[i]))
                return true;
    }
    return false;
}

// ---- temporary values ---------------------------------------------------------------------------
val cpp_temp(val v) {
    if (raii && v.t >= T_STR && v.t != T_REF && v.t != T_PTR && cpp_ends(v)) clean_add(NULL, v);
    return v;
}

val cpp_own(val v) {
    if (raii && v.t >= T_STR && v.t != T_REF && v.t != T_PTR)
        for (int i = nclean - 1; i >= 0 && (!F || i >= F->nclean); i--)
            if (!cleans[i].slot && cleans[i].v.t == v.t && cleans[i].v.o == v.o) {
                cleans[i].v = NILV;
                break;
            }
    return v;
}

val ptr_to(val o, struct cls *c) { return (val){ .t = T_PTR, .k = AT_OBJ, .x = c ? (u16)(c->id + 1) : 0, .o = o.o }; }
val cpp_ptr(val r)  // &r

{
    if (r.t != T_REF) {
        if (r.t >= T_STR) return ptr_to(r, r.t == T_OBJ ? r.in->c : NULL);
        bad_type("lvalue required as unary '&' operand");
    }
    u16 st = r.k == AT_ENT ? 0 : r.x & (CLSID | KONST);
    val v = load(r);
    if (v.t == T_REF) return cpp_ptr(v);
    if (r.k == AT_ELEM) return (val){ .t = T_PTR, .k = AT_ELEM, .x = st, .n = r.n, .o = r.o };
    if (v.t >= T_STR && v.t != T_PTR && v.t != T_TYPE)
        return (val){ .t = T_PTR, .k = AT_OBJ, .x = st ? st : v.t == T_OBJ ? (u16)(v.in->c->id + 1) : 0, .o = v.o };
    if (r.k == AT_ENT) return (val){ .t = T_PTR, .k = AT_SLOT, .p = r.x ? &r.e->k : &r.e->v };
    r.t = T_PTR, r.x = st;
    return r;
}

static _Noreturn void segfault(void) {
    out_flush();
    streams_flush();
    err_out("Segmentation fault (core dumped)\n", 33);
    leave(139);
}

val cpp_deref(val p) {
    p = follow(p);
    switch (p.t) {
    case T_PTR:
        if (sampling) return it_get(p);
        if (!p.o) segfault();
        if (p.k == AT_OBJ && p.o->kind == K_ENT && owner_of(p.e) && owner_of(p.e)->top == p.e) segfault();  // *end()
        p.t = T_REF;
        if (p.k == AT_OBJ) p.n = 0;
        return p;
    case T_ARR: return ref_elem(p.a, 0);
    case T_FUN: return p;
    case T_NIL: segfault();
    case T_OBJ: {
        val r = user_call(p, intern("operator*", 9), NULL, 0);
        if (r.t != T_TAGS) return r;
        bad_type("no match for 'operator*' (operand type is '%s')", type_str(cpp_type_of(p)));
    }
    }
    return it_get(p);
}

// ---- copying and moving -------------------------------------------------------------------------
static struct inst *inst_new(struct cls *c, struct tenv *te) {
    struct inst *in = gc_new(K_INST, sizeof *in + c->nf * sizeof(val));
    in->c = c, in->te = te;
    if (c->nf) memcpy(in->f, c->proto, c->nf * sizeof(val));
    return in;
}

static void run_ctor(struct inst *in, struct cls *c, struct func *fn, val *a, int n) {
    struct cls *was = in->c;
    // virtual functions are not yet those of the class below
    if (CC(c)->poly && !CC(c)->moved && was != c && was->own >= 0) in->c = c;
    if (fn->deleted) bad_type("use of deleted function '%s::%s'", c->name->s, c->name->s);
    call_func(fn, vobj(T_OBJ, in), a, n, NULL, NULL);
    in->c = was;
}

static val member_copy(val v, bool move)  // a field of another object

{
    if (v.t < T_STR || v.t == T_REF || v.t == T_PTR || v.t == T_TYPE) return v;
    return move ? cpp_moved(v) : cpp_copy(v);
}

static void copy_part(struct inst *to, struct inst *from, struct cls *c, bool move) {
    struct ccls *x = CC(c);
    if (!x->loud && to->c == from->c && to->c == c) {
        for (int i = 0; i < c->nf; i++) to->f[i] = member_copy(from->f[i], move);
        return;
    }
    struct func *fn = move && x->move ? x->move : x->copy;
    if (fn && fn->body) {
        val r = ref_obj(vobj(T_OBJ, from));
        if (move) r = rv(r);
        to->h.ek = 1;
        run_ctor(to, c, fn, &r, 1);
        return;
    }
    if (x->deleted || (fn && fn->deleted) || (!move && !x->copy && (x->move || x->massign)))
        bad_type("use of deleted function '%s::%s(const %s&)'", c->name->s, c->name->s, c->name->s);
    for (int i = 0; i < x->nbases; i++)
        if (x->bases[i].c) copy_part(to, from, x->bases[i].c, move);
    int a = part_off(to->c, c), b = part_off(from->c, c), n = c->nf - c->own;
    for (int i = 0; i < n; i++) to->f[a + i] = member_copy(from->f[b + i], move);
}

static val copy_inst(val v, bool move) {
    struct inst *in = inst_new(v.in->c, v.in->te);
    copy_part(in, v.in, v.in->c, move);
    return vobj(T_OBJ, in);
}

static val copy_fun(val v, bool move) {
    struct fun *f = v.f;
    bool own = false;
    if (f->h.flag == 7) {  // std::function around a function with another type
        struct fun *g = fun_nat(f->nat, f->m, member_copy(f->self, move));
        g->iface = f->iface, g->h.flag = 7;
        return vobj(T_FUN, g);
    }
    for (int i = 0; i < f->ncap && !f->nat; i++) own |= f->cap[i].t != T_REF && f->cap[i].t != T_PTR;
    if (!own) return v;
    struct fun *g = gc_new(K_FUN, sizeof *g + f->ncap * sizeof(val));
    g->fn = f->fn, g->self = f->self, g->te = f->te, g->ncap = f->ncap;
    for (int i = 0; i < f->ncap; i++) g->cap[i] = member_copy(f->cap[i], move);
    return vobj(T_FUN, g);
}

val cpp_copy(val v) {
    switch (v.t) {
    case T_STR: {
        val r = vstrn(v.s->s, (int)v.s->len);
        r.s->h.flag = v.s->h.flag;
        return r;
    }
    case T_OBJ: return copy_inst(v, false);
    case T_FUN: return copy_fun(v, false);
    case T_REF: return cpp_copy(follow(v));
    case T_ARR:
    case T_MAP:
    case T_NAT:
    case T_ENT:
    case T_IT: return std_copy(v);
    }
    return v;
}

val cpp_moved(val v) {
    switch (v.t) {
    case T_STR: {
        if (v.s->h.flag) return cpp_copy(v);
        val r = vstrn(v.s->s, (int)v.s->len);
        v.s->len = 0, v.s->s[0] = 0, v.s->hash = 0, v.s->ascii = 1;
        return r;
    }
    case T_OBJ: return copy_inst(v, true);
    case T_FUN: return copy_fun(v, true);
    case T_ARR:
    case T_MAP:
    case T_NAT:
    case T_ENT:
    case T_IT: return std_move(v);
    }
    return v;
}

val cpp_take(val r) {
    if (r.t != T_REF) return r.t >= T_STR ? cpp_own(r) : r;
    val v = follow(r);
    if (v.t < T_STR || v.t == T_PTR || v.t == T_TYPE) return v;
    return (rflags(r) & RV) && !(rflags(r) & KONST) ? cpp_moved(v) : cpp_copy(v);
}

val cpp_like(val to, val v) { return cpp_init(cpp_type_of(to), NULL, v); }

// ---- building objects ---------------------------------------------------------------------------
val cut_bits(val v, int bits)  // what a field with that many bits keeps of a number

{
    if (bits > 0 && bits < 64 && v.t < T_STR)
        v.i = v.t >= T_U8 || v.t == T_BOOL ? v.i & ((1ll << bits) - 1) : (i64)((u64)v.i << (64 - bits)) >> (64 - bits);
    return v;
}

static struct func *next_ctor(struct func *f) {
    while (f && !f->ctor) f = f->next;
    return f;
}

static struct func *best_of(struct func **l, int n, val *a, int na, struct tenv *te)  // NULL: none fits

{
    struct func *r = NULL;
    int low = 1 << 30;
    for (int i = 0; i < n; i++) {
        struct func *f = l[i];
        if (f->vari ? na < f->nreq : na < f->nreq || na > f->np) continue;
        int sum = f->vari ? 50 : 0;
        for (int j = 0; j < na && sum >= 0; j++) {
            int fit = cpp_fit(a[j], f->ps[MIN(j, f->np - 1)].ty, te);
            sum = fit < 0 ? -1 : sum + fit;
        }
        if (sum < 0 || !cpp_where(f, a, na, te)) continue;
        sum = sum * 4 + (f->ntp ? 1 : 0) + (f->np > na ? 1 : 0) - (f->where ? 1 : 0);
        if (sum < low) low = sum, r = f;
    }
    return r;
}

static bool wants_list(struct func *f) {
    struct type *t = f->np && f->nreq <= 1 ? f->ps[0].ty : NULL;
    if (t && t->k == TY_REF) t = t->arg[0];
    return is_a(t, N_initializer_list);
}

static struct func *pick_ctor(struct cls *c, struct tenv *te, val *a, int n, bool braces, val *list) {
    struct func *l[64];
    int k = 0;
    if (braces && n) {  // {…} prefers initializer_list
        for (struct func *f = next_ctor(c->m); f; f = next_ctor(f->next))
            if (wants_list(f)) {
                struct arr *b = arr_new(A_BRACE, 0, (u32)n);
                for (int i = 0; i < n; i++) ((val *)adata(b))[i] = a[i];
                *list = vA(b);
                if (cpp_fit(*list, f->ps[0].ty, te) >= 0) return f;
            }
        list->t = T_NIL;
    }
    for (struct func *f = next_ctor(c->m); f && k < 64; f = next_ctor(f->next)) l[k++] = f;
    return best_of(l, k, a, n, te);
}

static val field_value(struct inst *in, struct field *f, struct tenv *te)  // the first value that the class gives

{
    if (!f->init) return cpp_dflt(f->ty, te);
    struct node *n = f->init;
    if (n->op == E_CONST && f->ty && f->ty->k == TY_PRIM && n->v.t == f->ty->tag) return n->v;
    struct func *fn = &nobody;
    if (n->op == E_BODY) fn = n->p, n = n->a;
    struct frame g = {
        .fp = SP, .self = vobj(T_OBJ, in), .fn = fn, .te = te, .up = F, .line = n->line, .nclean = nclean
    };
    SP += fn->nslots;
    F = &g;
    val v = pv(n, &g);
    v = n->op == E_LIST ? cpp_make(f->ty, te, (val *)adata(v.a), (int)v.a->n, true) : cpp_init(f->ty, te, v);
    if (nclean > g.nclean) clean_keep(g.nclean, v);
    F = g.up, SP = g.fp;
    return v;
}

static void build(struct inst *in, struct cls *c, struct tenv *te, val *a, int n, bool braces);

// the virtual bases come first, built by the class of the whole object
static void build_virtual(struct inst *in, struct cls *c, struct tenv *te) {
    if (in->h.ek) return;
    in->h.ek = 1;
    for (int i = 0; i < CC(c)->nbases; i++) {
        struct cls *b = CC(c)->bases[i].c;
        if (!b) continue;
        struct tenv *t = te_part(te, c, b);
        in->h.ek = 0;
        build_virtual(in, b, t);
        in->h.ek = 1;
        if (CC(c)->bases[i].virt) {
            struct inst *x = in;
            if (x->h.mark & 0x40) continue;
            build(in, b, t, NULL, 0, false);
        }
    }
}

static bool has_virtual(struct cls *c) {
    for (int i = 0; i < CC(c)->nbases; i++)
        if (CC(c)->bases[i].virt || (CC(c)->bases[i].c && has_virtual(CC(c)->bases[i].c))) return true;
    return false;
}

static void guard_part(val v)  // when the constructor fails, what is already there ends

{
    if (!raii || !cpp_ends(v)) return;
    struct nat *g = nat_new(R_EXC);
    g->a = v, g->i = 77;
    clean_add(NULL, vobj(T_NAT, g));
}

static void default_build(struct inst *in, struct cls *c, struct tenv *te) {
    struct ccls *x = CC(c);
    if (!in->h.ek && has_virtual(c)) build_virtual(in, c, te);
    for (int i = 0; i < x->nbases; i++)
        if (x->bases[i].c && !x->bases[i].virt) build(in, x->bases[i].c, te_part(te, c, x->bases[i].c), NULL, 0, false);
    int at0 = part_off(in->c, c);
    for (int i = 0; i < c->nf - c->own; i++) {
        struct field *f = &c->f[c->own + i];
        if (f->init || !f->ty || f->ty->k != TY_PRIM) in->f[at0 + i] = field_value(in, f, te);
    }
}

static val run_ctor_node(struct node *n, struct frame *f)  // E_CTOR: bases and fields, before the body

{
    struct cls *c = n->p;
    struct inst *in = f->self.in;
    struct ccls *x = CC(c);
    int nb = x->nbases, nf = c->nf - c->own;
    struct node **plan = n->p2;
    if (!plan) {  // which initialiser belongs to what
        plan = n->p2 = mem((nb + nf + 1) * sizeof *plan);
        for (struct node *i = n->b; i; i = i->next) {
            if (i->s) {
                for (int j = 0; j < nf; j++)
                    if (c->f[c->own + j].name == i->s) plan[nb + j] = i;
                continue;
            }
            struct type *t = cpp_resolve(i->ty, f->te);
            // another constructor does the work
            if (t->c == c || (x->general && t->c == x->general)) plan[nb + nf] = i;
            for (int j = 0; j < nb; j++)
                if (x->bases[j].c == t->c) plan[j] = i;
        }
        for (struct node *i = n->b; i; i = i->next) {
            bool used = false;
            for (int j = 0; j <= nb + nf; j++) used |= plan[j] == i;
            if (!used && i->ty && has_virtual(c)) i->w = 1;  // a virtual base further up
        }
    }
    val *a = SP;
    int k;
#define ARGS(i) (k = cpp_args(i, f, &a))
    int nc = nclean;
    if (plan[nb + nf]) {
        ARGS(plan[nb + nf]);
        build(in, c, f->te, a, k, plan[nb + nf]->q);
        SP = a;
        return NILV;
    }
    if (!in->h.ek && has_virtual(c)) {
        in->h.ek = 1;
        struct cls *done[16];
        int nd = 0;
        for (int i = 0; i < x->nparts; i++) {  // in the order of the inheritance
            struct cls *p = x->parts[i].c;
            bool virt = false;
            for (int j = 0; j < x->nparts; j++)
                for (int l = 0; l < CC(x->parts[j].c)->nbases; l++)
                    virt |= CC(x->parts[j].c)->bases[l].virt && CC(x->parts[j].c)->bases[l].c == p;
            if (!virt || nd == 16) continue;
            done[nd++] = p;
            struct node *init = NULL;
            for (struct node *q = n->b; q; q = q->next)
                if (q->ty && cpp_resolve(q->ty, f->te)->c == p) init = q;
            if (init) ARGS(init), build(in, p, te_part(f->te, c, p), a, k, init->q), SP = a;
            else build(in, p, te_part(f->te, c, p), NULL, 0, false);
        }
        (void)done;
    }
    for (int i = 0; i < nb; i++) {
        struct cls *b = x->bases[i].c;
        if (!b || x->bases[i].virt) continue;
        if (plan[i]) ARGS(plan[i]), build(in, b, te_part(f->te, c, b), a, k, plan[i]->q), SP = a;
        else build(in, b, te_part(f->te, c, b), NULL, 0, false);
    }
    int off = part_off(in->c, c);
    for (int i = 0; i < nf; i++) {
        struct field *fd = &c->f[c->own + i];
        struct node *p = plan[nb + i];
        val v;
        f->line = p ? p->line : f->line;
        if (!p) {
            if (!fd->init && fd->ty && fd->ty->k == TY_PRIM) continue;
            v = field_value(in, fd, f->te);
        } else if (p->slot == 1 && !p->lin && p->b->op != E_LIST && fd->ty &&
            (fd->ty->k == TY_PRIM || fd->ty->k == TY_REF || fd->ty->k == TY_PTR))
            v = cpp_init(fd->ty, f->te, pv(p->b, f));
        else {
            ARGS(p);
            v = cpp_make(fd->ty, f->te, a, k, p->q);
            SP = a;
        }
        if (fd->bits) v = cut_bits(v, fd->bits);
        in->f[off + i] = v;
        if (raii) cpp_own(v);
        if (nclean > nc && !raii) clean_to(nc);
        guard_part(v);
        nc = nclean;
    }
    return NILV;
}

static void copy_whole(struct inst *in, struct cls *c, struct tenv *te, val a) {
    val v = follow(a);
    (void)te;
    copy_part(in, v.in, c, is_rv(a));
}

static _Noreturn void no_ctor(struct cls *c, val *a, int n) {
    struct str *o = str_room(80);
    for (int i = 0; i < n; i++) str_fmt(o, "%s%s", i ? ", " : "", type_str(cpp_type_of(a[i])));
    bad_type("no matching function for call to '%s::%s(%s)'", c->name->s, c->name->s, o->s);
}

static val designated(val v, struct sym **s)  // .name = value

{
    *s = NULL;
    if (v.t == T_ENT && v.e->k.t == T_TYPE) *s = (struct sym *)v.e->k.p;
    return *s ? v.e->v : v;
}

static void aggregate(struct inst *in, struct cls *c, struct tenv *te, val *a, int n, int *used) {
    struct ccls *x = CC(c);
    int k = 0, off = part_off(in->c, c), nf = c->nf - c->own;
    for (int i = 0; i < x->nbases; i++) {
        struct cls *b = x->bases[i].c;
        if (!b) continue;
        struct tenv *t = te_part(te, c, b);
        if (k < n && follow(a[k]).t == T_ARR && follow(a[k]).a->h.flag == A_BRACE) {
            struct arr *l = follow(a[k++]).a;
            build(in, b, t, (val *)adata(l), (int)l->n, true);
        } else if (k < n && follow(a[k]).t == T_OBJ && derived(follow(a[k]).in->c, b)) copy_whole(in, b, t, a[k++]);
        else if (k < n && !CC(b)->hasctor) {
            int u = 0;
            aggregate(in, b, t, a + k, n - k, &u);
            k += u;
        } else build(in, b, t, NULL, 0, false);
    }
    for (int i = 0; i < nf; i++) {
        struct field *f = &c->f[c->own + i];
        struct sym *s;
        if (f->bits && f->name->s[0] == '$') continue;  // int : 3
        if (k < n) {
            val v = designated(a[k], &s);
            if (!s || s == f->name) {
                struct type *t = f->ty->dep ? cpp_resolve(f->ty, te) : f->ty;
                val w = follow(v);
                bool list = w.t == T_ARR && w.a->h.flag == A_BRACE;
                if (!list && !s && t->k == TY_ARR && !is_cstr(w)) {  // the inner brackets were left out
                    int m = (int)MIN((i64)(n - k), MAX(t->num, 0));
                    in->f[off + i] = cpp_make(t, te, a + k, m, true);
                    k += m;
                    continue;
                }
                in->f[off + i] = list ? cpp_make(t, te, (val *)adata(w.a), (int)w.a->n, true) : cpp_init(t, te, v);
                if (f->bits) in->f[off + i] = cut_bits(in->f[off + i], f->bits);
                k++;
                if (x->isunion) break;
                continue;
            }
        }
        if (x->isunion && k < n) continue;
        if (f->init || !f->ty || f->ty->k != TY_PRIM) in->f[off + i] = field_value(in, f, te);
        if (x->isunion) break;
    }
    if (used) *used = k;
    else if (k < n) bad_type("too many initializers for '%s'", c->name->s);
}

static void build(struct inst *in, struct cls *c, struct tenv *te, val *a, int n, bool braces) {
    struct ccls *x = CC(c);
    val list = NILV;
    bool same = n == 1 && follow(a[0]).t == T_OBJ && derived(follow(a[0]).in->c, c);
    if (x->hasctor || x->copy || x->move) {
        struct func *fn = pick_ctor(c, te, a, n, braces, &list);
        if (fn && fn->body) {
            if (list.t) a = &list, n = 1;
            run_ctor(in, c, fn, a, n);
            return;
        }
        if (fn && fn->deleted) bad_type("use of deleted function '%s::%s'", c->name->s, c->name->s);
        if (!same && !(fn && fn->dflt)) {
            if (fn && !fn->body) bad_type("undefined reference to `%s::%s'", c->name->s, c->name->s);
            if (!x->hasctor && !n) {
                default_build(in, c, te);
                return;
            }
            if (x->bits) goto parent;
            no_ctor(c, a, n);
        }
        if (!same) {
            default_build(in, c, te);
            return;
        }
    }
    if (same) {
        copy_whole(in, c, te, a[0]);
        return;
    }
    if (!n) {
        default_build(in, c, te);
        return;
    }

parent:
    if (x->bits)  // using Base::Base
        for (int i = 0; i < x->nbases; i++) {
            struct cls *b = x->bases[i].c;
            struct tenv *t = te_part(te, c, b);
            val l2 = NILV;
            if (!b || (!pick_ctor(b, t, a, n, braces, &l2) && !CC(b)->bits)) continue;
            build(in, b, t, a, n, braces);
            int off = part_off(in->c, c);
            for (int j = 0; j < c->nf - c->own; j++) {
                struct field *f = &c->f[c->own + j];
                if (f->init || !f->ty || f->ty->k != TY_PRIM) in->f[off + j] = field_value(in, f, te);
            }
            return;
        }
    if (x->noagg || x->poly) no_ctor(c, a, n);
    if (x->packed) {
        struct arr *l = arr_new(A_TUPLE, 0, (u32)n);
        in->f[part_off(in->c, c)] = vA(l);
        for (int i = 0; i < n; i++) ((val *)adata(l))[i] = cpp_init(NULL, NULL, a[i]);
        return;
    }
    aggregate(in, c, te, a, n, NULL);
}

int ctor_fits(struct cls *c, struct tenv *te, val *a, int n)  // could construct() do it? < 0: no

{
    struct ccls *x = CC(c);
    val list = NILV;
    if (x->hasctor || x->copy || x->move) {
        struct func *f = pick_ctor(c, te, a, n, false, &list);
        if (f) return f->deleted ? -1 : 0;
        if (x->hasctor && !x->bits) return -1;
    }
    if (!n) return 0;
    if (x->bits)
        for (int i = 0; i < x->nbases; i++)
            if (x->bases[i].c && ctor_fits(x->bases[i].c, te_part(te, c, x->bases[i].c), a, n) >= 0) return 0;
    if (x->noagg || x->poly || n > c->nf) return -1;
    for (int i = 0; i < n; i++)
        if (c->f[i].ty && cpp_fit(a[i], cpp_resolve(c->f[i].ty, te_part(te, c, c->f[i].c)), NULL) < 0) return -1;
    return 0;
}

static struct func *pure(struct cls *c, struct cls *whole)  // a function that nobody has filled in

{
    for (struct func *f = c->m; f; f = f->next)
        if (f->abstr && !f->dtor) {
            struct cls *in = NULL;
            bool found = false;
            for (int i = CC(whole)->nparts - 1; i >= 0 && !found; i--) {
                in = CC(whole)->parts[i].c;
                for (struct func *g = in->m; g && !found; g = g->next)
                    found = g->name == f->name && !g->abstr && g->np == f->np && (g->isconst == f->isconst);
            }
            if (!found) return f;
        }
    for (int i = 0; i < CC(c)->nbases; i++) {
        struct func *f = CC(c)->bases[i].c ? pure(CC(c)->bases[i].c, whole) : NULL;
        if (f) return f;
    }
    return NULL;
}

val construct(struct cls *c, struct tenv *te, val *a, int n, bool braces) {
    if (UNLIKELY(c->abstr)) {
        struct func *f = pure(c, c);
        if (f)
            bad_type(
                "cannot declare an object of abstract type '%s'\n  note: the following virtual functions are pure within '%s': '%s'",
                c->name->s, c->name->s, f->name->s);
        c->abstr = 0;
    }
    struct inst *in = inst_new(c, te);
    if (sampling) {
        for (int i = 0; i < c->nf; i++)
            if (!in->f[i].t && c->f[i].ty) in->f[i] = zero_of(cpp_resolve(c->f[i].ty, te));
        return vobj(T_OBJ, in);
    }
    build(in, c, te, a, n, braces);
    return vobj(T_OBJ, in);
}

val cpp_new(struct cls *c, struct tenv *te, val *a, int n, struct node *site) {
    (void)site;
    return construct(c, te, a, n, false);
}

// ---- the end of objects -------------------------------------------------------------------------
static void destroy_part(struct inst *in, struct cls *c, bool whole) {
    struct ccls *x = CC(c);
    if (x->dtor && x->dtor->body) {
        struct cls *was = in->c;
        bool un = unwinding;
        if (x->poly && !x->moved) in->c = c;
        unwinding = false;
        call_func(x->dtor, vobj(T_OBJ, in), NULL, 0, NULL, NULL);
        unwinding = un;
        in->c = was;
    }
    int off = part_off(in->c, c);
    for (int i = c->nf - c->own - 1; i >= 0; i--) {
        val v = in->f[off + i];
        if (v.t >= T_STR && v.t != T_REF && v.t != T_PTR && cpp_ends(v)) cpp_destroy(v);
    }
    for (int i = x->nbases - 1; i >= 0; i--)
        if (x->bases[i].c && !x->bases[i].virt) destroy_part(in, x->bases[i].c, false);
    if (whole && has_virtual(c))
        for (int i = x->nparts - 1; i >= 0; i--) {
            bool virt = false;
            for (int j = 0; j < x->nparts; j++)
                for (int l = 0; l < CC(x->parts[j].c)->nbases; l++)
                    virt |= CC(x->parts[j].c)->bases[l].virt && CC(x->parts[j].c)->bases[l].c == x->parts[i].c;
            if (virt) destroy_part(in, x->parts[i].c, false);
        }
}

void cpp_destroy(val v) {
    switch (v.t) {
    case T_OBJ:
        if (v.in->h.flag) return;  // it has already ended
        v.in->h.flag = 1;
        destroy_part(v.in, v.in->c, true);
        break;
    case T_ARR: {
        struct arr *a = v.a;
        if (a->h.ek) return;
        bool back = a->h.flag == A_ARRAY || a->h.flag == A_TUPLE || a->h.flag == A_ILIST;
        for (u32 i = 0; i < a->n; i++) {
            val x = aget(a, back ? a->n - 1 - i : i);
            if (x.t >= T_STR && x.t != T_REF && x.t != T_PTR && cpp_ends(x)) cpp_destroy(x);
        }
        break;
    }
    case T_MAP: {
        struct ent *e = v.m->kind == M_TREE ? map_last(v.m) : v.m->head;
        for (struct ent *next; e; e = next) {
            next = v.m->kind == M_TREE ? e->prev : e->next;
            if (e->v.t >= T_STR && cpp_ends(e->v)) cpp_destroy(e->v);
            if (e->k.t >= T_STR && cpp_ends(e->k)) cpp_destroy(e->k);
        }
        break;
    }
    case T_FUN:
        if (v.f->h.flag == 7 && cpp_ends(v)) cpp_destroy(v.f->self);
        for (int i = v.f->ncap - 1; i >= 0 && !v.f->nat; i--) {
            val x = v.f->cap[i];
            if (x.t >= T_STR && x.t != T_REF && x.t != T_PTR && cpp_ends(x)) cpp_destroy(x);
        }
        break;
    case T_NAT:
        if (v.na->type == R_EXC && v.na->i == 77) {
            if (unwinding) cpp_destroy(v.na->a);
            break;
        }
        std_destroy(v);
    }
}

// ---- new values of a type -----------------------------------------------------------------------
val zero_of(struct type *t)  // some value of the type, without running anything

{
    bool was = sampling;
    sampling = true;
    if (t && t->k == TY_REF) t = t->arg[0];
    // so that its type is still known
    if (t && t->k == TY_PTR && t->narg && t->arg[0]->k != TY_FN && t->arg[0]->k != TY_VOID) {
        struct arr *a = arr_new(A_ARRAY, 0, 0);
        struct type *e = hashed(cpp_resolve(t->arg[0], F ? F->te : NULL)), at = { .k = TY_ARR, .narg = 1, .arg = &e };
        a->ty = hashed(&at);
        sampling = was;
        return (val){ .t = T_PTR, .k = AT_ELEM, .o = &a->h };
    }
    val v = !t || t->k == TY_AUTO || t->k == TY_VOID ? NILV
        : t->k == TY_PRIM                            ? mk(t->tag, 0)
                                                     : cpp_dflt(t, F ? F->te : NULL);
    if (t && t->k == TY_PRIM && t->tag >= T_F32) v = (val){ .t = t->tag, .d = 1 };
    sampling = was;
    return v;
}

static val null_ptr(struct type *t) {
    struct type *u = t->narg ? t->arg[0] : NULL;
    val v = { .t = T_PTR, .k = AT_SLOT };
    if (u && u->k == TY_NAME && u->c && u->c->kind != C_ENUM) v.x = (u16)(u->c->id + 1);
    return v;
}

// The rows of int m[3][4] lie behind each other in one buffer, so that a pointer can walk through all of them: "cap" of
// a row is the end of it. n elements of the type t, the basic ones are those of "all" from *at on
static struct arr *rows_in(struct type *t, i64 n, struct arr *all, u32 *at) {
    struct type ty = { .k = TY_ARR, .narg = 1, .arg = &t, .num = n };
    struct arr *a;
    if (t->k == TY_ARR) {
        a = arr_new(A_ARRAY, 0, (u32)n);
        for (i64 i = 0; i < n; i++) ((val *)adata(a))[i] = vA(rows_in(t->arg[0], t->num, all, at));
    } else a = aslice(all, *at, (u32)n), a->cap = all->cap, *at += (u32)n;
    a->ty = n < 100000 ? hashed(&ty) : NULL;
    return a;
}

bool a_row(val v) { return v.t == T_ARR && v.a->h.flag == A_ARRAY && (!v.a->ty || v.a->ty->k == TY_ARR); }
static u32 gather(struct arr *a, struct arr *all, u32 at)  // counts the elements in all rows, or moves them into "all"

{
    u32 k = 0;
    if (a->n && !a->h.ek && a_row(((val *)adata(a))[0])) {
        for (u32 i = 0; i < a->n; i++) k += gather(((val *)adata(a))[i].a, all, at + k);
        return k;
    }
    u32 w = a->h.ek ? tag_size[a->h.ek] : (u32)sizeof(val);
    if (all && a->n)
        memcpy(all->b->data + (size_t)at * w, adata(a), (size_t)a->n * w), a->b = all->b, a->off = at,
                                                                           a->cap = all->cap;
    return a->n;
}

void one_block(struct arr *a)  // an array of arrays whose rows were made one by one

{
    if (!a->n || a->h.ek || !a_row(((val *)adata(a))[0])) return;
    struct arr *r = ((val *)adata(a))[0].a;
    while (r->n && !r->h.ek && a_row(((val *)adata(r))[0])) r = ((val *)adata(r))[0].a;
    u32 k = gather(a, NULL, 0);
    if (k) gather(a, arr_new(A_ARRAY, r->h.ek, k), 0);
}

static val new_array(struct type *t, struct tenv *te, i64 n, int flag)  // t: type of the elements

{
    if (n < 0) throw_new("bad_array_new_length", NULL);
    if (t->k == TY_ARR && flag == A_ARRAY) {
        struct type *e = t;
        i64 all = n;
        for (; e->k == TY_ARR; e = e->arg[0]) all *= MAX(e->num, 0);
        if (e->k == TY_PRIM && all > 0 && all < 0x7FFFFFFF) {
            u32 at = 0;
            return vA(rows_in(t, n, arr_new(A_ARRAY, e->tag, (u32)all), &at));
        }
    }
    struct arr *a = arr_new(flag, t->k == TY_PRIM ? t->tag : 0, (u32)n);
    struct type at = { .k = TY_ARR, .narg = 1, .arg = &t, .num = flag == A_ARRAY ? n : 0 };
    a->ty = n < 100000 ? hashed(&at) : NULL;
    if (t->k != TY_PRIM)
        for (i64 i = 0; i < n; i++) ((val *)adata(a))[i] = cpp_dflt(t, te);
    if (t->k == TY_ARR) one_block(a);
    return vA(a);
}

val cpp_alloc(struct type *t, i64 n)  // room for n values that do not exist yet

{
    if (n < 0 || n > 0x7FFFFFFF) throw_new("bad_alloc", NULL);
    struct arr *a = arr_new(A_ARRAY, t->k == TY_PRIM ? t->tag : 0, (u32)n);
    struct type at = { .k = TY_ARR, .narg = 1, .arg = &t, .num = n };
    a->ty = hashed(&at);
    if (t->k != TY_PRIM)
        for (i64 i = 0; i < n; i++) ((val *)adata(a))[i] = t->k == TY_PTR ? null_ptr(t) : NILV;
    return (val){ .t = T_PTR,
        .k = AT_ELEM,
        .x = t->k == TY_NAME && t->c && t->c->kind != C_ENUM ? (u16)(t->c->id + 1) : 0,
        .o = &a->h };
}

static bool bytes_at(val p) {
    return p.t == T_PTR && p.k == AT_ELEM && p.o && p.o->kind == K_ARR && p.a->h.ek && tag_size[p.a->h.ek] == 1;
}

// bytes from malloc, operator new or a buffer as room for values of t: the views are kept in "cmp"
static val view_as(val p, struct type *t) {
    int al;
    struct arr *b = p.a, *l = b->cmp.t == T_ARR ? b->cmp.a : NULL;
    i64 size = MAX(type_size(t, &al), 1);
    val r = { .t = T_PTR };
    t = hashed(t);
    for (u32 i = 0; l && i < l->n && !r.o; i++)
        if (aget(l, i).a->ty->arg[0] == t) r.o = aget(l, i).o;
    if (!r.o) {
        struct cls *c = t->k == TY_NAME && t->c && t->c->kind != C_ENUM ? cls_for(t, NULL) : NULL;
        i64 n = MAX(b->n / size, 1);
        r = cpp_alloc(t, n);
        if (c && !CC(c)->hasctor && !CC(c)->loud)  // fields of a plain struct can be set right away
            for (i64 i = 0; i < n; i++) ((val *)adata(r.a))[i] = cpp_dflt(t, NULL);
        if (!l) b->cmp = vA(l = arr_new(A_LIST, 0, 0));
        apush(l, vA(r.a));
    }
    r.k = AT_ELEM, r.n = (u32)(p.n / size),
    r.x = t->k == TY_NAME && t->c && t->c->kind != C_ENUM ? (u16)(t->c->id + 1) : 0;
    return r;
}

static val same_bytes(val w, int tag)  // the bytes of an array as numbers of another type

{
    struct arr *s = aslice(w.a, 0, w.a->n);
    u32 from = tag_size[w.a->h.ek], to = tag_size[tag];
    s->h.ek = (u8)tag, s->n = w.a->n * from / to, s->off = w.a->off * from / to, s->cap = s->off + s->n, s->ty = NULL,
    s->cmp = NILV;
    return (val){ .t = T_PTR, .k = AT_ELEM, .n = w.n * from / to, .o = &s->h };
}

val cpp_put_at(val p, val v)  // new (p) T: v begins to live there; gives the pointer to it

{
    if (bytes_at(p))
        p = v.t <= T_FLT && !v.x ? tag_size[v.t] == 1 ? p : same_bytes(p, v.t) : view_as(p, cpp_type_of(v));
    val old = p.t == T_PTR && p.o && !(p.k == AT_ELEM && p.o->kind == K_ARR && p.n >= p.a->n) ? load(p) : NILV;
    if (v.t == T_OBJ && old.t == T_OBJ && old.in->c == v.in->c) {  // where an object of the class was
        memcpy(old.in->f, v.in->f, v.in->c->nf * sizeof(val));
        old.in->te = v.in->te, old.in->h.flag = 0;
    } else if (p.k == AT_ELEM && p.o->kind == K_ARR && !p.a->h.ek) aset(p.a, p.n, v);
    else if (v.t < T_STR || p.k == AT_SLOT) {
        p.t = T_REF;
        store(p, v);
        p.t = T_PTR;
    }
    if (v.t == T_OBJ) p.x = (u16)(v.in->c->id + 1);
    return p;
}

val cpp_dflt(struct type *t, struct tenv *te) {
    if (!t) return NILV;
    if (t->dep) t = cpp_resolve(t, te);
    switch (t->k) {
    case TY_PRIM: return t->tag >= T_F32 ? (val){ .t = t->tag } : mk(t->tag, 0);
    case TY_PTR: return null_ptr(t);
    case TY_ARR: return new_array(t->arg[0], te, MAX(t->num, 0), A_ARRAY);
    case TY_NAME:
        if (t->c) {
            if (t->c->kind == C_ENUM) return (val){ .t = T_I32, .x = (u16)(t->c->id + 1) };
            struct tenv *e = NULL;
            struct cls *c = cls_for(t, &e);
            return construct(c, e, NULL, 0, false);
        }
        return std_make(t, NULL, 0, false);
    }
    return NILV;
}

static val from_list(struct type *t, struct tenv *te, struct arr *l) {
    return cpp_make(t, te, (val *)adata(l), (int)l->n, true);
}

val cpp_conv_op(val o, struct type *t, bool *ok)  // operator bool()

{
    struct func *best = NULL;
    struct cls *in = NULL, *c = o.in->c;
    int low = 1 << 30;
    struct sym *s = intern("operator", 8);
    *ok = false;
    for (int i = CC(c)->nparts - 1; i >= 0; i--) {
        in = CC(c)->parts[i].c;
        for (struct func *f = in->m; f; f = f->next) {
            if (f->name != s || !FN(f)->cty) continue;
            struct type *ct = cpp_resolve(FN(f)->cty, te_part(o.in->te, c, in));
            int fit;
            if (ct->k == TY_REF) ct = ct->arg[0];
            if (hashed(ct) == hashed(t)) fit = 0;
            else if (ct->k == TY_PRIM && t->k == TY_PRIM) fit = 100 + (ct->tag != T_BOOL ? 0 : 50);
            else if (t->k == TY_PRIM && t->tag == T_BOOL && ct->k == TY_PTR) fit = 200;
            else if (ct->k == TY_PTR && is_a(t, N_string)) fit = 300;
            else continue;
            if (fit < low) low = fit, best = f;
        }
    }
    if (!best) return NILV;
    *ok = true;
    if (sampling) return zero_of(t);
    val r = meth(o, best, NULL, 0);
    return cpp_init(t, NULL, r);
}

static bool unwraps(struct type *t)  // does a std::reference_wrapper become a plain reference for this type?

{
    if (!t || t->dep || t->k == TY_AUTO || t->k == TY_VOID) return false;
    if (t->k != TY_NAME || t->c) return true;
    switch (t->name->id) {
    case N_reference_wrapper:
    case N_function:
    case N_move_only_function:
    case N_any:
    case N_optional:
    case N_variant:
    case N_expected:
    case N_pair:
    case N_tuple: return false;
    }
    return true;
}

static val bind_ref(struct type *t, struct tenv *te, val v)  // t: TY_REF

{
    struct type *u = t->arg[0];
    val w = follow(v);
    if (w.t == T_NAT && w.na->type == R_REFW && unwraps(u)) v = w.na->a, w = follow(v);
    if (w.t == T_ARR && w.a->h.flag == A_BRACE && u->k != TY_AUTO) {
        v = from_list(u, te, w.a);
        return cpp_temp(v);
    }
    bool fits = true;
    if (!u || u->k == TY_AUTO) {
    } else if (u->k == TY_PRIM) fits = w.t == u->tag && !w.x;
    else if (u->k == TY_NAME && u->c) {
        if (u->c->kind == C_ENUM) fits = w.x == u->c->id + 1;
        else fits = w.t == T_OBJ && derived(w.in->c, u->inst ? u->inst : u->c);
        if (fits && w.t == T_OBJ && v.t == T_REF && w.in->c != u->c) {
            v = rset(v, (rflags(v) & ~CLSID) | (u32)(u->c->id + 1));
            if (v.k == AT_ENT) v = ref_obj(w), v.x = (u16)(u->c->id + 1);
        }
    } else if (u->k == TY_NAME) {
        int k = std_fit(w, u);
        fits = !k || (k > 0 && w.t == T_NAT && w.na->type == R_STREAM);  // any stream as std::ostream&
    } else if (u->k == TY_PTR)
        fits = (w.t == T_PTR &&
                   (!u->arg[0] || !u->arg[0]->c || !(w.x & CLSID) || (w.x & CLSID) - 1 == u->arg[0]->c->id)) ||
            w.t == T_FUN;
    if (!fits) {
        if (u->k == TY_ARR && w.t == T_ARR) return lv(v);
        v = cpp_temp(cpp_init(u, te, v));
        return v;
    }
    if (v.t != T_REF) return v;
    v = lv(v);
    return u && u->mut ? rset(v, rflags(v) | KONST) : v;
}

val cpp_init(struct type *t, struct tenv *te, val v) {
    if (!t || (t->k == TY_AUTO && !t->size)) {
        val w = follow(v);
        if (DECAY(w)) {
            if (!w.a->ty || w.a->ty->k == TY_ARR) return (val){ .t = T_PTR, .k = AT_ELEM, .o = w.o };
        } else if (w.t == T_ARR && w.a->h.flag == A_BRACE) return std_init(NULL, w);
        else if (w.t == T_ENT) return std_copy(w);
        return cpp_take(v);
    }
    if (t->dep) t = cpp_resolve(t, te);
    val w = follow(v);
    if (w.t == T_NAT && w.na->type == R_REFW && t->k != TY_REF && unwraps(t)) v = w.na->a, w = follow(v);
    bool braces = w.t == T_ARR && w.a->h.flag == A_BRACE, ok;
    switch (t->k) {
    case TY_PRIM:
        if (LIKELY(w.t == t->tag)) {
            w.x = 0;
            return w;
        }
        if (w.t != T_NIL && w.t <= T_FLT) return cast_num(w, t->tag);
        if (braces) return w.a->n ? cpp_init(t, te, aget(w.a, 0)) : mk(t->tag, 0);
        if (w.t == T_OBJ) {
            w = cpp_conv_op(w, t, &ok);
            if (ok) return w;
        } else if (t->tag == T_BOOL) return vbool(truthy(w));
        else {
            val r = std_init(t, v);
            if (r.t != T_TAGS) return r;
        }
        bad_type("cannot convert '%s' to '%s' in initialization", type_str(cpp_type_of(v)), type_str(t));
    case TY_AUTO: return cpp_take(v);
    case TY_VOID: return NILV;
    case TY_REF: return bind_ref(t, te, v);
    case TY_FN: return cpp_take(v);
    case TY_NUM: return w;
    case TY_PTR: {
        struct type *u = t->arg[0];
        if (is_null(w) || (w.t == T_I32 && !w.i)) return null_ptr(t);
        if (w.t == T_FUN || (u && u->k == TY_FN)) return w;
        if (w.t == T_ARR && !braces) w = (val){ .t = T_PTR, .k = AT_ELEM, .o = w.o };
        else if (braces) return w.a->n ? cpp_init(t, te, aget(w.a, 0)) : null_ptr(t);
        else if (w.t == T_OBJ) {
            val r = cpp_conv_op(w, t, &ok);
            if (ok) return r;
        }
        if (w.t != T_PTR) {
            if (w.t == T_STR || w.t == T_OBJ || w.t <= T_FLT)
                bad_type("cannot convert '%s' to '%s' in initialization", type_str(cpp_type_of(v)), type_str(t));
            return cpp_take(v);
        }
        if (u && u->k == TY_NAME && u->c && u->c->kind != C_ENUM) {
            val o = load(w);
            if (o.t == T_OBJ && !derived(o.in->c, u->inst ? u->inst : u->c))
                bad_type("cannot convert '%s' to '%s' in initialization", type_str(cpp_type_of(v)), type_str(t));
            w.x = (u16)(u->c->id + 1);
        } else w.x &= (u16)~CLSID;
        if (u && u->mut) w.x |= KONST;
        else w.x &= (u16)~KONST;
        return w;
    }
    case TY_ARR:
        if (w.t == T_ARR && braces) return from_list(t, te, w.a);
        if (is_cstr(w)) {  // char s[] = "text"
            struct str *s = to_str(w);
            struct arr *a = arr_new(A_ARRAY, T_CHAR, (u32)MAX(t->num, (i64)s->len + (t->num < 0)));
            memcpy(adata(a), s->s, MIN(s->len, a->n));
            struct type *e = prim(T_CHAR), at = { .k = TY_ARR, .narg = 1, .arg = &e, .num = a->n };
            a->ty = hashed(&at);
            return vA(a);
        }
        return cpp_take(v);
    case TY_NAME:
        if (!t->c) return std_init(t, v);
        if (t->c->kind == C_ENUM) {
            if (braces) w = w.a->n ? follow(aget(w.a, 0)) : vint(0);
            if (!IS_INT(w))
                bad_type("cannot convert '%s' to '%s' in initialization", type_str(cpp_type_of(v)), type_str(t));
            return (val){ .t = T_I32, .x = (u16)(t->c->id + 1), .i = (i32)w.i };
        }
        {
            struct tenv *e = NULL;
            if (!t->narg && t->c->ntp) return deduce_make(t, te, &v, 1, false);
            struct cls *c = cls_for(t, &e);
            if (braces) return construct(c, e, (val *)adata(w.a), (int)w.a->n, true);
            if (w.t == T_OBJ && w.in->c == c && (w.in->te == e || !e)) return cpp_take(v);
            if (w.t == T_OBJ && !derived(w.in->c, c)) {
                val r = NILV;
                val list = NILV;
                if (!pick_ctor(c, e, &v, 1, false, &list)) {
                    r = cpp_conv_op(w, t, &ok);
                    if (ok) return r;
                }
            }
            return construct(c, e, &v, 1, false);
        }
    }
    return cpp_take(v);
}

val cpp_make(struct type *t, struct tenv *te, val *a, int n, bool braces) {
    if (!t) return n ? cpp_init(NULL, te, a[0]) : NILV;
    if (t->dep) t = cpp_resolve(t, te);
    if (braces && n == 1 && follow(a[0]).t == T_ARR && follow(a[0]).a->h.flag == A_BRACE && t->k != TY_ARR &&
        !(t->k == TY_NAME && (!t->c || !CC(t->c)->hasctor)))
        return cpp_init(t, te, a[0]);
    switch (t->k) {
    case TY_ARR: {
        struct type *e = t->arg[0];
        i64 want = t->num < 0 ? n : t->num;
        if (n == 1 && e->k == TY_PRIM && e->tag == T_CHAR && is_cstr(follow(a[0]))) return cpp_init(t, te, a[0]);
        if (t->num < 0 && e->k == TY_ARR && n && !(follow(a[0]).t == T_ARR)) want = (n + e->num - 1) / MAX(e->num, 1);
        struct arr *r = arr_new(A_ARRAY, e->k == TY_PRIM ? e->tag : 0, (u32)want);
        struct type at = { .k = TY_ARR, .narg = 1, .arg = &e, .num = want };
        r->ty = want < 100000 ? hashed(&at) : NULL;
        int k = 0;
        for (i64 i = 0; i < want; i++) {
            val v;
            // int m[2][2] = {1, 2, 3, 4}
            if (k < n && e->k == TY_ARR && !(follow(a[k]).t == T_ARR) && !is_cstr(follow(a[k]))) {
                int m = (int)MIN((i64)(n - k), e->num);
                v = cpp_make(e, te, a + k, m, true), k += m;
            } else if (k < n) v = cpp_init(e, te, a[k++]);
            else if (e->k == TY_PRIM) continue;
            else v = cpp_dflt(e, te);
            aset(r, (u32)i, v);
        }
        if (k < n) bad_type("too many initializers for '%s'", type_str(t));
        if (e->k == TY_ARR) one_block(r);
        return vA(r);
    }
    case TY_NAME:
        if (!t->c) return std_make(t, a, n, braces);
        if (t->c->kind == C_ENUM) return n ? cpp_init(t, te, a[0]) : cpp_dflt(t, te);
        {
            struct tenv *e = NULL;
            if (!t->narg && CC(t->c)->nown && !te_find(te, t->c)) return deduce_make(t, te, a, n, braces);
            struct cls *c = cls_for(t, &e);
            if (n == 1 && a[0].t == T_OBJ && a[0].in->c == c) return cpp_own(a[0]);  // the temporary value itself
            return construct(c, e, a, n, braces);
        }
    case TY_AUTO: return n ? cpp_init(NULL, te, a[0]) : NILV;
    }
    if (!n) return cpp_dflt(t, te);
    return cpp_init(t, te, a[0]);
}

static struct tenv *cpp_bind(struct func *fn, val self, val *a, int n, struct node *site);
val deduce_make(struct type *t, struct tenv *te, val *a, int n, bool braces) {
    struct cls *c = t->c;
    struct type *out[64] = { 0 };
    if (n == 1 && follow(a[0]).t == T_OBJ && (follow(a[0]).in->c == c || CC(follow(a[0]).in->c)->general == c))
        return cpp_init(cpp_type_of(a[0]), te, a[0]);
    struct func *best = NULL, *guide = NULL;
    int low = 1 << 30;
    for (struct func *g = CC(c)->guides; g; g = FN(g)->pool) {  // Name(A, B) -> Name<A>
        if (n < g->nreq || (n > g->np && !(g->np && g->ps[g->np - 1].pack))) continue;
        int cost = 0;
        for (int i = 0; i < n && cost >= 0; i++) {
            int k = cpp_fit(a[i], g->ps[MIN(i, g->np - 1)].ty, NULL);
            cost = k < 0 ? -1 : cost + k + (g->ps[MIN(i, g->np - 1)].pack ? 1 : 0);
        }
        if (cost >= 0 && cost < low) low = cost, guide = g;
    }
    if (guide) return cpp_make(cpp_resolve(guide->ret, cpp_bind(guide, NILV, a, n, NULL)), te, a, n, braces);
    for (struct func *f = next_ctor(c->m); f && !best; f = next_ctor(f->next))
        if (!f->deleted && (f->vari ? n >= f->nreq : n >= f->nreq && n <= f->np)) {
            bool ok = true;
            for (int i = 0; i < n && ok; i++) ok = cpp_fit(a[i], f->ps[MIN(i, f->np - 1)].ty, NULL) >= 0;
            if (ok) best = f;
        }
    if (!best && braces)
        for (struct func *f = next_ctor(c->m); f && !best; f = next_ctor(f->next))
            if (wants_list(f) && n) {
                struct type *p = f->ps[0].ty->k == TY_REF ? f->ps[0].ty->arg[0] : f->ps[0].ty;
                unify(p->arg[0], decayed(cpp_type_of(a[0])), c->tp, c->ntp, out);
                best = f;
                goto known;
            }
    for (int i = 0; best && i < n; i++) {
        struct param *p = &best->ps[MIN(i, best->np - 1)];
        if (p->pack && p->ty) {
            struct type *l[60], *bare = p->ty->k == TY_REF ? p->ty->arg[0] : p->ty;
            int k = 0;
            for (; i < n && k < 60; i++) l[k++] = decayed(cpp_type_of(a[i]));
            struct type r = { .k = TY_TUPLE, .narg = k, .arg = l };
            for (int j = 0; j < c->ntp; j++)
                if (c->tp[j].name == bare->name) out[j] = hashed(&r);
            break;
        }
        if (p->ty)
            unify(
                p->ty, p->ty->k == TY_REF ? hashed(cpp_type_of(a[i])) : decayed(cpp_type_of(a[i])), c->tp, c->ntp, out);
    }
    if (!best && CC(c)->packed) {  // overloaded{f, g, h}
        struct type *l[60], r = { .k = TY_TUPLE, .narg = MIN(n, 60), .arg = l };
        for (int i = 0; i < r.narg; i++) l[i] = decayed(cpp_type_of(a[i]));
        out[0] = hashed(&r);
    } else if (!best)  // an aggregate
        for (int i = 0; i < n && i < c->nf; i++)
            if (c->f[i].ty) unify(c->f[i].ty, decayed(cpp_type_of(a[i])), c->tp, c->ntp, out);

known:;
    int k = 0;
    struct type *args[64];
    for (int i = 0; i < c->ntp; i++) {
        if (!out[i]) {
            if (c->tp[i].def || (c->tp[i].ty && c->tp[i].tag != 1)) break;
            if (c->tp[i].pack) break;
            bad_type("class template argument deduction failed for '%s'", c->name->s);
        }
        if (out[i]->k == TY_TUPLE)
            for (int j = 0; j < out[i]->narg; j++) args[k++] = out[i]->arg[j];
        else args[k++] = out[i];
    }
    struct type *full = with_defaults(c, args, k);
    struct tenv *e = NULL;
    struct cls *in = cls_for(full, &e);
    return construct(in, e, a, n, braces);
}

// ---- how well an argument fits ------------------------------------------------------------------
static int converting;
static int fit_type(val v, struct type *t, struct tenv *te)  // v: not a reference

{
    if (!t || t->k == TY_AUTO) return 3;
    if (t->dep && te && t->k != TY_AUTO) t = cpp_resolve(t, te);
    bool braces = v.t == T_ARR && v.a->h.flag == A_BRACE;
    switch (t->k) {
    case TY_PRIM:
        if (v.t == t->tag && !v.x) return 0;
        if (v.x && IS_INT(v))
            return CC(classes[v.x - 1])->scoped ? -1 : t->tag == T_I32 ? 10 : t->tag == T_BOOL ? 110 : 100;
        if (v.t == T_NIL) return -1;
        if (v.t <= T_FLT) {
            if (t->tag == T_I32 && (v.t == T_BOOL || (v.t >= T_CHAR && v.t <= T_I16) || v.t == T_U8 || v.t == T_U16))
                return 10;
            if (t->tag == T_F64 && v.t == T_F32) return 10;
            return t->tag == T_BOOL ? 105 : 100;
        }
        if ((v.t == T_PTR || v.t == T_ARR) && t->tag == T_BOOL && !braces) return 110;
        if (braces) return v.a->n == 1 ? fit_type(follow(aget(v.a, 0)), t, te) : v.a->n ? -1 : 50;
        if (v.t == T_OBJ && !converting) {
            bool ok;
            bool was = sampling;
            sampling = true;
            cpp_conv_op(v, t, &ok);
            sampling = was;
            return ok ? 1000 : -1;
        }
        return v.t == T_NAT && std_fit(v, t) >= 0 ? 1000 : -1;
    case TY_PTR: {
        struct type *u = t->arg[0];
        if (is_null(v) && v.t == T_PTR)
            return (v.x & CLSID) && u && u->c ? derived(classes[(v.x & CLSID) - 1], u->c) ? 0 : -1 : 5;
        if (v.t == T_I32 && !v.i && !v.x) return 100;
        if (v.t == T_FUN) return u && (u->k == TY_FN || u->dep) ? 0 : u && u->k == TY_VOID ? 110 : -1;
        if (DECAY(v) && (!v.a->ty || v.a->ty->k == TY_ARR)) v = (val){ .t = T_PTR, .k = AT_ELEM, .o = v.o };
        if (v.t == T_OBJ && !converting) {
            bool ok, was = sampling;
            sampling = true;
            cpp_conv_op(v, t, &ok);
            sampling = was;
            return ok ? 1000 : -1;
        }
        if (v.t != T_PTR) return -1;
        if (!u || u->k == TY_AUTO) return 1;
        if (u->k == TY_VOID) return 110;
        if (u->k == TY_FN) return -1;
        if (v.k == AT_ENT || (v.k == AT_OBJ && v.o->kind == K_ENT)) return -1;
        int konst = (v.x & KONST) && !u->mut ? 200 : u->mut && !(v.x & KONST) ? 1 : 0;
        if (konst == 200) return -1;
        if (is_cstr(v) && v.o->kind == K_STR && !u->mut && v.o->ek == 1)
            return u->k == TY_PRIM && u->tag == T_CHAR ? 2 : u->dep ? 1 : -1;
        if (u->dep) {
            if (u->k == TY_NAME && u->c) {
                val o = load(v);
                return o.t == T_OBJ && derived(o.in->c, u->c) ? 1 + konst : -1;
            }
            return 1 + konst;
        }
        if (v.k == AT_ELEM && v.o->kind == K_ARR && v.n >= v.a->n) {
            struct type *e = cpp_elem_type(v.a);
            return !e || hashed(e) == hashed(u) ? konst : -1;
        }
        val o = load(v);
        if (u->k == TY_NAME && u->c && u->c->kind != C_ENUM) {
            if (o.t != T_OBJ) return -1;
            struct cls *st = v.x & CLSID ? classes[(v.x & CLSID) - 1] : o.in->c;
            int d = distance(st, u->inst ? u->inst : u->c);
            return d < 0 ? -1 : d * 10 + konst;
        }
        return hashed(cpp_type_of(o)) == hashed(u) ? konst : -1;
    }
    case TY_FN: return v.t == T_FUN ? 0 : -1;
    case TY_ARR:
        if (braces) return t->num >= 0 && !t->size && v.a->n > (u32)t->num ? -1 : 5;
        if (v.t != T_ARR || v.a->h.flag != A_ARRAY) return -1;
        if (t->num >= 0 && !t->size && v.a->n != (u32)t->num) return -1;
        return t->arg[0]->dep || !cpp_elem_type(v.a) || hashed(t->arg[0]) == hashed(cpp_elem_type(v.a)) ? 0 : -1;
    case TY_NAME:
        if (t->boxed) return 4;                     // typename T::x is not deduced
        if (t->dep && !t->c && !t->narg) return 3;  // T
        if (!t->c) return t->dep && is_type_fn(t->name->id) ? 3 : std_fit(v, t);
        if (t->c->kind == C_ENUM) return v.x == t->c->id + 1 ? 0 : -1;
        if (v.t == T_OBJ) {
            struct cls *c = v.in->c;
            if (t->dep || (!t->narg && t->c->ntp)) {
                if (c == t->c || CC(c)->general == t->c) {
                    if (!t->dep) return 1;
                    struct type *out[64] = { 0 };
                    struct param none = { 0 };
                    (void)none;
                    struct type *me = cpp_type_of(v);
                    for (int i = 0; i < t->narg && i < me->narg; i++)
                        if (!t->arg[i]->dep && hashed(t->arg[i]) != hashed(me->arg[i])) return -1;
                    (void)out;
                    return 1;
                }
                return derived(c, t->c) ? 21 : -1;
            }
            struct cls *want = t->inst;
            struct tenv *e = NULL;
            if (!want) want = t->narg || CC(t->c)->specs ? cls_for(t, &e) : t->c;
            else e = t->te;
            if (c == want) {
                if (!e || v.in->te == e) return 0;
                return -1;
            }
            int d = distance(c, want);
            if (d > 0) return 20 + d;
        }
        if (converting) return -1;
        {
            struct tenv *e = NULL;
            if (t->dep) return -1;
            struct cls *c = !t->narg && t->c->ntp ? t->c : cls_for(t, &e);
            if (braces && !CC(c)->hasctor) return (int)v.a->n <= c->nf ? 400 : -1;
            converting++;
            int r = -1;
            val list = NILV, one = v;
            struct func *f = braces ? pick_ctor(c, e, (val *)adata(v.a), (int)v.a->n, true, &list) : NULL;
            if (!braces) {
                struct func *l[64];
                int k = 0;
                for (struct func *g = next_ctor(c->m); g && k < 64; g = next_ctor(g->next))
                    if (!g->isexpl) l[k++] = g;
                f = best_of(l, k, &one, 1, e);
            }
            converting--;
            if (f && !f->deleted) r = 1000;
            if (r < 0 && v.t == T_OBJ) {
                bool ok, was = sampling;
                sampling = true;
                cpp_conv_op(v, t, &ok);
                sampling = was;
                if (ok) r = 1000;
            }
            return r;
        }
    }
    return 3;
}

int cpp_fit(val v, struct type *t, struct tenv *te) {
    if (!t) return 3;
    val w = follow(v);
    if (UNLIKELY(w.t == T_NAT && w.na->type == R_REFW)) {
        struct type *u = t->dep ? cpp_resolve(t, te) : t;
        if (unwraps(u->k == TY_REF ? u->arg[0] : u)) {
            int k = cpp_fit(w.na->a, u, te);
            return k < 0 ? -1 : k + 500;
        }
    }
    if (t->k != TY_REF) {
        int r = fit_type(follow(v), t, te);
        return r;
    }
    struct type *u = t->arg[0];
    if (t->dep && te) t = cpp_resolve(t, te), u = t->arg[0];
    bool left = v.t == T_REF && !(rflags(v) & RV), konst = v.t == T_REF && (rflags(v) & KONST);
    int cost = 0;
    if (t->rval) {
        bool any = u->k == TY_AUTO || (u->k == TY_NAME && u->dep && !u->c && !u->narg && !u->boxed && !u->mut);
        if (!any && left && !(is_cstr(follow(v)) && is_a(u, N_string))) return -1;
        cost = any ? 1 : 0;
    } else if (!u->mut) {
        if (!left && v.t < T_STR) return -1;
        if (!left && v.t == T_REF) return -1;
        if (!left && !(v.t == T_NAT || v.t == T_IT)) return -1;  // T& needs something with a name (streams are lenient)
        if (konst && !(u->k == TY_NAME && u->dep && !u->c)) return -1;
    } else cost = left ? konst ? 0 : 1 : 2;
    int r = fit_type(follow(v), u, te);
    if (r < 0) return -1;
    if (!u->mut && !t->rval && r >= 100) return -1;
    if (!u->mut && !t->rval && r >= 10 && r < 20) return -1;
    return r + cost;
}

int cpp_fit_ref(struct func *f, struct param *p, val a, int fit) {
    (void)f, (void)p, (void)a;
    return fit;
}

static struct tenv *cpp_bind(struct func *fn, val self, val *a, int n, struct node *site);

// constraints know the parameters
static val run_where(struct node *n, struct func *fn, val *a, int na, struct tenv *te) {
    val *fp = SP;
    SP += fn->nslots + fn->np + 4;
    for (int i = 0; i < fn->np; i++) fp[i] = i < na ? a[i] : NILV;
    struct frame g = { .fp = fp, .fn = &nobody, .te = te, .up = F, .line = F ? F->line : 0, .nclean = nclean };
    F = &g;
    val v = ev(n, &g);
    F = g.up, SP = fp;
    return follow(v);
}

static struct type *constrained;  // the type that "std::integral auto x" checks

bool cpp_where(struct func *f, val *a, int n, struct tenv *te) {
    struct cfn *x = FN(f);
    struct node *ta = call_site ? call_site->d : NULL;
    if (x && x->nx > 0) {  // f<int> of its own
        if (!ta) {
            for (int i = 0; i < n && i < f->np; i++)
                if (cpp_fit(a[i], f->ps[i].ty, te) >= 10) return false;
            return n > 0;
        }
        struct type **t = ta->p;
        for (int i = 0; i < ta->slot && i < x->nx; i++)
            if (hashed(cpp_resolve(t[i], F ? F->te : NULL)) != hashed(x->xargs[i])) return false;
        return true;
    }
    if (ta && !f->ntp && f->c && f->c->kind == C_SPACE && !(call_site && call_site->op == E_METHOD)) return false;
    if (!f->where && !f->ntp) return true;
    bool ok = true;
    struct handler h;
    jmp_buf jb, *old = trying;
    struct frame *fr = F;
    val *sp = SP;
    int nc = nclean, q = quiet, pk = pack_i, conv0 = converting;
    bool was = sampling;
    if (setjmp(jb)) ok = false;
    else {
        h.up = H, h.f = F, h.sp = SP, h.nclean = nclean;
        if (setjmp(h.jb)) ok = false;
        else {
            H = &h, trying = &jb;
            converting = 0;
            struct tenv *e =
                f->ntp ? cpp_bind(f, f->c && f->c->kind != C_SPACE && F ? F->self : NILV, a, n, call_site) : te;
            if (f->ntp)  // do the types that were found out fit all arguments?
                for (int i = 0; i < n && ok && !f->vari; i++)
                    if (f->ps[i].ty && f->ps[i].ty->dep && f->ps[i].ty->k != TY_REF)
                        ok = cpp_fit(a[i], cpp_resolve(f->ps[i].ty, e), e) >= 0;
            if (ok && f->where) {
                quiet++;
                constrained = NULL;
                for (struct node *w = f->where; w; w = w->op == E_AND ? w->a : NULL) {
                    struct node *t = w->op == E_AND ? w->b : w;
                    if (t->op == E_TRAIT && t->w && t->col > 0 && t->col <= n)
                        t->v = vobj(T_TYPE, decayed(cpp_type_of(a[t->col - 1])));
                }
                ok = truthy(run_where(f->where, f, a, n, e));
            }
        }
        H = h.up;
    }
    trying = old, F = fr, SP = sp, nclean = nc, quiet = q, pack_i = pk, converting = conv0, sampling = was;
    return ok;
}

bool cpp_less(val cmp, val a, val b)  // cmp(a, b), for the containers

{
    if (a.t >= T_STR && a.t < T_REF) a = ref_obj(a);
    if (b.t >= T_STR && b.t < T_REF) b = ref_obj(b);
    val r = fcall2(cmp, a, b);
    return truthy(r);
}

static void deduce(struct func *fn, struct param *p, val v, struct type **out) {
    struct type *t = p->ty;
    if (!t || !t->dep) return;
    // T&&: also T& for something with a name
    if (t->k == TY_REF && t->rval && t->arg[0]->k == TY_NAME && !t->arg[0]->c && !t->arg[0]->narg &&
        !t->arg[0]->boxed) {
        for (int i = 0; i < fn->ntp; i++)
            if (fn->tp[i].name == t->arg[0]->name && !out[i]) {
                struct type *x = hashed(cpp_type_of(v));
                out[i] = v.t == T_REF && !(rflags(v) & RV) ? mk_ref(rflags(v) & KONST ? mk_const(x) : x, false) : x;
            }
        return;
    }
    val w = follow(v);
    if (w.t == T_ARR && w.a->h.flag == A_BRACE) {
        struct type *u = t->k == TY_REF ? t->arg[0] : t;
        if ((is_a(u, N_initializer_list) || is_a(u, N_vector)) && u->narg && w.a->n)
            unify(u->arg[0], decayed(cpp_type_of(aget(w.a, 0))), fn->tp, fn->ntp, out);
        return;
    }
    if (w.t == T_NIL) return;
    if (w.t == T_PTR && !w.o && !(w.x & CLSID) && t->k == TY_PTR) return;
    unify(t, t->k == TY_REF ? hashed(cpp_type_of(v)) : decayed(cpp_type_of(v)), fn->tp, fn->ntp, out);
}

static struct type *ref_free(struct type *t) { return t->k == TY_REF ? t : hashed(t); }

static struct tenv *cpp_bind(struct func *fn, val self, val *a, int n, struct node *site) {
    struct tenv *up = bind_te, *from = F ? F->te : NULL;
    struct cls *c = fn->c;
    bind_te = NULL;
    if (self.t == T_REF) self = follow(self);
    if (c && c->kind != C_SPACE && c->ntp) {
        if (self.t == T_OBJ && !fn->stat) up = self.in->c == c ? self.in->te : te_part(self.in->te, self.in->c, c);
        else if (self.t == T_OBJ && site && site->op == E_METHOD) up = te_part(self.in->te, self.in->c, c);
        else if (site && site->ty && site->op != E_NEW) {
            struct type *t = cpp_resolve(site->ty, from);
            if (t->k == TY_NAME && t->c && !t->dep) {
                struct cls *k = cls_for(t, &up);
                if (k != c) up = te_part(up, k, c);
            }
        } else if (!up) up = te_find(from, c);
    }
    if (!fn->ntp) return up;
    struct tenv *was_te = unify_te;
    unify_te = up;
    struct type *b[64] = { 0 };
    struct type **x = NULL;
    int nx = 0;
    if (site && site->d &&
        (site->op == E_CALL || site->op == E_METHOD || site->op == E_SVAL || site->op == E_SUPER ||
            site->op == E_FUNCREF))
        x = site->d->p, nx = site->d->slot;
    for (int i = 0, j = 0; j < nx && i < fn->ntp; i++) {
        if (fn->tp[i].pack) {
            struct type *l[60];
            int k = 0;
            for (; j < nx; j++) {
                struct type *t = cpp_resolve(x[j], from);
                if (t->k == TY_TUPLE)
                    for (int q = 0; q < t->narg; q++) l[k++] = t->arg[q];
                else l[k++] = ref_free(t);
            }
            struct type r = { .k = TY_TUPLE, .narg = k, .arg = l };
            b[i] = hashed(&r);
        } else b[i] = ref_free(cpp_resolve(x[j++], from));
    }
    for (int i = 0; i < n; i++) {
        struct param *p = &fn->ps[MIN(i, fn->np - 1)];
        if (!fn->np) break;
        if (p->pack && i >= fn->np - 1) {
            struct type *bare = p->ty ? p->ty->k == TY_REF ? p->ty->arg[0] : p->ty : NULL, *l[60];
            bool rv0 = p->ty && p->ty->k == TY_REF && p->ty->rval;
            int k = 0;
            if (bare && bare->k == TY_NAME && !bare->c && !bare->narg) {
                for (int j = i; j < n && k < 60; j++) {
                    struct type *t = rv0 || p->ty->k == TY_REF ? hashed(cpp_type_of(a[j])) : decayed(cpp_type_of(a[j]));
                    l[k++] = rv0 && a[j].t == T_REF && !(rflags(a[j]) & RV) ? mk_ref(t, false) : t;
                }
                for (int j = 0; j < fn->ntp; j++)
                    if (fn->tp[j].name == bare->name && !b[j]) {
                        struct type *r = mktype(TY_TUPLE);
                        r->narg = k, r->arg = mem((k + 1) * sizeof *l);
                        memcpy(r->arg, l, k * sizeof *l);
                        bool refs = false;
                        for (int q = 0; q < k; q++) refs |= l[q]->k == TY_REF;
                        b[j] = hashed(r);
                        if (refs) {  // hashing forgets the kind of reference; there are few of them
                            static struct {
                                struct type *h, *r;
                            } keep[256];
                            u32 h = (u32)((u64)b[j] >> 4) % 256;
                            if (keep[h].h != b[j]) keep[h].h = b[j], keep[h].r = r;
                            b[j] = keep[h].r;
                        }
                    }
            } else if (bare)  // Pair<Args>... args
                for (int j = 0; j < fn->ntp; j++)
                    if (fn->tp[j].pack && !b[j]) {
                        struct type *one[64] = { 0 };
                        for (int q = i; q < n && k < 60; q++) {
                            one[j] = NULL;
                            unify(bare, hashed(cpp_type_of(a[q])), fn->tp, fn->ntp, one);
                            if (one[j]) l[k++] = one[j];
                        }
                        struct type r = { .k = TY_TUPLE, .narg = k, .arg = l };
                        b[j] = hashed(&r);
                    }
            break;
        }
        deduce(fn, p, a[i], b);
    }
    unify_te = was_te;
    for (int i = 0; i < fn->ntp; i++) {
        if (b[i]) {
            if (fn->tp[i].tag == 1 && b[i]->k == TY_NUM && fn->tp[i].ty && fn->tp[i].ty->k == TY_PRIM &&
                b[i]->tag != fn->tp[i].ty->tag)
                b[i] = hashed(mk_num(cast_num(num_val(b[i]), fn->tp[i].ty->tag)));
            continue;
        }
        if (fn->tp[i].pack) {
            struct type r = { .k = TY_TUPLE };
            b[i] = hashed(&r);
        } else if (fn->tp[i].tag == 1 && fn->tp[i].def)
            b[i] = hashed(mk_num(eval_in(fn->tp[i].def, tenv_get(up, NULL, fn->tp, b, i))));
        else if (fn->tp[i].ty && fn->tp[i].tag != 1)
            b[i] = ref_free(cpp_resolve(fn->tp[i].ty, tenv_get(up, NULL, fn->tp, b, i)));
    }
    return tenv_get(up, NULL, fn->tp, b, fn->ntp);
}

val cpp_bind_param(struct param *p, val v, struct tenv *te) {
    if (p->tag) {
        if (LIKELY(v.t == p->tag)) {
            v.x = 0;
            return v;
        }
        val w = follow(v);
        if (w.t == p->tag) {
            w.x = 0;
            return w;
        }
        return cpp_init(p->ty, te, v);
    }
    struct type *t = p->ty;
    if (t && t->dep) t = cpp_resolve(t, te);
    if (t && t->k == TY_REF) return bind_ref(t, te, v);
    // a temporary value becomes the parameter itself; it still ends with the expression of the caller
    if (v.t != T_REF && v.t >= T_STR && v.t != T_PTR) {
        val w = v;
        if (!t || t->k == TY_AUTO) return v.t == T_ARR ? cpp_init(NULL, te, v) : v;
        if (w.t == T_OBJ && t->k == TY_NAME && t->c && w.in->c == (t->inst ? t->inst : t->c)) return v;
        if (t->k == TY_NAME && !t->c && std_fit(w, t) == 0) return v;
    }
    val r = cpp_init(t, te, v);
    return raii && r.t >= T_STR && r.t != T_REF && r.o != v.o ? cpp_temp(r) : r;
}

// ---- calls --------------------------------------------------------------------------------------
static int pack_count(struct node *n, struct frame *f)  // of E_EXPAND and E_FOLD

{
    struct node *p = n->p;
    if (p) {
        val v = p->op == E_PACK ? follow(ev(p->a, f)) : NILV;
        if (v.t == T_ARR) return (int)v.a->n;
    }
    struct type *t = n->s ? find_type(f->te, n->s) : NULL;
    return t && t->k == TY_TUPLE ? t->narg : 0;
}

int cpp_expand(struct node *x, struct frame *f) {
    int n = pack_count(x, f), old = pack_i;
    for (int i = 0; i < n; i++) {
        pack_i = i;
        val v = pv(x->a, f);
        *SP++ = v;
    }
    pack_i = old;
    return n;
}

int cpp_args(struct node *n, struct frame *f, val **base) {
    val *a = *base = SP;
    int k = 0;
    if (UNLIKELY(n->lin)) {
        for (struct node *x = n->b; x; x = x->next) {
            if (x->op == E_EXPAND) k += cpp_expand(x, f);
            else {
                val v = pv(x, f);
                *SP++ = v, k++;
            }
        }
        return k;
    }
    SP += n->slot;
    for (struct node *x = n->b; x; x = x->next) a[k++] = pv(x, f);
    return k;
}

static _Noreturn void no_match(struct node *n, const char *name, val *a, int k) {
    struct str *o = str_room(100);
    for (int i = 0; i < k; i++) {
        val v = follow(a[i]);
        str_fmt(o, "%s%s", i ? ", " : "",
            v.t == T_ARR && v.a->h.flag == A_BRACE ? "<brace-enclosed initializer list>" : type_str(cpp_type_of(v)));
    }
    syntax_error(n ? n->line : cur_line(), n && n->col > 0 ? n->col : 1, "no matching function for call to '%s(%s)'",
        name, o->s);
}

static struct func *pick_pool(struct sym *s, val *a, int n, struct tenv *te) {
    struct func *l[64];
    int k = 0;
    for (struct func *f = pool_of(s); f && k < 64; f = FN(f)->pool) l[k++] = f;
    return best_of(l, k, a, n, te);
}

// what it would give, by its type
static val sample_call(struct func *fn, val self, val *a, int n, struct fun *clo, struct node *site) {
    if (!fn->ret && !fn->retref && fn->body) {
        bool ret = false;  // auto, or void
        for (struct node *s = fn->body->a; s; s = s->next) ret |= s->op == E_RETURN && s->a;
        if (!ret) return NILV;
        return call_func(fn, self, a, n, clo, site);
    }
    struct tenv *te = self.t == T_OBJ ? self.in->te : NULL;
    if (fn->gen) te = cpp_bind(fn, self, a, n, site);
    if (!fn->ret) return NILV;
    struct type *t = cpp_resolve(fn->ret, te);
    val v = zero_of(t);
    if (t->k == TY_REF && v.t >= T_STR && v.t != T_REF) v = ref_obj(v);
    else if (t->k == TY_REF) {
        struct arr *b = arr_new(A_ARRAY, 0, 1);
        ((val *)adata(b))[0] = v;
        v = ref_elem(b, 0);
    }
    return v;
}

static val invoke(struct func *fn, val self, val *a, int n, struct fun *clo, struct node *site) {
    if (UNLIKELY(fn->deleted)) bad_type("use of deleted function '%s'", fn->name->s);
    if (UNLIKELY(!fn->body && !fn->nat))
        bad_type(fn->dflt ? "'%s' is not supported here" : "undefined reference to `%s'", fn->name->s);
    if (UNLIKELY(sampling)) return sample_call(fn, self, a, n, clo, site);
    return call_func(fn, self, a, n, clo, site);
}

val meth(val self, struct func *fn, val *a, int n) {
    int nc = nclean;
    val r = invoke(fn, follow(self), a, n, NULL, NULL);
    if (nclean > nc) clean_keep(nc, r);
    return r;
}

static inline struct func *named_next(struct func *f, struct sym *s) {
    while (f && f->name != s) f = f->next;
    return f;
}

struct func *find_named(struct cls *c, struct sym *s, struct cls **in)  // the first class upwards that knows the name

{
    struct func *f = named_next(c->m, s);
    if (f) return *in = c, f;
    for (int i = 0; i < CC(c)->nbases; i++)
        if (CC(c)->bases[i].c && (f = find_named(CC(c)->bases[i].c, s, in)) != NULL) return f;
    return NULL;
}

static bool overrides(struct func *f, struct func *g) {
    if (f->np != g->np || f->isconst != g->isconst || f->stat != g->stat) return false;
    for (int i = 0; i < f->np; i++) {
        struct type *a = f->ps[i].ty, *b = g->ps[i].ty;
        if (!a || !b || a->dep || b->dep) continue;
        if (hashed(a) != hashed(b)) return false;
    }
    return true;
}

static struct func *final_of(struct cls *c, struct func *f)  // the function that replaces a virtual one in the class c

{
    for (int i = CC(c)->nparts - 1; i >= 0; i--) {
        struct cls *p = CC(c)->parts[i].c;
        if (p == f->c) break;
        if (part_off(p, f->c) < 0) continue;
        for (struct func *g = named_next(p->m, f->name); g; g = named_next(g->next, f->name))
            if (overrides(g, f)) return g;
    }
    if (c != f->c)
        for (int i = CC(c)->nparts - 1; i >= 0 && f->abstr; i--) {  // from a class beside it
            struct cls *p = CC(c)->parts[i].c;
            for (struct func *g = named_next(p->m, f->name); g; g = named_next(g->next, f->name))
                if (!g->abstr && overrides(g, f)) return g;
        }
    return f;
}

static bool is_konst(struct node *o, val at) {
    if (at.t == T_REF && (rflags(at) & KONST)) return true;
    if (!o || !F) return false;
    struct type *t;
    switch (o->op) {
    case E_LOCAL:
    case E_SFIELD:
    case E_CAP: t = o->ty; return t && (t->mut || (t->k == TY_REF && t->arg[0] && t->arg[0]->mut)) && t->k != TY_PTR;
    case E_THIS: return F->fn && F->fn->isconst;
    case E_TFIELD:
        return (F->fn && F->fn->isconst && !(o->ty && (o->ty->k == TY_REF || o->ty->k == TY_PTR))) ||
            (o->ty && o->ty->mut);
    case E_FIELD: return is_konst(o->a, NILV);
    case E_INDEX: return is_konst(o->a, NILV);
    case E_DEREF: return o->a->op == E_THIS && F->fn && F->fn->isconst;
    }
    return false;
}

struct func *cpp_method(struct cls *c, val at, struct node *n, val *a, int k, bool *one) {
    struct cls *st = c, *in = NULL;
    u32 id = at.t == T_REF ? rflags(at) & CLSID : 0;
    if (id && classes[id - 1] != c && part_off(c, classes[id - 1]) >= 0) st = classes[id - 1];
    if (n && n->a && n->a->op == E_THIS && F && F->fn) {  // inside of a member function: the class of that function
        struct func *fn = F->fn;
        for (struct frame *g = F; g && !fn->c; g = g->up) fn = g->fn ? g->fn : fn;
        if (fn->c && fn->c->kind != C_SPACE && part_off(c, fn->c) >= 0) st = fn->c;
    }
    struct func *f = find_named(st, n->s, &in), *l[64];
    int m = 0;
    if (!f) return NULL;
    for (struct func *g = f; g && m < 64; g = named_next(g->next, n->s)) l[m++] = g;
    if (CC(in)->scoped) {  // using Base::f
        struct dcl *d = find_in(in, internf("using %s", n->s->s));
        for (struct func *g = d ? named_next(d->c->m, n->s) : NULL; g && m < 64; g = named_next(g->next, n->s)) {
            bool have = false;
            for (int i = 0; i < m; i++) have |= overrides(l[i], g);
            if (!have) l[m++] = g;
        }
    }
    struct tenv *te = follow(at).t == T_OBJ ? te_part(follow(at).in->te, c, in) : NULL;
    if (m > 1 || f->where) {
        bool both = false;
        for (int i = 1; i < m; i++) both |= l[i]->isconst != l[0]->isconst;
        if (both) {  // "const" at the end: for objects that cannot be changed
            bool konst = is_konst(n->a, at);
            struct func *q[64];
            int w = 0;
            for (int i = 0; i < m; i++)
                if (!konst || l[i]->isconst || l[i]->stat) q[w++] = l[i];
            struct func *r = best_of(q, w, a, k, te);
            if (!konst && r && r->isconst)
                for (int i = 0; i < w; i++)
                    if (!q[i]->isconst && q[i] != r && q[i]->np == r->np && best_of(&q[i], 1, a, k, te) == q[i]) {
                        r = q[i];
                        break;
                    }
            f = r;
        } else {
            struct func *q[64];
            int w = 0;
            bool rval = at.t != T_REF || (rflags(at) & RV);
            for (int i = 0; i < m; i++)
                if (!(FN(l[i])->rref && !rval) && !(FN(l[i])->lref && rval && !l[i]->isconst)) q[w++] = l[i];
            for (int i = 0; i < w && rval; i++)
                if (FN(q[i])->rref) {
                    struct func *t = q[0];
                    q[0] = q[i], q[i] = t;
                }
            f = best_of(q, w, a, k, te);
        }
        if (!f) no_match(n, n->s->s, a, k);
    } else if (one) *one = true;
    if (f->vari ? k < f->nreq : k < f->nreq || k > f->np) no_match(n, n->s->s, a, k);
    if (FN(f)->priv && F && n->line && !CC(f->c)->ptr) {
        struct func *me = F->fn;
        for (struct frame *g = F; g && me && !me->c; g = g->up) me = g->fn;
        bool ok = !me ||
            (me->c &&
                (me->c == f->c ||
                    (me->c->kind != C_SPACE &&
                        (part_off(me->c, f->c) >= 0 || me->c->outer == f->c || f->c->outer == me->c)))) ||
            (me && FN(me) && FN(me)->friend_);
        if (!ok && me->c && me->c->kind == C_SPACE && !f->c->lib)
            syntax_error(n->line, MAX(n->col, 1), "'%s::%s' is private within this context", f->c->name->s, n->s->s);
    }
    if (f->virt && f->c != c) f = final_of(c, f);
    else if (f->virt && st != c) f = final_of(c, f);
    if (f->abstr && !f->body) f = final_of(c, f);
    return f;
}

bool has_method(val o, struct sym *m) {
    struct cls *in;
    o = follow(o);
    return o.t == T_OBJ && (find_named(o.in->c, m, &in) || (CC(o.in->c)->packed && !strcmp(m->s, "operator()")));
}

val user_call(val o, struct sym *m, val *a, int n) {
    val at = o;
    o = follow(o);
    struct cls *in;
    if (o.t != T_OBJ || !find_named(o.in->c, m, &in)) return NOVAL;
    struct node site = { .op = E_NEW, .s = m };
    struct func *f = cpp_method(o.in->c, at, &site, a, n, NULL);
    return meth(o, f, a, n);
}

static int call_fit(val f, val *a, int n)  // how well do the arguments fit? < 0: not at all

{
    f = follow(f);
    if (f.t == T_OBJ) {
        struct node site = { .op = E_NEW, .s = intern("operator()", 10) };
        bool ok;
        jmp_buf jb, *was = trying;
        int q = quiet;
        quiet = 1, trying = &jb;
        ok = !setjmp(jb) && cpp_method(f.in->c, ref_obj(f), &site, a, n, NULL);
        quiet = q, trying = was;
        return ok ? 50 : -1;
    }
    if (f.t != T_FUN || !f.f->fn) return f.t == T_FUN ? 100 : -1;
    struct func *g = f.f->fn;
    int cost = 0;
    if (g->vari ? n < g->nreq : n < g->nreq || n > g->np) return -1;
    for (int i = 0; i < n && i < g->np; i++) {
        int k = cpp_fit(a[i], g->ps[i].ty, f.f->te);
        if (k < 0) return -1;
        cost += k;
    }
    return cost;
}

static val call_value(val callee, val *a, int k, struct node *site) {
    val fn = follow(callee);
    if (fn.t == T_OBJ && CC(fn.in->c)->packed) {  // struct overloaded : Ts... { using Ts::operator()...; }
        val l = fn.in->f[part_off(fn.in->c, fn.in->c)], *e = (val *)adata(l.a);
        int best = -1, low = 1 << 30;
        for (u32 i = 0; i < l.a->n; i++) {
            int c = call_fit(e[i], a, k);
            if (c >= 0 && c < low) low = c, best = (int)i;
        }
        if (best < 0)
            syntax_error(site ? site->line : cur_line(), 1, "no match for call to '(%s)'", type_str(cpp_type_of(fn)));
        return call_value(ref_elem(l.a, (u32)best), a, k, site);
    }
    if (fn.t == T_PTR && fn.o) fn = follow(cpp_deref(fn));
    if (fn.t == T_FUN) {
        if (fn.f->nat) return fn.f->nat(fn.f, a, k);
        struct func *g = fn.f->fn;
        if (UNLIKELY(g->vari ? k < g->nreq : k < g->nreq || k > g->np))
            no_match(site, g->name->s[0] == '<' ? "lambda" : g->name->s, a, k);
        if (g->gen) bind_te = fn.f->te;
        return invoke(g, fn.f->self, a, k, fn.f, site);
    }
    if (fn.t == T_OBJ) {
        struct node n = { .op = E_METHOD,
            .s = intern("operator()", 10),
            .line = site ? site->line : cur_line(),
            .d = site ? site->d : NULL,
            .a = site ? site->a : NULL };
        struct func *f = cpp_method(fn.in->c, callee, &n, a, k, NULL);
        if (!f) syntax_error(cur_line(), 1, "no match for call to '(%s)'", type_str(cpp_type_of(fn)));
        return invoke(f, f->stat ? NILV : fn, a, k, NULL, &n);
    }
    if (is_null(fn)) {
        if (fn.t == T_NIL) throw_new("bad_function_call", NULL);
        segfault();
    }
    return std_method(callee, NULL, a, k, site);
}

val cpp_fun_of(struct func *fn)  // a function as a value: always the same one

{
    if (!FN(fn)->trail) {
        struct fun *c = gc_new(K_FUN, sizeof *c);
        c->fn = fn;
        FN(fn)->trail = konst(vobj(T_FUN, c), 0);
    }
    return FN(fn)->trail->v;
}

val cpp_call(struct node *n, struct frame *f) {
    val *a, r, callee = NILV;
    if (n->a) callee = pv(n->a, f);
    int k = cpp_args(n, f, &a);
    f->line = n->line;
    if (n->a) r = call_value(callee, a, k, n);
    else {
        struct func *fn = n->p;
        if (UNLIKELY(!n->q)) {
            bool one = false;
            struct node *site = call_site;
            call_site = n;
            // the T of a function outside is not the T of the class around this call
            struct tenv *te = fn && fn->c && fn->c->kind != C_SPACE ? f->te : NULL;
            if (te && n->ty) {
                struct type *t = cpp_resolve(n->ty, f->te);
                if (t->c && !t->dep) cls_for(t, &te);
            }
            struct func *g = fn && !n->w ? pick(fn, a, k, te, &one) : NULL;
            // the library has a function with this name as well: abs(complex<T>) must not take a double
            if (g && std_fn(n->s)) {
                if (one && !best_of(&g, 1, a, k, te)) g = NULL;
                else one &= !g->ntp && !g->lib && !f->te;
            }
            if (!g && (!fn || !fn->c || fn->c->kind == C_SPACE)) g = pick_pool(n->s, a, k, NULL), one = false;
            call_site = site;
            if (!g) {
                if (std_fn(n->s)) {
                    r = cpp_std_call(n->s->id, SP_STD, a, k, n, f);
                    goto done;
                }
                no_match(n, n->s->s, a, k);
            }
            if (g->vari ? k < g->nreq : k < g->nreq || k > g->np) no_match(n, n->s->s, a, k);
            fn = g;
            if (one && !n->lin && !n->w) n->p = fn, n->q = 1;
        }
        r = invoke(fn, fn->stat || !fn->c ? NILV : f->self, a, k, NULL, n);
    }

done:
    SP = a;
    return raii ? cpp_temp(r) : r;
}

static bool changing(int id)  // methods of the library that must not run when only a type is wanted

{
    switch (id) {
    case N_push_back:
    case N_pop_back:
    case N_push_front:
    case N_pop_front:
    case N_push:
    case N_pop:
    case N_clear:
    case N_resize:
    case N_reserve:
    case N_insert:
    case N_erase:
    case N_emplace:
    case N_emplace_back:
    case N_emplace_front:
    case N_assign:
    case N_swap:
    case N_get:
    case N_wait:
    case N_join:
    case N_lock:
    case N_unlock:
    case N_reset:
    case N_release:
    case N_append:
    case N_write:
    case N_read:
    case N_getline:
    case N_close:
    case N_open:
    case N_sort:
    case N_splice:
    case N_merge: return true;
    }
    return false;
}

val cpp_mcall(struct node *n, struct frame *f) {
    val at = pv(n->a, f), self, *a, r;
    *SP++ = at;
    int k = cpp_args(n, f, &a);
    f->line = n->line;
    self = follow(at);
    if (UNLIKELY(sampling) && self.t != T_OBJ && n->s && changing(n->s->id) &&
        !(self.t == T_NAT && n->s->id == N_get)) {
        SP = a - 1;
        return NILV;
    }
    if (LIKELY(self.t == T_OBJ)) {
        struct cls *c = self.in->c;
        struct func *fn;
        if (LIKELY(n->p == c)) fn = n->p2;
        else {
            bool one = false;
            struct node *site = call_site;
            call_site = n;
            fn = cpp_method(c, at, n, a, k, &one);
            call_site = site;
            if (fn && one && !n->lin &&
                !(at.t == T_REF && (rflags(at) & CLSID) && classes[(rflags(at) & CLSID) - 1] != c && !fn->virt))
                n->p = c, n->p2 = fn;
        }
        if (fn) {
            if (UNLIKELY(fn->gen && fn->stat && fn->c && fn->c->ntp && fn->c->kind != C_SPACE))
                bind_te = te_part(self.in->te, self.in->c, fn->c);
            r = invoke(fn, fn->stat && !fn->ntp && !fn->gen ? NILV : self, a, k, NULL, n);
            SP = a - 1;
            return raii ? cpp_temp(r) : r;
        }
        int i = field_index(c, n->s);  // a field that can be called
        if (i >= 0) {
            r = call_value(ref_slot(&self.in->f[i]), a, k, n);
            SP = a - 1;
            return raii ? cpp_temp(r) : r;
        }
        struct dcl *d = find_member(c, n->s);
        if (d && d->kind == D_VAR) {
            r = call_value(ref_slot(&d->f->sv), a, k, n);
            SP = a - 1;
            return raii ? cpp_temp(r) : r;
        }
        if (n->ty && n->s->id == N_operator) {
            bool ok;
            r = cpp_conv_op(self, cpp_resolve(n->ty, f->te), &ok);
            if (ok) return SP = a - 1, r;
        }
    }
    // pair.second(x)
    if ((n->s->id == N_first || n->s->id == N_second) &&
        (self.t == T_ENT || (self.t == T_ARR && self.a->h.flag == A_TUPLE))) {
        struct node x = { .op = E_FIELD, .s = n->s, .line = n->line, .col = n->col };
        r = call_value(cpp_field(&x, at), a, k, n);
    } else r = std_method(at, n->s, a, k, n);
    SP = a - 1;
    return raii ? cpp_temp(r) : r;
}

val fcall(val fn, val *a, int n) {
    int nc = nclean;
    val r = call_value(fn, a, n, NULL);
    if (UNLIKELY(nclean > nc)) clean_keep(nc, r);
    return r;
}

val fcall1(val fn, val a) { return fcall(fn, &a, 1); }

val fcall2(val fn, val a, val b) {
    val v[2] = { a, b };
    return fcall(fn, v, 2);
}

// ---- operators ----------------------------------------------------------------------------------
struct sym *op_sym(int op) {
    static const char *const s[E_COUNT] = { [E_ADD] = "+",
        [E_SUB] = "-",
        [E_MUL] = "*",
        [E_DIV] = "/",
        [E_MOD] = "%",
        [E_BAND] = "&",
        [E_BOR] = "|",
        [E_BXOR] = "^",
        [E_SHL] = "<<",
        [E_SHR] = ">>",
        [E_LT] = "<",
        [E_LE] = "<=",
        [E_GT] = ">",
        [E_GE] = ">=",
        [E_EQ] = "==",
        [E_NE] = "!=",
        [E_CMP3] = "<=>",
        [E_NEG] = "-",
        [E_POS] = "+",
        [E_NOT] = "!",
        [E_BNOT] = "~",
        [E_INCPRE] = "++",
        [E_DECPRE] = "--",
        [E_INCPOST] = "++",
        [E_DECPOST] = "--",
        [E_INDEX] = "[]",
        [E_DEREF] = "*",
        [E_ADDR] = "&",
        [E_COMMA] = ",",
        [E_AND] = "&&",
        [E_OR] = "||",
        [E_SET] = "=" };
    static struct sym *t[E_COUNT], *set[E_COUNT];
    if (op >= 256) {  // a += b
        op >>= 8;
        if (!set[op]) set[op] = internf("operator%s=", s[op]);
        return set[op];
    }
    if (!t[op]) t[op] = internf("operator%s", s[op] ? s[op] : "?");
    return t[op];
}

static bool user_op(int op, val a, val b, int n, val *r)  // an operator that the program defines

{
    struct sym *s = op_sym(op);
    val oa = follow(a);
    struct cls *in;
    if (oa.t == T_OBJ && find_named(oa.in->c, s, &in)) {
        struct func *l[64], *f;
        int m = 0;
        bool konst = a.t == T_REF && (rflags(a) & KONST);
        for (struct func *g = named_next(in->m, s); g && m < 64; g = named_next(g->next, s))
            if (!g->dflt && (!konst || g->isconst || g->stat) && (g->np <= 1 || g->nreq <= 1)) l[m++] = g;
        val post = vint(0);
        bool later = op == E_INCPOST || op == E_DECPOST;
        f = best_of(l, m, later ? &post : &b, later ? 1 : n - 1, te_part(oa.in->te, oa.in->c, in));
        if (f) {
            if (f->virt) f = final_of(oa.in->c, f);
            *r = invoke(f, oa, later ? &post : &b, later ? 1 : n - 1, NULL, NULL);
            if (raii) cpp_temp(*r);
            return true;
        }
    }
    if (pool_of(s)) {
        val v[2] = { a, b };
        if (op == E_INCPOST || op == E_DECPOST) v[1] = vint(0), n = 2;
        struct node *site = call_site;
        call_site = NULL;
        struct func *f = pick_pool(s, v, n, NULL);
        call_site = site;
        if (f) {
            *r = invoke(f, NILV, v, n, NULL, NULL);
            if (raii) cpp_temp(*r);
            return true;
        }
    }
    return false;
}

static val order(int c) {
    val v = vint(c);
    v.x = (u16)(ordering[0]->id + 1);
    return v;
}

static bool compare_user(int op, val a, val b, val *r)  // with what the class offers

{
    val x;
    if (user_op(op, a, b, 2, r)) return true;
    if (op == E_NE && user_op(E_EQ, a, b, 2, &x)) return *r = vbool(!truthy(follow(x))), true;
    if (op == E_EQ && user_op(E_EQ, b, a, 2, &x)) return *r = x, true;
    if (op == E_NE && user_op(E_EQ, b, a, 2, &x)) return *r = vbool(!truthy(follow(x))), true;
    if (op >= E_LT && op <= E_GE && user_op(E_CMP3, a, b, 2, &x)) {
        i64 c = follow(x).i;
        *r = vbool(op == E_LT ? c < 0 : op == E_LE ? c <= 0 : op == E_GT ? c > 0 : c >= 0);
        return true;
    }
    if (op >= E_LT && op <= E_GE && user_op(E_CMP3, b, a, 2, &x)) {
        i64 c = -follow(x).i;
        *r = vbool(op == E_LT ? c < 0 : op == E_LE ? c <= 0 : op == E_GT ? c > 0 : c >= 0);
        return true;
    }
    return false;
}

static int field_cmp(struct inst *a, struct inst *b, struct cls *c, bool eq)  // = default

{
    for (int i = 0; i < c->nf; i++) {
        val x = follow(a->f[i]), y = follow(b->f[i]);
        if (eq) {
            if (!compare(E_EQ, x, y).i) return 1;
        } else {
            int r = (int)follow(compare(E_CMP3, x, y)).i;
            if (r) return r;
        }
    }
    return 0;
}

static bool cpp_eq(val a, val b);
static int cpp_cmp(val a, val b);

bool cpp_oper(int op, val a, val b, val *r) {
    val x = follow(a), y = follow(b);
    bool one = b.t == T_NIL &&
        (op == E_NEG || op == E_POS || op == E_NOT || op == E_BNOT || (op >= E_INCPRE && op <= E_DECPOST));
    if (op == E_CMP3 && a.t == T_I32 && b.t == T_NIL) return *r = order((int)a.i), true;  // the result of a comparison
    if (x.t == T_OBJ || y.t == T_OBJ || (x.x && x.t == T_I32) || (y.x && y.t == T_I32)) {
        if (op >= E_LT && op <= E_CMP3) {
            if (op == E_CMP3 && user_op(op, a, b, 2, r)) return true;
            if (op != E_CMP3 && compare_user(op, a, b, r)) return true;
            if (x.t == T_OBJ && y.t == T_OBJ && x.in->c == y.in->c) {
                struct ccls *c = CC(x.in->c);
                if (c->cmp3 || (c->eq && (op == E_EQ || op == E_NE))) {
                    int k = field_cmp(x.in, y.in, x.in->c, op == E_EQ || op == E_NE);
                    *r = op == E_CMP3 ? order(k)
                                      : vbool(op == E_EQ     ? !k
                                                : op == E_NE ? k != 0
                                                : op == E_LT ? k < 0
                                                : op == E_LE ? k <= 0
                                                : op == E_GT ? k > 0
                                                             : k >= 0);
                    return true;
                }
            }
            for (int i = 0; i < CC(x.t == T_OBJ ? x.in->c : cpp_std)->nbases && x.t == T_OBJ; i++) {}
        } else if (user_op(op, a, b, one ? 1 : 2, r)) return true;
        if (op >= 256 && x.t != T_OBJ && y.t == T_OBJ) {}
        if (x.t == T_OBJ || y.t == T_OBJ) {  // operator int() and the like
            bool ok = false;
            struct type *want = prim(T_I32);
            val o = x.t == T_OBJ ? x : y, p = x.t == T_OBJ ? y : x;
            if (op < 256 && (IS_NUM(p) || p.t == T_BOOL || p.t == T_NIL || p.t == T_OBJ)) {
                if (IS_NUM(p)) want = prim(p.t);
                val c = cpp_conv_op(o, want, &ok), d = p;
                if (ok && p.t == T_OBJ && x.t == T_OBJ && y.t == T_OBJ) d = cpp_conv_op(y, want, &ok);
                if (ok) {
                    if (one) *r = unary(op, c);
                    else if (op >= E_LT && op <= E_CMP3) *r = x.t == T_OBJ ? compare(op, c, d) : compare(op, d, c);
                    else *r = x.t == T_OBJ ? arith(op, c, d) : arith(op, d, c);
                    return true;
                }
            }
            if (is_text(p) || p.t == T_NAT) {  // cout << x with "operator std::string()"
                static struct type *text;
                if (!text) text = hashed(named(intern("string", 6)));
                val c = cpp_conv_op(o, text, &ok);
                if (!ok && op == E_SHL)
                    for (int t = T_F64; t >= T_BOOL && !ok; t = t == T_F64 ? T_I32
                            : t == T_I32                                   ? T_I64
                            : t == T_I64                                   ? T_CHAR
                            : t == T_CHAR                                  ? T_BOOL
                                                                           : 0) {
                        if (!t) break;
                        struct type *ct = NULL;
                        for (struct func *f = o.in->c->m; f; f = f->next)
                            if (FN(f)->cty && !f->isexpl) ct = cpp_resolve(FN(f)->cty, o.in->te);
                        if (!ct) break;
                        c = cpp_conv_op(o, ct, &ok);
                    }
                if (ok) return std_oper(op, x.t == T_OBJ ? c : a, x.t == T_OBJ ? b : c, r);
            }
            if (op >= E_LT && op <= E_CMP3 && x.t == T_OBJ && y.t == T_OBJ && x.in->c->lib) return false;
            return false;
        }
        if (IS_NUM(x) && (IS_NUM(y) || y.t == T_BOOL) && op < 256) return false;
    } else if (op < E_COUNT && op != E_INDEX && pool_of(op_sym(op)) && !(IS_NUM(y) || y.t == T_BOOL || is_text(y)) &&
        user_op(op, a, b, one ? 1 : 2, r))
        return true;  // vector + vector
    if (std_oper(op, a, b, r)) return true;
    if (op < E_COUNT && op != E_INDEX && (IS_NUM(y) || y.t == T_BOOL || is_text(y)) && pool_of(op_sym(op)) &&
        user_op(op, a, b, one ? 1 : 2, r))
        return true;
    if (op >= 256 && user_op(op, a, b, 2, r)) return true;
    if (op >= 256) {  // a += b as a = a + b, for library values
        val v;
        if (x.t == T_OBJ) return false;
        if (cpp_oper(op >> 8, a, b, &v)) return cpp_assign(a, v), *r = a, true;
    }
    return false;
}

val cpp_oper2(int op, val a, val b) {
    if (op >= E_LT && op <= E_CMP3) return compare(op, a, b);
    return arith(op, a, b);
}

#define FAST(T, R)                       \
    switch (n->op) {                     \
    case E_LT: return vbool(a.R < b.R);  \
    case E_LE: return vbool(a.R <= b.R); \
    case E_GT: return vbool(a.R > b.R);  \
    case E_GE: return vbool(a.R >= b.R); \
    case E_EQ: return vbool(a.R == b.R); \
    case E_NE: return vbool(a.R != b.R);
val cpp_bin(struct node *n, struct frame *f)  // a + b, a < b and so on

{
    val a = PV(n->a), b;
    if (a.t == T_REF) {
        val x = follow(a);
        if (x.t < T_STR) a = x;
    }
    b = UNLIKELY(a.t >= T_STR) ? pv(n->b, f) : PV(n->b);  // an operator can want to change it: in >> n
    if (b.t == T_REF && a.t < T_STR) {
        val x = follow(b);
        if (x.t < T_STR) b = x;
    }
    if (LIKELY(a.t == b.t)) {
        if (LIKELY(a.t == T_I32) && !(a.x | b.x)) {
            FAST(T_I32, i)
        case E_ADD: return mk(T_I32, (i32)(a.i + b.i));
        case E_SUB: return mk(T_I32, (i32)(a.i - b.i));
        case E_MUL: return mk(T_I32, (i32)(a.i * b.i));
        case E_BAND: return mk(T_I32, a.i & b.i);
        case E_DIV:
            if (b.i > 0) return mk(T_I32, (i32)a.i / (i32)b.i);
            break;
        case E_MOD:
            if (b.i > 0) return mk(T_I32, (i32)a.i % (i32)b.i);
            break;
        }
    } else if (a.t == T_F64) {
        FAST(T_F64, d)
    case E_ADD: return vdbl(a.d + b.d);
    case E_SUB: return vdbl(a.d - b.d);
    case E_MUL: return vdbl(a.d * b.d);
    case E_DIV: return vdbl(a.d / b.d);
    }
}

else if (a.t == T_I64) {
    FAST(T_I64, i)
case E_ADD: return mk(T_I64, (i64)(a.u + b.u));
case E_SUB: return mk(T_I64, (i64)(a.u - b.u));

case E_MUL: return mk(T_I64, (i64)(a.u * b.u));
}
}
else if (a.t == T_U64) {
    FAST(T_U64, u)
case E_ADD: return mk(T_U64, (i64)(a.u + b.u));
case E_SUB: return mk(T_U64, (i64)(a.u - b.u));

case E_MUL: return mk(T_U64, (i64)(a.u * b.u));
}
}
}
f->line = n->line;
val r;
if ((a.t >= T_STR || b.t >= T_STR || (a.x && a.t == T_I32) || (b.x && b.t == T_I32)) && cpp_oper(n->op, a, b, &r))
    return r;

return n->op >= E_LT && n->op <= E_CMP3 ? compare(n->op, a, b) : arith(n->op, a, b);
}

val cpp_unary(struct node *n, struct frame *f)  // -x, +x, ~x, !x

{
    val a = PV(n->a), x = a.t == T_REF ? follow(a) : a, r;
    if (LIKELY(x.t <= T_FLT && !(x.x && x.t == T_I32))) {
        if (n->op == E_NOT) return vbool(!truthy(x));
        if (n->op == E_NEG && x.t == T_I32) return mk(T_I32, (i32)(0 - (u32)x.i));
        if (n->op == E_NEG && x.t == T_F64) return vdbl(-x.d);
        return unary(n->op, x);
    }
    f->line = n->line;
    if ((x.t == T_OBJ || (x.x && x.t == T_I32)) && user_op(n->op, a, NILV, 1, &r)) return r;
    if (x.t == T_OBJ && cpp_oper(n->op, a, NILV, &r)) return r;
    return unary(n->op, x);
}

// ---- reading an expression as a place or an object ----------------------------------------------
val pv(struct node *x, struct frame *f) {
    switch (x->op) {
    case E_CONST: return x->v;
    case E_LOCAL: {
        val *p = &f->fp[x->slot];
        if (p->t == T_REF) return *p;
        val r = ref_slot(p);
        if (UNLIKELY(x->ty && x->ty->mut)) r.x = KONST;
        return r;
    }
    case E_ADD:
    case E_SUB:
    case E_MUL:
    case E_DIV:
    case E_MOD:
    case E_BAND:
    case E_BOR:
    case E_BXOR:
    case E_SHL:
    case E_SHR:
    case E_LT:
    case E_LE:
    case E_GT:
    case E_GE:
    case E_EQ:
    case E_NE:
    case E_CMP3: return cpp_bin(x, f);
    case E_NEG:
    case E_NOT:
    case E_BNOT:
    case E_POS: return cpp_unary(x, f);
    case E_AND:
    case E_OR:
    case E_LAMBDA: return ev(x, f);
    }
    return place(x, f);
}

static val new_list(struct node *n, struct frame *f)  // {a, b, c}

{
    val *a;
    int k = cpp_args(n, f, &a);
    struct arr *l = arr_new(A_BRACE, 0, (u32)k);
    for (int i = 0; i < k; i++) ((val *)adata(l))[i] = a[i];
    SP = a;
    return vA(l);
}

static struct type *trait_type(struct node *n, struct frame *f, int i) {
    return cpp_resolve(((struct type **)n->p)[i], f->te);
}

static bool run_trait(struct node *n, struct frame *f, struct type *first)  // std::is_same_v<A, B>, a concept

{
    struct type *t[64];
    int k = 0;
    if (first) t[k++] = first;
    else if (n->w && n->v.t == T_TYPE) t[k++] = n->v.ty;
    for (int i = 0; i < n->slot && k < 60; i++) {
        struct type *u = ((struct type **)n->p)[i];
        if (u->pack) {
            struct type *p = find_type(f->te, u->name);
            if (p && p->k == TY_TUPLE) {
                if (pack_i >= 0 && pack_i < p->narg) t[k++] = p->arg[pack_i];
                else
                    for (int j = 0; j < p->narg && k < 60; j++) t[k++] = p->arg[j];
                continue;
            }
        }
        t[k++] = trait_type(n, f, i);
    }
    struct dcl *d = n->p2;
    if (d) {
        struct type *b[64] = { 0 };
        for (int i = 0; i < d->ntp; i++) {
            if (d->tp[i].pack) {
                struct type r = { .k = TY_TUPLE, .narg = MAX(k - i, 0), .arg = t + i };
                b[i] = hashed(&r);
            } else
                b[i] = i < k                           ? hashed(t[i])
                    : d->tp[i].ty && d->tp[i].tag != 1 ? cpp_resolve(d->tp[i].ty, tenv_get(NULL, NULL, d->tp, b, i))
                                                       : NULL;
        }
        return truthy(eval_in(d->x, tenv_get(NULL, NULL, d->tp, b, d->ntp)));
    }
    if (n->s->id == N_is_base_of_v || n->s->id == N_derived_from) {
        struct type *b = n->s->id == N_derived_from ? t[1] : t[0], *c = n->s->id == N_derived_from ? t[0] : t[1];
        if (k < 2 || !b->c || !c->c || b->c->kind == C_ENUM || c->c->kind == C_ENUM) return false;
        return derived(cls_for(c, NULL), cls_for(b, NULL));
    }
    val r;
    if (!std_trait(n->s->id, t, k, &r)) bad_type("'%s' is not supported by Micro C++", n->s->s);
    return truthy(r);
}

static val run_requires(struct node *n, struct frame *f) {
    struct func *fn = n->p;
    val *fp = SP;
    bool was = sampling, ok = true;
    SP += fn->nslots + 1;
    struct frame g = { .fp = fp, .self = f->self, .fn = fn, .te = f->te, .up = F, .line = n->line, .nclean = nclean };
    for (int i = 0; i < fn->np; i++) {
        val v = zero_of(cpp_resolve(fn->ps[i].ty, f->te));
        if (v.t == T_ARR || v.t == T_MAP || v.t == T_STR) v = cpp_dflt(decayed(cpp_type_of(v)), f->te);
        fp[i] = v;
    }
    F = &g;
    for (struct node *r = n->b; r && ok; r = r->next) {
        if (r->op == E_TYPEREF) ok = cpp_resolve(r->ty, f->te) != NULL && !cpp_resolve(r->ty, f->te)->dep;
        else if (r->op == E_ASSERT) ok = truthy(ev(r->a, &g));
        else {
            sampling = true;
            val v = cpp_trial(r->a, &g, &ok);
            sampling = was;
            if (ok && r->p) {
                struct type *t = cpp_type_of(v);
                val w = follow(v);
                ok = run_trait(r->p, &g, t);
                // { os << x } -> std::same_as<std::ostream&>
                if (!ok && ((struct node *)r->p)->s->id == N_same_as &&
                    (!is_rv(v) || (w.t == T_NAT && w.na->type == R_STREAM)))
                    ok = run_trait(r->p, &g, mk_ref(v.t == T_REF && (rflags(v) & KONST) ? mk_const(t) : t, false));
            }
        }
    }
    F = g.up, SP = fp, sampling = was;
    return vbool(ok);
}

val cpp_trial(struct node *n, struct frame *f, bool *ok) {
    struct handler h;
    jmp_buf jb, *old = trying;
    struct frame *fr = F;
    val *volatile sp = SP, r = NILV;
    int nc = nclean, pk = pack_i;
    bool was = sampling;
    if (!f) {
        outside.fn = &nobody, outside.fp = SP, outside.line = n->line, outside.nclean = nclean;
        f = &outside;
    }
    *ok = false;
    F = f;
    quiet++;
    if (!setjmp(jb)) {
        h.up = H, h.f = f, h.sp = SP, h.nclean = nclean;
        if (!setjmp(h.jb)) {
            H = &h, trying = &jb;
            r = pv(n, f);
            if (n->op != E_STATIC && !sampling) r = follow(r);
            *ok = true;
        }
        H = h.up;
    }
    quiet--;
    trying = old, F = fr, SP = sp, nclean = nc, pack_i = pk, sampling = was, f->ctl = 0;
    return r;
}

struct type *static_type(struct node *n, struct frame *f)  // decltype and sizeof: nothing is run for good

{
    if ((n->op == E_LOCAL || n->op == E_CAP || n->op == E_TFIELD || n->op == E_SFIELD) && n->ty &&
        !(n->ty->k == TY_AUTO)) {
        struct type *t = cpp_resolve(n->ty, f->te), *u = t->k == TY_REF ? t->arg[0] : t;
        if (n->op == E_LOCAL && u->k == TY_NAME && !u->narg && (!u->c || CC(u->c)->nown)) {  // std::tuple t{1, 2}
            val v = follow(f->fp[n->slot]);
            if (v.t) {
                struct type *w = u->mut ? mk_const(cpp_type_of(v)) : cpp_type_of(v);
                return t->k == TY_REF ? mk_ref(w, t->rval) : w;
            }
        }
        if (u->k != TY_AUTO && !(u->k == TY_ARR && u->num < 0)) return t;
    }
    bool ok, was = sampling;
    sampling = n->op != E_LOCAL && n->op != E_CAP;
    val v = cpp_trial(n, f, &ok);
    sampling = was;
    if (!ok) bad_type("the type of this expression cannot be found out");
    struct type *t = cpp_type_of(v);
    return v.t == T_REF && n->op != E_LOCAL &&
            (n->op == E_CALL || n->op == E_METHOD || n->op == E_INDEX || n->op == E_DEREF || n->op == E_SET)
        ? mk_ref(t, false)
        : t;
}

static val *static_slot(struct node *n, struct frame *f)  // E_TSTATIC: each instance of a template has its own

{
    static struct one {
        struct one *next;
        struct field *f;
        struct tenv *te;
        val v;
        bool done;
    } **tab;
    struct field *fd = n->p;
    struct tenv *te = f->te;
    if (n->p2) {  // pi<double>
        struct dcl *d = n->p2;
        struct type *b[32] = { 0 };
        struct type all = { .k = TY_NAME, .name = d->s, .arg = n->d ? n->d->p : NULL, .narg = n->d ? n->d->slot : 0 },
                    *a = cpp_resolve(&all, f->te);
        for (int i = 0; i < d->ntp; i++) {
            if (d->tp[i].pack) {
                struct type r = { .k = TY_TUPLE, .narg = MAX(a->narg - i, 0), .arg = a->arg + i };
                b[i] = hashed(&r);
            } else if (i < a->narg) b[i] = hashed(a->arg[i]);
            else if (d->tp[i].tag == 1)
                b[i] = d->tp[i].def ? hashed(mk_num(eval_in(d->tp[i].def, tenv_get(NULL, NULL, d->tp, b, i)))) : NULL;
            else b[i] = d->tp[i].ty ? hashed(cpp_resolve(d->tp[i].ty, tenv_get(NULL, NULL, d->tp, b, i))) : NULL;
        }
        te = tenv_get(NULL, NULL, d->tp, b, d->ntp);
        if (d->c) {  // it has specialisations
            struct tenv *te2 = NULL;
            struct type *t = mk_name(
                d->c->name, d->c, d->tp[d->ntp - 1].pack ? a->arg : b, d->tp[d->ntp - 1].pack ? a->narg : d->ntp);
            struct cls *c = cls_for(t, &te2);
            if (c != d->c) fd = CC(c)->var, te = te2;
        }
    } else if (n->ty) {
        struct type *t = cpp_resolve(n->ty, f->te);
        struct cls *c = cls_for(t, &te);
        if (fd->c && c != fd->c && fd->c->kind != C_SPACE) te = te_part(te, c, fd->c);
    } else if (fd->c && fd->c->ntp && n->op == E_TSTATIC && f->self.t == T_OBJ && fd->c->kind != C_SPACE &&
        part_off(f->self.in->c, fd->c) >= 0)
        te = te_part(f->self.in->te, f->self.in->c, fd->c);
    else if (fd->c && fd->c->ntp && fd->c->kind != C_SPACE && te_find(te, fd->c)) te = te_find(te, fd->c);
    if (!tab) tab = mem(256 * sizeof *tab);
    u32 h = ((u32)((u64)fd >> 4) ^ (u32)((u64)te >> 4) * 3) % 256;
    struct one *o = tab[h];
    while (o && (o->f != fd || o->te != te)) o = o->next;
    if (!o) {
        o = mem(sizeof *o);
        o->next = tab[h], o->f = fd, o->te = te, tab[h] = o;
    }
    if (!o->done && n->op != E_STATIC) {
        o->done = true;
        struct frame g = { .fp = SP, .fn = &nobody, .te = te, .up = F, .line = fd->line, .nclean = nclean };
        F = &g;
        o->v = fd->init ? cpp_init(fd->ty, te, pv(fd->init, &g)) : cpp_dflt(fd->ty, te);
        cpp_own(o->v);
        clean_to(g.nclean);
        F = g.up;
        global_ends(&o->v);
    } else if (!o->done) {
        o->done = true;
        val v = fd->init ? cpp_init(fd->ty, te, pv(fd->init, f)) : cpp_dflt(fd->ty, te);
        o->v = cpp_own(v);
        global_ends(&o->v);
    }
    return &o->v;
}

static val static_value(struct node *n, struct frame *f)  // E_SVAL: T::name, std::string::npos

{
    struct type *t = cpp_resolve(n->ty, f->te);
    val *a = SP, r;
    int k = n->q ? cpp_args(n, f, &a) : 0;
    f->line = n->line;
    if (t->k == TY_REF) t = t->arg[0];
    if (t->k == TY_NAME && t->c) {
        struct tenv *te = NULL;
        struct cls *c = t->c->kind == C_ENUM ? t->c : cls_for(t, &te);
        struct dcl *d = find_member(c, n->s);
        if (!d) syntax_error(n->line, MAX(n->col, 1), "'%s' is not a member of '%s'", n->s->s, type_str(t));
        struct node x = *n;
        switch (d->kind) {
        case D_VALUE: return d->v;
        case D_VAR:
            if (!d->f->dep) return n->q ? call_value(ref_slot(&d->f->sv), a, k, n) : ref_slot(&d->f->sv);
            x.op = E_TSTATIC, x.p = d->f, x.p2 = NULL, x.ty = t, x.d = NULL;
            r = ref_slot(static_slot(&x, f));
            if (n->q) r = call_value(r, a, k, n), SP = a;
            return r;
        case D_FUNC:
            if (!n->q) return cpp_fun_of(d->fn);
            x.op = E_CALL, x.p = d->fn, x.q = 0, x.ty = t;
            call_site = &x;
            struct tenv *ft = te_part(te, c, d->fn->c);
            struct func *fn = pick(d->fn, a, k, ft ? ft : te, NULL);
            call_site = NULL;
            if (!fn) no_match(n, n->s->s, a, k);
            r = invoke(fn, fn->stat ? NILV : f->self, a, k, NULL, &x);
            SP = a;
            return raii ? cpp_temp(r) : r;
        }
        syntax_error(n->line, MAX(n->col, 1), "invalid use of '%s::%s'", type_str(t), n->s->s);
    }
    r = std_static(t, n->s, a, k, n->q);
    SP = a;
    if (r.t == T_TAGS) syntax_error(n->line, MAX(n->col, 1), "'%s' is not a member of '%s'", n->s->s, type_str(t));
    return r;
}

static val run_cast(struct node *n, struct frame *f) {
    struct type *t = n->ty->dep ? cpp_resolve(n->ty, f->te) : n->ty;
    val v = pv(n->a, f), w = follow(v);
    f->line = n->line;
    if (t->k == TY_VOID) return NILV;
    if (n->q == 2) {  // dynamic_cast
        struct type *u = t->narg ? t->arg[0] : NULL;
        if (!u || !u->c) return cpp_init(t, f->te, v);
        struct cls *c = cls_for(u, NULL);
        if (t->k == TY_PTR) {
            if (is_null(w)) return null_ptr(t);
            val o = load(w);
            if (o.t != T_OBJ || !derived(o.in->c, c) ||
                (c->ntp && hashed(u) != hashed(cpp_type_of(o)) && !base_type(o.in->c, o.in->te, u->c)))
                return null_ptr(t);
            return ptr_to(o, c);
        }
        if (w.t != T_OBJ || !derived(w.in->c, c)) throw_new("bad_cast", NULL);
        val r = ref_obj(w);
        r.x = (u16)(c->id + 1);
        return r;
    }
    if (t->k == TY_REF) {
        struct type *u = t->arg[0];
        if (t->rval) return v.t == T_REF ? rv(v) : v;  // static_cast<T&&>(x)
        if (w.t == T_OBJ && u->k == TY_NAME && u->c) {
            val r = v.t == T_REF && v.k != AT_ENT ? v : ref_obj(w);
            r.x = (u16)((u->c->id + 1) | (u->mut ? KONST : 0));
            return r;
        }
        return v.t == T_REF ? rset(v, rflags(v) & ~(u32)KONST) : v;
    }
    if (t->k == TY_PTR && DECAY(w)) w = (val){ .t = T_PTR, .k = AT_ELEM, .o = w.o };
    if (t->k == TY_PTR && w.t == T_PTR && w.o) {
        struct type *u = t->arg[0];
        if (u && bytes_at(w) &&
            (u->k == TY_PTR || (u->k == TY_NAME && !is_a(u, N_byte) && !(u->c && u->c->kind == C_ENUM))))
            return view_as(w, u);
        if (u && u->k == TY_NAME && u->c && u->c->kind != C_ENUM) {
            val o = load(w);
            if (o.t == T_OBJ) {
                w.x = (u16)(u->c->id + 1);
                return w;
            }
        } else if (n->q == 0 || n->q == 4 || (w.x & CLSID) || (u && u->k == TY_VOID)) {
            if (u && u->k == TY_PRIM && w.k == AT_ELEM && w.o->kind == K_ARR && w.a->h.ek && w.a->h.ek != u->tag)
                return same_bytes(w, u->tag);
            if (u && u->k == TY_PRIM && w.k == AT_SLOT && w.p->t != u->tag && w.p->t <= T_FLT) {
                struct arr *s = arr_new(A_ARRAY, u->tag, MAX(tag_size[w.p->t] / tag_size[u->tag], 1));
                if (w.p->t == T_F32) {
                    float x = (float)w.p->d;
                    memcpy(adata(s), &x, 4);
                } else memcpy(adata(s), &w.p->i, tag_size[w.p->t]);
                return (val){ .t = T_PTR, .k = AT_ELEM, .o = &s->h };
            }
            return w;
        }
    }
    // an address as a number
    if (t->k == TY_PRIM && (w.t == T_PTR || w.t == T_FUN) && t->tag != T_BOOL)
        return mk(t->tag,
            (i64)(size_t)w.o +
                (w.k == AT_ELEM ? w.n * (w.o->kind == K_STR ? 1 : MAX(w.a->h.ek ? tag_size[w.a->h.ek] : 16, 1)) : 0));
    if (t->k == TY_NAME && t->c && t->c->kind == C_ENUM && w.t <= T_FLT)
        return (val){ .t = T_I32, .x = (u16)(t->c->id + 1), .i = (i32)to_i(w) };
    val r = cpp_make(t, f->te, &v, 1, false);
    return raii && r.t >= T_STR ? cpp_temp(r) : r;
}

// operator new or delete of the class or of the program, with np parameters
static struct func *own_memory(struct type *t, const char *name, bool many, int np) {
    static bool none;
    static struct sym *known[4];
    if (none) return NULL;
    if (!known[0]) {
        const char *w[4] = { "operator new", "operator new[]", "operator delete", "operator delete[]" };
        for (int i = 0; i < 4; i++) known[i] = intern(w[i], (int)strlen(w[i]));
        none = true;
        for (int i = 0; i < 4 && none; i++) none = !pool_of(known[i]);
        for (int i = 0; i < nclasses && none; i++)
            for (struct func *g = classes[i]->m; g && none; g = g->next)
                none = strncmp(g->name->s, "operator new", 12) && strncmp(g->name->s, "operator delete", 15);
        if (none) return NULL;
    }
    int from = name[9] == 'n' ? 0 : 2;
    struct cls *c = t && t->k == TY_NAME && t->c && t->c->kind != C_ENUM ? cls_for(t, NULL) : NULL, *in;
    for (int i = from + many; i >= from; i--) {
        struct func *g = c ? find_named(c, known[i], &in) : NULL;
        for (; g; g = named_next(g->next, known[i]))
            if (g->np == np && g->body) return g;
        for (g = pool_of(known[i]); g; g = FN(g)->pool)
            if (g->np == np && g->body) return g;
    }
    return NULL;
}

static val run_new(struct node *n, struct frame *f) {
    struct type *t = n->ty->dep ? cpp_resolve(n->ty, f->te) : n->ty;
    val *a, v, room = NILV;
    struct func *own = own_memory(t, "operator new", n->c != NULL, n->a ? 2 : 1);
    if (UNLIKELY(own != NULL) && t->k != TY_AUTO && !sampling) {
        int al;
        val b[2] = { vsize((u64)type_size(t, &al) * (n->c ? (u64)MAX(to_i(EV(n->c, f)), 0) : 1)),
            n->a ? pv(n->a, f) : NILV };
        if (!n->a || cpp_fit(b[1], own->ps[1].ty, f->te) >= 0) {
            room = follow(fcall(cpp_fun_of(own), b, n->a ? 2 : 1));
            if (room.t != T_PTR || !room.o) return null_ptr(t);
            if (n->a && !n->c)
                n = &(struct node){ .op = n->op,
                    .q = n->q,
                    .slot = n->slot,
                    .line = n->line,
                    .col = n->col,
                    .lin = n->lin,
                    .b = n->b,
                    .ty = n->ty };
        }
    }
    if (n->c) {  // new T[n]
        i64 k = to_i(EV(n->c, f));
        f->line = n->line;
        if (n->b) {
            int m = cpp_args(n, f, &a);
            struct type *e = t, at = { .k = TY_ARR, .narg = 1, .arg = &e, .num = MAX(k, m) };
            v = cpp_make(&at, f->te, a, m, true);
            SP = a;
        } else {
            if (k > 0xFFFFFFF0ll || k < 0) throw_new(k < 0 ? "bad_array_new_length" : "bad_alloc", NULL);
            v = new_array(t, f->te, k, A_ARRAY);
        }
        return (val){ .t = T_PTR, .k = AT_ELEM, .o = v.o };
    }
    int k = cpp_args(n, f, &a);
    f->line = n->line;
    if (t->k == TY_AUTO && k) t = decayed(cpp_type_of(a[0]));
    v = cpp_own(cpp_make(t, f->te, a, k, n->q));
    SP = a;
    if (n->a) {  // new (place) T: into memory that is there
        val p = follow(pv(n->a, f));
        if (p.t == T_ARR) p = (val){ .t = T_PTR, .k = AT_ELEM, .o = p.o };
        if (p.t == T_PTR && p.o) return cpp_put_at(p, v);
    }
    if (room.t && (bytes_at(room) || load(room).t == T_OBJ)) return cpp_put_at(room, v);
    if (v.t >= T_STR && v.t != T_PTR && v.t != T_FUN && v.t != T_REF) {
        val p = ptr_to(v, v.t == T_OBJ ? v.in->c : NULL);
        p.n = 1;
        return p;
    }
    struct arr *b = arr_new(A_ARRAY, v.t <= T_FLT && !v.x ? v.t : 0, 1);
    aset(b, 0, v);
    return (val){ .t = T_PTR, .k = AT_ELEM, .o = &b->h };
}

void cpp_end_object(val p)  // delete p

{
    if (is_null(p)) return;
    if (p.k == AT_ELEM && p.o->kind == K_ARR) {
        if (raii) {
            val v = vA(p.a);
            if (!p.a->h.ek && p.a->n && cpp_ends(aget(p.a, 0))) cpp_destroy(v);
        }
        p.a->n = 0;
        return;
    }
    val o = load(p);
    if (o.t == T_OBJ && (p.x & CLSID)) {
        struct cls *st = classes[(p.x & CLSID) - 1];
        // without "virtual" only the part that the pointer knows ends
        if (st != o.in->c && part_off(o.in->c, st) >= 0 && !(CC(st)->dtor && CC(st)->dtor->virt)) {
            bool virt = false;
            for (int i = 0; i < CC(st)->nparts; i++)
                virt |= CC(CC(st)->parts[i].c)->dtor && CC(CC(st)->parts[i].c)->dtor->virt;
            for (struct func *f = st->m; f; f = f->next) virt |= f->dtor && f->virt;
            if (!virt) {
                if (!o.in->h.flag) o.in->h.flag = 1, destroy_part(o.in, st, true);
                return;
            }
        }
    }
    if (o.t >= T_STR && o.t != T_PTR) cpp_destroy(o);
}

val cpp_index(struct node *n, struct frame *f)  // a[i] as a place

{
    val at = pv(n->a, f);
    if (n->a->op != E_LOCAL) SP++[0] = at;
    val i = PV(n->b), a = follow(at), r;
    if (n->a->op != E_LOCAL) SP--;
    f->line = n->line;
    if (i.t == T_REF) {
        val x = follow(i);
        if (x.t < T_STR) i = x;
    }
    if (LIKELY(a.t == T_ARR && IS_INT(i)) && a.a->h.flag != A_BITS) {
        if (UNLIKELY(i.u >= a.a->n)) {
            if (sampling) return lib_sample(cpp_elem_type(a.a));
            if (i.u != a.a->n) bad_element(a.a, i);
        }
        if (!a.a->h.ek && i.u < a.a->n) {
            val *p = &((val *)adata(a.a))[i.u];
            if (p->t == T_REF) return *p;
        }
        r = ref_elem(a.a, (u32)i.u);
        if (UNLIKELY(at.t == T_REF && (rflags(at) & KONST))) r.x = KONST;
        return r;
    }
    if (a.t == T_OBJ) {
        if (user_op(E_INDEX, at, i, 2, &r)) return r;
    } else if (std_oper(E_INDEX, at, i, &r)) return r;
    syntax_error(n->line, 1, "no match for 'operator[]' (operand types are '%s' and '%s')", type_str(cpp_type_of(a)),
        type_str(cpp_type_of(i)));
}

static val fold(struct node *n, struct frame *f) {
    int k = pack_count(n, f), old = pack_i, op = n->q;
    val r = NILV, v;
    if (n->w) {  // from the left
        bool have = n->b != NULL;
        if (have) r = pv(n->b, f);
        for (int i = 0; i < k; i++) {
            pack_i = i;
            if (op == E_AND || op == E_OR) {
                bool b = have ? truthy(follow(r)) : op == E_AND;
                if (b == (op == E_OR)) break;
                r = vbool(truthy(EV(n->a, f))), have = true;
                continue;
            }
            v = pv(n->a, f);
            r = !have || op == E_COMMA ? v : cpp_oper2(op, r, v), have = true;
        }
        if (!have) r = op == E_AND ? vbool(true) : op == E_OR ? vbool(false) : NILV;
    } else if (op == E_AND || op == E_OR || op == E_COMMA) {
        r = op == E_AND ? vbool(true) : op == E_OR ? vbool(false) : NILV;
        for (int i = 0; i < k; i++) {
            pack_i = i;
            r = pv(n->a, f);
            if (op == E_COMMA) continue;
            r = vbool(truthy(follow(r)));
            if ((bool)r.i == (op == E_OR)) break;
        }
        pack_i = old;
        if (n->b && op != E_COMMA && (bool)truthy(r) == (op == E_AND)) r = vbool(truthy(EV(n->b, f)));
    } else {
        val *a = SP;
        for (int i = 0; i < k; i++) {
            pack_i = i;
            v = pv(n->a, f);
            *SP++ = v;
        }
        pack_i = old;
        bool have = n->b != NULL;
        if (have) r = pv(n->b, f);
        for (int i = k - 1; i >= 0; i--) r = have ? cpp_oper2(op, a[i], r) : a[i], have = true;
        SP = a;
    }
    pack_i = old;
    return r;
}

static val method_at(struct fun *me, val *a, int n)  // &C::f and &C::x, called with the object in front

{
    if (!n) bad_type("invalid use of a pointer to a member");
    val o = follow(a[0]);
    struct sym *s = (struct sym *)me->self.p;
    if (o.t == T_NAT && o.na->type == R_REFW) o = follow(o.na->a);
    if (o.t == T_PTR || (o.t == T_NAT && o.na->type != R_OPT)) o = follow(cpp_deref(o));
    struct cls *c = me->iface;
    if (o.t != T_OBJ || !derived(o.in->c, c)) bad_type("invalid use of a pointer to a member");
    if (me->m) {
        struct node site = { .op = E_NEW, .s = s, .line = cur_line() };
        struct func *f = cpp_method(
            o.in->c, o.in->c == c ? ref_obj(o) : rset(ref_obj(o), (u32)c->id + 1), &site, a + 1, n - 1, NULL);
        return invoke(f, o, a + 1, n - 1, NULL, NULL);
    }
    struct node x = { .op = E_FIELD, .s = s, .p2 = c, .line = cur_line() };
    val r = cpp_field(&x, a[0].t == T_REF && follow(a[0]).t == T_OBJ ? a[0] : ref_obj(o));
    return n > 1 ? cpp_assign(r, a[1]), r : r;
}

static val lib_method_at(struct fun *me, val *a, int n)  // &std::string::size

{
    struct sym *s = (struct sym *)me->self.p;
    if (!n) bad_type("invalid use of a pointer to a member");
    val at = a[0], o = follow(at);
    if (o.t == T_NAT && o.na->type == R_REFW) at = o.na->a, o = follow(at);
    if (o.t == T_PTR || (o.t == T_NAT && (o.na->type == R_UNIQUE || o.na->type == R_SHARED))) at = cpp_deref(o);
    if (s->id == N_first || s->id == N_second) {
        struct node x = { .op = E_FIELD, .s = s, .line = cur_line() };
        return cpp_field(&x, at);
    }
    return std_method(at, s, a + 1, n - 1, NULL);
}

static val bound_method(struct fun *me, val *a, int n)  // (object.*pointer)

{
    val v[32];
    v[0] = me->self.na->a;
    for (int i = 0; i < n && i < 31; i++) v[i + 1] = a[i];
    return fcall(me->self.na->b, v, n + 1);
}

static val std_function(struct fun *me, val *a, int n)  // ::toupper as a value

{
    return cpp_std_call(me->m, (int)me->self.i, a, n, (struct node *)me->iface, F);
}

// after a change of the field t: some have a number of bits, those of a union share their bytes
static void field_set(struct node *t, val r) {
    struct cls *c = t->p;
    if (!c || !c->lang || t->slot >= c->nf || t->slot < 0 || r.k != AT_SLOT) return;
    struct field *fd = &c->f[t->slot];
    if (fd->bits) *r.p = cut_bits(*r.p, fd->bits);
    if (!CC(c)->isunion) return;
    u64 raw = 0;
    val w = *r.p, *base = r.p - t->slot;
    bool some = w.t < T_STR;
    if (w.t == T_F32) {
        float y = (float)w.d;
        memcpy(&raw, &y, 4);
    } else if (some) raw = w.u;
    else if (w.t == T_ARR && w.a->h.ek && w.a->n * tag_size[w.a->h.ek] <= 8)
        memcpy(&raw, adata(w.a), w.a->n * tag_size[w.a->h.ek]), some = true;
    for (int i = 0; i < c->nf && some; i++) {
        val *q = &base[i];
        if (q == r.p || q->t >= T_STR) {
            if (q->t == T_ARR && q->a->h.ek && q->a->n * tag_size[q->a->h.ek] <= 8)
                memcpy(adata(q->a), &raw, q->a->n * tag_size[q->a->h.ek]);
            continue;
        }
        if (q->t == T_F32) {
            float y;
            memcpy(&y, &raw, 4);
            q->d = y;
        } else if (q->t == T_F64) q->u = raw;
        else *q = cast_num(mk(T_I64, (i64)raw), q->t);
    }
}

static void was_set(struct node *t, val r, struct frame *f)  // the place t got a new value

{
    if (t->op == E_FIELD || t->op == E_TFIELD) field_set(t, r);
    else if (t->op == E_INDEX && t->a->op == E_FIELD) {
        struct cls *c = t->a->p;
        // one of the bytes of a union
        if (c && c->lang && t->a->slot >= 0 && t->a->slot < c->nf && CC(c)->isunion) field_set(t->a, pv(t->a, f));
    }
}

static val op_place(struct node *n, struct frame *f)  // a += b, ++a: gives a reference

{
    val r = pv(n->a, f), v, x;
    int op = n->op;
    if (r.t != T_REF) {
        if (r.t < T_STR)
            syntax_error(n->line, MAX(n->col, 1),
                op == E_OPSET ? "lvalue required as left operand of assignment"
                              : "lvalue required as increment operand");
        r = ref_obj(r);
    }
    if (UNLIKELY(sampling)) return r;
    if (op == E_OPSET) {
        *SP++ = r;
        v = PV(n->b);
        SP--;
        f->line = n->line;
        val old = follow(r), w = follow(v);
        if (old.t >= T_STR || w.t >= T_STR || old.x || w.x) {
            if (cpp_oper(n->q << 8, r, v, &x)) return x.t == T_REF ? x : r;
            if (old.t < T_STR && w.t == T_OBJ) {
                bool ok;
                val c = cpp_conv_op(w, prim(old.t), &ok);
                if (ok) return store(r, arith(n->q, old, c)), r;
            }
        }
        x = arith(n->q, old, w);
        if (old.t == T_STR) cpp_assign(r, x);
        else store(r, x);
        if (n->a->op != E_LOCAL) was_set(n->a, r, f);
        return r;
    }
    f->line = n->line;
    val old = follow(r);
    bool inc = op == E_INCPRE || op == E_INCPOST, post = op >= E_INCPOST;
    if (!IS_NUM(old)) {
        if (cpp_oper(op, r, NILV, &x)) return x;
        syntax_error(n->line, MAX(n->col, 1), "no match for 'operator%s' (operand type is '%s')", inc ? "++" : "--",
            type_str(cpp_type_of(old)));
    }
    v = old;
    if (IS_FLT(v)) v.d += inc ? 1 : -1;
    else v = cast_num(mk(T_I64, v.i + (inc ? 1 : -1)), v.t);
    store(r, v);
    if (n->a->op != E_LOCAL) was_set(n->a, r, f);
    return post ? old : r;
}

static val cpp_place(struct node *n, struct frame *f)  // everything that run.c does not know as a place

{
    val a, r;
    switch (n->op) {
    case E_THIS: {
        val s = f->self;
        if (s.t == T_REF) s = follow(s);
        struct func *fn = f->fn;
        for (struct frame *g = f; g && fn && !fn->c; g = g->up) fn = g->fn;  // inside of a lambda
        struct cls *c = fn && fn->c && fn->c->kind != C_SPACE && s.t == T_OBJ && part_off(s.in->c, fn->c) >= 0 ? fn->c
            : s.t == T_OBJ                                                                                     ? s.in->c
                                                                                                               : NULL;
        u16 x = c ? (u16)(c->id + 1) : 0;
        if (fn && fn->isconst) x |= KONST;
        if (n->q) return (val){ .t = T_REF, .k = AT_OBJ, .x = x, .o = s.o };
        return (val){ .t = T_PTR, .k = AT_OBJ, .x = x, .o = s.o };
    }
    case E_DEREF:
        a = pv(n->a, f), r = follow(a);
        if (r.t == T_PTR && r.k == AT_OBJ && r.o && r.o->kind != K_ENT) {
            r.t = T_REF, r.n = 0;
            return r;
        }
        f->line = n->line;
        if (n->q) {  // the "->" in front of a member
            static struct sym *arrow;
            if (!arrow) arrow = intern("operator->", 10);
            while (r.t == T_OBJ && has_method(r, arrow)) r = follow(user_call(a, arrow, NULL, 0)), a = r;
            if (r.t == T_OBJ)
                syntax_error(n->line, MAX(n->col, 1), "base operand of '->' has non-pointer type '%s'",
                    type_str(cpp_type_of(r)));
        }
        if (r.t == T_OBJ) {
            val x = user_call(a, op_sym(E_DEREF), NULL, 0);
            if (x.t != T_TAGS) return x;
        }
        return cpp_deref(a);
    case E_TSTATIC: return ref_slot(static_slot(n, f));
    case E_MFIELD: {
        val s = f->self;
        if (s.t == T_REF) s = follow(s);
        if (n->p2 != s.in->c) {
            struct cls *c = n->p;
            struct field *fd = &c->f[n->slot];
            n->v = vint(part_off(s.in->c, fd->c) + n->slot - part_off(c, fd->c)), n->p2 = s.in->c;
        }
        val *p = &s.in->f[n->v.i];
        return p->t == T_REF ? *p : ref_slot(p);
    }
    case E_PACK: {
        val l = follow(ev(n->a, f));
        if (l.t != T_ARR || pack_i < 0 || pack_i >= (int)l.a->n)
            syntax_error(n->line, 1, "parameter packs not expanded with '...'");
        r = aget(l.a, (u32)pack_i);
        return r.t == T_REF ? r : ref_elem(l.a, (u32)pack_i);
    }
    case E_COND: return cpp_choose(n, f);
    case E_COMMA: ev(n->a, f); return pv(n->b, f);
    case E_SET: return cpp_set(n, f);
    case E_OPSET:
    case E_INCPRE:
    case E_DECPRE:
    case E_INCPOST:
    case E_DECPOST: return op_place(n, f);
    case E_CAST: return run_cast(n, f);
    case E_MOVE:
        a = pv(n->a, f);
        if (n->q) {  // std::forward<T>(x)
            struct type *t = cpp_resolve(n->ty, f->te);
            return t->k == TY_REF && !t->rval ? lv(a) : rv(a);
        }
        return rv(a);
    case E_LIST: return new_list(n, f);
    case E_MAKE: {
        val *b;
        int k = cpp_args(n, f, &b);
        f->line = n->line;
        r = cpp_make(n->ty, f->te, b, k, n->q);
        SP = b;
        return raii ? cpp_temp(r) : r;
    }
    case E_SCALL: {
        val *b;
        int k = cpp_args(n, f, &b);
        f->line = n->line;
        r = cpp_std_call((int)n->v.i, n->q, b, k, n, f);
        SP = b;
        return raii && r.t >= T_STR && r.t != T_REF ? cpp_temp(r) : r;
    }
    case E_SVAL: return static_value(n, f);
    case E_SUPER: {
        val *b;
        a = pv(n->a, f);
        int k = cpp_args(n, f, &b);
        f->line = n->line;
        struct node *site = call_site;
        call_site = n;
        struct func *fn = pick(n->p, b, k, f->te, NULL);
        call_site = site;
        if (!fn) fn = ((struct func *)n->p)->body && ((struct func *)n->p)->np == k ? n->p : NULL;
        if (!fn) no_match(n, n->s->s, b, k);
        r = invoke(fn, fn->stat ? NILV : follow(a), b, k, NULL, n);
        SP = b;
        return raii ? cpp_temp(r) : r;
    }
    case E_MACCESS: {
        a = pv(n->a, f), r = follow(pv(n->b, f));
        f->line = n->line;
        if (r.t != T_FUN)
            syntax_error(n->line, MAX(n->col, 1), "'%s' cannot be used as a member pointer", type_str(cpp_type_of(r)));
        if (!r.f->m) return r.f->nat(r.f, &a, 1);
        struct nat *b = nat_new(R_NONE);
        b->a = a, b->b = r;
        return vobj(T_FUN, fun_nat(bound_method, 0, vobj(T_NAT, b)));
    }
    case E_SETN: {  // .name = value
        struct ent *e = gc_new(K_ENT, sizeof *e);
        e->k = (val){ .t = T_TYPE, .p = (val *)n->s }, e->v = pv(n->a, f);
        return vobj(T_ENT, e);
    }
    case E_TEMP: {
        int nc = nclean;
        r = pv(n->a, f);
        if (nclean > nc) {
            if (r.t == T_REF && follow(r).t < T_STR) r = follow(r);
            clean_keep(nc, r);
        }
        return r;
    }
    case E_FOLD: return fold(n, f);
    case E_FIELD: return cpp_field(n, pv(n->a, f));
    }
    return ev(n, f);
}

val cpp_field(struct node *n, val at)  // the member n->s of the object at

{
    val a = at.t == T_REF ? follow(at) : at, r;
    u32 fl = at.t == T_REF ? rflags(at) & (KONST | RV) : RV;
    if (a.t == T_OBJ) {
        struct cls *c = a.in->c, *st = n->p2;
        if (c != n->p) {
            u32 id = at.t == T_REF ? rflags(at) & CLSID : 0;
            if (n->ty) st = cls_for(cpp_resolve(n->ty, F ? F->te : NULL), NULL);  // x.Base::field
            else if (!st || part_off(c, st) < 0) st = id && part_off(c, classes[id - 1]) >= 0 ? classes[id - 1] : c;
            int i = field_index(st, n->s);
            if (i < 0) {
                struct dcl *d = find_member(st, n->s);
                if (d && d->kind == D_VAR && !d->f->dep) return ref_slot(&d->f->sv);
                if (d && d->kind == D_VAR) {
                    struct node x = { .op = E_TSTATIC, .p = d->f, .ty = cpp_type_of(a), .line = n->line };
                    return ref_slot(static_slot(&x, F));
                }
                if (d && d->kind == D_VALUE) return d->v;
                if (d && d->kind == D_FUNC)
                    syntax_error(n->line, MAX(n->col, 1), "invalid use of non-static member function '%s'", n->s->s);
                syntax_error(
                    n->line, MAX(n->col, 1), "'%s' has no member named '%s'", type_str(cpp_type_of(a)), n->s->s);
            }
            struct field *fd = &st->f[i];
            if (st != c) i = part_off(c, fd->c) + i - part_off(st, fd->c);
            if (fd->priv && F && !CC(fd->c)->ptr) {
                struct func *me = F->fn;
                for (struct frame *g = F; g && me && !me->c; g = g->up) me = g->fn;
                if (me && me->c && me->c->kind == C_SPACE && !me->c->lib && !(FN(me) && FN(me)->friend_))
                    syntax_error(n->line, MAX(n->col, 1), "'%s %s::%s' is private within this context",
                        type_str(fd->ty), fd->c->name->s, n->s->s);
            }
            n->slot = i, n->p = c, n->p2 = st;
        }
        val *p = &a.in->f[n->slot];
        if (p->t == T_REF) return *p;
        r = ref_slot(p);
        r.x = (u16)fl;
        return r;
    }
    if (a.t == T_ARR && a.a->h.flag == A_TUPLE && a.a->n && !a.a->h.ek) {
        int i = n->s->id == N_first ? 0 : n->s->id == N_second ? 1 : -1;
        if (i >= 0 && i < (int)a.a->n) {
            val *p = &((val *)adata(a.a))[i];
            return p->t == T_REF ? *p : rset(ref_slot(p), fl);
        }
    }
    if (a.t == T_ENT && (n->s->id == N_first || n->s->id == N_second)) {
        val *p = n->s->id == N_first ? &a.e->k : &a.e->v;
        return p->t == T_REF ? *p : rset(ent_ref(a.e, p == &a.e->k), fl | (p == &a.e->k ? KONST : 0));
    }
    r = std_attr(at, n->s);
    if (r.t == T_TAGS)
        syntax_error(n->line, MAX(n->col, 1), "'%s' has no member named '%s'", type_str(cpp_type_of(a)), n->s->s);
    return r;
}

// ---- cond ? a : b: the type depends on both -----------------------------------------------------
// what an expression gives, as far as it can be seen; NULL: only by trying it
static struct type *quick_type(struct node *n, struct frame *f) {
    struct type *a, *b;
    switch (n->op) {
    case E_CONST: return is_cstr(n->v) ? ptr_type(prim(T_CHAR)) : cpp_type_of(n->v);
    case E_LOCAL: return f->fp[n->slot].t ? decayed(cpp_type_of(f->fp[n->slot])) : NULL;
    case E_CAP: return f->clo ? decayed(cpp_type_of(f->clo->cap[n->slot])) : NULL;
    case E_LT:
    case E_LE:
    case E_GT:
    case E_GE:
    case E_EQ:
    case E_NE:
    case E_AND:
    case E_OR:
    case E_NOT: return prim(T_BOOL);
    case E_CAST:
    case E_MAKE:
        return n->ty && !(n->ty->k == TY_NAME && n->ty->c && n->ty->c->ntp && !n->ty->narg)
            ? decayed(cpp_resolve(n->ty, f->te))
            : NULL;
    case E_NEG:
    case E_POS:
    case E_BNOT:
        a = quick_type(n->a, f);
        return a && a->k == TY_PRIM ? prim(a->tag < T_I32 || a->tag == T_U8 || a->tag == T_U16 ? T_I32 : a->tag) : NULL;
    case E_ADD:
    case E_SUB:
    case E_MUL:
    case E_DIV:
    case E_MOD:
    case E_BAND:
    case E_BOR:
    case E_BXOR:
    case E_SHL:
    case E_SHR:
        a = quick_type(n->a, f), b = quick_type(n->b, f);
        if (!a || !b || a->k != TY_PRIM || b->k != TY_PRIM) return NULL;
        return prim(arith(E_MUL, mk(a->tag, 0), mk(n->op == E_SHL || n->op == E_SHR ? T_BOOL : b->tag, 0)).t);
    case E_CALL: {
        struct func *fn = n->p;
        return fn && n->q && !fn->gen && fn->ret ? decayed(fn->ret) : NULL;
    }
    }
    return NULL;
}

val cpp_choose(struct node *n, struct frame *f) {
    bool first = truthy(EV(n->a, f));
    struct node *x = first ? n->b : n->c, *y = first ? n->c : n->b;
    if (x->op == E_THROW) return ev(x, f);
    val v = pv(x, f), w = follow(v);
    if (y->op == E_THROW || UNLIKELY(sampling) || (w.t > T_FLT && !is_cstr(w) && w.t != T_NAT) || w.t == T_NIL)
        return v;
    int bit = first ? 1 : 2;
    if (!(n->q & bit) || n->v.p != (val *)f->te) {
        struct type *t = quick_type(y, f);
        if (!t) {
            bool ok, was = sampling;
            sampling = true;
            val z = cpp_trial(y, f, &ok);
            sampling = was;
            if (ok && follow(z).t != T_NIL) t = decayed(cpp_type_of(z));
        }
        if (n->v.p != (val *)f->te) n->q = 0;
        n->v.p = (val *)f->te, n->q |= (u8)bit;
        if (first) n->p = t;
        else n->p2 = t;
    }
    struct type *t = first ? n->p : n->p2;
    if (!t || t->k == TY_VOID) return v;
    if (w.t <= T_FLT) {
        if (t->k == TY_PRIM) {
            if (t->tag == w.t) return v;
            int to = arith(E_ADD, mk(w.t, 0), mk(t->tag, 0)).t;
            return to == w.t ? w : cast_num(w, to);
        }
        if (t->k == TY_PTR && w.t == T_I32 && !w.i) return null_ptr(t);
    }
    if (t->k != TY_NAME || is_a(t, N_nullptr_t) || (t->c && t->c->kind == C_ENUM) || cpp_fit(v, t, f->te) < 0 ||
        (w.t == T_NAT && std_fit(w, t) == 0))
        return v;
    return cpp_init(t, f->te, v);
}

static struct node *pack_in(struct node *n)  // the parameter pack inside of an expression

{
    if (!n || n->op == E_PACK) return n;
    struct node *r = pack_in(n->a);
    if (!r) r = pack_in(n->b);
    return r ? r : pack_in(n->c);
}

static val copy_pack(val v, bool copy, struct node *init, struct frame *f) {
    struct arr *r = arr_new(A_PACK, 0, v.a->n);
    int old = pack_i;
    for (u32 i = 0; i < v.a->n; i++) {
        val x = aget(v.a, i);
        if (init) pack_i = (int)i, x = pv(init, f);
        else if (x.t != T_REF && x.t >= T_STR && x.t != T_PTR) x = ref_obj(x);
        ((val *)adata(r))[i] = copy ? cpp_own(cpp_take(x)) : x;
    }
    pack_i = old;
    return vA(r);
}

val cpp_lambda(struct node *n, struct frame *f) {
    struct func *fn = n->p;
    struct fun *c = gc_new(K_FUN, sizeof *c + fn->ncap * sizeof(val));
    c->fn = fn, c->self = fn->selfref ? cpp_copy(follow(f->self)) : f->self, c->te = f->te, c->ncap = fn->ncap;
    *SP++ = vobj(T_FUN, c);
    for (int i = 0; i < fn->ncap; i++) {
        struct capture *p = &fn->cap[i];
        if (p->init) {  // [name = value]
            struct node *k = pack_in(p->init);
            val l = k ? follow(ev(k->a, f)) : NILV;
            if (l.t == T_ARR && l.a->h.flag == A_PACK && pack_i < 0) {
                c->cap[i] = copy_pack(l, !p->byref, p->init, f);
                continue;
            }
            val v = pv(p->init, f);
            c->cap[i] = p->byref ? lv(v) : cpp_own(cpp_init(NULL, f->te, v));
            continue;
        }
        val *s = p->fromcap ? &f->clo->cap[p->from] : &f->fp[p->from], v = follow(*s);
        if (p->byref) c->cap[i] = s->t == T_REF ? *s : ref_slot(s);
        else c->cap[i] = v.t == T_ARR && v.a->h.flag == A_PACK ? copy_pack(v, true, NULL, f) : cpp_copy(v);
    }
    SP--;
    closure_seen(c);
    return cpp_temp(vobj(T_FUN, c));
}

val cpp_try(struct node *n, struct frame *f) {
    struct handler h, g;
    int pk = pack_i, nc;
    val r;
    h.up = H, h.f = f, h.sp = SP, h.nclean = nclean;
    if (!setjmp(h.jb)) {
        H = &h;
        r = ev(n->a, f);
        H = h.up;
        return r;
    }
    F = f, SP = h.sp, f->ctl = 0, pack_i = pk;
    struct node *c = n->b;
    while (c && c->q && !cpp_catches(h.exc, *(struct type **)c->p, f->te)) c = c->next;
    if (!c) throw_val(h.exc);
    val exc = h.exc, old = cpp_exc;
    *SP++ = exc;
    nc = nclean;
    g.up = H, g.f = f, g.sp = SP, g.nclean = nclean;
    if (setjmp(g.jb)) {  // the handler ends with an exception, perhaps the same one
        cpp_exc = old, F = f, SP = h.sp;
        if (raii && g.exc.o != exc.o && exc.t >= T_STR && cpp_ends(exc)) cpp_destroy(exc);
        throw_val(g.exc);
    }
    H = &g;
    cpp_exc = exc;
    if (c->slot >= 0) {
        struct type *t = c->q ? cpp_resolve(*(struct type **)c->p, f->te) : NULL;
        if (t && t->k == TY_REF) t = t->arg[0];
        if (c->w && exc.t >= T_STR && exc.t < T_REF) {
            f->fp[c->slot] = ref_obj(exc);
            if (t && t->k == TY_NAME && t->c && exc.t == T_OBJ) f->fp[c->slot].x = (u16)(t->c->id + 1);
        } else {
            f->fp[c->slot] = exc.t >= T_STR && exc.t < T_REF ? cpp_init(t, f->te, ref_obj(exc)) : exc;
            if (raii && cpp_ends(f->fp[c->slot])) clean_add(&f->fp[c->slot], NILV);
        }
    }
    r = ev(c->a, f);
    H = g.up, cpp_exc = old, SP = h.sp;
    if (nclean > nc) clean_keep(nc, f->ctl == CTL_RETURN ? f->ret : r);
    if (raii && exc.t >= T_STR && cpp_ends(exc)) cpp_destroy(exc);
    return r;
}

static val cpp_attr(val o, struct sym *s) {
    o = follow(o);
    if (o.t == T_OBJ) {
        struct dcl *d = find_member(o.in->c, s);
        if (d && d->kind == D_VAR && !d->f->dep) return d->f->sv;
        if (d && d->kind == D_VAR) {
            struct node x = { .op = E_TSTATIC, .p = d->f, .ty = cpp_type_of(o), .line = cur_line() };
            return *static_slot(&x, F);
        }
        if (d && d->kind == D_VALUE) return d->v;
        return NOVAL;
    }
    val r = std_attr(o, s);
    return r.t == T_REF ? follow(r) : r;
}

// ---- statements that run.c leaves to the language -----------------------------------------------
val cpp_decl(struct node *n, struct frame *f) {
    struct type *t = n->ty;
    int nc = nclean;
    val v;
    f->line = n->line;
    if (!n->a) v = cpp_dflt(t, f->te);
    else if (n->a->op == E_CONST)
        v = !t ? n->a->v : t->k == TY_PRIM && n->a->v.t == t->tag ? n->a->v : cpp_init(t, f->te, n->a->v);
    else {
        // left by another variable; a closure in the first value would follow it
        if (UNLIKELY(f->fp[n->slot].t == T_REF)) f->fp[n->slot] = NILV;
        v = pv(n->a, f);
        if (n->w) {
            if (v.t == T_REF) v = cpp_take(v);
        } else if (t && t->k == TY_PRIM) {
            val w = follow(v);
            if (LIKELY(w.t == t->tag)) v = w, v.x = 0;
            else v = cpp_init(t, f->te, w);
        } else v = cpp_init(t, f->te, v);
    }
    if (UNLIKELY(raii)) {
        cpp_own(v);
        if (nclean > nc) {  // a reference into a temporary value keeps it
            bool keep = v.t == T_REF && t && t->k == TY_REF;
            f->fp[n->slot] = v;
            if (keep) nc = nclean;
            else clean_keep(nc, v);
        }
        f->fp[n->slot] = v;
        if (v.t >= T_STR && v.t != T_REF && v.t != T_PTR && cpp_ends(v)) clean_add(&f->fp[n->slot], NILV);
        return NILV;
    }
    f->fp[n->slot] = v;
    return NILV;
}

void cpp_assign(val r, val v) {
    if (r.t != T_REF) {
        if (r.t < T_STR) bad_type("lvalue required as left operand of assignment");
        r = ref_obj(r);
    }
    val old = load(r);
    if (old.t == T_REF) {
        cpp_assign(old, v);
        return;
    }
    if (old.t < T_STR && old.t != T_NIL) {
        val w = follow(v);
        if (w.t < T_STR && w.t != T_NIL) {
            if (r.k == AT_SLOT && w.t == old.t) w.x = old.x, *r.p = w;
            else store(r, w);
        } else if (old.x) store(r, cpp_init(classes[old.x - 1]->self, NULL, v));
        else store(r, cpp_init(prim(old.t), NULL, v));
        return;
    }
    switch (old.t) {
    case T_OBJ: {
        val w = follow(v);
        struct ccls *c = CC(old.in->c);
        if (w.t == T_ARR && w.a->h.flag == A_BRACE && !find_named(old.in->c, op_sym(E_SET), &(struct cls *){ NULL }))
            v = cpp_init(cpp_type_of(old), NULL, v), w = v;
        struct cls *in;
        struct func *f = find_named(old.in->c, op_sym(E_SET), &in);
        if (f && in == old.in->c) {
            struct func *l[32];
            int k = 0;
            for (; f && k < 32; f = named_next(f->next, op_sym(E_SET)))
                if (!f->dflt) l[k++] = f;
            f = best_of(l, k, &v, 1, old.in->te);
            if (f) {
                meth(old, f, &v, 1);
                return;
            }
        }
        if (w.t != T_OBJ || w.in->c != old.in->c) {
            if (cpp_fit(v, cpp_type_of(old), NULL) < 0) {  // std::function that holds an object
                v = cpp_take(v);
                goto put;
            }
            val x = cpp_init(cpp_type_of(old), NULL, v);
            if (raii && x.o != w.o) cpp_temp(x);
            cpp_assign(r, x);
            return;
        }
        if (w.o == old.o) return;
        if (c->assign && c->assign->deleted)
            bad_type("use of deleted function '%s& %s::operator=(const %s&)'", old.in->c->name->s, old.in->c->name->s,
                old.in->c->name->s);
        bool move = is_rv(v);
        struct cls *k = old.in->c;
        for (int i = 0; i < c->nbases; i++) {  // a base with an operator of its own
            struct cls *b = c->bases[i].c;
            struct func *g = b ? named_next(b->m, op_sym(E_SET)) : NULL;
            if (g && !g->dflt && !g->deleted) {
                val q = ref_obj(w);
                q.x = (u16)(b->id + 1);
                if (move) q = rv(q);
                meth(old, g, &q, 1);
            }
        }
        for (int i = 0; i < k->nf; i++) {
            val *p = &old.in->f[i], q = w.in->f[i];
            if (c->nbases && k->f[i].c != k && named_next(k->f[i].c->m, op_sym(E_SET)) &&
                !named_next(k->f[i].c->m, op_sym(E_SET))->dflt)
                continue;
            if (p->t < T_STR && q.t < T_STR && p->t) *p = q;
            else if (p->t == T_REF)
                bad_type("use of deleted function '%s::operator=': non-static reference member '%s'", k->name->s,
                    k->f[i].name->s);
            else if (q.t < T_STR || q.t == T_PTR) {
                if (p->t >= T_STR && p->t != T_PTR && raii && cpp_ends(*p)) cpp_destroy(*p);
                *p = q;
            } else {
                val s = ref_slot(&w.in->f[i]);
                if (p->t == T_NIL) *p = move ? cpp_moved(q) : cpp_copy(q);
                else if (p->t == T_ARR && p->a->h.flag == A_ARRAY) std_assign(*p, q, move);
                else cpp_assign(ref_slot(p), move ? rv(s) : s);
            }
        }
        return;
    }
    case T_PTR: {
        val x = follow(v);
        if (x.t == T_ARR) x = (val){ .t = T_PTR, .k = AT_ELEM, .o = x.o };
        if (is_null(x) || (x.t == T_I32 && !x.i) || (x.t == T_ARR)) x = (val){ .t = T_PTR, .k = AT_SLOT };
        if (x.t == T_OBJ) x = cpp_init(cpp_type_of(old), NULL, v);
        if (x.t == T_PTR && (old.x & CLSID) && (!x.o || x.k != AT_ENT)) x.x = (u16)((x.x & ~CLSID) | (old.x & CLSID));
        else if (x.t < T_STR)
            bad_type("invalid conversion from '%s' to '%s'", type_str(cpp_type_of(x)), type_str(cpp_type_of(old)));
        v = x;
        break;
    }
    case T_NIL:
    case T_FUN:
    case T_TYPE: v = cpp_take(v); break;
    default: {
        val w = follow(v);
        if (old.t == T_NAT && w.t == T_FUN) {
            v = cpp_take(v);
            break;
        }
        std_assign(old, v, is_rv(v));
        return;
    }
    }

put:
    if (raii && (old.t == T_FUN || old.t == T_OBJ) && cpp_ends(old)) cpp_destroy(old);
    switch (r.k) {
    case AT_SLOT: *r.p = v; break;
    case AT_ELEM: aset(r.a, r.n, v); break;
    case AT_ENT: *(r.x ? &r.e->k : &r.e->v) = v; break;
    default: bad_type("this value cannot be changed");
    }
}

val cpp_set(struct node *n, struct frame *f) {
    struct node *t = n->a;
    val v, r;
    if (t->op == E_LOCAL) {
        val *p = &f->fp[t->slot];
        if (p->t < T_STR && p->t) {
            v = PV(n->b);
            if (v.t == T_REF) v = follow(v);
            p = &f->fp[t->slot];
            if (LIKELY(v.t == p->t)) {
                v.x = p->x;
                *p = v;
                return v.t < T_STR ? ref_slot(p) : v;
            }
            f->line = n->line;
            cpp_assign(ref_slot(p), v);
            return ref_slot(p);
        }
    }
    v = pv(n->b, f);
    *SP++ = v;
    r = pv(t, f);
    SP--;
    f->line = n->line;
    if (raii && r.t != T_REF && r.t >= T_STR) r = ref_obj(r);
    if (UNLIKELY(sampling)) return r;
    cpp_assign(r, v);
    if (t->op != E_LOCAL) was_set(t, r, f);
    return r;
}

val cpp_return(struct node *n, struct frame *f) {
    struct node *a = n->a;
    struct func *fn = f->fn;
    val v = NILV;
    int nc = nclean;
    if (a) {
        struct type *t = fn->ret;
        if (LIKELY(t && t->k == TY_PRIM)) {
            v = EV(a, f);
            f->line = n->line;
            if (LIKELY(v.t == t->tag)) v.x = 0;
            else v = cpp_init(t, f->te, v);
        } else if (fn->retref) {
            v = pv(a, f);
            // decltype(auto)
            if (t && t->k == TY_AUTO && a->op == E_LOCAL && a->col != -1 && f->fp[a->slot].t != T_REF)
                v = cpp_moved(follow(v));
            else if (t && t->k == TY_REF) v = bind_ref(t->dep ? cpp_resolve(t, f->te) : t, f->te, v);
            // a parameter that was bound to a temporary value, which lives longer than this call
            if (v.t == T_REF && v.k == AT_SLOT && v.p >= f->fp && v.p < f->fp + fn->nslots) {
                val x = *v.p;
                v = x.t >= T_STR && x.t != T_PTR && x.t != T_REF ? rset(ref_obj(x), rflags(v)) : x;
            }
            cpp_own(v);
        } else {
            val *p = a->op == E_LOCAL ? &f->fp[a->slot] : NULL;
            // a variable of the function: itself, or what it holds
            if (p && p->t >= T_STR && p->t != T_REF && p->t != T_PTR && !DECAY(*p)) {
                bool loud = p->t == T_OBJ && CC(p->in->c)->loud;
                f->line = n->line;
                if (n->w || (!loud && !raii)) v = *p;
                else v = rv(ref_slot(p));
                if (t && t->k == TY_NAME && t->dep) t = cpp_resolve(t, f->te);
                if (!t || t->k == TY_AUTO) v = cpp_take(v);
                else if (v.t != T_REF &&
                    ((t->k == TY_NAME && t->c && v.t == T_OBJ && v.in->c == (t->inst ? t->inst : t->c)) ||
                        (t->k == TY_NAME && !t->c && std_fit(v, t) == 0))) {
                } else v = cpp_init(t, f->te, v.t == T_REF ? v : rv(ref_slot(p)));
            } else {
                v = pv(a, f);
                f->line = n->line;
                v = cpp_init(t, f->te, v);
                cpp_own(v);
            }
        }
        if (UNLIKELY(nclean > nc)) clean_keep(nc, v);
    }
    f->ret = v, f->label = NULL, f->ctl = CTL_RETURN;
    return NILV;
}

static bool take_apart(struct node *n, struct frame *f, val v)  // [a, b] = v

{
    val o = follow(v);
    struct node *b = n->b;
    int i = 0;
    switch (o.t) {
    case T_ARR:
        if ((int)o.a->n != n->slot)
            syntax_error(n->line, 1, "%d names provided for structured binding, but '%s' has %u elements", n->slot,
                type_str(cpp_type_of(o)), o.a->n);
        for (; b; b = b->next, i++) {
            val x = o.a->h.ek ? NILV : ((val *)adata(o.a))[i];
            f->fp[b->slot] = x.t == T_REF ? x : ref_elem(o.a, (u32)i);
        }
        return true;
    case T_ENT:
        f->fp[b->slot] = ent_ref(o.e, true);
        if (b->next) f->fp[b->next->slot] = ent_ref(o.e, false);
        return true;
    case T_OBJ:
        if (o.in->c->nf != n->slot) {
            val x = user_call(v, intern("get", 3), NULL, 0);
            (void)x;
            syntax_error(n->line, 1, "%d names provided for structured binding, but '%s' has %d fields", n->slot,
                type_str(cpp_type_of(o)), o.in->c->nf);
        }
        for (; b; b = b->next, i++) f->fp[b->slot] = o.in->f[i].t == T_REF ? o.in->f[i] : ref_slot(&o.in->f[i]);
        return true;
    }
    for (; b; b = b->next, i++) {
        static const char *const names[] = { "first", "second", "third" };
        val x = std_attr(o, intern(names[MIN(i, 2)], (int)strlen(names[MIN(i, 2)])));
        if (x.t == T_TAGS) return false;
        f->fp[b->slot] = x;
    }
    return true;
}

static val run_bindings(struct node *n, struct frame *f) {
    int nc = nclean;
    val v = pv(n->a, f);
    f->line = n->line;
    if (n->q) v = v.t == T_REF ? v : cpp_own(v);
    else {
        val w = follow(v);
        v = DECAY(w) ? cpp_copy(w) : w.t == T_ENT ? std_copy(w) : cpp_take(v);
    }
    if (raii && nclean > nc) clean_keep(nc, v);
    f->fp[n->slot] = v;
    if (raii && v.t >= T_STR && v.t != T_REF && cpp_ends(v)) clean_add(&f->fp[n->slot], NILV);
    if (!take_apart(n->c, f, v)) syntax_error(n->line, 1, "cannot decompose '%s'", type_str(cpp_type_of(v)));
    return NILV;
}

#define LOOP_CTL()                                                                   \
    if (UNLIKELY(--budget < 0)) thr_yield();                                         \
    if (UNLIKELY(nclean > nc)) clean_keep(nc, f->ctl == CTL_RETURN ? f->ret : NILV); \
    if (UNLIKELY(f->ctl)) {                                                          \
        if (f->ctl == CTL_BREAK && !f->label) {                                      \
            f->ctl = 0;                                                              \
            break;                                                                   \
        }                                                                            \
        if (f->ctl != CTL_CONTINUE) break;                                           \
        f->ctl = 0;                                                                  \
    }

static inline void each_item(struct node *n, struct frame *f, val x) {
    if (n->c) {
        if (!n->c->q) x = cpp_take(x);
        f->fp[n->slot] = x;
        take_apart(n->c->c, f, x);
    } else if (n->q)
        f->fp[n->slot] = n->ty && !(x.t == T_REF && n->ty->arg[0]->k == TY_AUTO && !n->ty->arg[0]->mut)
            ? bind_ref(n->ty->dep ? cpp_resolve(n->ty, f->te) : n->ty, f->te, x)
            : lv(x);
    else {
        val w = x.t == T_REF ? load(x) : x;
        if (w.t < T_STR && (!n->ty || (n->ty->k == TY_PRIM && n->ty->tag == w.t))) f->fp[n->slot] = w;
        else {
            w = cpp_init(n->ty, f->te, x);
            f->fp[n->slot] = w;
            if (raii && cpp_ends(w)) cpp_own(w), clean_add(&f->fp[n->slot], NILV);
        }
    }
}

val cpp_each(struct node *n, struct frame *f)  // for (x : range)

{
    int all = nclean;
    val src = pv(n->a, f), s;
    f->line = n->line;
    s = follow(src);
    if (s.t == T_ARR && s.a->h.flag == A_BRACE) src = cpp_temp(std_init(NULL, s)), s = src;
    *SP++ = src;
    int nc = nclean;
    if (s.t == T_ARR || s.t == T_STR) {
        for (u32 i = 0; i < (s.t == T_ARR ? s.a->n : s.s->len); i++) {
            val x = (val){ .t = T_REF, .k = AT_ELEM, .n = i, .o = s.o };
            if (s.t == T_ARR && !s.a->h.ek) {
                val *p = &((val *)adata(s.a))[i];
                if (p->t == T_REF) x = *p;
            }
            each_item(n, f, x);
            ev(n->d, f);
            LOOP_CTL()
        }
    } else if (s.t == T_MAP) {
        struct ent *e = map_first(s.m);
        for (; e; e = e->next) {
            val x = s.m->set || s.m->kind == M_LIST ? ent_ref(e, true) : ref_obj(vobj(T_ENT, e));
            if (s.m->set && x.t == T_REF) x = rset(x, rflags(x) | KONST);
            each_item(n, f, x);
            ev(n->d, f);
            LOOP_CTL()
        }
    } else if (s.t == T_IT) {
        val x;
        s = vI(iter_copy(s.it));
        while (iter_next(s.it, &x)) {
            each_item(n, f, x);
            ev(n->d, f);
            LOOP_CTL()
        }
    } else {
        val b = it_begin(src), e = it_end(src);
        *SP++ = b, *SP++ = e;
        for (val *it = &SP[-2]; !it_eq(*it, SP[-1]); *it = it_inc(*it, 1)) {
            val x = it_get(*it);
            if (raii && x.t != T_REF && x.t >= T_STR) cpp_temp(x);
            each_item(n, f, x);
            ev(n->d, f);
            LOOP_CTL()
        }
        SP -= 2;
    }
    SP--;
    if (nclean > all) clean_keep(all, f->ctl == CTL_RETURN ? f->ret : NILV);
    return NILV;
}

struct cases {
    int n;
    struct node *dflt;
    struct {
        i64 lo, hi;
        struct node *at;
    } c[];
};

static val run_switch(struct node *n, struct frame *f) {
    val v = follow(EV(n->a, f));
    struct node *first = n->b->op == E_BLOCK || n->b->op == E_LABELS ? n->b->a : n->b, *s;
    struct cases *t = n->p;
    int nc = nclean;
    f->line = n->line;
    if (v.t == T_OBJ) {
        bool ok;
        v = cpp_conv_op(v, prim(T_I32), &ok);
    }
    if (!IS_INT(v) && v.t != T_BOOL) syntax_error(n->line, MAX(n->col, 1), "switch quantity not an integer");
    if (!t) {
        int k = 0;
        for (s = first; s; s = s->next) k += s->op == E_CASE;
        t = mem(sizeof *t + k * sizeof t->c[0]);
        for (s = first; s; s = s->next)
            if (s->op == E_CASE) {
                if (!s->a) {
                    t->dflt = s;
                    continue;
                }
                val c = follow(ev(s->a, f));
                t->c[t->n].lo = t->c[t->n].hi = c.i;
                if (s->b) t->c[t->n].hi = follow(ev(s->b, f)).i;
                for (int i = 0; i < t->n; i++)
                    if (t->c[i].lo == c.i && !f->te) syntax_error(s->line, MAX(s->col, 1), "duplicate case value");
                t->c[t->n++].at = s;
            }
        if (!f->te) n->p = t;
    }
    s = t->dflt;
    for (int i = 0; i < t->n; i++)
        if (v.i >= t->c[i].lo && v.i <= t->c[i].hi) {
            s = t->c[i].at;
            break;
        }
    for (; s; s = s->next) {
        if (s->op == E_CASE || s->op == E_LABEL) continue;
        f->line = s->line;
        ev(s, f);
        if (UNLIKELY(f->ctl)) break;
    }
    if (nclean > nc) clean_keep(nc, f->ctl == CTL_RETURN ? f->ret : NILV);
    if (f->ctl == CTL_BREAK && !f->label) f->ctl = 0;
    return NILV;
}

static val run_labels(struct node *n, struct frame *f)  // a block with labels for goto

{
    int nc = nclean;
    struct node *s = n->a;
    while (s) {
        if (s->op == E_LABEL) {
            s = s->next;
            continue;
        }
        f->line = s->line;
        ev(s, f);
        if (f->ctl == CTL_BREAK && f->label) {
            struct node *l = n->a;
            while (l && !(l->op == E_LABEL && l->s == f->label)) l = l->next;
            if (l) {
                if (--budget < 0) thr_yield();
                f->ctl = 0, f->label = NULL, s = l->next;
                clean_to(nc);
                continue;
            }
        }
        if (f->ctl) break;
        s = s->next;
    }
    if (nclean > nc) clean_keep(nc, f->ctl == CTL_RETURN ? f->ret : NILV);
    return NILV;
}

static val **ends;  // global objects, to be destroyed at the end
static int nends, capends;

void global_ends(val *slot) {
    if (slot->t != T_FUN || slot->f->nat != NULL || !slot->f->h.ek)
        if (!raii || slot->t < T_STR || slot->t == T_REF || !cpp_ends(*slot)) return;
    if (nends == capends) {
        val **p = mem((capends = capends * 2 + 32) * sizeof *p);
        if (nends) memcpy(p, ends, nends * sizeof *p);
        ends = p;
    }
    ends[nends++] = slot;
}

static val run_static_node(struct node *n, struct frame *f) {
    struct field *fd = n->p;
    if (fd->dep) return static_slot(n, f), NILV;
    if (n->q && fd->busy) return NILV;
    fd->busy = 1;
    int nc = nclean;
    val v = fd->init ? cpp_init(fd->ty, f->te, pv(fd->init, f)) : cpp_dflt(fd->ty, f->te);
    fd->sv = cpp_own(v);
    if (nclean > nc) clean_keep(nc, v);
    global_ends(&fd->sv);
    return NILV;
}

static val cpp_ev(struct node *n, struct frame *f) {
    val v;
    switch (n->op) {
    case E_EXPR: {
        int nc = nclean;
        v = pv(n->a, f);
        if (UNLIKELY(nclean > nc)) clean_to(nc);
        return NILV;
    }
    case E_DECLN: return run_bindings(n, f);
    case E_STATIC: return run_static_node(n, f);
    case E_CTOR: return run_ctor_node(n, f);
    case E_SWITCH: return run_switch(n, f);
    case E_LABELS: return run_labels(n, f);
    case E_CASE:
    case E_LABEL: return NILV;
    case E_IFC:  // if (T x = …)
        ev(n->a, f);
        if (n->q) return vbool(truthy(f->fp[n->slot]));
        return vbool(truthy(follow(ev(n->b, f))));
    case E_THROW: {
        if (!n->a) {
            if (cpp_exc.t == T_NIL) terminate_now();
            throw_val(cpp_exc);
        }
        v = pv(n->a, f);
        f->line = n->line;
        // throw e: moved
        if (n->a->op == E_LOCAL && f->fp[n->a->slot].t >= T_STR && f->fp[n->a->slot].t != T_REF) v = rv(v);
        throw_val(cpp_take(v));
    }
    case E_NEW: return run_new(n, f);
    case E_DELETE:
        v = pv(n->a, f);
        f->line = n->line;
        if (n->q == 2) {
            v = follow(v);
            // it can be made again at the same place
            if (v.t == T_OBJ && !v.in->h.flag) cpp_destroy(v), v.in->h.flag = 0;
            return NILV;
        }
        v = follow(v);
        if (v.t != T_PTR && v.t != T_NIL)
            syntax_error(n->line, MAX(n->col, 1), "type '%s' argument given to 'delete', expected pointer",
                type_str(cpp_type_of(v)));
        {
            struct type *t = v.t == T_PTR && v.o
                ? v.k == AT_ELEM && n->q && v.o->kind == K_ARR ? cpp_elem_type(v.a) : cpp_type_of(load(v))
                : NULL;
            struct func *own = t ? own_memory(t, "operator delete", n->q, 1) : NULL;
            bool sized = t && !own && (own = own_memory(t, "operator delete", n->q, 2)) != NULL;
            int al;
            val b[2] = { v, own ? vsize((u64)type_size(t, &al)) : NILV };
            cpp_end_object(v);
            if (UNLIKELY(own != NULL) && !sampling) fcall(cpp_fun_of(own), b, 1 + sized);
        }
        return NILV;
    case E_ADDR:
        if (n->a->op == E_FUNCREF) return ev(n->a, f);
        v = pv(n->a, f);
        f->line = n->line;
        if (v.t == T_FUN) return v;
        return cpp_ptr(v);
    case E_THIS: v = cpp_place(n, f); return n->q ? follow(v) : v;
    case E_FUNCREF: {
        if (n->q) {
            struct fun *g = fun_nat(std_function, (int)n->v.i, mk(T_I32, n->slot));
            g->iface = (struct cls *)n;
            return vobj(T_FUN, g);
        }
        struct func *fn = n->p;
        if (n->d) {  // &f<int>
            struct fun *c = gc_new(K_FUN, sizeof *c);
            c->fn = fn, c->te = cpp_bind(fn, NILV, NULL, 0, n);
            return vobj(T_FUN, c);
        }
        return cpp_fun_of(fn);
    }
    case E_MPTR: {
        if (n->q) return vobj(T_FUN, fun_nat(lib_method_at, 0, (val){ .t = T_TYPE, .p = (val *)n->s }));
        struct fun *g = fun_nat(method_at, n->p != NULL, (val){ .t = T_TYPE, .p = (val *)n->s });
        struct cls *c = cls_for(cpp_resolve(n->ty, f->te), NULL), *in = NULL;
        if (n->p) find_named(c, n->s, &in);  // &B::f, when f comes from A, is a pointer to a member of A
        else {
            int i = field_index(c, n->s);
            in = i >= 0 ? c->f[i].c : NULL;
        }
        g->iface = in && derived(c, in) ? in : c;
        return vobj(T_FUN, g);
    }
    case E_TPARAM: {
        struct type *t = find_type(f->te, n->s);
        if (t && t->k == TY_TUPLE && pack_i >= 0 && pack_i < t->narg) t = t->arg[pack_i];
        if (!t) syntax_error(n->line, MAX(n->col, 1), "'%s' was not declared in this scope", n->s->s);
        if (t->k != TY_NUM) syntax_error(n->line, MAX(n->col, 1), "'%s' is not a constant", n->s->s);
        v = num_val(t);
        return n->ty && n->ty->k == TY_PRIM && v.t != n->ty->tag ? cast_num(v, n->ty->tag) : v;
    }
    case E_TRAIT:
        // enable_if
        if (n->s->s[0] == '$') return vbool(truthy(num_val(cpp_resolve(((struct type **)n->p)[0], f->te))));
        if (!n->p2 && !is_trait(n->s->id)) syntax_error(n->line, 1, "'%s' is not supported by Micro C++", n->s->s);
        {
            struct type *t[64];
            val r;
            if (n->p2 || n->s->id == N_is_base_of_v || n->s->id == N_derived_from) return vbool(run_trait(n, f, NULL));
            int k = 0;
            if (n->w && n->v.t == T_TYPE) t[k++] = n->v.ty;
            for (int i = 0; i < n->slot && k < 60; i++) {
                struct type *u = ((struct type **)n->p)[i], *p = u->pack ? find_type(f->te, u->name) : NULL;
                if (p && p->k == TY_TUPLE && pack_i < 0)
                    for (int j = 0; j < p->narg && k < 60; j++) t[k++] = p->arg[j];
                else t[k++] = p && p->k == TY_TUPLE && pack_i < p->narg ? p->arg[pack_i] : cpp_resolve(u, f->te);
            }
            if (!std_trait(n->s->id, t, k, &r)) syntax_error(n->line, 1, "'%s' is not supported by Micro C++", n->s->s);
            return r;
        }
    case E_REQ: return run_requires(n, f);
    case E_SIZEOF: {
        int al;
        if (n->q == 2) {
            struct type *t = find_type(f->te, n->s);
            if (n->a) {
                v = follow(ev(n->a, f));
                return vsize(v.t == T_ARR ? v.a->n : 0);
            }
            return vsize(t && t->k == TY_TUPLE ? (u64)t->narg : 0);
        }
        if (n->q == 3)
            return vbool(n->a->op == E_CALL && n->a->p
                    ? FN((struct func *)n->a->p)->noexc
                    : n->a->op == E_CONST || n->a->op == E_LOCAL || n->a->op == E_ADD);
        struct type *t = n->ty ? cpp_resolve(n->ty, f->te) : NULL;
        if (n->q == 4) {  // offsetof(T, name)
            struct tenv *te = NULL;
            struct cls *c = t->k == TY_NAME && t->c && t->c->kind != C_ENUM ? cls_for(t, &te) : NULL;
            i64 at[c ? c->nf + 1 : 1];
            if (c) cpp_layout(c, te, at, &al);
            for (int i = 0; c && i < c->nf; i++)
                if (c->f[i].name == n->s) return vsize((u64)at[i] / 8);
            bad_type("'%s' has no member named '%s'", type_str(t), n->s->s);
        }
        if (!t) {
            if (n->a->op == E_CONST && is_cstr(n->a->v)) return vsize(to_str(n->a->v)->len + 1);
            if (n->a->op == E_LOCAL && !(n->a->ty && n->a->ty->k == TY_PTR)) {
                v = follow(f->fp[n->a->slot]);
                if (DECAY(v))
                    return vsize(
                        v.a->n * (u64)type_size(cpp_elem_type(v.a) ? cpp_elem_type(v.a) : prim(v.a->h.ek), &al));
            }
            t = static_type(n->a, f);
        }
        if (t->k == TY_REF) t = t->arg[0];
        i64 s = t->k == TY_FN && !t->num ? 8 : type_size(t, &al);
        return vsize(n->q ? (u64)al : (u64)s);
    }
    case E_TYPEID:
        if (n->ty) return type_info(cpp_resolve(n->ty, f->te));
        v = pv(n->a, f);
        f->line = n->line;
        if (n->a->op == E_DEREF && follow(v).t == T_NIL) throw_new("bad_typeid", NULL);
        if (follow(v).t == T_OBJ && !CC(follow(v).in->c)->poly && v.t == T_REF && (rflags(v) & CLSID))
            return type_info(classes[(rflags(v) & CLSID) - 1]->self);
        return type_info(cpp_type_of(v));
    case E_ASSERT: return NILV;
    case E_BODY: return ev(n->a, f);
    case E_NAME: syntax_error(n->line, MAX(n->col, 1), "'%s' was not declared in this scope", n->s->s);
    case E_ARM: return NILV;
    }
    v = cpp_place(n, f);
    return v.t == T_REF ? follow(v) : v;
}

// ---- what the shared parts ask for --------------------------------------------------------------
bool cpp_catches(val e, struct type *t, struct tenv *te) {
    t = cpp_resolve(t, te);
    if (t->k == TY_NAME && t->c && t->c->kind != C_ENUM) return e.t == T_OBJ && derived(e.in->c, cls_for(t, NULL));
    if (t->k == TY_PRIM) return e.t == t->tag && !e.x;
    int r = fit_type(e, t, te);
    return r >= 0 && r < 100;
}

val cpp_exception(const char *cls, const char *msg)  // an error of the library

{
    struct dcl *d = find_in(cpp_std, intern(cls, (int)strlen(cls)));
    if (!d || d->kind != D_CLASS) d = find_in(cpp_std, intern("runtime_error", 13));
    val a = msg ? vstr(msg) : NILV;
    bool was = sampling;
    sampling = false;
    val e = construct(d->c, NULL, &a, msg != NULL, false);
    sampling = was;
    return e;
}

void terminate_now(void) {
    out_flush();
    streams_flush();
    extern val term_handler;
    if (term_handler.t == T_FUN) {
        val h = term_handler;
        term_handler = NILV;
        call_val(h, NULL, 0);
        out_flush();
    } else if (cpp_exc.t == T_NIL) err_out("terminate called without an active exception\n", 45);
    err_out("Aborted (core dumped)\n", 22);
    leave(134);
}

static void cpp_uncaught(val e) {
    out_flush();
    streams_flush();
    extern val term_handler;
    if (term_handler.t == T_FUN) {
        cpp_exc = e;
        terminate_now();
    }
    struct str *o = str_room(100);
    const char *name = type_str(cpp_type_of(e));
    struct str *full = str_room(60);
    if (e.t == T_OBJ) {
        struct cls *l[16];
        int k = 0;
        for (struct cls *c = e.in->c->outer; c && k < 16 && c != cpp_global; c = c->outer)
            if (c->name->len) l[k++] = c;
        while (k--) str_fmt(full, "%s::", l[k]->name->s);
    }
    str_fmt(full, "%s",
        is_cstr(e)         ? "char const*"
            : e.t == T_STR ? "std::__cxx11::basic_string<char, std::char_traits<char>, std::allocator<char> >"
            : e.t == T_I64 ? "long"
                           : name);
    str_fmt(o, "terminate called after throwing an instance of '%s'\n", full->s);
    err_out(o->s, (int)o->len);
    struct dcl *d = find_in(cpp_std, intern("exception", 9));
    if (e.t == T_OBJ && derived(e.in->c, d->c)) {
        val w = user_call(ref_obj(e), intern("what", 4), NULL, 0);
        struct str *s = str_room(100);
        str_fmt(s, "  what():  %s\n", to_str(w)->s);
        err_out(s->s, (int)s->len);
    }
    err_out("Aborted (core dumped)\n", 22);
    leave(134);
}

static void cpp_overflow(void) {
    out_flush();
    segfault();
}

static val cpp_conv(val v, struct type *t, struct tenv *te) { return cpp_init(t, te, v); }

static bool cpp_truth(val v) {
    v = follow(v);
    switch (v.t) {
    case T_NIL: return false;
    case T_PTR: return v.o != NULL;
    case T_FUN: return true;
    case T_OBJ: {
        bool ok;
        val r = cpp_conv_op(v, prim(T_BOOL), &ok);
        if (ok) return r.i;
        val x;
        if (user_op(E_NOT, v, NILV, 1, &x)) return !truthy(follow(x));
        bad_type("could not convert '%s' to 'bool'", type_str(cpp_type_of(v)));
    }
    }
    return std_truth(v);
}

static bool cpp_eq(val a, val b) {
    val r;
    if (a.t == T_FUN && b.t == T_FUN && a.f->nat && a.f->nat == b.f->nat &&
        (a.f->nat == method_at || a.f->nat == lib_method_at))
        return a.f->m == b.f->m && a.f->iface == b.f->iface && a.f->self.p == b.f->self.p;
    if (a.t == T_OBJ || b.t == T_OBJ) {
        if (compare_user(E_EQ, a, b, &r)) return truthy(follow(r));
        if (a.t == b.t && a.in->c == b.in->c) {
            if (CC(a.in->c)->eq) return !field_cmp(a.in, b.in, a.in->c, true);
            if (a.o == b.o && !quiet) return true;
        }
        bad_type("no match for 'operator==' (operand types are '%s' and '%s')", type_str(cpp_type_of(a)),
            type_str(cpp_type_of(b)));
    }
    return std_eq(a, b);
}

static int cpp_cmp(val a, val b) {
    val r;
    if (a.t == T_OBJ || b.t == T_OBJ) {
        if (compare_user(E_LT, a, b, &r)) {
            if (truthy(follow(r))) return -1;
            return compare_user(E_LT, b, a, &r) && truthy(follow(r)) ? 1 : 0;
        }
        if (a.t == b.t && a.in->c == b.in->c && CC(a.in->c)->cmp3) return field_cmp(a.in, b.in, a.in->c, false);
        bad_type("no match for 'operator<' (operand types are '%s' and '%s')", type_str(cpp_type_of(a)),
            type_str(cpp_type_of(b)));
    }
    return std_cmp(a, b);
}

static val lib_method(val at, struct sym *s, val *a, int n, struct node *site) {
    if (at.t == T_TAGS) no_match(site, s->s, a, n);
    if (!s) return call_value(at, a, n, site);
    return std_method(at, s, a, n, site);
}

val cpp_iter(val v) { return cpp_view_of(v); }

bool cpp_next(val v, val *x) {
    (void)v, (void)x;
    return false;
}

void cpp_exit(int code, bool all) {
    if (all)
        while (nends > 0) {
            val v = *ends[--nends];
            if (v.t == T_FUN && v.f->h.ek) call_val(v, NULL, 0);
            else cpp_destroy(v);
        }
    out_flush();
    streams_flush();
    leave(code);
}

void cpp_run_init(void) {
    static const char *const names[] = { "strong_ordering", "weak_ordering", "partial_ordering" };
    for (int i = 0; i < 3; i++) {
        extern struct cls *new_cls(struct sym * s, int kind, struct cls *outer);
        struct cls *c = ordering[i] = new_cls(intern(names[i], (int)strlen(names[i])), C_ENUM, cpp_std);
        CC(c)->scoped = CC(c)->done = 1, CC(c)->etag = T_I32;
        new_dcl(D_CLASS, cpp_std, c->name)->c = c;
        static const struct {
            const char *s;
            int v;
        } vals[] = { { "less", -1 }, { "equal", 0 }, { "equivalent", 0 }, { "greater", 1 }, { "unordered", -2 } };
        for (int j = 0; j < LEN(vals); j++) {
            val v = vint(vals[j].v);
            v.x = (u16)(ordering[0]->id + 1);
            new_dcl(D_VALUE, c, intern(vals[j].s, (int)strlen(vals[j].s)))->v = v;
        }
    }
    outside.fn = &nobody, outside.fp = SP;
}

static int cpp_run(void) {
    extern struct node *global_inits;
    struct frame f = { .fp = SP, .fn = &nobody, .line = 1 };
    for (int i = 0; i < nclasses; i++) {  // methods of a base that is a template need the environment of the base
        struct ccls *x = classes[i]->lang;
        for (int j = 0; j < x->nparts; j++)
            if (x->parts[j].c != classes[i] && x->parts[j].c->ntp)
                for (struct func *g = x->parts[j].c->m; g; g = g->next) g->gen = 1;
    }
    F = &f;
    for (struct node *n = global_inits; n; n = n->next) ev(n, &f);
    val a[2] = { vint(prog_argc + 1), NILV };
    if (cpp_main->np > 1) {
        struct arr *v = arr_new(A_ARRAY, 0, (u32)prog_argc + 2);
        val *p = adata(v);
        p[0] = cstr(str_new(file_name, (int)strlen(file_name)), 0);
        for (int i = 0; i < prog_argc; i++) p[i + 1] = cstr(str_new(prog_argv[i], (int)strlen(prog_argv[i])), 0);
        p[prog_argc + 1] = (val){ .t = T_PTR, .k = AT_SLOT };
        a[1] = (val){ .t = T_PTR, .k = AT_ELEM, .o = &v->h };
    }
    val r = call_func(cpp_main, NILV, a, MIN(cpp_main->np, 2), NULL, NULL);
    cpp_exit(r.t == T_NIL ? 0 : (int)(to_i(r) & 255), true);
}

// Where the fields of an object lie, the way g++ does it on x86-64. All places are in bits, because of the fields that
// have only a few of them.
static bool has_virt(struct cls *c)  // is there a virtual base above?

{
    for (int i = 0; i < CC(c)->nbases; i++)
        if (CC(c)->bases[i].virt || (CC(c)->bases[i].c && has_virt(CC(c)->bases[i].c))) return true;
    return false;
}

static bool plain_type(struct type *t, struct tenv *te)  // like in C: nobody else uses the room at the end of it

{
    t = cpp_resolve(t, te);
    if (t->k == TY_ARR) return plain_type(t->arg[0], te);
    if (t->k != TY_NAME) return t->k != TY_REF;
    if (!t->c) return t->name->id == N_array && t->narg && plain_type(t->arg[0], te);
    if (t->c->kind == C_ENUM) return true;
    struct tenv *in = NULL;
    struct cls *c = cls_for(t, &in);
    if (CC(c)->nbases || CC(c)->poly || CC(c)->hasctor || CC(c)->loud || CC(c)->noagg) return false;
    for (int i = 0; i < c->nf; i++)
        if (!plain_type(c->f[i].ty, in)) return false;
    return true;
}

struct layout {
    i64 *at;
    int al, nvirt;
    struct cls *top, *virt[20];
    struct tenv *vte[20];
};

static i64 upto(i64 n, i64 a) { return (n + a - 1) / a * a; }

// the part of an object that belongs to c and begins at "from"; gives its size without the room at the end
static i64 lay_part(struct layout *l, struct cls *c, struct tenv *te, i64 from) {
    struct ccls *x = CC(c);
    bool dyn = x->poly || has_virt(c);
    i64 n = 0;
    int first = -1, al = 1, a;
    for (int i = 0; i < x->nbases && first < 0; i++)
        // its table of functions serves both
        if (!x->bases[i].virt && x->bases[i].c && (CC(x->bases[i].c)->poly || has_virt(x->bases[i].c))) first = i;
    if (dyn && first < 0) n = 64, al = 8;
    for (int k = -1; k < x->nbases; k++) {
        int i = k < 0 ? first : k;
        if (i < 0 || (k >= 0 && k == first)) continue;
        struct type *t = cpp_resolve(x->bases[i].ty, te);
        struct tenv *be = NULL;
        struct cls *b = cls_for(t, &be);
        if (x->bases[i].virt) {
            int j = 0;
            while (j < l->nvirt && l->virt[j] != b) j++;
            if (j == l->nvirt && j < 20) l->virt[j] = b, l->vte[j] = be, l->nvirt++;
            continue;
        }
        if (!b->nf && !CC(b)->poly && !has_virt(b)) continue;
        struct layout sub = { .al = 1, .top = b };
        i64 s = lay_part(&sub, b, be, 0);
        if (plain_type(t, te)) s = upto(s, sub.al * 8);
        n = upto(n, sub.al * 8), al = MAX(al, sub.al);
        if (l->at || has_virt(b)) sub = *l, lay_part(l, b, be, from + n), l->al = sub.al;
        n += s;
    }
    int own = part_off(l->top, c);
    for (int i = c->own; i < c->nf; i++) {
        i64 s = type_size(cpp_resolve(c->f[i].ty, te), &a), at = 0;
        int bits = c->f[i].bits;
        if (x->dense) a = MIN(a, x->dense);
        if (bits == NEW_UNIT) {
            n = upto(n, s * 8);
            continue;
        }
        if (x->isunion) n = MAX(n, bits ? bits : s * 8);
        else if (bits) {
            at = n / (s * 8) != (n + bits - 1) / (s * 8) && !x->dense ? upto(n, s * 8) : n;
            n = at + bits;
        } else at = upto(n, a * 8), n = at + s * 8;
        al = MAX(al, a);
        if (l->at && own >= 0) l->at[own + i - c->own] = from + at;
    }
    l->al = MAX(MAX(l->al, al), x->wide);
    return n;
}

// the size of an object; at: gets the place of every field, in bits
i64 cpp_layout(struct cls *c, struct tenv *te, i64 *at, int *align) {
    struct layout l = { .at = at, .al = 1, .top = c };
    i64 n = lay_part(&l, c, te, 0);
    for (int i = 0; i < l.nvirt; i++) {  // the virtual bases come last
        struct layout sub = { .al = 1, .top = l.virt[i] };
        if (!l.virt[i]->nf) continue;
        i64 s = lay_part(&sub, l.virt[i], l.vte[i], 0);
        n = upto(n, sub.al * 8);
        lay_part(&l, l.virt[i], l.vte[i], n);
        n += s;
    }
    *align = l.al;
    return n ? upto(n, l.al * 8) / 8 : 1;
}

i64 type_size(struct type *t, int *align) {
    i64 n;
    *align = 8;
    switch (t->k) {
    case TY_PRIM: n = t->tag == T_BOOL ? 1 : tag_size[t->tag]; return *align = (int)n, n;
    case TY_PTR:
    case TY_REF: return 8;
    case TY_ARR: n = type_size(t->arg[0], align); return n * MAX(t->num, 0);
    case TY_FN: return *align = 1, 1;
    case TY_VOID: return *align = 1, 1;
    case TY_NAME:
        if (!t->c && (t->name->id == N___int128_t || t->name->id == N___uint128_t)) return *align = 16, 16;
        if (t->c) {
            if (t->c->kind == C_ENUM) return *align = tag_size[CC(t->c)->etag], tag_size[CC(t->c)->etag];
            struct tenv *te = NULL;
            struct cls *c = cls_for(t, &te);
            return cpp_layout(c, te, NULL, align);
        }
        return std_size(t, align);
    }
    return 8;
}

static u64 cpp_hashv(val v) { return std_hash(v); }
static void cpp_text(struct str *o, val v) { std_text(o, v); }
void cpp_parse(void);

const struct language cpp = {
    .name = "microcpp",
    .title = "Micro C++",
    .ext = "cpp",
    .help =
        "Classes, templates, lambdas, concepts, exceptions, smart pointers and the standard library (containers, algorithms, streams, threads, format, chrono, random) of C++23.\n"
        "Programs consist of one file. For bigger ones there is the full C++: g++ FILE.cpp -o PROGRAM",
    .parse = cpp_parse,
    .run = cpp_run,
    .ev = cpp_ev,
    .place = cpp_place,
    .method = lib_method,
    .attr = cpp_attr,
    .conv = cpp_conv,
    .dflt = cpp_dflt,
    .fit = cpp_fit,
    .oper = cpp_oper,
    .truth = cpp_truth,
    .text = cpp_text,
    .cmp = cpp_cmp,
    .eq = cpp_eq,
    .hash = cpp_hashv,
    .bind = cpp_bind,
    .type_of = cpp_type_of,
    .uncaught = cpp_uncaught,
    .destroy = cpp_destroy,
    .overflow = cpp_overflow,
};
