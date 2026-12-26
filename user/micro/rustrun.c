// SPDX-License-Identifier: GPL-3.0-or-later
// Micro Rust, third part: runs what only Rust has. Patterns, "?", moves and Drop, operators of the program, generic
// functions, panics.
#include "rust.h"
#include <sys/syscall.h>

static inline __attribute__((always_inline)) val EV(struct node *x, struct frame *f) {
    if (x->op == E_CONST) return x->v;
    if (x->op == E_LREF) return f->fp[x->slot];
    return ev(x, f);
}

#define SYM(w)                               \
    ({                                       \
        static struct sym *y;                \
        if (!y) y = intern(w, sizeof w - 1); \
        y;                                   \
    })
#define HEAP(v)     ((v).t >= T_STR && (v).t <= T_ENT)
#define SITE_POS(p) (p) & 0xFFFFF, (p) >> 20

// ---- small objects ------------------------------------------------------------------------------
val wrap1(struct cls *c, val x) {
    struct inst *in = gc_new(K_INST, sizeof *in + sizeof(val));
    in->c = c, in->f[0] = x;
    return vobj(T_OBJ, in);
}

val unit_of(struct cls *c) {
    if (!c->consts) {
        val v = vobj(T_OBJ, new_inst(c, NULL));
        c->consts = mem(sizeof(val)), *c->consts = v;
    }
    return *c->consts;
}

val some(val x) { return wrap1(C_some, x); }
val none(void) { return unit_of(C_none); }
val ok(val x) { return wrap1(C_ok, x); }
val err(val x) { return wrap1(C_err, x); }
val opt(bool there, val x) { return there ? some(x) : none(); }
val order(int c) { return unit_of(classes[C_ordering->id + 2 + (c > 0) - (c < 0)]); }
val rust_ok(val x) { return ok(x); }

bool is_some(val v, val *x) {
    v = follow(v);
    if (v.t != T_OBJ || (v.in->c != C_some && v.in->c != C_ok)) return false;
    *x = v.in->f[0];
    if (v.x == LENT) *x = lend(*x);
    return true;
}

bool rust_opt(val o, val *x) { return is_some(o, x); }

val lend(val v) {
    if (HEAP(v)) v.x = LENT;
    return v;
}

struct cls *lib_cls(const char *s)  // "Duration", "io::Error"

{
    const char *c = strstr(s, "::");
    struct sym *y = intern(c ? c + 2 : s, (int)strlen(c ? c + 2 : s));
    if (c) {
        struct sym *w = intern(s, (int)(c - s));
        for (struct item *m = stdmod->items; m; m = m->next)
            if (m->kind == D_MOD && m->name == w)
                for (struct item *i = ((struct rmod *)m->p)->items; i; i = i->next)
                    if (i->kind == D_CLS && i->name == y) return i->p;
    } else
        for (int i = 0; i < nclasses; i++)
            if (classes[i]->name == y && classes[i]->lib && classes[i]->kind != C_IFACE) return classes[i];
    die("the library has no %s", s);
}

val lib_make(const char *cls, int n, ...) {
    struct cls *c = lib_cls(cls);
    struct inst *in = new_inst(c, NULL);
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i++) in->f[i] = va_arg(ap, val);
    va_end(ap);
    return vobj(T_OBJ, in);
}

val lib_enum(const char *cls, const char *variant) {
    struct cls *c = lib_cls(cls);
    for (int i = 1; i <= c->nconsts; i++)
        if (!strcmp(classes[c->id + i]->name->s, variant)) return unit_of(classes[c->id + i]);
    die("the library has no %s::%s", cls, variant);
}

val lib_get(val o, const char *field) {
    o = follow(o);
    int i = field_index(o.in->c, intern(field, (int)strlen(field)));
    return i < 0 ? NILV : o.in->f[i];
}

// ---- what the program says about its types ------------------------------------------------------
struct func *user_fn(struct cls *c, int which) {
    static const struct {
        const char *trait, *name;
    } tab[U_COUNT] = {
        [U_EQ] = { "PartialEq", "eq" },
        [U_CMP] = { "Ord", "cmp" },
        [U_PCMP] = { "PartialOrd", "partial_cmp" },
        [U_HASH] = { "Hash", "hash" },
        [U_DISPLAY] = { "Display", "fmt" },
        [U_DEBUG] = { "Debug", "fmt" },
        [U_DROP] = { "Drop", "drop" },
        [U_CLONE] = { "Clone", "clone" },
        [U_NEXT] = { "Iterator", "next" },
        [U_BACK] = { "DoubleEndedIterator", "next_back" },
        [U_DEREF] = { "Deref", "deref" },
        [U_DEREFM] = { "DerefMut", "deref_mut" },
        [U_DEFAULT] = { "Default", "default" },
        [U_INTOITER] = { "IntoIterator", "into_iter" },
    };
    struct rcls *r = RC(c);
    if (!r->looked) {
        for (int i = 0; i < U_COUNT; i++)
            r->u[i] = trait_method(
                c, intern(tab[i].trait, (int)strlen(tab[i].trait)), intern(tab[i].name, (int)strlen(tab[i].name)));
        r->looked = true;
    }
    return r->u[which];
}

bool derives(struct cls *c, int what) {
    return c->lib || (c->derive & what) || (c->kind == C_VARIANT && (c->super->derive & what));
}

struct cls *class_of_val(val v, struct sym *m) {
    static const u8 more[] = { T_I32, T_I64, T_U32, T_U64, T_U8, T_I8, T_I16, T_U16, T_F64, T_F32 };
    struct cls *c = NULL;
    int id = 0;
    switch (v.t) {
    case T_OBJ: return v.in->c;
    case T_STR: id = N_String; break;
    case T_ARR:
        id = v.a->h.flag == A_TUPLE  ? N_tuple
            : v.a->h.flag == A_DEQUE ? N_VecDeque
            : v.a->h.flag == A_HEAP  ? N_BinaryHeap
                                     : N_Vec;
        break;
    case T_MAP: id = v.m->kind == M_TREE ? v.m->set ? N_BTreeSet : N_BTreeMap : v.m->set ? N_HashSet : N_HashMap; break;
    case T_FUN: id = N_Fn; break;
    case T_NIL: id = -T_NIL - 100; break;
    case T_NAT:
        id = v.na->type == R_BIG      ? (int)v.na->j
            : v.na->type == R_RC      ? N_Rc
            : v.na->type == R_REFCELL ? N_RefCell
            : v.na->type == R_CELL    ? N_Cell
            : v.na->type == R_MUTEX   ? N_Mutex
                                      : 0;
        break;
    case T_INT:
    case T_FLT:  // any of the number types that has this method
        for (int i = v.t == T_INT ? 0 : 8; i < LEN(more); i++) {
            c = kind_class(-more[i]);
            if (c->m && find_method(c, m)) return c;
        }
        return NULL;
    default: id = -v.t;
    }
    if (id) c = kind_class(id);
    return c && (c->m || c->nifs) ? c : NULL;
}

struct bound_tab {
    struct param p[32];
    struct type *t[32];
    int n;
};

static void unify(struct type *p, struct type *t, struct bound_tab *b);

struct type *rust_type_of(val v) {
    struct type *a = NULL, *b = NULL;
    v = follow(v);
    switch (v.t) {
    case T_STR: return ty_str;
    case T_OBJ: {
        struct cls *c = v.in->c->kind == C_VARIANT ? v.in->c->super : v.in->c;
        if (c == C_opt || c == C_res) {
            struct type *t = mktype(TY_NAME), *x[2] = { NULL, NULL };
            t->name = c->name, t->c = c, t->narg = c == C_opt ? 1 : 2, t->arg = x;
            if (v.in->c == C_some || v.in->c == C_ok) x[0] = type_of(v.in->f[0]);
            if (v.in->c == C_err) x[1] = type_of(v.in->f[0]);
            return hashed(t);
        }
        if (v.in->te && v.in->te->n) {
            struct type *t = mktype(TY_NAME), *x[8];
            t->name = c->name, t->c = c, t->narg = MIN(v.in->te->n, 8), t->arg = x;
            for (int i = 0; i < t->narg; i++) x[i] = v.in->te->e[i].ty;
            return hashed(t);
        }
        if (c->ntp && c->ntp <= 8) {  // the fields show the type arguments
            struct type *t = mktype(TY_NAME), *x[8] = { NULL };
            t->name = c->name, t->c = c, t->narg = c->ntp, t->arg = x;
            for (int i = 0; i < v.in->c->nf; i++) {
                struct type *ft = strip(v.in->c->f[i].ty);
                if (!ft || !ft->dep) continue;
                for (int k = 0; k < c->ntp; k++) {
                    if (ft->k == TY_NAME && !ft->c && !ft->narg && ft->name == c->tp[k].name && !x[k])
                        x[k] = type_of(v.in->f[i]);
                    else if (ft->narg == 1 && strip(ft->arg[0]) && strip(ft->arg[0])->name == c->tp[k].name && !x[k])
                        x[k] = elem_type(type_of(v.in->f[i]));
                }
            }
            static int deep;  // the other ones may be hidden in it: [[T; N]; M], Vec<Option<T>>
            struct bound_tab b;
            int open = 0;
            b.n = c->ntp;
            for (int k = 0; k < c->ntp; k++) b.p[k].name = c->tp[k].name, b.t[k] = x[k], open += !x[k];
            for (int i = 0; i < v.in->c->nf && open && deep < 3; i++) {
                struct type *ft = v.in->c->f[i].ty;
                if (!ft || !strip(ft)->dep) continue;
                deep++;
                unify(ft, type_of(v.in->f[i]), &b);
                deep--;
                open = 0;
                for (int k = 0; k < c->ntp; k++) x[k] = b.t[k], open += !x[k];
            }
            return hashed(t);
        }
        return c->self;
    }
    case T_ARR: {
        if (v.a->ty) return v.a->ty;
        if (v.a->h.flag == A_TUPLE) {
            struct type *t = mktype(TY_TUPLE), *x[12];
            t->narg = MIN(v.a->n, 12), t->arg = x;
            for (int i = 0; i < t->narg; i++) x[i] = type_of(aget(v.a, i));
            return hashed(t);
        }
        a = v.a->h.ek ? prim(v.a->h.ek) : v.a->n ? type_of(aget(v.a, 0)) : NULL;
        if (v.a->h.flag == A_ARRAY) {
            struct type *t = mktype(TY_ARR), *x[1] = { a };
            t->narg = 1, t->arg = x, t->num = v.a->n + 1;
            return hashed(t);
        }
        return tyname(v.a->h.flag == A_DEQUE ? N_VecDeque : v.a->h.flag == A_HEAP ? N_BinaryHeap : N_Vec, 1, a, NULL);
    }
    case T_MAP:
        if (v.m->ty) return v.m->ty;
        if (v.m->n) a = type_of(map_first(v.m)->k), b = v.m->set ? NULL : type_of(map_first(v.m)->v);
        return tyname(v.m->kind == M_TREE ? v.m->set ? N_BTreeSet : N_BTreeMap
                : v.m->set                ? N_HashSet
                                          : N_HashMap,
            v.m->set ? 1 : 2, a, b);
    case T_FUN: return mktype(TY_FN);
    case T_IT:
        return v.it->kind == I_RANGE ? tyname(N_Range, 1, prim(v.it->x.t), NULL) : tyname(N_Iterator, 0, NULL, NULL);
    case T_NAT:
        switch (v.na->type) {
        case R_BIG: return tyname((int)v.na->j, 0, NULL, NULL);
        case R_RC: return tyname(N_Rc, 1, type_of(v.na->a), NULL);
        case R_WEAK: return tyname(N_Weak, 0, NULL, NULL);
        case R_CELL: return tyname(N_Cell, 1, type_of(v.na->a), NULL);
        case R_REFCELL: return tyname(N_RefCell, 1, type_of(v.na->a), NULL);
        case R_MUTEX: return tyname(N_Mutex, 1, type_of(v.na->a), NULL);
        case R_RWLOCK: return tyname(N_RwLock, 1, type_of(v.na->a), NULL);
        case R_FMT: return tyname(N_Formatter, 0, NULL, NULL);
        case R_ATOMIC: return tyname(N_Atomic, 1, prim(v.na->a.t), NULL);
        }
        return tyname(N_Object, 0, NULL, NULL);
    }
    return ty_auto;
}

static bool same_type(struct type *a, struct type *b) {
    a = strip(a), b = strip(b);
    return a == b || (a && b && hashed(a) == hashed(b));
}

struct type *rust_param(struct func *fn, int i) { return fn->lang && i < fn->np ? RF(fn)->pty[i] : NULL; }
bool val_is(val v, struct type *t)  // is the value of this very type?

{
    bool ref = t && t->k == TY_REF;
    v = follow(v), t = strip(t);
    if (!t) return false;
    if (t->k == TY_PRIM) return v.t == t->tag || (v.t == T_INT && t->tag == T_I32) || (v.t == T_FLT && t->tag == T_F64);
    if (t->k == TY_NAME && t->c) return v.t == T_OBJ && is_sub(v.in->c, t->c);
    if (t->k == TY_NAME && t->name->id == N_String) return v.t == T_STR && ref == (v.s->h.ek != 0);
    struct type *u = type_of(v);
    return u && u->k == t->k && u->name == t->name &&
        (!t->narg || !u->narg || !t->arg[0] || !u->arg[0] || same_type(u->arg[0], t->arg[0]) ||
            (strip(u->arg[0])->k == TY_PRIM && strip(u->arg[0])->tag == T_INT));
}

int rust_fit(val v, struct type *t, struct tenv *te) {
    if (t && t->dep) t = resolve(t, te);
    bool ref = t && t->k == TY_REF;
    t = strip(t);
    if (!t || t->k == TY_AUTO) return 10;
    int bad = v.t == T_REF && !ref ? 1 : 0;
    v = follow(v);
    switch (t->k) {
    case TY_PRIM:
        if (v.t == t->tag) return bad;
        if (v.t == T_INT && t->tag >= T_I8 && t->tag <= T_U64) return t->tag == T_I32 ? 1 : 2;
        if (v.t == T_FLT && (t->tag == T_F64 || t->tag == T_F32)) return t->tag == T_F64 ? 1 : 2;
        return -1;
    case TY_NAME: {
        if (t->dep) return 20;
        if (t->c) {
            if (t->c->kind == C_IFACE) {
                struct cls *c = class_of_val(v, NULL);
                return c && has_trait(c, t->c) ? 5 : 15;
            }
            if (v.t != T_OBJ || !is_sub(v.in->c, t->c)) return -1;
            if (t->narg && t->c->ntp) {
                struct type *u = type_of(v);
                for (int i = 0; u && i < t->narg && i < u->narg; i++)
                    if (u->arg[i] && t->arg[i] && !t->arg[i]->dep && !same_type(t->arg[i], u->arg[i]) &&
                        !(strip(u->arg[i])->k == TY_PRIM && strip(u->arg[i])->tag == T_INT) &&
                        !(strip(u->arg[i])->k == TY_PRIM && strip(u->arg[i])->tag == T_FLT))
                        return -1;
            }
            return bad;
        }
        int id = t->name->id;
        if (id == N_String) return v.t == T_STR ? bad : -1;
        struct type *u = type_of(v);
        if (!u) return -1;
        if (u->k == TY_ARR && id == N_Vec) return same_type(u->arg[0], t->arg[0]) ? 1 : 3;
        if (u->k != TY_NAME || u->name != t->name) return v.t == T_IT && id == N_Iterator ? 1 : -1;
        if (t->narg && u->narg && u->arg[0] && t->arg[0] && !t->arg[0]->dep && !same_type(t->arg[0], u->arg[0]))
            return strip(u->arg[0])->k == TY_PRIM && strip(u->arg[0])->tag == T_INT && strip(t->arg[0])->k == TY_PRIM
                ? 2
                : -1;
        return bad;
    }
    case TY_ARR:
        if (v.t != T_ARR || v.a->h.flag == A_TUPLE) return -1;
        if (v.a->n && t->arg[0] && !t->arg[0]->dep && rust_fit(aget(v.a, 0), t->arg[0], te) < 0) return -1;
        return t->num && v.a->h.flag == A_ARRAY && t->num != (i64)v.a->n + 1 && !t->size ? -1 : 1;
    case TY_TUPLE:
        if (v.t != T_ARR || v.a->h.flag != A_TUPLE || (int)v.a->n != t->narg) return -1;
        for (int i = 0; i < t->narg; i++)
            if (rust_fit(aget(v.a, i), t->arg[i], te) < 0) return -1;
        return bad;
    case TY_FN: return v.t == T_FUN ? 0 : -1;
    case TY_VOID: return v.t == T_NIL ? 0 : -1;
    }
    return 10;
}

// ---- moving, copying, cloning -------------------------------------------------------------------
val own(val v) {
    if (v.t == T_OBJ) {
        struct inst *o = v.in;
        if (!o->c->copy || !o->c->nf) return v;
        struct inst *in = gc_new(K_INST, sizeof *in + o->c->nf * sizeof(val));
        in->c = o->c, in->te = o->te;
        for (int i = 0; i < o->c->nf; i++) in->f[i] = o->f[i].t >= T_STR ? own(o->f[i]) : o->f[i];
        return vobj(T_OBJ, in);
    }
    if (v.t == T_ARR && (v.a->h.flag == A_TUPLE || v.a->h.flag == A_ARRAY)) {
        struct arr *a = acopy(v.a);
        if (!a->h.ek)
            for (u32 i = 0; i < a->n; i++) {
                val *p = &((val *)adata(a))[i];
                if (p->t >= T_STR) *p = own(*p);
            }
        return vA(a);
    }
    return v;
}

val rust_copy(val v) { return rclone(v); }

val rclone(val v) {
    v = follow(v);
    switch (v.t) {
    case T_STR: return vS(str_new(v.s->s, (int)v.s->len));
    case T_OBJ: {
        struct cls *c = v.in->c;
        struct func *fn = user_fn(c, U_CLONE);
        if (fn) return call_func(fn, lend(v), SP, 0, NULL, NULL);
        if (!c->nf) return vobj(T_OBJ, v.in);
        if (!derives(c, DV_CLONE | DV_COPY) && !c->copy)
            syntax_error(cur_line(), 1, "no method named `clone` found for %s `%s` in the current scope",
                c->kind == C_VARIANT ? "enum" : "struct", c->kind == C_VARIANT ? c->super->name->s : c->name->s);
        struct inst *in = new_inst(c, v.in->te);
        val r = vobj(T_OBJ, in);
        for (int i = 0; i < c->nf; i++)
            in->f[i] =
                v.in->f[i].x == LENT || v.in->f[i].t < T_STR || v.in->f[i].t == T_REF ? v.in->f[i] : rclone(v.in->f[i]);
        return r;
    }
    case T_ARR: {
        struct arr *a = acopy(v.a);
        val r = vA(a);
        if (a->h.flag == A_PACK || a->h.flag == A_CONST) a->h.flag = A_LIST;
        if (!a->h.ek)
            for (u32 i = 0; i < a->n; i++) {
                val x = aget(a, i);
                if (x.t >= T_STR && x.t != T_REF && x.x != LENT) x = rclone(x), ((val *)adata(a))[i] = x;
            }
        return r;
    }
    case T_MAP: {
        struct map *m = map_new(v.m->kind, v.m->set);
        val r = vobj(T_MAP, m);
        m->ty = v.m->ty;
        for (struct ent *e = map_first(v.m); e; e = map_next(v.m, e)) {
            val k = e->k.t < T_STR || e->k.x == LENT ? e->k : rclone(e->k);
            map_put(m, k, e->v.t < T_STR || e->v.x == LENT ? e->v : rclone(e->v), NULL);
        }
        return r;
    }
    case T_IT: return vI(iter_copy(v.it));
    case T_NAT: {
        struct nat *o = v.na, *r;
        switch (o->type) {
        case R_RC:
            o->i++;
            v.x = 0;
            return v;
        case R_WEAK:
            if (o->a.t == T_NAT) o->a.na->j++;
            r = nat_new(R_WEAK), r->a = o->a;
            return vobj(T_NAT, r);
        case R_CELL:
        case R_REFCELL:
        case R_ONCE:
            r = nat_new(o->type), r->ty = o->ty;
            r->a = rclone(o->a);
            return vobj(T_NAT, r);
        case R_SENDER: r = nat_new(R_SENDER), r->a = o->a, o->a.na->j++; return vobj(T_NAT, r);
        }
        return v;
    }
    }
    v.x = 0;
    return v;
}

bool droppable(val v)  // could its end be of interest?

{
    if (v.t == T_REF) return v.x == GUARD;
    if (v.x == LENT) return false;
    return v.t == T_OBJ ? !(v.in->c->super == C_ordering)
        : v.t == T_ARR  ? !v.a->h.ek
                        : v.t == T_MAP || v.t == T_FUN || (v.t == T_NAT && v.na->type != R_BIG);
}

static struct nat *guard_nat(val g) { return (struct nat *)((char *)g.p - offsetof(struct nat, a)); }
void rust_release(val g)  // a lock or a borrow ends

{
    struct nat *n = guard_nat(g);
    if (g.n) n->i--;
    else {
        n->i = 0;
        if (rust_panicking && (n->type == R_MUTEX || n->type == R_RWLOCK)) n->x = 1;  // poisoned
    }
    if (n->type != R_REFCELL) thr_wake(n, 1 << 20);
}

static void hold(val g)  // a guard that has a name counts

{
    struct nat *n = guard_nat(g);
    if (g.n) n->i++;
    else n->i = -1;
}

void bind_var(val *slot, val v) {
    *slot = v;
    if (!raii || !droppable(v)) return;
    if (v.t == T_REF) hold(v);
    clean_add(slot, NILV);
}

static struct clean *entry_of(val *slot, int low) {
    for (int i = nclean - 1; i >= low; i--)
        if (cleans[i].slot == slot) return &cleans[i];
    return NULL;
}

static bool is_place(struct node *n) {
    return n->op == E_LREF || n->op == E_CAP || n->op == E_THIS || n->op == E_FIELD || n->op == E_TFIELD ||
        n->op == E_INDEX || n->op == E_DEREF || n->op == E_SFIELD;
}

static bool on_place(struct node *n) {
    while (n->op == E_FIELD || n->op == E_INDEX || n->op == E_DEREF) n = n->a;
    return is_place(n);
}

static void out_of_temp(val v)  // f().x: the rest of it still ends with the statement

{
    for (int i = nclean - 1; i >= 0; i--) {
        val o = cleans[i].v, *p = NULL;
        if (cleans[i].slot || (o.t != T_OBJ && o.t != T_ARR) || (o.t == T_ARR && o.a->h.ek)) continue;
        int k = o.t == T_OBJ ? o.in->c->nf : (int)o.a->n;
        p = o.t == T_OBJ ? o.in->f : adata(o.a);
        for (int j = 0; j < k; j++)
            if (p[j].t == v.t && p[j].o == v.o) {
                p[j] = NILV;
                return;
            }
    }
}

static void moved(struct node *n, struct frame *f)  // the value has left this place

{
    val *p;
    int low = 0;
    switch (n->op) {
    case E_LREF: p = &f->fp[n->slot], low = f->nclean; break;
    case E_CAP:
        p = &f->clo->cap[n->slot];
        if (p->t == T_REF && f->fn->cap[n->slot].byref && p->k == AT_SLOT) p = p->p;
        break;
    case E_THIS: p = &f->self; break;
    case E_FIELD:
    case E_TFIELD: {
        val r = place(n, f);
        if (r.t == T_REF && r.k == AT_SLOT && HEAP(*r.p)) *r.p = NILV;
        return;
    }
    default: return;
    }
    struct clean *c = entry_of(p, low);
    if (c) c->v = mk(T_TAGS, 0);
    else if (n->op == E_CAP) *p = NILV;
}

// x = v, when the end of the old value matters; f: x is a variable of this function
void rust_assign_var(val *p, val v, struct frame *f) {
    struct clean *c = entry_of(p, f ? f->nclean : 0);
    val old = *p;
    if (c && c->v.t == T_TAGS) c->v = NILV;
    else if (droppable(old) && !(old.t == v.t && old.o == v.o)) {
        *p = NILV;
        destroy(old);
    }
    if (v.t == T_REF && v.x == GUARD) hold(v);
    put(p, v);
    if (!c && f && droppable(v)) clean_add(p, NILV);
}

val rust_take_out(struct node *n, val v, struct frame *f)  // E_COPY: the value of a place is used

{
    if (n->a->op == E_SFIELD)
        return ((struct field *)n->a->p)->isconst && v.t != T_STR && v.t != T_FUN ? rclone(v) : own(v);
    if (!raii) return own(v);
    if (v.x == LENT) {
        if (v.t == T_OBJ && v.in->c->copy) return own(v);
        if (v.t == T_ARR && (v.a->h.flag == A_ARRAY || v.a->h.flag == A_TUPLE)) return lend(own(v));
        return v;
    }
    if (!droppable(v)) return own(v);
    if (v.t == T_OBJ && v.in->c->copy && v.in->c->nf) return own(v);
    if (v.t == T_FUN) {
        bool any = false;
        for (int i = 0; i < v.f->ncap; i++) any |= droppable(v.f->cap[i]);
        if (!any) return v;
    }
    if (v.t == T_OBJ && (v.in->c == C_some || v.in->c == C_ok || v.in->c == C_err) && !droppable(v.in->f[0])) return v;
    if (on_place(n->a)) moved(n->a, f);
    else out_of_temp(v);
    return v.t == T_ARR ? own(v) : v;
}

val rust_take(val *p, val v)  // into a "move" closure

{
    if (!raii) return own(v);
    if (!droppable(v) || (v.t == T_OBJ && v.in->c->copy)) return own(v);
    struct clean *c = entry_of(p, 0);
    if (c) c->v = mk(T_TAGS, 0);
    return v;
}

static void drop_all(val v);

static void rust_destroy(val v) {
    if (!raii) return;
    if (v.t == T_REF) {
        if (v.x == GUARD) rust_release(v);
        return;
    }
    if (droppable(v)) drop_all(v);
}

static void drop_all(val v) {
    switch (v.t) {
    case T_OBJ: {
        struct cls *c = v.in->c;
        struct func *fn = user_fn(c, U_DROP);
        if (!c->nf && !fn) return;
        if (v.o->flag) return;  // it is gone already
        v.o->flag = 1;
        if (fn) call_func(fn, lend(v), SP, 0, NULL, NULL);
        for (int i = 0; i < c->nf; i++) rust_destroy(v.in->f[i]);
        return;
    }
    case T_ARR:
        if (v.a->h.flag == A_PACK || v.a->h.ek) return;
        for (u32 i = 0; i < v.a->n; i++) rust_destroy(aget(v.a, i));
        if (v.a->h.flag == A_LIST || v.a->h.flag == A_DEQUE) v.a->n = 0;
        return;
    case T_MAP:
        for (struct ent *e = map_first(v.m), *nx; e; e = nx)
            nx = map_next(v.m, e), rust_destroy(e->k), rust_destroy(e->v);
        map_clear(v.m);
        return;
    case T_FUN:
        for (int i = 0; i < v.f->ncap; i++)
            // a closure without any of these is copied, not moved
            if (v.f->fn && !v.f->fn->cap[i].byref && droppable(v.f->cap[i])) {
                val x = v.f->cap[i];
                v.f->cap[i] = NILV;
                rust_destroy(x);
            }
        return;
    case T_NAT: {
        struct nat *n = v.na;
        switch (n->type) {
        case R_RC:
            if (n->i > 0 && --n->i == 0) {
                val x = n->a;
                rust_destroy(x);
            }
            return;
        case R_WEAK:
            if (n->a.t == T_NAT && !n->i) n->a.na->j--, n->i = 1;
            return;
        case R_CELL:
        case R_REFCELL:
        case R_MUTEX:
        case R_RWLOCK:
        case R_ONCE: {
            val x = n->a;
            if (!n->j) n->j = 1, rust_destroy(x);
            return;
        }
        case R_SENDER:
        case R_RECEIVER: rust_drop_nat(n); return;
        }
    }
    }
}

val rust_self(struct node *n, struct func *fn, val at, val self, struct frame *f)  // what a method gets as its object

{
    if (fn->selfref == 0) {
        val v = self;
        if (v.t == T_OBJ && v.in->c->copy) return RF(fn)->selfmut ? own(v) : v;
        if (raii && droppable(v) && is_place(n->a)) moved(n->a, f);
        return v;
    }
    if (!raii) return fn->selfref == 2 && at.t == T_REF ? at : self;
    if (at.t != T_REF && !is_place(n->a) && droppable(self)) clean_add(NULL, self);
    return fn->selfref == 2 && at.t == T_REF ? at : lend(self);
}

bool consumes(struct sym *m) {
    if (!strncmp(m->s, "into", 4)) return true;
    switch (m->id) {
    case N_try_into:
    case N_and:
    case N_xor:
    case N_transpose:
    case N_leak: return true;
    case N_unwrap:
    case N_expect:
    case N_unwrap_or:
    case N_unwrap_or_else:
    case N_unwrap_or_default:
    case N_map:
    case N_and_then:
    case N_ok:
    case N_err:
    case N_ok_or:
    case N_ok_or_else:
    case N_unwrap_err:
    case N_expect_err:
    case N_map_err:
    case N_into_iter:
    case N_into_inner:
    case N_join:
    case N_into_boxed_slice:
    case N_map_or:
    case N_map_or_else:
    case N_into_keys:
    case N_into_values:
    case N_into_sorted_vec:
    case N_into_vec:
    case N_filter:
    case N_or:
    case N_or_else:
    case N_flatten:
    case N_zip: return true;
    }
    return false;
}

val rust_same(struct node *n, val r, int i) {
    switch (n->s->id) {
    case N_as_ref:
    case N_as_mut:
    case N_as_deref:
    case N_as_deref_mut:
    case N_as_slice:
    case N_as_mut_slice:
    case N_borrow:
    case N_borrow_mut:
    case N_deref:
    case N_by_ref:
    case N_iter:
    case N_iter_mut: return lend(r);
    }
    cleans[i].v = NILV;  // it lives on
    return r;
}

val rust_consume(struct node *n, val at, struct frame *f)  // the same for methods of the library

{
    // make().len(): it ends with the statement
    if (at.t != T_REF && !is_place(n->a) && droppable(at) && !consumes(n->s)) clean_add(NULL, at);
    if (at.t != T_REF || at.x == GUARD || !consumes(n->s) || !is_place(n->a)) return at;
    val v = load(at);
    // a method of what the Rc holds
    if (v.t == T_REF || !droppable(v) || (v.t == T_NAT && v.na->type == R_RC && n->s->id != N_into)) return at;
    if (v.t == T_OBJ &&
        (v.in->c->copy || ((v.in->c == C_some || v.in->c == C_ok || v.in->c == C_err) && !droppable(v.in->f[0]))))
        return at;
    moved(n->a, f);
    return v;
}

void rust_escape(val r, val *fp, val *end)  // a closure leaves the function whose variables it uses

{
    struct fun *c = r.f;
    for (int i = 0; i < c->ncap; i++)
        if (c->cap[i].t == T_REF && c->cap[i].k == AT_SLOT && c->cap[i].p >= fp && c->cap[i].p < end) {
            val v = *c->cap[i].p;
            c->cap[i] = v;
            struct clean *e = raii ? entry_of(c->cap[i].p, 0) : NULL;
            if (e) e->v = mk(T_TAGS, 0);
        }
}

// ---- through Rc and the like --------------------------------------------------------------------
val deref(val v) {
    if (v.t == T_REF) return load(v);
    if (v.t == T_NAT) {
        if (v.na->type == R_RC) return lend(v.na->a);
        if (v.na->type == R_LAZY) return inner(v);
    }
    if (v.t == T_OBJ) {
        struct func *fn = user_fn(v.in->c, U_DEREF);
        if (fn) return call_func(fn, lend(v), SP, 0, NULL, NULL);
    }
    return v;
}

val inner(val v) {
    for (;;) {
        v = follow(v);
        if (v.t != T_NAT) return v;
        if (v.na->type == R_LAZY) {
            if (!v.na->i) {
                val x = call_val(v.na->b, NULL, 0);
                v.na->a = conv(x, v.na->ty, NULL), v.na->i = 1;
            }
        } else if (v.na->type != R_RC) return v;
        v = lend(v.na->a);
    }
}

val inner_ref(val v) {
    for (;;) {
        val x = v.t == T_REF ? load(v) : v;
        if (x.t == T_REF) {
            v = x;
            continue;
        }
        if (x.t == T_NAT && x.na->type == R_LAZY) inner(x);
        if (x.t != T_NAT || (x.na->type != R_RC && x.na->type != R_LAZY)) return v;
        v = ref_slot(&x.na->a);
    }
}

// ---- a value gets a type ------------------------------------------------------------------------
static bool plain_tag(int t) { return t == T_BOOL || (t >= T_CHAR && t <= T_FLT); }

val elem_conv(struct arr *a, val v) {
    struct type *t = a->ty && a->ty->narg ? strip(a->ty->arg[0]) : NULL;
    if (!t || t->dep) return v;
    if (t->k == TY_PRIM) return v.t == T_INT || v.t == T_FLT ? conv(v, t, NULL) : v;
    return v.t >= T_STR && v.t != T_REF && v.t != T_STR ? conv(v, t, NULL) : v;
}

static void type_array(struct arr *a, struct type *t) {
    if (a->ty == t) return;
    struct type *e = strip(t->arg[0]);
    if (!e) return;
    if (a->h.flag == A_PACK || e->dep) return;
    a->ty = t;
    if (e->k == TY_PRIM) {
        if (!a->n && !a->b) a->h.ek = e->tag;
        else if (a->h.ek != e->tag && (a->h.ek == T_INT || a->h.ek == T_FLT || !a->n)) arepack(a, e->tag);
        else if (!a->h.ek && a->n && aget(a, 0).t != T_REF && plain_tag(aget(a, 0).t)) arepack(a, e->tag);
        return;
    }
    if (a->h.ek) {
        if (e->k == TY_NAME && !e->c && (e->name->id == N_i128 || e->name->id == N_u128)) arepack(a, 0);
        else return;
    }
    for (u32 i = 0; i < a->n; i++) {
        val *p = &((val *)adata(a))[i];
        *p = conv(*p, e, NULL);
    }
}

val rust_conv(val v, struct type *t, struct tenv *te) {
    t = strip(t);
    if (!t) return v;
    if (t->dep) t = strip(resolve(t, te));
    if (v.t == T_REF) return v;
    switch (t->k) {
    case TY_PRIM:
        if (IS_INT(v) && t->tag >= T_I8 && t->tag <= T_U64 && v.t != T_CHAR) return cast_num(v, t->tag);
        if (IS_FLT(v) && t->tag >= T_F32) return cast_num(v, t->tag);
        return v;
    case TY_TUPLE:
        if (v.t == T_ARR && v.a->h.flag == A_TUPLE)
            for (u32 i = 0; i < v.a->n && (int)i < t->narg; i++)
                if (t->arg[i]) ((val *)adata(v.a))[i] = conv(aget(v.a, i), t->arg[i], te);
        return v;
    case TY_ARR:
        if (v.t == T_ARR && !t->dep) type_array(v.a, t);
        return v;
    case TY_NAME: {
        if (t->c) {
            if (v.t != T_OBJ || !t->narg) return v;
            struct cls *c = v.in->c;
            if (c == C_some || c == C_ok || c == C_err) {
                int i = c == C_err;
                if (i < t->narg && t->arg[i]) v.in->f[0] = conv(v.in->f[0], t->arg[i], te);
                return v;
            }
            if (!v.in->te && c->ntp && c->nf && (t->c == c || t->c == c->super) && !t->dep) {
                v.in->te = tenv_get(NULL, NULL, c->tp, t->arg, MIN(t->narg, c->ntp));
                for (int i = 0; i < c->nf; i++)
                    if (c->f[i].ty && c->f[i].ty->dep) v.in->f[i] = conv(v.in->f[i], c->f[i].ty, v.in->te);
            }
            return v;
        }
        int id = t->name ? t->name->id : 0;
        if (id == N_i128 || id == N_u128)
            return IS_INT(v)                 ? big_new(v.t == T_U64 ? (__int128)v.u : (__int128)v.i, id)
                : is_big(v) && v.na->j != id ? big_new(big_of(v), id)
                                             : v;
        if (id == N_String || !t->narg) return v;
        if (v.t == T_ARR) {
            if (v.a->h.id == 7 && id != N_Vec) return collect_as(v, t);  // collect() without a type: now it is known
            if (id == N_Vec || id == N_VecDeque || id == N_BinaryHeap) type_array(v.a, t);
            return v;
        }
        if (v.t == T_MAP && !v.m->ty) {
            v.m->ty = t;
            if (v.m->n && v.m->kind != M_TREE)
                for (struct ent *e = map_first(v.m); e; e = map_next(v.m, e)) {
                    e->k = conv(e->k, t->arg[0], te);
                    if (t->narg > 1) e->v = conv(e->v, t->arg[1], te);
                }
            else if (v.m->n && t->narg > 1)
                for (struct ent *e = map_first(v.m); e; e = map_next(v.m, e)) e->v = conv(e->v, t->arg[1], te);
            return v;
        }
        if (v.t == T_NAT && t->arg[0] && v.na->type != R_BIG && v.na->a.t != T_REF &&
            (id == N_Rc || id == N_RefCell || id == N_Cell || id == N_Mutex || id == N_RwLock)) {
            v.na->a = conv(v.na->a, t->arg[0], te), v.na->ty = strip(t->arg[0]);
            return v;
        }
        return v;
    }
    }
    return v;
}

val rust_dflt(struct type *t, struct tenv *te)  // Default::default()

{
    if (!t) return NILV;
    if (t->dep) t = resolve(t, te);
    t = strip(t);
    if (t->hash == 0 && t->k == TY_NAME && !t->size) t = hashed(t);
    val r;
    switch (t->k) {
    case TY_PRIM: return defval(t, te);
    case TY_VOID: return NILV;
    case TY_TUPLE: {
        struct arr *a = arr_new(A_TUPLE, 0, t->narg);
        for (int i = 0; i < t->narg; i++) ((val *)adata(a))[i] = rust_dflt(t->arg[i], te);
        return vA(a);
    }
    case TY_ARR: {
        u32 n = t->size ? (u32)to_i(call_body(t->size, F->fn, F->self, te)) : (u32)MAX(t->num - 1, 0);
        struct arr *a = arr_new(A_ARRAY, 0, 0);
        for (u32 i = 0; i < n; i++) {
            val x = rust_dflt(t->arg[0], te);
            if (!i && plain_tag(x.t)) a->h.ek = x.t;
            apush(a, x);
        }
        return vA(a);
    }
    case TY_NAME: {
        struct cls *c = t->c;
        if (c == C_opt) return none();
        if (c) {
            struct func *fn = user_fn(c, U_DEFAULT);
            if (fn && !fn->abstr) {
                struct node s = { .op = E_NOP };
                struct rcall rc = { .self = t };
                struct node d = { .p = &rc };
                s.d = &d;
                return call_func(fn, NILV, SP, 0, NULL, &s);
            }
            if (c->kind == C_ENUM) {
                for (int i = 1; i <= c->nconsts; i++)
                    if (RC(classes[c->id + i])->dflt) return unit_of(classes[c->id + i]);
            } else if (c->kind == C_CLASS && derives(c, DV_DEFAULT)) {
                struct tenv *in = t->narg && c->ntp ? tenv_get(NULL, NULL, c->tp, t->arg, MIN(t->narg, c->ntp)) : NULL;
                struct inst *o = new_inst(c, in);
                r = vobj(T_OBJ, o);
                for (int i = 0; i < c->nf; i++) o->f[i] = rust_dflt(c->f[i].ty, in);
                return r;
            }
            syntax_error(cur_line(), 1, "the trait bound `%s: Default` is not satisfied", c->name->s);
        }
        int id = t->name ? t->name->id : 0;
        switch (id) {
        case N_String: return vS(str_room(0));
        case N_i128:
        case N_u128: return big_new(0, id);
        case N_Vec:
        case N_VecDeque:
        case N_BinaryHeap:
        case N_HashMap:
        case N_HashSet:
        case N_BTreeMap:
        case N_BTreeSet: {
            struct rcall rc = { .self = t };
            return conv(std_call(id, N_new, NULL, NULL, 0, &rc), t, te);
        }
        case N_Rc:
        case N_RefCell:
        case N_Cell:
        case N_Mutex:
        case N_RwLock: r = rust_dflt(t->narg ? t->arg[0] : NULL, te); return std_call(id, N_new, NULL, &r, 1, NULL);
        case N_Atomic: r = rust_dflt(t->arg[0], te); return std_call(N_AtomicI32, N_new, NULL, &r, 1, NULL);
        case N_PhantomData: return NILV;
        }
        if (std_known(id, N_new)) return std_call(id, N_new, NULL, NULL, 0, NULL);
    }
    }
    syntax_error(cur_line(), 1,
        t->dep ? "type annotations needed: the type `%s` is not known here"
               : "the trait bound `%s: Default` is not satisfied",
        type_str(t));
}

// ---- type parameters of a call ------------------------------------------------------------------
static void unify(struct type *p, struct type *t, struct bound_tab *b) {
    p = strip(p), t = strip(t);
    if (!p || !t || !p->dep || t->k == TY_AUTO) return;
    if (p->k == TY_NAME && !p->c && !p->narg) {
        for (int i = 0; i < b->n; i++)
            if (b->p[i].name == p->name &&
                (!b->t[i] || (b->t[i]->k == TY_PRIM && (b->t[i]->tag == T_INT || b->t[i]->tag == T_FLT))))
                b->t[i] = t;
        return;
    }
    if (p->k == TY_ARR) {
        if (p->size && p->size->op == E_SCALL && t->k == TY_ARR && t->num > 0) {  // [T; N]
            struct type *n = mktype(TY_NUM);
            n->num = t->num - 1;
            for (int i = 0; i < b->n; i++)
                if (b->p[i].name == p->size->s) b->t[i] = hashed(n);
        }
        if (p->narg) unify(p->arg[0], elem_type(t), b);
        return;
    }
    if (p->k == TY_NAME && t->k == TY_ARR && t->narg) t = tyname(N_Vec, 1, t->arg[0], NULL);
    if (p->k != t->k ||
        (p->k == TY_NAME && (p->c != t->c || (!p->c && p->name != t->name && !(elem_type(t) && p->narg == 1)))))
        return;
    for (int i = 0; i < p->narg && i < t->narg; i++)
        if (p->arg[i] && t->arg[i]) unify(p->arg[i], t->arg[i], b);
}

struct type *here(struct type *t) { return t && t->dep && F ? resolve(t, F->te) : t; }

static struct tenv *rust_bind(struct func *fn, val self, val *a, int n, struct node *site) {
    struct rcall *rc = site && site->d ? site->d->p : NULL;
    struct rfn *r = RF(fn);
    struct bound_tab b;
    struct type *st = rc ? here(rc->self) : NULL;
    if (!r || (fn->np && !r->pty)) return NULL;  // a closure: it has the types of where it was made
    b.n = 0;
    b.p[b.n].name = SYM("Self"), b.t[b.n++] = st ? st : self.t != T_NIL ? type_of(self) : NULL;
    for (struct generics *g = r->g; g; g = g->up)
        for (int i = 0; i < g->n && b.n < 32; i++) b.p[b.n].name = g->tp[i].name, b.t[b.n++] = NULL;
    if (rc && rc->nga)
        for (int i = 0; i < rc->nga && i < r->nga; i++)
            if (rc->ga[i]->k != TY_AUTO) b.t[1 + i] = here(rc->ga[i]);
    for (int i = 0; i < n && i < fn->np; i++) unify(r->pty[i], type_of(a[i]), &b);
    if (rc && rc->hint) {
        unify(r->ret, here(rc->hint), &b);
        if (!b.t[0] && r->ret && r->ret->dep && strip(r->ret)->name == b.p[0].name && !strip(r->ret)->narg)
            b.t[0] = here(rc->hint);
    }
    if (r->self && b.t[0]) unify(r->self, b.t[0], &b);      // impl<T> Stack<T>: T from the type of the object
    if (F && F->te && fn->c && F->fn && F->fn->c == fn->c)  // Self::new() inside the same impl
        for (int i = 0; i < b.n; i++)
            if (!b.t[i] || (i == 0 && b.t[0]->dep))
                for (struct tenv *e = F->te; e; e = e->up)
                    for (int k = 0; k < e->n; k++)
                        if (e->e[k].name == b.p[i].name && e->e[k].ty) b.t[i] = e->e[k].ty;
    if (!b.t[0] && fn->c) b.t[0] = fn->c->self;
    for (int i = 0; i < b.n; i++)
        if (b.t[i] && !b.t[i]->hash && b.t[i]->k != TY_PRIM && !b.t[i]->size) b.t[i] = hashed(b.t[i]);
    return tenv_get(NULL, NULL, b.p, b.t, b.n);
}

// ---- comparing ----------------------------------------------------------------------------------
static _Noreturn void no_operator(const char *op, struct cls *c) {
    syntax_error(cur_line(), 1, "binary operation `%s` cannot be applied to type `%s`", op,
        (c->kind == C_VARIANT ? c->super : c)->name->s);
}

bool req(val a, val b) {
    a = inner(a), b = inner(b);
    if (a.t != b.t && a.t != T_OBJ && b.t != T_OBJ) {
        if (is_big(a) && IS_INT(b)) return big_of(a) == (b.t == T_U64 ? (__int128)b.u : (__int128)b.i);
        if (is_big(b) && IS_INT(a)) return req(b, a);
        if (IS_NUM(a) && IS_NUM(b)) return eq_val(a, b);
        return false;
    }
    switch (a.t) {
    case T_OBJ: {
        struct cls *c = a.in->c;
        struct func *fn = user_fn(c, U_EQ);
        if (fn) {
            struct func *g =
                b.t == T_OBJ && b.in->c == c && !fn->next ? fn : pick_method(c, fn->name, &b, 1, NULL, NULL);
            return truthy(call_func(g ? g : fn, lend(a), &b, 1, NULL, NULL));
        }
        if (b.t != T_OBJ) return false;
        if (!derives(c, DV_EQ)) no_operator("==", c);
        if (c != b.in->c) return false;
        if (a.o == b.o && !c->nf) return true;
        for (int i = 0; i < c->nf; i++)
            if (!eq_val(a.in->f[i], b.in->f[i])) return false;
        return true;
    }
    case T_ARR: {
        struct arr *x = a.a, *y = b.a;
        if (x->n != y->n) return false;
        if (x->h.ek && x->h.ek == y->h.ek && x->h.ek < T_F32)
            return !x->n || !memcmp(adata(x), adata(y), (size_t)x->n * tag_size[x->h.ek]);
        for (u32 i = 0; i < x->n; i++)
            if (!eq_val(aget(x, i), aget(y, i))) return false;
        return true;
    }
    case T_MAP:
        if (a.m->n != b.m->n) return false;
        for (struct ent *e = map_first(a.m); e; e = map_next(a.m, e)) {
            struct ent *o = map_find(b.m, e->k);
            if (!o || (!a.m->set && !eq_val(e->v, o->v))) return false;
        }
        return true;
    case T_NAT:
        if (a.na == b.na) return true;
        if (a.na->type != b.na->type) return false;
        if (a.na->type == R_BIG) return big_of(a) == big_of(b);
        if (a.na->type == R_CELL || a.na->type == R_REFCELL) return eq_val(a.na->a, b.na->a);
        return false;
    case T_IT:
        return a.it == b.it ||
            (a.it->kind == I_RANGE && b.it->kind == I_RANGE && a.it->i == b.it->i && a.it->n == b.it->n);
    case T_STR: return a.s->len == b.s->len && !memcmp(a.s->s, b.s->s, a.s->len);
    }
    return a.t == T_NIL || (a.t <= T_FLT ? eq_val(a, b) : a.o == b.o);
}

int rcmp(val a, val b) {
    a = inner(a), b = inner(b);
    if (a.t <= T_FLT && b.t <= T_FLT && a.t && b.t) return cmp_val(a, b);
    switch (a.t) {
    case T_STR:
        if (b.t == T_STR) return cmp_val(a, b);
        break;
    case T_OBJ: {
        struct cls *c = a.in->c;
        if (c == C_reverse && b.t == T_OBJ && b.in->c == c) return cmp_val(b.in->f[0], a.in->f[0]);
        struct func *fn = user_fn(c, U_CMP);
        if (fn) return order_of(call_func(fn, lend(a), &b, 1, NULL, NULL));
        if ((fn = user_fn(c, U_PCMP)) != NULL) {
            val x,
                r = call_func(b.t == T_OBJ && b.in->c == c ? fn : pick_method(c, fn->name, &b, 1, NULL, NULL), lend(a),
                    &b, 1, NULL, NULL);
            return is_some(r, &x) ? order_of(x) : 2;
        }
        if (b.t != T_OBJ) break;
        if (!derives(c, DV_ORD)) no_operator("<", c);
        if (c != b.in->c) return c->id < b.in->c->id ? -1 : 1;
        for (int i = 0; i < c->nf; i++) {
            int r = cmp_val(a.in->f[i], b.in->f[i]);
            if (r) return r;
        }
        return 0;
    }
    case T_ARR:
        if (b.t != T_ARR) break;
        for (u32 i = 0; i < a.a->n && i < b.a->n; i++) {
            int r = cmp_val(aget(a.a, i), aget(b.a, i));
            if (r) return r;
        }
        return (a.a->n > b.a->n) - (a.a->n < b.a->n);
    case T_MAP: {
        if (b.t != T_MAP) break;
        struct ent *x = map_first(a.m), *y = map_first(b.m);
        for (; x && y; x = map_next(a.m, x), y = map_next(b.m, y)) {
            int r = cmp_val(x->k, y->k);
            if (!r && !a.m->set) r = cmp_val(x->v, y->v);
            if (r) return r;
        }
        return (x != NULL) - (y != NULL);
    }
    case T_NAT:
        if (is_big(a) && is_big(b)) return (big_of(a) > big_of(b)) - (big_of(a) < big_of(b));
        if (is_big(a) && IS_INT(b)) return (big_of(a) > (__int128)b.i) - (big_of(a) < (__int128)b.i);
        if (b.t == T_NAT && (a.na->type == R_CELL || a.na->type == R_REFCELL)) return cmp_val(a.na->a, b.na->a);
        break;
    case T_NIL:
        if (b.t == T_NIL) return 0;
    }
    if (is_big(b) && IS_INT(a)) return -rcmp(b, a);
    syntax_error(cur_line(), 1, "can't compare `%s` with `%s`", type_str(type_of(a)), type_str(type_of(b)));
}

static u64 mix(u64 h, u64 x) {
    h = (h ^ x) * 0x9E3779B97F4A7C15ull;
    return h ^ h >> 29;
}

u64 rust_hash(val v) {
    v = inner(v);
    switch (v.t) {
    case T_STR: {
        if (v.s->hash) return v.s->hash;
        u64 h = 0xcbf29ce484222325ull;
        for (u32 i = 0; i < v.s->len; i++) h = (h ^ (u8)v.s->s[i]) * 0x100000001b3ull;
        h ^= h >> 32;
        return v.s->hash = (u32)h ? (u32)h : 1;
    }
    case T_OBJ: {
        struct cls *c = v.in->c;
        struct func *fn = user_fn(c, U_HASH);
        if (fn) {
            val h = vobj(T_NAT, nat_new(R_HASHER));
            hash_into(v, h);
            return hash_finish(h.na);
        }
        if (!derives(c, DV_HASH))
            syntax_error(cur_line(), 1, "the trait bound `%s: Hash` is not satisfied",
                (c->kind == C_VARIANT ? c->super : c)->name->s);
        u64 h = c->kind == C_VARIANT ? c->id : 17;
        for (int i = 0; i < c->nf; i++) h = mix(h, hash_val(v.in->f[i]));
        return h;
    }
    case T_ARR: {
        u64 h = v.a->n;
        for (u32 i = 0; i < v.a->n; i++) h = mix(h, hash_val(aget(v.a, i)));
        return h;
    }
    case T_MAP: {
        u64 h = v.m->n;
        for (struct ent *e = map_first(v.m); e; e = map_next(v.m, e))
            h = mix(h, hash_val(e->k)), h = v.m->set ? h : mix(h, hash_val(e->v));
        return h;
    }
    case T_NAT: return is_big(v) ? mix((u64)big_of(v), (u64)(big_of(v) >> 64)) : (u64)v.o >> 4;
    case T_NIL: return 3;
    }
    return IS_FLT(v) ? mix(v.u, 1) : v.u * 0x9E3779B1u;
}

// ---- operators ----------------------------------------------------------------------------------
static struct sym *op_name(int op, bool set) {
    static const char *const names[][2] = { [E_ADD - E_ADD] = { "add", "add_assign" },
        [E_SUB - E_ADD] = { "sub", "sub_assign" },
        [E_MUL - E_ADD] = { "mul", "mul_assign" },
        [E_DIV - E_ADD] = { "div", "div_assign" },
        [E_MOD - E_ADD] = { "rem", "rem_assign" },
        [E_BAND - E_ADD] = { "bitand", "bitand_assign" },
        [E_BOR - E_ADD] = { "bitor", "bitor_assign" },
        [E_BXOR - E_ADD] = { "bitxor", "bitxor_assign" },
        [E_SHL - E_ADD] = { "shl", "shl_assign" },
        [E_SHR - E_ADD] = { "shr", "shr_assign" } };
    if (op == E_NEG) return SYM("neg");
    if (op == E_NOT) return SYM("not");
    if (op < E_ADD || op > E_SHR) return NULL;
    const char *s = names[op - E_ADD][set];
    return intern(s, (int)strlen(s));
}

val pass_self(struct func *fn, val at, val v) {
    if (fn->selfref == 0) return RF(fn)->selfmut ? own(v) : v;
    return fn->selfref == 2 && at.t == T_REF ? at : lend(v);
}

static val big_arith(int op, val a, val b) {
    int tag = is_big(a) ? (int)a.na->j : (int)b.na->j;
    __int128 x = is_big(a) ? big_of(a)
        : a.t == T_U64     ? (__int128)a.u
                           : (__int128)a.i,
             y = is_big(b) ? big_of(b)
        : b.t == T_U64     ? (__int128)b.u
                           : (__int128)b.i,
             r = 0;
    bool o = false, uns = tag == N_u128;
    unsigned __int128 ux = (unsigned __int128)x, uy = (unsigned __int128)y, ur = 0;
    switch (op) {
    case E_ADD: o = uns ? __builtin_add_overflow(ux, uy, &ur) : __builtin_add_overflow(x, y, &r); break;
    case E_SUB: o = uns ? __builtin_sub_overflow(ux, uy, &ur) : __builtin_sub_overflow(x, y, &r); break;
    case E_MUL: o = uns ? __builtin_mul_overflow(ux, uy, &ur) : __builtin_mul_overflow(x, y, &r); break;
    case E_DIV:
    case E_MOD:
        if (!y)
            rpanic(op == E_DIV ? "attempt to divide by zero"
                               : "attempt to calculate the remainder with a divisor of zero");
        if (uns) ur = op == E_DIV ? ux / uy : ux % uy;
        else r = op == E_DIV ? x / y : x % y;
        break;
    case E_BAND: r = x & y, ur = ux & uy; break;
    case E_BOR: r = x | y, ur = ux | uy; break;
    case E_BXOR: r = x ^ y, ur = ux ^ uy; break;
    case E_SHL:
    case E_SHR:
        if (y < 0 || y > 127) rpanic("attempt to shift %s with overflow", op == E_SHL ? "left" : "right");
        r = op == E_SHL ? (__int128)(ux << (int)y) : x >> (int)y, ur = op == E_SHL ? ux << (int)y : ux >> (int)y;
    }
    if (o) rpanic("attempt to %s with overflow", op == E_ADD ? "add" : op == E_SUB ? "subtract" : "multiply");
    return big_new(uns ? (__int128)ur : r, tag);
}

static val set_op(int op, struct map *a, struct map *b) {
    struct map *m = map_new(a->kind, true);
    val r = vobj(T_MAP, m);
    m->ty = a->ty;
    for (struct ent *e = map_first(a); e; e = map_next(a, e)) {
        bool in = map_find(b, e->k) != NULL;
        if (op == E_BOR || (op == E_BAND ? in : !in)) map_put(m, rclone(e->k), NILV, NULL);
    }
    if (op == E_BOR || op == E_BXOR)
        for (struct ent *e = map_first(b); e; e = map_next(b, e))
            if (op == E_BOR || !map_find(a, e->k)) map_put(m, rclone(e->k), NILV, NULL);
    return r;
}

static bool rust_oper(int op, val a, val b, val *r) {
    if (op == E_INDEX) {
        bool ref = a.t == T_REF;
        val at = ref ? inner_ref(a) : a, v = inner(a);
        b = follow(b);
        if (v.t == T_MAP) {
            struct ent *e = map_find(v.m, b);
            if (!e) rpanic("%s", v.m->kind == M_TREE ? "no entry found for key" : "no entry found for key");
            *r = ref ? ref_ent(e) : e->v;
            return true;
        }
        if (b.t == T_IT && (v.t == T_ARR || v.t == T_STR)) {
            *r = index_range(v, b, false);
            return true;
        }
        if (v.t == T_ARR && IS_INT(b)) {
            if (b.u >= v.a->n) {
                if (v.a->h.flag == A_DEQUE) rpanic("%s", "out of bounds access");
                bad_element(v.a, b);
            }
            *r = ref ? ref_elem(v.a, (u32)b.u) : aget(v.a, (u32)b.u);
            return true;
        }
        if (v.t == T_OBJ) {
            struct func *fn = ref ? pick_method(v.in->c, SYM("index_mut"), &b, 1, NULL, NULL) : NULL;
            if (!fn) fn = pick_method(v.in->c, SYM("index"), &b, 1, NULL, NULL);
            if (fn) {
                *r = call_func(fn, pass_self(fn, at, v), &b, 1, NULL, NULL);
                if (!ref && r->t == T_REF) *r = follow(*r);
                return true;
            }
            if (user_fn(v.in->c, U_DEREF)) return rust_oper(op, deref(v), b, r);
        }
        if (v.t == T_STR) syntax_error(cur_line(), 1, "the type `str` cannot be indexed by `%s`", type_str(type_of(b)));
        return false;
    }
    if (op >= 256) {  // a += b on something that is no number
        op >>= 8;
        val at = inner_ref(a), v = inner(a);
        b = follow(b);
        if (v.t == T_STR && op == E_ADD && inner(b).t == T_STR) {
            struct str *s = own_str(at).s, *o = inner(b).s;
            if (o == s) o = str_new(s->s, (int)s->len);
            str_add(s, o->s, (int)o->len), s->hash = 0;
            *r = NILV;
            return true;
        }
        if (v.t == T_NIL && at.t == T_REF) {  // or_default() without a type
            store(at, op == E_SUB ? unary(E_NEG, b) : b.t == T_STR ? rclone(b) : b);
            *r = NILV;
            return true;
        }
        if (is_big(v) || (is_big(b) && IS_INT(v))) {
            store(at, big_arith(op, v, b));
            *r = NILV;
            return true;
        }
        struct sym *m = op_name(op, true);
        struct cls *c = class_of_val(v, m);
        struct func *fn = c ? pick_method(c, m, &b, 1, NULL, NULL) : NULL;
        if (fn) {
            call_func(fn, pass_self(fn, at, v), &b, 1, NULL, NULL);
            *r = NILV;
            return true;
        }
        if (v.t == T_MAP && b.t == T_MAP) {
            store(at, set_op(op, v.m, b.m));
            *r = NILV;
            return true;
        }
        static const char *const sign[] = { "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=" };
        syntax_error(cur_line(), 1, "binary assignment operation `%s` cannot be applied to type `%s`", sign[op - E_ADD],
            type_str(type_of(v)));
    }
    if (op >= E_LT && op <= E_CMP3) return false;  // eq_val and cmp_val know it
    if (a.t == T_NIL && op != E_NEG && op != E_NOT && b.t <= T_FLT)
        return *r = op == E_ADD ? b : op == E_SUB ? unary(E_NEG, b) : cast_num(vint(0), b.t), true;
    a = a.t == T_OBJ ? a : inner(a), b = b.t == T_OBJ ? b : inner(b);
    if (a.t == T_STR && op == E_ADD && b.t == T_STR) {
        // the left side is moved, so it is changed in place
        struct str *s = a.x == LENT ? str_new(a.s->s, (int)a.s->len) : a.s;
        if (b.s == s) b.s = str_new(s->s, (int)s->len);
        str_add(s, b.s->s, (int)b.s->len), s->hash = 0;
        *r = vS(s);
        return true;
    }
    if (is_big(a) || is_big(b)) {
        if (op == E_NEG) return *r = big_new(-big_of(a), (int)a.na->j), true;
        if (op == E_NOT) return *r = big_new(~big_of(a), (int)a.na->j), true;
        if ((is_big(a) || IS_INT(a)) && (is_big(b) || IS_INT(b))) return *r = big_arith(op, a, b), true;
    }
    if (a.t == T_MAP && b.t == T_MAP && a.m->set && b.m->set && op >= E_SUB && op <= E_BXOR)
        return *r = set_op(op, a.m, b.m), true;
    struct sym *m = op_name(op, false);
    if (!m) return false;
    int n = op == E_NEG || op == E_NOT ? 0 : 1;
    struct cls *c = class_of_val(a, m);
    struct func *fn = c ? pick_method(c, m, &b, n, NULL, NULL) : NULL;
    if (!fn && C_any->m) fn = pick_method(C_any, m, &b, n, NULL, NULL);
    if (fn) return *r = call_func(fn, pass_self(fn, a, a), &b, n, NULL, NULL), true;
    if (a.t == T_OBJ && user_fn(a.in->c, U_DEREF) && !IS_NUM(b)) return rust_oper(op, deref(a), b, r);
    if (a.t == T_STR && op == E_ADD)
        syntax_error(cur_line(), 1, "mismatched types: expected `&str`, found `%s`", type_str(type_of(b)));
    static const char *const what[] = { "add", "subtract", "multiply", "divide" };
    if (n && op <= E_DIV) {
        char tb[100];
        snprintf(tb, sizeof tb, "%s", type_str(type_of(op == E_ADD || op == E_SUB ? b : a)));
        syntax_error(cur_line(), 1,
            op == E_ADD       ? "cannot %s `%s` to `%s`"
                : op == E_SUB ? "cannot %s `%s` from `%s`"
                              : "cannot %s `%s` by `%s`",
            what[op - E_ADD], tb, type_str(type_of(op == E_ADD || op == E_SUB ? a : b)));
    }
    if (!n)
        syntax_error(cur_line(), 1, "cannot apply unary operator `%s` to type `%s`", op == E_NEG ? "-" : "!",
            type_str(type_of(a)));
    return false;
}

static bool rust_truth(val v) {
    if (v.t == T_NIL) return false;  // a "return" is under way
    syntax_error(cur_line(), 1, "mismatched types: expected `bool`, found `%s`", type_str(type_of(v)));
}

// ---- patterns -----------------------------------------------------------------------------------
static bool peeking;       // raii: the guard of an arm looks first, nothing is moved
val unshare(val v, val o)  // an Option that gets a reference into it: it has to be the only one with this content

{
    val x = o.in->f[0];
    // it cannot have been copied
    if (!o.in->c->nf ||
        (x.t > T_STR && !(x.t == T_OBJ && (x.in->c->copy || x.in->c->lib)) &&
            !(x.t == T_ARR && (x.a->h.flag == A_TUPLE || x.a->h.flag == A_ARRAY))))
        return o;
    struct inst *in = new_inst(o.in->c, o.in->te);
    in->f[0] = o.in->f[0].t >= T_STR ? own(o.in->f[0]) : o.in->f[0];
    val r = vobj(T_OBJ, in);
    r.x = o.x;
    store(v, r);
    return r;
}

static val part(val from, val *p) {
    return from.t == T_REF ? p->t == T_REF ? *p : ref_slot(p) : from.x == LENT ? lend(*p) : *p;
}

bool pmatch(struct node *p, val v, val *home, struct frame *f) {
    val o;
    switch (p->op) {
    case E_PANY:
    case E_PREST: return true;
    case E_PBIND:
        if (p->a && !pmatch(p->a, v, NULL, f)) return false;
        if (p->q) {  // ref, ref mut
            if (p->q == 1) v = lend(v.t == T_REF ? follow(v) : v);
            f->fp[p->slot] = v;
            return true;
        }
        if (p->w && v.t != T_REF) v = own(v);
        if (!raii) {
            f->fp[p->slot] = v;
            return true;
        }
        if (peeking) {
            f->fp[p->slot] = lend(v);
            return true;
        }
        if (home && droppable(v) && v.t != T_REF && !(v.t == T_OBJ && v.in->c->copy)) *home = NILV;
        bind_var(&f->fp[p->slot], v);
        return true;
    case E_PCONST: {
        val c = p->a ? ev(p->a, f) : p->v;
        o = v.t == T_REF ? follow(v) : v;
        if (o.t == c.t && o.t < T_F32) return o.i == c.i;
        return eq_val(o, c);
    }
    case E_PRANGE: {
        o = follow(v);
        if (p->a && cmp_val(o, p->a->op == E_CONST ? p->a->v : ev(p->a, f)) < 0) return false;
        if (!p->b) return true;
        int c = cmp_val(o, p->b->op == E_CONST ? p->b->v : ev(p->b, f));
        return p->q ? c <= 0 : c < 0;
    }
    case E_PSTRUCT: {
        o = v.t == T_REF ? follow(v) : v;
        struct cls *c = p->p;
        if (o.t != T_OBJ) o = inner(o);
        if (o.t != T_OBJ || o.in->c != c) {
            if (o.t == T_OBJ && c->kind == C_CLASS && user_fn(o.in->c, U_DEREF)) return pmatch(p, deref(o), NULL, f);
            return false;
        }
        if (!p->a) return true;
        if (v.t == T_REF && p->lin && (c == C_some || c == C_ok || c == C_err)) o = unshare(v, o);
        val from = v.t == T_REF ? v : o;
        if (p->q == 1) {
            int i = 0, k = 0, rest = p->slot, n = 0;
            if (rest >= 0)
                for (struct node *x = p->a; x; x = x->next) n++;
            for (struct node *x = p->a; x; x = x->next, i++) {
                if (i == rest) {
                    k = c->nf - (n - i - 1);
                    continue;
                }
                if (!pmatch(x, part(from, &o.in->f[k]), &o.in->f[k], f)) return false;
                k++;
            }
            return true;
        }
        for (struct node *x = p->a; x; x = x->next)
            if (!pmatch(x->a, part(from, &o.in->f[x->slot]), &o.in->f[x->slot], f)) return false;
        return true;
    }
    case E_PTUPLE: {
        o = v.t == T_REF ? follow(v) : v;
        if (o.t == T_NIL) return !p->a;
        if (o.t != T_ARR) o = inner(o);
        if (o.t != T_ARR)
            syntax_error(SITE_POS(p->line), "mismatched types: expected `%s`, found tuple", type_str(type_of(o)));
        val from = v.t == T_REF ? v : o, *d = adata(o.a);
        int i = 0, rest = p->slot, n = 0;
        u32 k = 0;
        for (struct node *x = p->a; x; x = x->next) n++;
        if (rest<0 ? n != (int)o.a->n : n - 1>(int) o.a->n)
            syntax_error(SITE_POS(p->line),
                "mismatched types: expected a tuple with %u elements, found one with %d elements", o.a->n, n);
        for (struct node *x = p->a; x; x = x->next, i++) {
            if (i == rest) {
                k = o.a->n - (u32)(n - i - 1);
                continue;
            }
            if (!pmatch(x, part(from, &d[k]), &d[k], f)) return false;
            k++;
        }
        return true;
    }
    case E_PSLICE: {
        o = inner(v);
        if (o.t != T_ARR) return false;
        int i = 0, rest = p->slot, n = 0;
        u32 k = 0;
        for (struct node *x = p->a; x; x = x->next) n++;
        if (rest<0 ? n != (int)o.a->n : n - 1>(int) o.a->n) return false;
        for (struct node *x = p->a; x; x = x->next, i++) {
            if (i == rest) {
                u32 m = o.a->n - (u32)(n - 1);
                if (x->op == E_PBIND) {
                    struct arr *s = aslice(o.a, k, m);
                    s->h.flag = A_PACK;
                    f->fp[x->slot] = lend(vA(s));
                }
                k += m;
                continue;
            }
            val e = v.t == T_REF ? ref_elem(o.a, k) : aget(o.a, k);
            if (e.t == T_REF && load(e).t == T_REF) e = load(e);
            if (!pmatch(x, v.x == LENT ? lend(e) : e, NULL, f)) return false;
            k++;
        }
        return true;
    }
    case E_POR:
        for (struct node *x = p->a; x; x = x->next)
            if (pmatch(x, v, home, f)) return true;
        return false;
    case E_PREF: o = v.t == T_REF ? load(v) : v; return pmatch(p->a, o.x == LENT || !raii ? own(o) : o, NULL, f);
    }
    return false;
}

// ---- the nodes ----------------------------------------------------------------------------------
static val from_vals(int flag, val *a, u32 n)  // a new array of these values, packed when they are all of one kind

{
    int t = n && plain_tag(a[0].t) && flag != A_TUPLE ? a[0].t : 0;
    for (u32 i = 1; i < n && t; i++)
        if (a[i].t != t) t = 0;
    struct arr *r = arr_new(flag, t, n);
    if (t)
        for (u32 i = 0; i < n; i++) aset(r, i, a[i]);
    else if (n) memcpy(adata(r), a, n * sizeof *a);
    return vA(r);
}

// a body with "break" or "continue" in the middle of an expression
static NOINLINE val deep_body(struct node *n, struct frame *f) {
    jmp_buf jb, *old = f->loop;
    struct handler *h = H;
    val *sp = SP, r = NILV;
    f->loop = &jb;
    if (!setjmp(jb)) r = ev(n->a, f);
    else H = h, SP = sp, F = f;
    f->loop = old;
    return r;
}

static struct type *err_type(struct frame *f) {
    struct type *t = f->fn->lang ? strip(RF(f->fn)->ret) : NULL;
    if (t && t->dep) t = strip(resolve(t, f->te));
    return t && t->c == C_res && t->narg > 1 ? strip(t->arg[1]) : NULL;
}

static NOINLINE val try_fail(struct node *n, val v, struct frame *f) {
    val o = inner(v), r = o;
    if (o.t != T_OBJ || (o.in->c != C_err && o.in->c != C_none)) {
        if (o.t == T_NIL) return NILV;
        syntax_error(SITE_POS(n->line), "the `?` operator can only be applied to values that implement `Try`");
    }
    f->line = n->line;
    if (o.in->c == C_err) {
        struct type *t = err_type(f);
        val e = o.in->f[0], c = t ? rust_from(e, t) : e;
        r = c.t == e.t && c.o == e.o ? o : err(c);
    }
    f->ret = r, f->ctl = CTL_RETURN, f->label = NULL;
    if (n->q) longjmp(*f->deep, 1);
    return NILV;
}

static val get_disc(struct cls *c) {
    struct rcls *r = RC(c);
    if (r->special) {  // the number is an expression
        struct cls *e = c->super;
        i64 d = 0;
        for (int i = 1; i <= e->nconsts; i++) {
            struct rcls *v = RC(classes[e->id + i]);
            if (v->special) d = to_i(ev(v->discx, F));
            else if (v->discx) d = v->disc;
            v->disc = d++, v->special = 0;
        }
    }
    return mk(T_I64, r->disc);
}

static val cast_to(val v, struct type *t, struct frame *f) {
    v = inner(v);
    if (t->dep) t = resolve(t, f->te);
    t = strip(t);
    if (v.t == T_OBJ && v.in->c->kind == C_VARIANT) v = get_disc(v.in->c);
    if (t->k == TY_NAME && !t->c && (t->name->id == N_i128 || t->name->id == N_u128))
        return IS_FLT(v) ? big_new((__int128)v.d, t->name->id)
            : is_big(v)  ? big_new(big_of(v), t->name->id)
                         : big_new(v.t == T_U64 ? (__int128)v.u : (__int128)v.i, t->name->id);
    if (t->k != TY_PRIM) return v;
    if (is_big(v))
        return t->tag >= T_F32
            ? cast_num(vdbl(v.na->j == N_u128 ? (double)(unsigned __int128)big_of(v) : (double)big_of(v)), t->tag)
            : cast_num(mk(T_I64, (i64)big_of(v)), t->tag);
    if (t->tag == T_CHAR && v.t != T_CHAR && v.t != T_U8 && v.t != T_INT)
        syntax_error(cur_line(), 1, "only `u8` can be cast as `char`, not `%s`", type_str(type_of(v)));
    if (v.t == T_STR) syntax_error(cur_line(), 1, "non-primitive cast: `&str` as `%s`", type_str(t));
    if (!IS_NUM(v) && v.t != T_BOOL)
        syntax_error(cur_line(), 1, "non-primitive cast: `%s` as `%s`", type_str(type_of(v)), type_str(t));
    return cast_num(v, t->tag);
}

static NOINLINE val do_scall(struct node *n, struct frame *f) {
    val *a = SP, r;
    int k = 0;
    struct rcall *rc = n->d ? n->d->p : NULL;
    SP += n->slot;
    if (SP + 256 > stack_hi) stack_full();
    for (struct node *x = n->b; x; x = x->next) a[k++] = EV(x, f);
    f->line = n->line;
    if (n->q == 0 && n->v.i) r = std_call((int)n->v.i, n->s->id, n, a, k, rc);
    else if (n->q == 1) {  // Trait::method(x, …)
        struct cls *tr = n->p, *c;
        val v = follow(a[0]);
        c = class_of_val(v, n->s);
        struct func *fn = c ? trait_method(c, tr->name, n->s) : NULL;
        if (!fn && C_any->m) fn = trait_method(C_any, tr->name, n->s);
        if (!fn && v.t == T_NAT)
            v = inner(v), c = class_of_val(v, n->s), fn = c ? trait_method(c, tr->name, n->s) : NULL;
        if (fn && fn->next && c && tr->lib) {  // From<A>, From<B>: the arguments decide
            struct func *g = pick_method(c, n->s, a + 1, k - 1, NULL, NULL);
            if (g) fn = g;
        }
        if (fn) r = call_func(fn, pass_self(fn, a[0], v), a + 1, k - 1, NULL, n);
        else r = rust_method(a[0], n->s, a + 1, k - 1, n);
    } else {  // T::f(…), T::NAME
        struct type *t = rc->self->dep ? resolve(rc->self, f->te) : rc->self;
        struct cls *tr = n->p;
        t = strip(t);
        if (t->dep) {
            for (int i = 0; i < k && t->dep; i++) {
                struct type *u = type_of(a[i]);
                if (u && type_class(u) && find_method(type_class(u), n->s)) t = u;
            }
            if (t->dep && f->self.t && t->name->id == N_Self) t = type_of(f->self);
            if (t->dep)
                syntax_error(
                    SITE_POS(n->line), "type annotations needed: the type `%s` is not known here", type_str(t));
        }
        if (t->k == TY_NUM) {
            SP = a;
            return vsize((u64)t->num);
        }
        // a number without a type yet: the first one that knows this name
        if (t->k == TY_PRIM && (t->tag == T_INT || t->tag == T_FLT)) {
            static const u8 more[] = { T_I32, T_I64, T_U32, T_U64, T_U8, T_I8, T_I16, T_U16, T_F64, T_F32 };
            struct type *u = NULL;
            for (int i = t->tag == T_INT ? 0 : 8; i < LEN(more) && !u; i++) {
                struct type *x = prim(more[i]);
                if (find_method(type_class(x), n->s) || rust_assoc(x, n->s)) u = x;
            }
            t = u ? u : prim(t->tag == T_INT ? T_I32 : T_F64);
        }
        struct cls *c = type_class(t);
        struct item *it = n->q == 3 ? rust_assoc(t, n->s) : NULL;
        if (it) {
            struct node s = { .op = E_SFIELD, .p = it->p, .q = 1, .line = n->line };
            SP = a;
            return ev(&s, f);
        }
        struct func *fn = NULL;
        if (c) fn = tr ? trait_method(c, tr->name, n->s) : NULL;
        if (c && (!fn || fn->next)) {
            struct func *g = pick_method(c, n->s, a, k, NULL, NULL);
            if (g && !g->abstr) fn = g;
        }
        if (fn && fn->abstr) fn = NULL;
        if (fn && !fn->noself && k) r = call_func(fn, pass_self(fn, a[0], follow(a[0])), a + 1, k - 1, NULL, n);
        else if (fn) {
            struct node s = *n, d = *n->d;
            struct rcall q = *rc;
            q.self = t, d.p = &q, s.d = &d;
            r = call_func(fn, NILV, a, k, NULL, &s);
        } else {
            int id = t->k == TY_PRIM ? -t->tag : t->k == TY_ARR ? N_Vec : t->name ? t->name->id : 0;
            struct rcall q = *rc;
            q.self = t;
            if (n->q == 3) {
                r = std_const(id, n->s->id);
                if (r.t == T_TAGS)
                    syntax_error(SITE_POS(n->line),
                        "no associated item named `%s` found for type `%s` in the current scope", n->s->s, type_str(t));
            } else r = std_call(id, n->s->id, n, a, k, &q);
        }
    }
    SP = a;
    return r;
}

static NOINLINE val do_struct(struct node *n, struct frame *f) {
    struct cls *c = n->p;
    struct type *t = n->ty;
    struct tenv *te = NULL;
    if (t && c->ntp && t->narg) {
        if (t->dep) t = resolve(t, f->te);
        if (!t->dep) te = tenv_get(NULL, NULL, c->tp, t->arg, MIN(t->narg, c->ntp));
    }
    struct inst *in = new_inst(c, te);
    val r = vobj(T_OBJ, in);
    bool have[64] = { 0 };
    for (struct node *x = n->b; x; x = x->next) {
        val v = EV(x->a, f);
        if (f->ctl) return NILV;
        if (x->ty && (v.t != x->ty->tag || x->ty->k != TY_PRIM)) f->line = x->line, v = conv(v, x->ty, te);
        else if (te && c->f[x->slot].ty && c->f[x->slot].ty->dep) v = conv(v, c->f[x->slot].ty, te);
        in->f[x->slot] = v;
        if (x->slot < 64) have[x->slot] = true;
    }
    if (n->c) {
        val b = follow(ev(n->c, f));
        for (int i = 0; i < c->nf && b.t == T_OBJ; i++)
            if (i >= 64 || !have[i]) {
                in->f[i] = own(b.in->f[i]);
                if (raii && droppable(b.in->f[i])) b.in->f[i] = NILV;
            }
    }
    return r;
}

bool rust_simple_panic;                // the message is a &str, not a String
static bool only_text(struct node *n)  // rustc puts literals into the text itself

{
    struct rfmt *r = n->p;
    for (struct node *x = n->b; x; x = x->next)
        if (x->op != E_CONST || (x->v.t != T_STR && x->v.t != T_INT && x->v.t != T_I32)) return false;
    for (int i = 0; i < r->n; i++)
        if (r->p[i].arg >= 0 &&
            (r->p[i].s.ty || r->p[i].s.width >= 0 || r->p[i].s.prec >= 0 || r->p[i].warg >= 0 || r->p[i].parg >= 0))
            return false;
    return true;
}

static NOINLINE val do_fmt(struct node *n, struct frame *f) {
    struct rfmt *r = n->p;
    val a[100], dest = NILV;
    int k = 0;
    if (n->a) dest = place(n->a, f);
    for (struct node *x = n->b; x; x = x->next) a[k++] = EV(x, f);
    if (f->ctl) return NILV;
    f->line = n->line;
    struct str *o = str_room(60);
    val os = vS(o);
    fmt_run(o, r, a, k);
    if (UNLIKELY(fmt_bad)) {  // a fmt() of the program returned Err
        fmt_bad = false;
        if (n->q == F_WRITE || n->q == F_WRITELN) return err(unit_of(C_fmterr));
        rpanic("a formatting trait implementation returned an error when the underlying stream did not");
    }
    switch (n->q) {
    case F_FORMAT: return os;
    case F_PRINT:
    case F_PRINTLN: out(o->s, (int)o->len); return NILV;
    case F_EPRINT:
    case F_EPRINTLN: out_flush(), err_out(o->s, (int)o->len); return NILV;
    case F_WRITE:
    case F_WRITELN: return call_method(dest, SYM("write_text"), &os, 1, n);
    }
    rust_simple_panic = only_text(n);
    switch (n->q) {
    case F_PANIC: rpanic("%s", n->w ? "explicit panic" : o->s);
    case F_UNREACHABLE: rpanic("internal error: entered unreachable code%s%s", n->w ? "" : ": ", o->s);
    case F_TODO: rpanic("not yet implemented%s%s", n->w ? "" : ": ", o->s);
    case F_UNIMPL: rpanic("not implemented%s%s", n->w ? "" : ": ", o->s);
    }
    return NILV;
}

static NOINLINE val do_assert(struct node *n, struct frame *f) {
    if (n->q == AS_MATCHES) {
        val v = EV(n->a, f);
        int nc = nclean;
        bool was = peeking;
        peeking = true;
        bool r = pmatch(n->c, v, NULL, f) && (!n->b || truthy(ev(n->b, f)));
        peeking = was;
        if (nclean > nc) clean_to(nc);
        return vbool(r);
    }
    val a = EV(n->a, f), b;
    if (n->q == AS_DBG) {
        struct str *o = str_room(80);
        str_fmt(o, "[%s:%d:%d] %s = ", file_name, SITE_POS(n->line), n->v.s->s);
        fmt_val(o, a, &(struct fspec){ .ty = '?', .alt = 1, .width = -1, .prec = -1 });
        str_add(o, "\n", 1);
        out_flush(), err_out(o->s, (int)o->len);
        return a;
    }
    if (n->q == AS_TRUE) {
        if (truthy(a)) return NILV;
        f->line = n->line;
        if (n->c) {
            val m = follow(ev(n->c, f));
            rust_simple_panic = n->c->op == E_CONST || (n->c->op == E_FMT && only_text(n->c));
            rpanic("%s", m.s->s);
        }
        rust_simple_panic = true;
        rpanic("assertion failed: %s", n->v.s->s);
    }
    b = EV(n->b, f);
    f->line = n->line;
    if (eq_val(a, b) == (n->q == AS_EQ)) return NILV;
    struct str *x = fmt_str(a, '?'), *y = fmt_str(b, '?');
    const char *m = n->c ? follow(ev(n->c, f)).s->s : NULL;
    rpanic("assertion `left %s right` failed%s%s\n  left: %s\n right: %s", n->q == AS_EQ ? "==" : "!=", m ? ": " : "",
        m ? m : "", x->s, y->s);
}

static void set_parts(struct node *t, val v, struct frame *f)  // (a, b) = (b, a)

{
    val o = follow(v);
    if (o.t != T_ARR) syntax_error(SITE_POS(t->line), "mismatched types in this assignment");
    int i = 0, n = t->slot;
    for (struct node *x = t->b; x; x = x->next, i++) {
        if (x->op == E_PANY) continue;
        if (x->op == E_RANGE) {  // ".."
            i += (int)o.a->n - n;
            continue;
        }
        if (i >= (int)o.a->n) break;
        val e = aget(o.a, (u32)i);
        if (x->op == E_TUPLE || x->op == E_ARRAY) set_parts(x, e, f);
        else {
            val r = place(x, f);
            if (raii && r.k == AT_SLOT && x->op == E_LREF) rust_assign_var(r.p, e, f);
            else store(r, e);
        }
    }
}

enum { STAYS = 3 };                            // x of a temporary value that lives as long as its block: let x = &f();
static void statement_end(int from, val keep)  // the temporary values of a "let" end, its variables stay

{
    for (int i = nclean - 1; i >= from; i--) {
        if (i >= nclean || cleans[i].slot || cleans[i].v.x == STAYS) continue;
        val v = cleans[i].v;
        memmove(&cleans[i], &cleans[i + 1], (nclean - i - 1) * sizeof *cleans), nclean--;
        if (v.t == keep.t && v.o == keep.o) continue;
        SP++[0] = v;
        rust_destroy(v);
        SP--;
    }
}

static bool lets(struct node *n) { return n->op == E_LET || (n->op == E_AND && (lets(n->a) || lets(n->b))); }
val rust_scoped(struct node *n, struct frame *f)  // "if" and "while", when the end of a value matters

{
    int nc = nclean;
    val r = NILV;
    if (n->op == E_IF) {
        bool yes = truthy(EV(n->a, f));
        if (nclean > nc && !f->ctl && (!yes || !lets(n->a))) clean_to(nc);
        if (!f->ctl) r = yes ? ev(n->b, f) : n->c ? ev(n->c, f) : NILV;
        if (nclean > nc) clean_keep(nc, f->ctl ? f->ret : r);
        return r;
    }
    for (;;) {
        f->line = n->line;
        bool yes = truthy(EV(n->a, f));
        if (nclean > nc && !f->ctl && (!yes || !lets(n->a))) clean_to(nc);
        if (f->ctl || !yes) break;
        ev(n->b, f);
        if (nclean > nc) clean_keep(nc, f->ctl ? f->ret : NILV);
        extern int budget;
        if (UNLIKELY(--budget < 0)) thr_yield();
        if (UNLIKELY(f->ctl)) {
            bool mine = !f->label || f->label == n->s;
            if (f->ctl == CTL_BREAK && mine) f->ctl = 0, f->label = NULL;
            else if (f->ctl == CTL_CONTINUE && mine) {
                f->ctl = 0, f->label = NULL;
                continue;
            }
            return NILV;
        }
    }
    if (nclean > nc) clean_keep(nc, f->ret);
    return NILV;
}

static val rust_ev(struct node *n, struct frame *f) {
    val v, w;
    switch (n->op) {
    case E_THIS: return f->self;
    case E_MATCH: {
        v = n->q ? place(n->a, f) : EV(n->a, f);
        if (UNLIKELY(f->ctl)) return NILV;
        int nc = nclean;
        val tmp = v, *home = NULL;  // raii: what nobody takes out of a temporary value ends here
        if (UNLIKELY(raii) && !n->q && v.x != LENT && !is_place(n->a) && n->a->op != E_CONST && droppable(v))
            home = &tmp, clean_add(&tmp, NILV), nc++;
        for (struct node *a = n->b; a; a = a->next) {
            if (a->b) {
                bool was = peeking;
                peeking = raii;
                bool hit = pmatch(a->c, v, NULL, f) && truthy(EV(a->b, f));
                peeking = was;
                if (!hit) {
                    if (nclean > nc) clean_to(nc);
                    continue;
                }
                if (raii) pmatch(a->c, v, home, f);
            } else if (!pmatch(a->c, v, home, f)) continue;
            if (home) nc--;
            f->line = a->a->line;
            val r = EV(a->a, f);
            if (UNLIKELY(nclean > nc)) {
                val keep = f->ctl ? f->ret : r;
                clean_keep(nc, keep);
            }
            return r;
        }
        if (v.t == T_NIL && f->ctl) return NILV;
        syntax_error(SITE_POS(n->line), "non-exhaustive patterns: `%s` not covered", fmt_str(v, '?')->s);
    }
    case E_LET:
        v = n->q ? place(n->a, f) : EV(n->a, f);
        if (UNLIKELY(f->ctl)) return vbool(false);
        // what the pattern leaves ends with the "if"
        if (UNLIKELY(raii) && !n->q && v.x != LENT && v.t != T_REF && !is_place(n->a) && n->a->op != E_CONST &&
            droppable(v)) {
            int k = nclean;
            val rest = v;
            clean_add(NULL, v);
            bool hit = pmatch(n->c, v, &rest, f);
            cleans[k].v = rest;
            return vbool(hit);
        }
        return vbool(pmatch(n->c, v, NULL, f));
    case E_TRY:
        v = EV(n->a, f);
        if (UNLIKELY(f->ctl)) return NILV;
        if (LIKELY(v.t == T_OBJ && (v.in->c == C_ok || v.in->c == C_some)))
            return v.x == LENT ? lend(v.in->f[0]) : v.in->f[0];
        if (v.t == T_REF && is_some(v, &w)) return w;
        return try_fail(n, v, f);
    case E_MAKE: {
        struct cls *c = n->p;
        if (n->slot == 1) {
            v = EV(n->b, f);
            if (UNLIKELY(f->ctl)) return NILV;
            struct type *t = c->f[0].ty;
            if (t && !t->dep && !c->lib) v = conv(v, t, NULL);
            return wrap1(c, v);
        }
        struct inst *in = new_inst(c, NULL);
        int i = 0;
        for (struct node *x = n->b; x; x = x->next, i++) {
            v = EV(x, f);
            if (UNLIKELY(f->ctl)) return NILV;
            struct type *t = c->f[i].ty;
            in->f[i] = t && !t->dep ? conv(v, t, NULL) : v;
        }
        return vobj(T_OBJ, in);
    }
    case E_STRUCT: return do_struct(n, f);
    case E_SCALL: return do_scall(n, f);
    case E_FMT: return do_fmt(n, f);
    case E_ADDR:
        v = n->q ? place(n->a, f) : EV(n->a, f);
        if (UNLIKELY(raii) && HEAP(v) && v.t != T_REF) {
            if (!is_place(n->a) && n->a->op != E_CONST && droppable(v)) v.x = n->w ? STAYS : 0, clean_add(NULL, v);
            v.x = LENT;
        }
        return v;
    case E_TEMP:  // only looked at: it ends with the statement
        v = EV(n->a, f);
        if (v.t == T_REF) {
            if (v.x == GUARD && n->a->op == E_METHOD) hold(v), clean_add(NULL, v);
        } else if (droppable(v)) v.x = n->w ? STAYS : 0, clean_add(NULL, v), v.x = LENT;
        return v;
    case E_DEREF:
        v = EV(n->a, f);
        if (v.t == T_REF) {
            if (v.k == AT_SLOT) return *v.p;
            return load(v);
        }
        if (v.t < T_STR) return v;
        f->line = n->line;
        return deref(v);
    case E_TUPLE: {
        struct arr *a = arr_new(A_TUPLE, 0, (u32)n->slot);
        u32 i = 0;
        for (struct node *x = n->b; x; x = x->next) {
            v = EV(x, f);
            if (UNLIKELY(f->ctl)) return NILV;
            ((val *)a->b->data)[i++] = v;
        }
        return vA(a);
    }
    case E_LIST:
    case E_ARRAY: {
        val *a = SP;
        u32 i = 0;
        SP += n->slot;
        if (SP + 256 > stack_hi) stack_full();
        for (struct node *x = n->b; x; x = x->next) {
            a[i++] = EV(x, f);
            if (UNLIKELY(f->ctl)) return SP = a, NILV;
        }
        v = from_vals(n->op == E_LIST ? A_LIST : A_ARRAY, a, i);
        SP = a;
        return v;
    }
    case E_REPEAT: {
        v = EV(n->a, f), w = follow(EV(n->b, f));
        if (UNLIKELY(f->ctl)) return NILV;
        if (w.i < 0 || w.i > INT32_MAX) rpanic("capacity overflow");
        int t = plain_tag(v.t) ? v.t : 0;
        u32 c = (u32)w.i;
        struct arr *a = arr_new(n->q ? A_LIST : A_ARRAY, t, c);
        val r = vA(a);
        if (t) {
            if (v.i || t >= T_F32)
                for (u32 i = 0; i < c; i++) aset(a, i, v);
        } else
            for (u32 i = 0; i < c; i++) ((val *)a->b->data)[i] = i + 1 < c ? v.x == LENT ? v : rclone(v) : v;
        return r;
    }
    case E_RANGE: return range_new(n->a ? EV(n->a, f) : NILV, n->b ? EV(n->b, f) : NILV, n->q);
    case E_CAST: v = EV(n->a, f), f->line = n->line; return cast_to(v, n->ty, f);
    case E_DECLN: {
        int nc = nclean;
        if (!n->a) {  // let x;
            if (n->c->op == E_PBIND) f->fp[n->c->slot] = NILV, raii ? clean_add(&f->fp[n->c->slot], NILV) : (void)0;
            return NILV;
        }
        v = n->q ? place(n->a, f) : EV(n->a, f);
        if (UNLIKELY(f->ctl)) return NILV;
        if (n->ty) f->line = n->line, v = conv(v, n->ty, f->te);
        if (raii && nclean > nc) SP++[0] = v, statement_end(nc, v), SP--;
        // let _ = f(); let (a, _) = f();
        if (UNLIKELY(raii) && n->c->op != E_PBIND && !n->q && v.x != LENT && !is_place(n->a) && droppable(v)) {
            bool hit = pmatch(n->c, v, NULL, f);
            if (hit || !n->b) {
                destroy(v);
                if (hit) return NILV;
            }
        } else if (LIKELY(pmatch(n->c, v, NULL, f))) return NILV;
        if (n->b) {
            ev(n->b, f);
            return NILV;
        }
        syntax_error(SITE_POS(n->line), "refutable pattern in local binding: `%s` not covered", fmt_str(v, '?')->s);
    }
    // takes the element of a loop apart
    case E_EACH: pmatch(n->c, f->fp[n->slot], NULL, f); return NILV;
    case E_DEEPB: return deep_body(n, f);
    case E_LABEL: {
        struct node b = { .a = n->b };
        v = n->q ? deep_body(&b, f) : ev(n->b, f);
        if (f->ctl == CTL_BREAK && f->label == n->s) v = f->ret, f->ctl = 0, f->label = NULL;
        return v;
    }
    case E_SETN:
        v = EV(n->b, f);
        if (UNLIKELY(f->ctl)) return NILV;
        if (n->a->op != E_PANY) set_parts(n->a, v, f);
        else if (raii && droppable(v)) destroy(v);
        return NILV;
    case E_ASSERT: return do_assert(n, f);
    case E_EXPR: {  // a statement: what it leaves behind ends here
        int nc = nclean;
        v = EV(n->a, f);
        if (n->q && !f->ctl && droppable(v) && v.t != T_REF) destroy(v);
        if (nclean > nc) clean_keep(nc, f->ctl ? f->ret : NILV);
        return NILV;
    }
    case E_OWNERS:
        if (f->fn->selfref == 0 && !f->fn->noself && droppable(f->self)) clean_add(&f->self, NILV);
        for (int i = 0; i < n->slot; i++)
            if (droppable(f->fp[i])) v = f->fp[i], bind_var(&f->fp[i], v);
        return NILV;
    case E_SFIELD: {
        struct field *s = n->p;
        if (s->init && !s->busy) {
            struct node *i = s->init;
            s->busy = 1;
            s->sv = ev(i, f);
            if (s->ty && !s->ty->dep) s->sv = conv(s->sv, s->ty, NULL);
            if (s->sv.t == T_NAT && s->sv.na->type == R_LAZY && s->ty)
                s->sv.na->ty = s->ty->narg ? strip(s->ty->arg[0]) : NULL;
            s->init = NULL, s->busy = 0;
        } else if (s->busy)
            syntax_error(SITE_POS(s->line), "cycle detected when evaluating the constant `%s`", s->name->s);
        n->q = 0;
        return NILV;
    }
    }
    die("%s:%d: this is not a part of Micro Rust yet (node %d)", file_name, n->line & 0xFFFFF, n->op);
}

static val rust_place(struct node *n, struct frame *f) {
    val v;
    switch (n->op) {
    case E_THIS: return f->self.t >= T_STR || f->self.t == T_REF ? f->self : ref_slot(&f->self);
    case E_DEREF:
        v = place(n->a, f);
        if (v.t != T_REF) {  // a temporary: Rc::new(x), or the object itself
            v = v.t == T_NAT && v.na->type == R_RC ? ref_slot(&v.na->a) : v;
            return v;
        }
        {
            val x = load(v);
            if (x.t == T_REF) return x;
            if (x.t == T_NAT && (x.na->type == R_RC || x.na->type == R_LAZY)) return inner(x), ref_slot(&x.na->a);
            if (x.t == T_OBJ && !(n->a->op == E_THIS)) {
                struct func *fn = user_fn(x.in->c, U_DEREFM);
                if (!fn) fn = user_fn(x.in->c, U_DEREF);
                if (fn) return call_func(fn, pass_self(fn, v, x), SP, 0, NULL, NULL);
            }
            return v;
        }
    case E_FIELD:
        v = inner_ref(place(n->a, f));
        {
            val o = inner(v);
            if (o.t == T_NAT && (o.na->type == R_REFCELL || o.na->type == R_MUTEX))
                syntax_error(SITE_POS(n->line), "no field `%s` on type `%s`", n->s->s, type_str(type_of(o)));
            for (int i = 0; i < 8 && o.t == T_OBJ; i++) {
                int k = field_index(o.in->c, n->s);
                if (k >= 0) return o.in->f[k].t == T_REF ? ref_slot(&o.in->f[k]) : ref_slot(&o.in->f[k]);
                struct func *fn = user_fn(o.in->c, U_DEREFM);
                if (!fn) fn = user_fn(o.in->c, U_DEREF);
                if (!fn) break;
                v = call_func(fn, pass_self(fn, v, o), SP, 0, NULL, NULL), o = inner(v);
            }
            if (o.t == T_ARR && o.a->h.flag == A_TUPLE && isdigit((u8)n->s->s[0]) && atoi(n->s->s) < (int)o.a->n)
                return ref_slot(&((val *)adata(o.a))[atoi(n->s->s)]);
            return ev(n, f);
        }
    case E_COPY: return ev(n, f);
    default: return ev(n, f);
    }
}

static val rust_attr(val o, struct sym *s) {
    bool lent = o.x == LENT;
    if (o.t == T_ARR && isdigit((u8)s->s[0])) {
        int i = atoi(s->s);
        if (i < (int)o.a->n && o.a->h.flag == A_TUPLE) return lent ? lend(aget(o.a, (u32)i)) : aget(o.a, (u32)i);
        return NOVAL;
    }
    if (o.t == T_NAT) {
        val v = inner(o);
        if (v.t == T_NAT) return NOVAL;
        if (v.t == T_OBJ) {
            int i = field_index(v.in->c, s);
            if (i >= 0) return v.in->f[i];
        }
        return rust_attr(v, s);
    }
    if (o.t == T_OBJ && user_fn(o.in->c, U_DEREF)) {
        val v = inner(deref(o));
        if (v.t == T_OBJ) {
            int i = field_index(v.in->c, s);
            if (i >= 0) return v.in->f[i];
        }
        return rust_attr(v, s);
    }
    if (o.t == T_IT && o.it->kind == I_RANGE) {
        if (s->id == N_start) return range_end(o.it, false);
        if (s->id == N_end) return range_end(o.it, true);
    }
    return NOVAL;
}

// ---- methods: first what the program wrote for the types of the library, then the library -------
void no_method(struct node *site, struct sym *m, val self) {
    self = follow(self);
    struct cls *c = self.t == T_OBJ ? self.in->c->kind == C_VARIANT ? self.in->c->super : self.in->c : NULL;
    int pos = site ? site->line : cur_line();
    if (!m) syntax_error(SITE_POS(pos), "expected function, found `%s`", type_str(type_of(self)));
    syntax_error(SITE_POS(pos), "no method named `%s` found for %s `%s` in the current scope", m->s,
        c ? c->kind == C_ENUM ? "enum" : "struct" : "type", type_str(type_of(self)));
}

static struct func *user_method(val v, struct sym *m, val *a, int n) {
    struct cls *c = class_of_val(v, m);
    struct func *fn = NULL, *first = NULL;
    if (c && v.t != T_OBJ) {
        int many = 0;
        for (struct func *f = c->m; f; f = f->next)
            if (f->name == m && !f->noself) many++, first = first ? first : f;
        if (many > 1) {  // impl T for Vec<i32>, impl T for Vec<String>
            int low = 1 << 30;
            for (struct func *f = c->m; f; f = f->next) {
                if (f->name != m || f->np != n) continue;
                int fit = rust_fit(v, RF(f)->self, NULL);
                for (int i = 0; i < n && fit >= 0; i++) {
                    int k = rust_fit(a[i], RF(f)->pty[i], NULL);
                    fit = k < 0 ? -1 : fit + k;
                }
                if (fit >= 0 && fit < low) low = fit, fn = f;
            }
        } else fn = first ? first : pick_method(c, m, a, n, NULL, NULL);
        if (fn && first && RF(fn)->self && rust_fit(v, RF(fn)->self, NULL) < 0) fn = NULL;
    }
    if (!fn && C_any->m) fn = pick_method(C_any, m, a, n, NULL, NULL);
    if (!fn && C_any->nifs && !C_any->m) fn = pick_method(C_any, m, a, n, NULL, NULL);
    return fn && !fn->abstr && !fn->noself ? fn : NULL;
}

// fmt::Display::fmt(x, f): which of the traits; -1: the one of the method around it
static int fmt_kind(struct node *site) {
    static const struct {
        const char *name;
        int ty;
    } tab[] = { { "Display", 0 }, { "Debug", '?' }, { "LowerHex", 'x' }, { "UpperHex", 'X' }, { "Octal", 'o' },
        { "Binary", 'b' }, { "LowerExp", 'e' }, { "UpperExp", 'E' }, { "Pointer", 'p' } };
    if (site && site->op == E_SCALL && site->q == SC_TRAIT)
        for (int i = 0; i < LEN(tab); i++)
            if (!strcmp(((struct cls *)site->p)->name->s, tab[i].name)) return tab[i].ty;
    return -1;
}

// on an object of the program: what is derived, and what every type has
static val obj_method(val at, val v, struct sym *m, val *a, int n, struct node *site) {
    struct cls *c = v.in->c;
    struct func *fn;
    if (c->super == C_ordering) {
        int o = c->id - C_ordering->id - 2;
        switch (m->id) {
        case N_then: return o ? v : a[0];
        case N_then_with: return o ? v : call_val(a[0], NULL, 0);
        case N_reverse: return order(-o);
        case N_is_eq: return vbool(!o);
        case N_is_ne: return vbool(o);
        case N_is_lt: return vbool(o < 0);
        case N_is_le: return vbool(o <= 0);
        case N_is_gt: return vbool(o > 0);
        case N_is_ge: return vbool(o >= 0);
        }
    }
    switch (m->id) {
    case N_clone: return rclone(v);
    case N_to_owned: return rclone(v);
    case N_eq: return vbool(req(v, a[0]));
    case N_ne: return vbool(!req(v, a[0]));
    case N_cmp: return order(rcmp(v, a[0]));
    case N_partial_cmp: {
        int r = rcmp(v, a[0]);
        return r == 2 ? none() : some(order(r));
    }
    case N_lt: return vbool(rcmp(v, a[0]) < 0);
    case N_le: return vbool(rcmp(v, a[0]) <= 0);
    case N_gt: return vbool(rcmp(v, a[0]) == 1);
    case N_ge: {
        int r = rcmp(v, a[0]);
        return vbool(r == 1 || r == 0);
    }
    case N_max:
        if (n == 1) return rcmp(a[0], v) >= 0 ? a[0] : v;
        break;
    case N_min:
        if (n == 1) return rcmp(a[0], v) < 0 ? a[0] : v;
        break;
    case N_clamp:
        if (n == 2) return rcmp(v, a[0]) < 0 ? a[0] : rcmp(v, a[1]) > 0 ? a[1] : v;
        break;
    case N_hash:
        if (n == 1) return hash_into(v, a[0]), NILV;
        break;
    case N_to_string:
        if (user_fn(c, U_DISPLAY)) return vS(fmt_str(v, 0));
        syntax_error(SITE_POS(site ? site->line : cur_line()), "`%s` doesn't implement `std::fmt::Display`",
            (c->kind == C_VARIANT ? c->super : c)->name->s);
    case N_into: {
        struct type *t = site ? here(site->ty) : NULL;
        return t ? rust_from(v, t) : v;
    }
    case N_try_into: {
        struct type *t = site ? here(site->ty) : NULL;
        if (t && t->c) {
            struct func *g = pick_method(t->c, SYM("try_from"), &v, 1, NULL, NULL);
            if (g) return call_func(g, NILV, &v, 1, NULL, NULL);
        }
        break;
    }
    case N_borrow:
    case N_as_ref:
    case N_as_mut:
    case N_borrow_mut:
    case N_by_ref:
    case N_as_any_ref:
        if (!user_fn(c, U_DEREF) || m->id == N_by_ref) return at;
        break;
    case N_fmt: return fmt_call(v, fmt_kind(site), a[0]);
    case N_type_id: return vsize((u64)(c->kind == C_VARIANT ? c->super : c)->id);
    case N_downcast_ref:
    case N_downcast_mut:
    case N_downcast:
    case N_is: {
        struct rcall *rc = site && site->d ? site->d->p : NULL;
        bool is = rc && rc->nga && val_is(v, here(rc->ga[0]));
        if (m->id == N_is) return vbool(is);
        if (m->id == N_downcast) return is ? ok(v) : err(v);
        return is ? some(at) : none();
    }
    case N_write_text: {  // write!(x, …)
        val s = a[0];
        if (find_method(c, SYM("write_str"))) return call_method(at, SYM("write_str"), &s, 1, site);
        if (find_method(c, SYM("write"))) {
            struct arr *b = arr_new(A_LIST, T_U8, s.s->len);
            if (b->n) memcpy(adata(b), s.s->s, b->n);
            val x = vA(b);
            call_method(at, SYM("write"), &x, 1, site);
            return ok(NILV);
        }
        break;
    }
    case N_write_char:
        if (find_method(c, SYM("write_str"))) {
            val s = vS(text_of(a[0]));
            return call_method(at, SYM("write_str"), &s, 1, site);
        }
        break;
    case N_write_all:
        if (find_method(c, SYM("write"))) return call_method(at, SYM("write"), a, n, site), ok(NILV);
        break;
    }
    if ((fn = user_fn(c, U_NEXT)) != NULL) {
        if (m->id == N_into_iter || m->id == N_by_ref) return at;
        return iter_method(vI(iter_new(I_USER, v, NILV)), m, a, n, site);
    }
    if (m->id == N_into_iter && user_fn(c, U_INTOITER)) return call_func(user_fn(c, U_INTOITER), v, a, n, NULL, site);
    if (user_fn(c, U_DEREF)) {
        val d = place(
            &(struct node){ .op = E_DEREF, .a = &(struct node){ .op = E_CONST, .v = at }, .line = cur_line() }, F);
        if (d.t == T_REF ? load(d).o != v.o : d.o != v.o)
            return call_method(d.t == T_REF ? d : follow(d), m, a, n, site);
    }
    int i = field_index(c, m);
    if (i >= 0 && follow(v.in->f[i]).t == T_FUN)
        syntax_error(SITE_POS(site ? site->line : cur_line()),
            "no method named `%s` found for struct `%s` in the current scope: `%s` is a field, to call it write `(….%s)(…)`",
            m->s, c->name->s, m->s, m->s);
    no_method(site, m, v);
}

val rust_method(val at, struct sym *m, val *a, int n, struct node *site) {
    if (at.t == T_TAGS) syntax_error(SITE_POS(site->line), "no function `%s` takes these arguments", m->s);
    if (m && m->id == N_fmt && n == 1 && inner(at).t != T_OBJ && fmt_kind(site) >= 0 && follow(at).t != T_NAT)
        return fmt_call(at, fmt_kind(site), a[0]);
    val v = at.t == T_REF ? follow(at) : at;
    if (!m) {
        v = inner(v);
        if (v.t == T_FUN) return call_val(v, a, n);
        no_method(site, m, v);
    }
    struct func *fn;
    if (v.t != T_OBJ ? (fn = user_method(v, m, a, n)) != NULL
            : v.in->c->kind != C_VARIANT || !v.in->c->lib
            ? (fn = C_any->m || C_any->nifs ? user_method(v, m, a, n) : NULL) != NULL
            : (fn = find_method(v.in->c, m)) != NULL || (C_any->m && (fn = user_method(v, m, a, n)) != NULL))
        if (!fn->abstr) return call_func(fn, pass_self(fn, at, v), a, n, NULL, site);
    switch (v.t) {
    case T_OBJ:
        if (v.in->c->lib && (v.in->c->super == C_opt || v.in->c->super == C_res)) return opt_method(at, m, a, n, site);
        return obj_method(at, v, m, a, n, site);
    case T_STR: return str_method(at, m, a, n, site);
    case T_ARR: return vec_method(at, m, a, n, site);
    case T_MAP: return map_method(at, m, a, n, site);
    case T_IT: return iter_method(v, m, a, n, site);
    case T_NAT:
        if (is_big(v)) return num_method(v, m, a, n, site);
        return nat_method(at, m, a, n, site);
    case T_FUN:
        if (m->id == N_clone) return v;
        if (m->id == N_call || m->id == N_call_mut || m->id == N_call_once) return call_val(v, a, n);
        no_method(site, m, v);
    case T_NIL:
        if (at.t == T_REF) {  // or_default() without a type: the method shows what it has to be
            int id = m->id == N_push || m->id == N_extend || m->id == N_len || m->id == N_iter ? N_Vec
                : m->id == N_insert    ? n == 2 ? N_HashMap : N_HashSet
                : m->id == N_entry     ? N_HashMap
                : m->id == N_push_str  ? N_String
                : m->id == N_push_back ? N_VecDeque
                                       : 0;
            if (id) {
                store(at, std_call(id, N_new, NULL, NULL, 0, NULL));
                return rust_method(at, m, a, n, site);
            }
        }
        if (m->id == N_clone) return v;
        if (m->id == N_fmt) return fmt_call(v, fmt_kind(site), a[0]);
        no_method(site, m, v);
    }
    return num_method(v, m, a, n, site);
}

val call0(val fn) { return call_val(fn, NULL, 0); }
val rust_iter(val v)  // what "for x in v" walks through

{
    val s = inner(v), x;
    if (s.t == T_OBJ) {
        struct cls *c = s.in->c;
        if (c->super == C_opt || c->super == C_res) {
            struct iter *it = iter_new(I_ONCE, NILV, NILV);
            if (v.t == T_REF && s.in->c->nf) it->x = ref_slot(&s.in->f[0]);
            else if (is_some(s, &x)) it->x = x;
            if (!(c == C_some || c == C_ok)) it->done = 1;
            return vI(it);
        }
        if (user_fn(c, U_NEXT)) return vI(iter_new(I_USER, s, NILV));
        struct func *fn = pick_method(c, SYM("into_iter"), NULL, 0, NULL, NULL);
        if (fn) {
            struct func *best = NULL;  // impl for X, for &X, for &mut X
            for (struct func *f = c->m; f; f = f->next)
                if (f->name == fn->name) {
                    struct type *t = RF(f)->self;
                    bool ref = t && t->k == TY_REF, mut = ref && t->mut;
                    if (v.t == T_REF ? mut : s.x == LENT ? ref && !mut : !ref) best = f;
                }
            val r = call_func(best ? best : fn, best && RF(best)->self->k == TY_REF && RF(best)->self->mut ? v : s, SP,
                0, NULL, NULL);
            return iter_of(r, 0);
        }
        if (user_fn(c, U_DEREF)) return iter_of(deref(s), 0);
        syntax_error(cur_line(), 1, "`%s` is not an iterator", c->name->s);
    }
    if (s.t == T_NAT && s.na->type == R_RECEIVER) return vI(iter_new(I_RECV, s, NILV));
    if (s.t == T_NAT) {
        val r = nat_method(v, SYM("into_iter"), NULL, 0, NULL);
        if (r.t == T_IT) return r;
    }
    if (s.t != T_NIL && s.t > T_FLT && s.t != T_FUN && s.t != T_NAT) return iter_of(v.t == T_REF ? inner_ref(v) : s, 0);
    syntax_error(cur_line(), 1, "`%s` is not an iterator", type_str(type_of(s)));
}

bool rust_next(val v, val *x, bool back) {
    val s = follow(v);
    struct func *fn = user_fn(s.in->c, back ? U_BACK : U_NEXT);
    if (!fn)
        syntax_error(cur_line(), 1, "the trait bound `%s: DoubleEndedIterator` is not satisfied", s.in->c->name->s);
    val r = call_func(fn, s, SP, 0, NULL, NULL);
    return is_some(r, x);
}

bool rust_recv(struct nat *ch, val *x);

// ---- panic, start and end -----------------------------------------------------------------------
bool rust_panicking;
static val *hook;  // panic::set_hook

void rust_set_hook(val h) {
    if (!hook) hook = mem(sizeof *hook);
    *hook = h;
}

const char *rust_thread_name(void);

void rpanic(const char *f, ...) {
    char b[600], *big = NULL;
    va_list ap;
    if (!strchr(f, '%')) rust_simple_panic = true;
    va_start(ap, f);
    int n = vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    if (n >= (int)sizeof b && (big = malloc((size_t)n + 1)) != NULL) {
        va_start(ap, f);
        vsnprintf(big, (size_t)n + 1, f, ap);
        va_end(ap);
    }
    val e = rust_panic(big ? big : b);
    free(big);
    throw_val(e);
}

val rust_panic(const char *msg)  // tells it at once; the stack is cleaned up afterwards

{
    static bool told;
    struct nat *p = nat_new(R_PANIC);
    p->a = vstr(msg), p->j = !rust_simple_panic, rust_simple_panic = false;
    int line = 0, col = 0;
    for (struct frame *f = F; f && !line; f = f->up)  // functions of the library do not count
        if (!f->fn || !f->fn->lib) line = f->line & 0xFFFFF, col = f->line >> 20;
    if (rust_panicking) {  // in a drop() on the way out
        const char *t = rust_thread_name();
        struct str *o = str_room(200);
        out_flush();
        str_fmt(o,
            "\nthread '%s' (%d) panicked at %s:%d:%d:\n%s\nnote: run with `RUST_BACKTRACE=1` environment variable to display a backtrace\nthread '%s' (%d) panicked at library/core/src/panicking.rs:233:5:\npanic in a destructor during cleanup\nthread caused non-unwinding panic. aborting.\n",
            t ? t : "<unnamed>", (int)syscall(SYS_gettid), file_name, line, col, msg, t ? t : "<unnamed>",
            (int)syscall(SYS_gettid));
        err_out(o->s, (int)o->len);
        leave(134);
    }
    rust_panicking = true;
    if (hook && hook->t == T_FUN) {
        val h = *hook,
            info = lib_make("PanicHookInfo", 5, p->a, vobj(T_NAT, p), vstr(file_name), mk(T_U32, line), mk(T_U32, col));
        *hook = NILV;
        call1(h, info);
        *hook = h;
        return vobj(T_NAT, p);
    }
    const char *t = rust_thread_name();
    struct str *o = str_room(200);
    out_flush();
    str_fmt(o, "\nthread '%s' (%d) panicked at %s:%d:%d:\n%s\n", t ? t : "<unnamed>", (int)syscall(SYS_gettid),
        file_name, line, col, msg);
    if (!told) str_fmt(o, "note: run with `RUST_BACKTRACE=1` environment variable to display a backtrace\n");
    told = true;
    err_out(o->s, (int)o->len);
    return vobj(T_NAT, p);
}

static void rust_uncaught(val e) {
    (void)e;
    if (nclean) clean_to(0);
    leave(101);
}

static void rust_overflow(void) {
    out_flush();
    struct str *o = str_room(200);
    const char *t = rust_thread_name();
    str_fmt(o, "\nthread '%s' (%d) has overflowed its stack\nfatal runtime error: stack overflow, aborting\n",
        t ? t : "<unknown>", (int)syscall(SYS_gettid));
    err_out(o->s, (int)o->len);
    leave(134);
}

static int rust_run(void) {
    struct func *m = rust_main();
    if (m->np) syntax_error(SITE_POS(m->line), "`main` function has wrong type");
    val r = call_func(m, NILV, SP, 0, NULL, NULL), x = follow(r);
    if (x.t == T_OBJ && x.in->c == C_err) {
        out_flush();
        struct str *o = str_room(80);
        str_add(o, "Error: ", 7);
        fmt_val(o, x.in->f[0], &(struct fspec){ .ty = '?', .width = -1, .prec = -1 });
        str_add(o, "\n", 1);
        err_out(o->s, (int)o->len);
        return 1;
    }
    if (is_some(x, &r)) x = follow(r);
    if (x.t == T_OBJ && x.in->c->lib && x.in->c->nf && !strcmp(x.in->c->name->s, "ExitCode"))
        return (int)to_i(x.in->f[0]);
    return 0;
}

static void rust_text(struct str *o, val v) { fmt_val(o, v, NULL); }

const struct language rust = {
    .name = "microrust",
    .title = "Micro Rust",
    .ext = "rs",
    .help =
        "It knows structs, enums, traits, generics, closures, iterators, pattern matching, modules, macros by example, threads and the usual parts of the standard library.\n"
        "It does not know async, crates and the borrow checker: it expects programs that rustc accepts. The full Rust is there as rustc and cargo.",
    .parse = rust_parse,
    .run = rust_run,
    .ev = rust_ev,
    .place = rust_place,
    .method = rust_method,
    .attr = rust_attr,
    .conv = rust_conv,
    .dflt = rust_dflt,
    .fit = rust_fit,
    .oper = rust_oper,
    .truth = rust_truth,
    .text = rust_text,
    .cmp = rcmp,
    .eq = req,
    .hash = rust_hash,
    .bind = rust_bind,
    .type_of = rust_type_of,
    .uncaught = rust_uncaught,
    .destroy = rust_destroy,
    .overflow = rust_overflow,
};
