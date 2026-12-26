// SPDX-License-Identifier: GPL-3.0-or-later
// Micro Rust, second part: what the names mean, and which types can be seen without running the program. This is not
// the type checker of Rust: programs are expected to be right. What is known here gives numbers, parse(), collect() and
// the like the type they need.
#include "rust.h"

struct type *ty_str, *ty_auto;
struct cls *C_opt, *C_some, *C_none, *C_res, *C_ok, *C_err, *C_ordering, *C_any, *C_reverse, *C_display, *C_debug,
    *C_fmterr, *C_cow;
static struct type *ty_usize, *ty_bool, *ty_char, *ty_void;
#define NID(t)           ((t)->name ? (t)->name->id : 0)
#define IS_NAME(t, x)    ((t) && (t)->k == TY_NAME && !(t)->c && NID(t) == (x))
#define ERR_AT(pos, ...) syntax_error((pos) & 0xFFFFF, (pos) >> 20, __VA_ARGS__)
// the parent notices "return" / "break" behind this node; the value is moved or copied; a place is wanted
enum { RS = 1, OWN = 2, LS = 4, PLACE = 8 };

// ---- finding names ------------------------------------------------------------------------------
static struct item *real(struct item *i);
static struct item *walk(struct rpath *p, int *used, bool value);

static struct item *cls_item(struct cls *c) {
    struct item *i = mem(sizeof *i);
    i->name = c->name, i->kind = D_CLS, i->p = c, i->in = root;
    return i;
}

static struct cls *variant_of(struct cls *e, struct sym *s) {
    for (int i = 1; i <= e->nconsts; i++)
        if (classes[e->id + i]->name == s) return classes[e->id + i];
    return NULL;
}

static struct item *std_item(struct sym *parent, struct sym *s)  // something of the library that is not written in Rust

{
    static struct item *list;
    for (struct item *i = stdmod->items; i; i = i->next)
        if (i->name == s && i->kind == D_CLS && isupper((u8)s->s[0])) return i;
    for (struct item *i = list; i; i = i->next)
        if (i->name == s && i->p == parent) return i;
    struct item *i = mem(sizeof *i);
    *i = (struct item){ .next = list, .name = s, .kind = D_STD, .p = parent, .in = stdmod };
    return list = i;
}

static bool known_prelude(int id)  // what every program sees without "use"

{
    switch (id) {
    case N_Option:
    case N_Some:
    case N_None:
    case N_Result:
    case N_Ok:
    case N_Err:
    case N_Vec:
    case N_String:
    case N_Box:
    case N_ToString:
    case N_Clone:
    case N_Copy:
    case N_Drop:
    case N_Iterator:
    case N_IntoIterator:
    case N_Extend:
    case N_Default:
    case N_PartialEq:
    case N_Eq:
    case N_PartialOrd:
    case N_Ord:
    case N_From:
    case N_Into:
    case N_TryFrom:
    case N_TryInto:
    case N_FromIterator:
    case N_AsRef:
    case N_AsMut:
    case N_Fn:
    case N_FnMut:
    case N_FnOnce:
    case N_Send:
    case N_Sync:
    case N_Sized:
    case N_Unpin:
    case N_ToOwned:
    case N_drop:
    case N_DoubleEndedIterator:
    case N_ExactSizeIterator:
    case N_Debug:
    case N_Hash: return id != N_Debug && id != N_Hash;
    }
    return false;
}

static int prim_tag(int id) {
    switch (id) {
    case N_bool: return T_BOOL;
    case N_char: return T_CHAR;
    case N_i8: return T_I8;
    case N_i16: return T_I16;
    case N_i32: return T_I32;
    case N_i64:
    case N_isize: return T_I64;
    case N_u8: return T_U8;
    case N_u16: return T_U16;
    case N_u32: return T_U32;
    case N_u64:
    case N_usize: return T_U64;
    case N_f32: return T_F32;
    case N_f64: return T_F64;
    }
    return 0;
}

static bool in_std(struct rmod *m) {
    while (m->up) m = m->up;
    return m == stdmod;
}

struct item *find_item(struct rmod *m, struct sym *s, bool up, bool value) {
    for (struct rmod *k = m; k; k = k->up) {
        struct item *alt = NULL;
        for (struct item *i = k->items; i; i = i->next) {
            if (i->name != s || i->glob || (i->kind == D_USE && i->busy)) continue;
            bool v = i->kind == D_FN || i->kind == D_CONST;
            if (i->kind == D_USE || i->kind == D_CLS || v == value) return i;
            alt = i;
        }
        if (alt) return alt;
        for (struct item *i = k->items; i; i = i->next) {
            if (!i->glob || i->busy) continue;
            i->busy = 1;
            struct item *t = real(i), *r = NULL;
            if (t && t->kind == D_MOD) r = find_item(t->p, s, false, value);
            else if (t && t->kind == D_CLS && ((struct cls *)t->p)->kind == C_ENUM) {
                struct cls *v = variant_of(t->p, s);
                if (v) r = cls_item(v);
            }
            // use std::collections::*
            if (!r && t && (t->kind == D_STD || (t->kind == D_MOD && in_std(t->p))) && isupper((u8)s->s[0])) {
                r = std_item(t->name, s);
                if (r->kind == D_STD && !std_known(s->id, N_new) && !std_known(s->id, 0)) r = NULL;
            }
            i->busy = 0;
            if (r) return r;
        }
        if (!up || !k->block) break;
    }
    if (!up) return NULL;
    if (m && in_std(m)) {
        for (struct item *i = stdmod->items; i; i = i->next)
            if (i->name == s) return i;
        if (isupper((u8)s->s[0])) return std_item(stdmod->name, s);
    }
    if (known_prelude(s->id)) return std_item(stdmod->name, s);
    return NULL;
}

static void path_text(struct str *o, struct rpath *p, int n) {
    for (int i = 0; i < n; i++) str_fmt(o, i ? "::%s" : "%s", p->s[i]->s);
}

static struct item *real(struct item *i)  // through "use"

{
    if (!i || i->kind != D_USE) return i;
    if (i->p) return i->p;
    bool was = i->busy;
    i->busy = 1;
    int used;
    struct item *r = walk(i->path, &used, false);
    if (!r || used < i->path->n) r = walk(i->path, &used, true);
    i->busy = was;
    if (!r || used < i->path->n) {
        struct str *o = str_room(60);
        path_text(o, i->path, i->path->n);
        struct sym *s = i->path->s[0];
        if (!r && used <= 1 && i->path->n > 1 && s->id != N_crate && s->id != N_self && s->id != N_super)
            ERR_AT(i->path->pos, "unresolved import `%s`: Micro Rust has the standard library, but no crates", s->s);
        ERR_AT(i->path->pos, "unresolved import `%s`", o->s);
    }
    return i->p = r;
}

static struct rmod *no_block(struct rmod *m) {
    while (m->block) m = m->up;
    return m;
}

static struct item *mod_item(struct rmod *m) {
    struct item *i = mem(sizeof *i);
    i->name = m->name, i->kind = D_MOD, i->p = m, i->in = m;
    return i;
}

static struct item *walk(struct rpath *p, int *used, bool value)  // modules, types and variants, as far as they go

{
    struct item *it = NULL, *nx;
    int i = 1;
    *used = 0;
    if (!p->n) return NULL;
    struct sym *s = p->s[0];
    if (s->id == N_crate) it = mod_item(in_std(p->m) ? stdmod : root);
    else if (s->id == N_self) it = mod_item(no_block(p->m));
    else if (s->id == N_super) {
        struct rmod *m = no_block(p->m)->up;
        while (m && i < p->n && p->s[i]->id == N_super) m = no_block(m)->up, i++;
        if (!m) ERR_AT(p->pos, "there are too many leading `super` keywords");
        it = mod_item(no_block(m));
    } else {
        it = p->root ? NULL : find_item(p->m, s, true, value && p->n == 1);
        if (!it && (s->id == N_std || s->id == N_core || s->id == N_alloc)) it = mod_item(stdmod);
    }
    it = real(it);
    if (!it) return NULL;
    for (; i < p->n; i++) {
        s = p->s[i];
        if (it->kind == D_MOD) {
            struct rmod *m = it->p;
            nx = find_item(m, s, false, value && i == p->n - 1);
            if (!nx && in_std(m)) nx = std_item(m->name, s);
        } else if (it->kind == D_STD && !isupper((u8)it->name->s[0]) && !prim_tag(it->name->id) &&
            it->name->id != N_str)
            nx = std_item(it->name, s);
        else if (it->kind == D_STD && prim_tag(it->name->id) && (s->id == N_consts || it->in != stdmod))
            nx = std_item(it->name, s);
        else if (it->kind == D_STD && it->name->id == N_str && isupper((u8)s->s[0])) nx = std_item(it->name, s);
        else if (it->kind == D_CLS && ((struct cls *)it->p)->kind == C_ENUM) {
            struct cls *v = variant_of(it->p, s);
            nx = v ? cls_item(v) : NULL;
        } else break;
        if (!nx) {
            *used = i;
            return it->kind == D_CLS ? it : NULL;
        }
        it = real(nx);
        if (!it) return NULL;
    }
    *used = i;
    return it;
}

// ---- types --------------------------------------------------------------------------------------
struct type *strip(struct type *t) {
    while (t && t->k == TY_REF) t = t->arg[0];
    return t;
}

static struct type *ty_new(int k, int n, struct type *a, struct type *b) {
    struct type *t = mktype(k), *v[2] = { a, b };
    t->narg = n, t->arg = v;
    return hashed(t);
}

static struct type *ref_of(struct type *t) { return t ? ty_new(TY_REF, 1, t, NULL) : NULL; }
static struct type *pair_of(struct type *a, struct type *b) { return ty_new(TY_TUPLE, 2, a, b); }
static struct type *arr_of(struct type *t) { return t ? ty_new(TY_ARR, 1, t, NULL) : NULL; }  // an array or a slice
static struct type *iter_ty(struct type *t) { return t ? tyname(N_Iterator, 1, t, NULL) : NULL; }

static struct type *opt_ty(struct type *t) {
    if (!t) return NULL;
    struct type *o = mktype(TY_NAME), *v[1] = { t };
    o->name = C_opt->name, o->c = C_opt, o->narg = 1, o->arg = v;
    return hashed(o);
}

static bool is_open(struct type *t) { return t && t->k == TY_PRIM && (t->tag == T_INT || t->tag == T_FLT); }

static bool open_inside(struct type *t) {
    if (!t) return false;
    if (is_open(t)) return true;
    for (int i = 0; i < t->narg && t->k != TY_FN; i++)
        if (open_inside(t->arg[i])) return true;
    return false;
}

struct type *elem_type(struct type *t)  // what comes out of it, one by one

{
    t = strip(t);
    if (!t) return NULL;
    if (t->k == TY_ARR) return t->arg[0];
    if (t->k != TY_NAME) return NULL;
    switch (NID(t)) {
    case N_HashMap:
    case N_BTreeMap: return t->narg > 1 ? pair_of(t->arg[0], t->arg[1]) : NULL;
    case N_Vec:
    case N_VecDeque:
    case N_HashSet:
    case N_BTreeSet:
    case N_BinaryHeap:
    case N_Iterator:
    case N_Option:
    case N_Range:
    case N_Result:
    case N_IntoIterator:
    case N_DoubleEndedIterator:
    case N_ExactSizeIterator:
    case N_LinkedList: return t->narg ? t->arg[0] : NULL;
    }
    return NULL;
}

static struct type *param_type(struct generics *g, struct sym *s)  // is it a type parameter? its bound

{
    static struct type none;
    for (; g; g = g->up)
        for (int i = 0; i < g->n; i++)
            if (g->tp[i].name == s) return g->tp[i].ty ? g->tp[i].ty : &none;
    return NULL;
}

static void fix(struct type *t);

struct type *assoc_type(struct cls *c, struct sym *s) {
    for (; c; c = c->super) {
        for (struct item *i = c->lang ? RC(c)->assoc : NULL; i; i = i->next)
            if (i->name == s && i->kind == D_TYPE) return i->ty;
        for (int k = 0; k < c->nifs; k++) {
            struct type *t = c->ifs[k] ? assoc_type(c->ifs[k], s) : NULL;
            if (t) return t;
        }
    }
    return NULL;
}

static void set_args(struct type *t, struct type **a, int n) {
    t->arg = a, t->narg = n;
    for (int i = 0; i < n; i++)
        if (a[i]) fix(a[i]), t->dep |= a[i]->dep;
}

static bool std_type(struct type *t, struct item *it, struct rpath *p)  // HashMap, Rc, …

{
    int id = it->name->id;
    struct type **a = p->ga[p->n - 1];
    int n = p->nga[p->n - 1];
    for (int i = 0; i < n; i++) fix(a[i]);
    switch (id) {
    case N_Box:
    case N_Cow:
    case N_Pin:
    case N_ManuallyDrop:
    case N_NonNull:
    case N_Ref:
    case N_RefMut:
    case N_MutexGuard:
    case N_RwLockReadGuard:
    case N_RwLockWriteGuard:
        if (!n) return t->k = TY_AUTO, true;
        struct type *in = a[id == N_Cow ? n - 1 : n - 1];
        *t = *in, t->hash = 0, t->boxed = 1;
        return true;
    case N_String:
    case N_str:
    case N_Path:
    case N_PathBuf:
    case N_OsString:
    case N_OsStr:
    case N_CString:
    case N_CStr: *t = *ty_str; return true;
    case N_i128:
    case N_u128: t->name = it->name; return true;
    case N_Arc: t->name = tyname(N_Rc, 0, NULL, NULL)->name; break;
    case N_LinkedList: t->name = tyname(N_VecDeque, 0, NULL, NULL)->name; break;
    case N_RangeInclusive:
    case N_RangeFrom:
    case N_RangeTo:
    case N_RangeFull: t->name = tyname(N_Range, 0, NULL, NULL)->name; break;
    case N_Peekable:
    case N_Rev:
    case N_Enumerate:
    case N_Skip:
    case N_Take:
    case N_StepBy:
    case N_Cycle:
    case N_Iter:
    case N_IterMut:
    case N_IntoIter:
    case N_Chars:
    case N_CharIndices:
    case N_Bytes:
    case N_Lines:
    case N_SplitWhitespace:
    case N_Split:
    case N_Windows:
    case N_Chunks:
    case N_Map:
    case N_Filter:
    case N_Zip:
    case N_Chain:
    case N_Fuse:
    case N_Args: {
        struct type *e = n ? elem_type(a[0]) : NULL;
        if (!e && n && (id == N_Iter || id == N_IntoIter || id == N_IterMut)) e = a[0];
        if (id == N_Chars) e = ty_char;
        if (id == N_Lines || id == N_SplitWhitespace || id == N_Split) e = ty_str;
        *t = *tyname(N_Iterator, e != NULL, e, NULL), t->hash = 0;
        return true;
    }
    case N_AtomicUsize:
    case N_AtomicU64:
        t->name = tyname(N_Atomic, 0, NULL, NULL)->name, t->arg = mem(sizeof *t->arg), t->arg[0] = prim(T_U64),
        t->narg = 1;
        return true;
    case N_AtomicI64:
    case N_AtomicIsize:
        t->name = tyname(N_Atomic, 0, NULL, NULL)->name, t->arg = mem(sizeof *t->arg), t->arg[0] = prim(T_I64),
        t->narg = 1;
        return true;
    case N_AtomicU32:
        t->name = tyname(N_Atomic, 0, NULL, NULL)->name, t->arg = mem(sizeof *t->arg), t->arg[0] = prim(T_U32),
        t->narg = 1;
        return true;
    case N_AtomicI32:
        t->name = tyname(N_Atomic, 0, NULL, NULL)->name, t->arg = mem(sizeof *t->arg), t->arg[0] = prim(T_I32),
        t->narg = 1;
        return true;
    case N_AtomicU8:
        t->name = tyname(N_Atomic, 0, NULL, NULL)->name, t->arg = mem(sizeof *t->arg), t->arg[0] = prim(T_U8),
        t->narg = 1;
        return true;
    case N_AtomicU16:
        t->name = tyname(N_Atomic, 0, NULL, NULL)->name, t->arg = mem(sizeof *t->arg), t->arg[0] = prim(T_U16),
        t->narg = 1;
        return true;
    case N_AtomicBool:
        t->name = tyname(N_Atomic, 0, NULL, NULL)->name, t->arg = mem(sizeof *t->arg), t->arg[0] = ty_bool, t->narg = 1;
        return true;
    default: t->name = it->name;
    }
    set_args(t, a, n);
    return true;
}

static void fix_name(struct type *t, struct rpath *p) {
    struct sym *s = p->n ? p->s[0] : NULL;
    int last = p->n - 1;
    t->size = NULL;
    if (p->self) {  // <T as Trait>::Name
        fix(p->self);
        if (p->as) fix(p->as);
        struct type *b = strip(p->self), *r = p->n ? NULL : b;
        if (p->n && b && b->c) r = assoc_type(b->c, p->s[0]);
        if (r) fix(r), *t = *r, t->hash = 0, t->rval = 1;
        else t->k = TY_AUTO;
        return;
    }
    if (s->id == N_Self) {
        struct type *self = p->g ? p->g->self : NULL;
        if (p->n == 1) {
            if (self) fix(self), *t = *self, t->hash = 0, t->rval = 1;
            else t->dep = 1;  // in a trait: whoever it is
            return;
        }
        for (struct generics *g = p->g; g; g = g->up)
            for (struct impl *im = impls; im; im = im->next)
                if (im->g == g)
                    for (struct item *i = im->assoc; i; i = i->next)
                        if (i->kind == D_TYPE && i->name == p->s[1]) {
                            fix(i->ty), *t = *i->ty, t->hash = 0, t->rval = 1;
                            return;
                        }
        struct type *b = strip(self), *r = b && b->c ? assoc_type(b->c, p->s[1]) : NULL;
        if (r) fix(r), *t = *r, t->hash = 0, t->rval = 1;
        else t->k = TY_AUTO;
        return;
    }
    if (param_type(p->g, s)) {
        if (p->n > 1) t->k = TY_AUTO;
        else t->dep = 1;
        return;
    }
    int used, tag = p->n == 1 ? prim_tag(s->id) : 0;
    struct item *it = walk(p, &used, false);
    if (tag && (!it || it->kind == D_STD)) {
        *t = *prim(tag), t->rval = 1;
        return;
    }
    if (!it && p->n == 1 && (s->id == N_str || s->id == N_i128 || s->id == N_u128))
        it = std_item(stdmod->name, s), used = 1;
    if (it && used < p->n) {
        if (it->kind == D_CLS || it->kind == D_STD || it->kind == D_TYPE) {  // Type::Name
            t->k = TY_AUTO;
            struct type *r = it->kind == D_CLS ? assoc_type(it->p, p->s[used]) : NULL;
            if (r) fix(r), *t = *r, t->hash = 0, t->rval = 1;
            return;
        }
        it = NULL;
    }
    if (!it) {
        struct sym *n = p->s[last];
        if (p->n == 1 && (std_known(n->id, N_new) || std_known(n->id, 0)))
            ERR_AT(p->pos, "cannot find type `%s` in this scope; it has to be imported with `use`", n->s);
        ERR_AT(
            p->pos, p->n > 1 ? "failed to resolve: could not find `%s`" : "cannot find type `%s` in this scope", n->s);
    }
    switch (it->kind) {
    case D_CLS: {
        struct cls *c = it->p;
        if (c->kind == C_VARIANT) ERR_AT(p->pos, "expected type, found variant `%s`", c->name->s);
        t->c = c, t->name = c->name;
        set_args(t, p->ga[last], p->nga[last]);
        return;
    }
    case D_TYPE: {
        fix(it->ty);
        struct type *r = it->ty;
        int n = p->nga[last];
        for (int i = 0; i < n; i++) fix(p->ga[last][i]);
        if (r->dep && n && it->g && it->g->n)
            r = resolve(r, tenv_get(NULL, NULL, it->g->tp, p->ga[last], MIN(n, it->g->n)));
        *t = *r, t->hash = 0, t->rval = 1;
        return;
    }
    case D_STD:
        if (tag || prim_tag(it->name->id)) {
            *t = *prim(prim_tag(it->name->id)), t->rval = 1;
            return;
        }
        if (!isupper((u8)it->name->s[0]) && it->name->id != N_str && it->name->id != N_i128 && it->name->id != N_u128)
            break;
        std_type(t, it, p);
        return;
    }
    ERR_AT(p->pos, "expected type, found %s `%s`",
        it->kind == D_FN                             ? "function"
            : it->kind == D_MOD || it->kind == D_STD ? "module"
                                                     : "constant",
        p->s[last]->s);
}

static struct node *lk(struct node *n, int fl);
static void fix(struct type *t)  // rval: it is done

{
    if (!t || t->rval || t->hash) return;
    t->rval = 1;
    if (t->k == TY_NAME && t->size) fix_name(t, (struct rpath *)t->size);
    else {
        for (int i = 0; i < t->narg; i++)
            if (t->arg[i]) fix(t->arg[i]), t->dep |= t->arg[i]->dep;
        if (t->size) {
            t->size = lk(t->size, 0);
            if (t->size->op == E_CONST) t->num = to_i(t->size->v) + 1, t->size = NULL;
            else {
                t->num = (i64)(uintptr_t)t->size;  // two different sizes are two different types
                if (t->size->op == E_SCALL) t->dep = 1;
            }
        }
    }
}

static struct type *hash_ty(struct type *t) { return !t || t->hash || t->k == TY_PRIM ? t : t->size ? t : hashed(t); }
struct cls *kind_class(int id)  // user methods for i32, String, Vec … are kept in classes, too

{
    static struct cls *tab[64];
    static int ids[64], n;
    for (int i = 0; i < n; i++)
        if (ids[i] == id) return tab[i];
    if (n == 64) return NULL;
    struct sym *s = id > 0 ? tyname(id, 0, NULL, NULL)->name
        : -id < T_TAGS     ? internf("%s", type_str(prim(-id)))
                           : intern("()", 2);
    tab[n] = rclass(s, C_BUILTIN), tab[n]->ready = 1, tab[n]->proto = mem(sizeof(val)), ids[n++] = id;
    return tab[n - 1];
}

struct cls *type_class(struct type *t) {
    t = strip(t);
    if (!t) return NULL;
    switch (t->k) {
    case TY_PRIM: return kind_class(-t->tag);
    case TY_NAME:
        if (t->c) return t->c;
        if (t->dep && !t->narg) return NULL;
        return kind_class(NID(t));
    case TY_ARR: return kind_class(N_Vec);
    case TY_TUPLE: return kind_class(N_tuple);
    case TY_VOID: return kind_class(-T_NIL - 100);
    case TY_FN: return kind_class(N_Fn);
    }
    return NULL;
}

struct func *trait_method(struct cls *c, struct sym *trait, struct sym *name) {
    for (struct cls *k = c; k; k = k->super)
        for (struct func *f = k->m; f; f = f->next)
            if (f->name == name && f->trait == trait && !f->abstr) return f;
    for (struct cls *k = c; k; k = k->super)
        for (int i = 0; i < k->nifs; i++) {
            struct func *f = k->ifs[i] ? trait_method(k->ifs[i], trait, name) : NULL;
            if (f) return f;
        }
    return NULL;
}

bool has_trait(struct cls *c, struct cls *trait) {
    return c && (is_sub(c, trait) || (c->super && is_sub(c->super, trait)));
}

static bool needs(struct type *t, int depth)  // does a value need a look when it gets this type?

{
    t = strip(t);
    if (!t || depth > 5) return false;
    switch (t->k) {
    case TY_PRIM: return t->tag >= T_I8;
    case TY_NAME: {
        int id = NID(t);
        if (!t->c && (id == N_i128 || id == N_u128)) return true;
        if (!t->c && !t->narg) return t->dep;
        if (!t->c && (id == N_HashMap || id == N_BTreeMap)) return true;
        if (t->c && t->c->kind == C_IFACE) return false;
    }
        __attribute__((fallthrough));
    case TY_TUPLE:
    case TY_ARR:
        for (int i = 0; i < t->narg; i++)
            if (needs(t->arg[i], depth + 1)) return true;
    }
    return false;
}

static struct type *conv_type(struct type *t) {
    t = strip(t);
    return needs(t, 0) ? hash_ty(t) : NULL;
}

// ---- the types that can be seen -----------------------------------------------------------------
struct loopctx {
    struct loopctx *up;
    struct sym *label;
    bool deep;
};

struct lctx {
    struct lctx *up;
    struct func *fn;
    struct type **vt;
    struct node **open;
    struct type *self, *ret;
    struct loopctx *loop;
    struct generics *g;
};

static struct lctx *LC;
static void settle(struct node *n, struct type *t);
static struct type *st(struct node *n);

static struct type **var_ty(struct node *n, struct node ***open)  // the entry of a variable

{
    struct lctx *c = LC;
    int slot = n->slot;
    bool cap = n->op == E_CAP;
    while (cap && c) {
        struct capture *p = NULL;
        for (int i = 0; i < c->fn->ncap && !p; i++)
            if (c->fn->cap[i].to == slot) p = &c->fn->cap[i];
        if (!p) return NULL;
        slot = p->from, cap = p->fromcap, c = c->up;
    }
    if (!c || !c->vt) return NULL;
    if (open) *open = &c->open[slot];
    return &c->vt[slot];
}

static struct type *field_type(struct cls *c, int i, struct type *t) {
    struct type *f = c->f[i].ty;
    if (!f || !f->dep) return f;
    t = strip(t);
    if (!t || !t->narg || !c->ntp) return NULL;
    f = resolve(f, tenv_get(NULL, NULL, c->tp, t->arg, MIN(t->narg, c->ntp)));
    return f->dep ? NULL : f;
}

static struct type *cls_type(struct cls *c) { return c->kind == C_VARIANT ? c->super->self : c->self; }
static struct type *numeric(struct type *t) { return t && t->k == TY_PRIM && t->tag >= T_I8 ? t : NULL; }
static val fn_value(struct fun *me, val *a, int n);
static struct type *takes(struct node *x)  // a function as an argument: what it wants to get, if that is one value

{
    struct type *t = NULL;
    if (x && x->op == E_LAMBDA) t = ((struct func *)x->p)->np == 1 ? ((struct func *)x->p)->ps[0].ty : NULL;
    else if (x && x->op == E_CONST && x->v.t == T_FUN) {
        struct fun *f = x->v.f;
        if (!f->nat) t = f->fn && RF(f->fn) && f->fn->np == 1 ? RF(f->fn)->pty[0] : NULL;
        else if (f->nat == fn_value && ((struct node *)f->fn)->op == E_MAKE)
            t = ((struct cls *)((struct node *)f->fn)->p)->nf == 1 ? ((struct cls *)((struct node *)f->fn)->p)->f[0].ty
                                                                   : NULL;
    }
    t = strip(t);
    return t && !t->dep && t->k != TY_AUTO ? t : NULL;
}

static struct type *lambda_ret(struct node *n) {
    if (n && n->op == E_CONST && n->v.t == T_FUN) {
        struct fun *f = n->v.f;
        struct type *t = NULL;
        if (!f->nat) t = f->fn && RF(f->fn) ? RF(f->fn)->ret : NULL;
        else if (f->nat == fn_value && ((struct node *)f->fn)->op == E_MAKE) {
            struct cls *c = ((struct node *)f->fn)->p;
            if (c->kind == C_VARIANT) c = c->super;
            t = c->ntp ? NULL : c->self;
        }
        return t && !t->dep ? t : NULL;
    }
    if (!n || n->op != E_LAMBDA) return NULL;
    struct func *fn = n->p;
    if (RF(fn)->ret) return RF(fn)->ret;
    return fn->te ? (struct type *)fn->te : NULL;  // noted by link_lambda
}

// the result of a method, with the type arguments of its object
static struct type *subst(struct type *r, struct func *fn, struct type *self) {
    if (!r || !r->dep) return r;
    self = strip(self);
    struct cls *c = fn->c;
    if (c && self && self->narg && c->ntp)
        r = resolve(r, tenv_get(NULL, NULL, c->tp, self->arg, MIN(self->narg, c->ntp)));
    return r->dep ? NULL : r;
}

static struct type *method_type(struct node *n) {
    struct type *t = st(n->a), *e, *r;
    int id = n->s->id;
    if (n->p2 && n->p == NULL) return subst(RF((struct func *)n->p2)->ret, n->p2, t);
    switch (id) {
    case N_len:
    case N_count:
    case N_capacity:
    case N_leading_zeros:
    case N_trailing_zeros:
    case N_count_ones: return id == N_len || id == N_count || id == N_capacity ? ty_usize : prim(T_U32);
    case N_to_string:
    case N_to_uppercase:
    case N_to_lowercase:
    case N_trim:
    case N_trim_start:
    case N_trim_end:
    case N_replace:
    case N_join:
    case N_to_ascii_uppercase:
    case N_to_ascii_lowercase:
    case N_as_str:
    case N_trim_matches:
    case N_concat:
        if ((id == N_to_ascii_uppercase || id == N_to_ascii_lowercase) && t && t->k == TY_PRIM) return t;
        return ty_str;
    case N_is_empty:
    case N_contains:
    case N_starts_with:
    case N_ends_with:
    case N_is_some:
    case N_is_none:
    case N_is_ok:
    case N_is_err:
    case N_any:
    case N_all:
    case N_contains_key:
    case N_is_alphabetic:
    case N_is_numeric:
    case N_is_alphanumeric:
    case N_is_whitespace:
    case N_is_ascii_digit:
    case N_eq:
    case N_ne:
    case N_lt:
    case N_gt:
    case N_le:
    case N_ge: return ty_bool;
    case N_chars: return iter_ty(ty_char);
    case N_bytes: return iter_ty(prim(T_U8));
    case N_as_bytes: return arr_of(prim(T_U8));
    case N_into_bytes: return tyname(N_Vec, 1, prim(T_U8), NULL);
    case N_byte_at: return prim(T_U8);
    case N_char_indices: return iter_ty(pair_of(ty_usize, ty_char));
    case N_lines:
    case N_split:
    case N_split_whitespace:
    case N_splitn:
    case N_rsplit:
    case N_split_terminator:
    case N_split_ascii_whitespace: return iter_ty(ty_str);
    case N_iter:
    case N_iter_mut:
    case N_into_iter:
    case N_drain: return iter_ty(elem_type(t));
    case N_keys:
    case N_into_keys: return t && t->narg ? iter_ty(t->arg[0]) : NULL;
    case N_values:
    case N_values_mut:
    case N_into_values: return t && t->narg > 1 ? iter_ty(t->arg[1]) : NULL;
    case N_filter:
    case N_rev:
    case N_skip:
    case N_take:
    case N_step_by:
    case N_peekable:
    case N_cloned:
    case N_copied:
    case N_chain:
    case N_inspect:
    case N_skip_while:
    case N_take_while:
    case N_cycle:
    case N_fuse:
    case N_by_ref:
        if (t && t->k == TY_NAME && t->c == C_opt) return t;
        return iter_ty(elem_type(t));
    case N_enumerate: return iter_ty(pair_of(ty_usize, elem_type(t)));
    case N_zip: return n->b ? iter_ty(pair_of(elem_type(t), elem_type(st(n->b)))) : NULL;
    case N_windows:
    case N_chunks:
    case N_chunks_exact: e = elem_type(t); return e ? iter_ty(arr_of(e)) : NULL;
    case N_map:
        r = lambda_ret(n->b);
        if (t && t->k == TY_NAME && t->c == C_opt) return opt_ty(r);
        return iter_ty(r);
    case N_flat_map: return iter_ty(elem_type(lambda_ret(n->b)));
    case N_filter_map: return iter_ty(elem_type(lambda_ret(n->b)));
    case N_flatten: return iter_ty(elem_type(elem_type(t)));
    case N_next:
    case N_last:
    case N_first:
    case N_min:
    case N_max:
    case N_min_by_key:
    case N_max_by_key:
    case N_min_by:
    case N_max_by:
    case N_find:
    case N_nth:
    case N_peek:
    case N_next_back:
    case N_pop:
    case N_pop_front:
    case N_pop_back:
    case N_front:
    case N_back:
    case N_reduce:
    case N_first_mut:
    case N_last_mut:
        if ((id == N_min || id == N_max) && n->b) return t;
        if (t && t->c == C_opt) return NULL;
        if (IS_NAME(t, N_BTreeMap)) return NULL;
        return IS_NAME(t, N_String) ? id == N_pop ? opt_ty(ty_char)
                : id == N_find                    ? opt_ty(ty_usize)
                                                  : NULL
                                    : opt_ty(elem_type(t));
    case N_position:
    case N_rfind: return opt_ty(ty_usize);
    case N_get:
    case N_get_mut:
    case N_remove:
        if (t && t->k == TY_NAME && (NID(t) == N_HashMap || NID(t) == N_BTreeMap))
            return t->narg > 1 ? opt_ty(t->arg[1]) : NULL;
        e = elem_type(t);
        if (n->b && n->b->op == E_RANGE) return opt_ty(t);
        return id == N_remove && IS_NAME(t, N_Vec) ? e : IS_NAME(t, N_Cell) ? t->narg ? t->arg[0] : NULL : opt_ty(e);
    case N_unwrap:
    case N_expect:
    case N_unwrap_or:
    case N_unwrap_or_default:
    case N_unwrap_or_else:
        if (t && t->k == TY_NAME && (t->c == C_opt || t->c == C_res)) return t->narg ? t->arg[0] : NULL;
        return NULL;
    case N_ok: return t && t->c == C_res && t->narg ? opt_ty(t->arg[0]) : NULL;
    case N_ok_or:
    case N_ok_or_else:
    case N_map_err:
    case N_or:
    case N_or_else:
    case N_as_ref:
    case N_as_mut:
    case N_as_deref:
    case N_as_deref_mut:
        return t && t->c ? t->narg
                ? t->c == C_opt && (id == N_ok_or || id == N_ok_or_else) ? tyname(N_Result, 1, t->arg[0], NULL) : t
                : NULL
                         : t;
    case N_to_owned:
    case N_to_vec: return t && t->k == TY_ARR ? tyname(N_Vec, 1, t->arg[0], NULL) : t;
    case N_as_slice:
    case N_as_mut_slice: return t && elem_type(t) ? arr_of(elem_type(t)) : NULL;
    case N_clone:
    case N_abs:
    case N_pow:
    case N_powi:
    case N_powf:
    case N_sqrt:
    case N_floor:
    case N_ceil:
    case N_round:
    case N_trunc:
    case N_sin:
    case N_cos:
    case N_tan:
    case N_exp:
    case N_ln:
    case N_log10:
    case N_log2:
    case N_log:
    case N_atan2:
    case N_hypot:
    case N_to_radians:
    case N_to_degrees:
    case N_signum:
    case N_clamp:
    case N_rem_euclid:
    case N_div_euclid:
    case N_wrapping_add:
    case N_wrapping_sub:
    case N_wrapping_mul:
    case N_saturating_add:
    case N_saturating_sub:
    case N_saturating_mul:
    case N_rotate_left:
    case N_rotate_right:
    case N_isqrt:
    case N_fract:
    case N_cbrt:
    case N_mul_add:
    case N_recip:
    case N_atan:
    case N_acos:
    case N_asin:
    case N_sinh:
    case N_cosh:
    case N_tanh:
    case N_replace_with: return t;
    case N_abs_diff:
        if (t && t->k == TY_PRIM)
            return prim(t->tag == T_I32 ? T_U32
                    : t->tag == T_I64   ? T_U64
                    : t->tag == T_I8    ? T_U8
                    : t->tag == T_I16   ? T_U16
                                        : t->tag);
        return NULL;
    case N_checked_add:
    case N_checked_sub:
    case N_checked_mul:
    case N_checked_div:
    case N_checked_rem:
    case N_checked_pow: return opt_ty(t);
    case N_sum:
    case N_product: return n->ty ? n->ty : NULL;
    case N_collect:
    case N_into: return n->ty;
    case N_parse: return n->ty ? tyname(N_Result, 1, n->ty, NULL) : NULL;
    case N_fold: return n->b ? st(n->b) : NULL;
    case N_borrow:
    case N_borrow_mut:
    case N_lock:
    case N_read:
    case N_write:
    case N_get_or_insert_with:
        return t && t->k == TY_NAME && !t->c && t->narg
            ? id == N_lock || id == N_read || id == N_write ? tyname(N_Result, 1, t->arg[0], NULL) : t->arg[0]
            : NULL;
    case N_or_insert:
    case N_or_insert_with:
    case N_or_default:
        return n->a->op == E_METHOD && n->a->s->id == N_entry && (t = st(n->a->a)) && t->narg > 1 ? t->arg[1] : NULL;
    case N_to_digit: return opt_ty(prim(T_U32));
    case N_as_secs_f64:
    case N_as_secs_f32: return prim(id == N_as_secs_f32 ? T_F32 : T_F64);
    }
    return NULL;
}

static struct type *stype(struct node *n)  // NULL: nothing can be said

{
    struct type *t, *u;
    if (!n) return NULL;
    switch (n->op) {
    case E_CONST:
        if (n->v.t == T_STR) return ty_str;
        if (n->v.t == T_NIL) return ty_void;
        if (n->v.t < T_STR) return prim(n->v.t);
        return n->v.t == T_OBJ && n->v.in->c != C_none && !n->v.in->c->ntp ? cls_type(n->v.in->c) : NULL;
    case E_LREF:
    case E_CAP: {
        struct type **v = var_ty(n, NULL);
        return v ? *v : NULL;
    }
    case E_THIS: return LC ? LC->self : NULL;
    case E_COPY: return strip(stype(n->a));
    case E_TEMP: return stype(n->a);
    case E_ADDR: return ref_of(st(n->a));
    case E_DEREF:
        t = st(n->a);
        return t && t->k == TY_NAME && !t->c && t->narg && (NID(t) == N_Rc || NID(t) == N_Mutex || NID(t) == N_RefCell)
            ? t->arg[0]
            : t && t->c && !t->c->lib ? t
                                      : t;
    case E_TFIELD: return LC && LC->self && (t = strip(LC->self)) && t->c ? field_type(t->c, n->slot, t) : NULL;
    case E_FIELD:
        t = st(n->a);
        if (IS_NAME(t, N_Rc) && t->narg) t = strip(t->arg[0]);
        if (t && t->k == TY_TUPLE && isdigit((u8)n->s->s[0]))
            return atoi(n->s->s) < t->narg ? t->arg[atoi(n->s->s)] : NULL;
        if (!t || !t->c) return NULL;
        int i = field_index(t->c, n->s);
        return i >= 0 ? field_type(t->c, i, t) : NULL;
    case E_SFIELD: return ((struct field *)n->p)->ty;
    case E_INDEX:
        t = st(n->a), u = st(n->b);
        if (n->b->op == E_RANGE || IS_NAME(u, N_Range))
            return IS_NAME(t, N_Vec) ? arr_of(t->narg ? t->arg[0] : NULL) : t;
        if (t && t->k == TY_NAME && (NID(t) == N_HashMap || NID(t) == N_BTreeMap))
            return t->narg > 1 ? t->arg[1] : NULL;
        return IS_NAME(t, N_String) ? NULL : elem_type(t);
    case E_CALL:
        if (!n->p) {
            t = st(n->a);
            if (n->a->op == E_LAMBDA) return lambda_ret(n->a);
            return t && t->k == TY_FN ? t->arg[t->narg - 1] : NULL;
        }
        if (n->q) {
            struct func *fn = n->p;
            struct rcall *rc = n->d ? n->d->p : NULL;
            t = RF(fn) ? RF(fn)->ret : NULL;
            if (t && t->dep && fn->c && rc && rc->self) t = subst(t, fn, rc->self);
            if (t && t->dep && fn->ntp && rc && rc->nga)
                t = resolve(t, tenv_get(NULL, NULL, fn->tp, rc->ga, MIN(rc->nga, fn->ntp)));
            if (t && t->dep && fn->ntp) {  // a type parameter that an argument shows
                struct node *x = n->b;
                for (int k = 0; x && k < fn->np; k++, x = x->next) {
                    struct type *p = strip(RF(fn)->pty[k]);
                    if (p && p->k == TY_NAME && !p->c && !p->narg && t->k == TY_NAME && t->name == p->name)
                        return st(x);
                    if (p && p->k == TY_NAME && t->k == TY_NAME && !t->narg && p->narg == 1 && strip(p->arg[0]) &&
                        strip(p->arg[0])->name == t->name)
                        return elem_type(st(x));
                    if (p && p->k == TY_ARR && t->k == TY_NAME && !t->narg && strip(p->arg[0])->name == t->name)
                        return elem_type(st(x));
                }
            }
            return t && t->dep ? NULL : t;
        }
        return NULL;
    case E_MAKE: {
        struct cls *c = n->p;
        if (c == C_some && n->b) return opt_ty(st(n->b));
        if (c == C_ok && n->b) return tyname(N_Result, 1, st(n->b), NULL);
        return c->ntp ? NULL : cls_type(c);
    }
    case E_STRUCT: {
        struct cls *c = n->p;
        if (!c || c->ntp) return n->ty;
        return cls_type(c);
    }
    case E_ADD:
    case E_SUB:
    case E_MUL:
    case E_DIV:
    case E_MOD:
    case E_BAND:
    case E_BOR:
    case E_BXOR:
        t = st(n->a), u = st(n->b);
        if (t && t->k == TY_PRIM && !is_open(t)) return t;
        if (u && u->k == TY_PRIM && !is_open(u) && (!t || is_open(t)))
            return is_open(t) || n->a->op == E_CONST ? u : NULL;
        if (IS_NAME(t, N_String) && n->op == E_ADD) return t;
        if (t && t->c && u) {  // an operator of the program
            static const int tr[][2] = { { E_ADD, N_add }, { E_SUB, N_sub }, { E_MUL, N_mul }, { E_DIV, N_div },
                { E_MOD, N_rem } };
            for (int k = 0; k < LEN(tr); k++)
                if (tr[k][0] == n->op)
                    for (struct func *f = t->c->m; f; f = f->next)
                        if (f->name->id == tr[k][1] && f->np == 1 &&
                            (strip(RF(f)->pty[0]) == u ||
                                (strip(RF(f)->pty[0]) && strip(RF(f)->pty[0])->c && strip(RF(f)->pty[0])->c == u->c)))
                            return RF(f)->ret && !RF(f)->ret->dep ? RF(f)->ret : NULL;
            return NULL;
        }
        return is_open(t) ? t : NULL;
    case E_SHL:
    case E_SHR: return numeric(st(n->a));
    case E_NEG:
    case E_NOT: t = st(n->a); return t && t->k == TY_PRIM ? t : NULL;
    case E_LT:
    case E_LE:
    case E_GT:
    case E_GE:
    case E_EQ:
    case E_NE:
    case E_AND:
    case E_OR:
    case E_LET: return ty_bool;
    case E_CAST: return n->ty;
    case E_IF: t = stype(n->b); return t && t != ty_void ? t : n->c ? stype(n->c) : t;
    case E_BLOCK: return n->b ? stype(n->b) : NULL;
    case E_MATCH:
        for (struct node *a = n->b; a; a = a->next)
            if ((t = stype(a->a)) != NULL && !is_open(t)) return t;
        return n->b ? stype(n->b->a) : NULL;
    case E_TRY:
        t = st(n->a);
        return t && t->c && t->narg ? t->arg[0] : IS_NAME(t, N_Result) && t->narg ? t->arg[0] : NULL;
    case E_FMT: return n->q == F_FORMAT ? ty_str : NULL;
    case E_LIST: t = n->b ? st(n->b) : NULL; return t ? tyname(N_Vec, 1, t, NULL) : NULL;
    case E_ARRAY: return arr_of(n->b ? st(n->b) : NULL);
    case E_REPEAT: t = st(n->a); return !t ? NULL : n->q ? tyname(N_Vec, 1, t, NULL) : arr_of(t);
    case E_TUPLE: {
        struct type *a[12], *r;
        int k = 0;
        for (struct node *x = n->b; x && k < 12; x = x->next) a[k++] = st(x);
        if (n->slot != k) return NULL;
        r = mktype(TY_TUPLE), r->narg = k, r->arg = a;
        return hashed(r);
    }
    case E_RANGE:
        t = n->a ? st(n->a) : NULL, u = n->b ? st(n->b) : NULL;
        t = t && !is_open(t) ? t : u ? u : t;
        return t ? tyname(N_Range, 1, t, NULL) : NULL;
    case E_METHOD: return method_type(n);
    case E_SCALL: {
        struct rcall *rc = n->d ? n->d->p : NULL;
        if (n->q == SC_DYN || n->q == SC_CONST) return NULL;
        if (n->ty) return n->ty;
        int parent = (int)n->v.i;
        if (parent == N_String && n->s->id != N_from_utf8) return ty_str;
        if (rc && rc->self && !rc->self->dep &&
            (n->s->id == N_new || n->s->id == N_with_capacity || n->s->id == N_from || n->s->id == N_default) &&
            (rc->self->k == TY_PRIM || rc->self->narg))
            return rc->self;
        if ((parent == N_Rc || parent == N_RefCell || parent == N_Cell || parent == N_Mutex || parent == N_RwLock) &&
            n->s->id == N_new && n->b)
            return (t = st(n->b)) ? tyname(parent, 1, t, NULL) : NULL;
        if (parent == N_Rc && n->s->id == N_clone && n->b) return st(n->b);
        return NULL;
    }
    case E_LAMBDA: {
        struct func *fn = n->p;
        struct type *f = mktype(TY_FN), *a[1] = { lambda_ret(n) };
        (void)fn;
        f->narg = 1, f->arg = a;
        return a[0] ? hashed(f) : NULL;
    }
    case E_ASSERT: return n->q == AS_MATCHES ? ty_bool : n->q == AS_DBG ? st(n->a) : NULL;
    case E_LABEL:
    case E_LOOP: return n->ty;
    }
    return NULL;
}

static struct type *st(struct node *n) { return strip(stype(n)); }

// ---- giving types to what is open ---------------------------------------------------------------
static void settle_iter(struct node *n, struct type *e)  // n gives elements of this type

{
    if (!n || !e) return;
    struct type *o;
    switch (n->op) {
    case E_RANGE: settle(n->a, e), settle(n->b, e); return;
    case E_ADDR:
    case E_COPY:
    case E_TEMP: settle_iter(n->a, e); return;
    case E_METHOD:
        switch (n->s->id) {
        case N_map:
            if (n->b && n->b->op == E_LAMBDA && !RF((struct func *)n->b->p)->ret)
                settle(((struct func *)n->b->p)->body, e);
            return;
        case N_flat_map:
            if (n->b && n->b->op == E_LAMBDA) settle(((struct func *)n->b->p)->body, tyname(N_Vec, 1, e, NULL));
            return;
        case N_filter_map:
        case N_map_while:
            if (n->b && n->b->op == E_LAMBDA) settle(((struct func *)n->b->p)->body, opt_ty(e));
            return;
        case N_chain: settle_iter(n->a, e), settle_iter(n->b, e); return;
        case N_enumerate:
            if (e->k == TY_TUPLE && e->narg == 2) settle_iter(n->a, e->arg[1]);
            return;
        case N_zip:
            if (e->k == TY_TUPLE && e->narg == 2) settle_iter(n->a, e->arg[0]), settle_iter(n->b, e->arg[1]);
            return;
        case N_filter:
        case N_rev:
        case N_skip:
        case N_take:
        case N_step_by:
        case N_peekable:
        case N_cloned:
        case N_copied:
        case N_inspect:
        case N_skip_while:
        case N_take_while:
        case N_cycle:
        case N_fuse:
        case N_iter:
        case N_into_iter:
        case N_iter_mut: settle_iter(n->a, e); return;
        }
        return;
    case E_SCALL:
        if (n->s->id == N_repeat || n->s->id == N_once) settle(n->b, e);
        if (n->s->id == N_successors && n->b && (o = opt_ty(e))) settle(n->b, o);
        return;
    default: settle(n, tyname(N_Vec, 1, e, NULL));
    }
}

static void settle(struct node *n, struct type *t) {
    t = strip(t);
    if (!n || !t || t->k == TY_AUTO || is_open(t)) return;
    struct type *e, *num = numeric(t);
    switch (n->op) {
    case E_CONST:
        if (num && (n->v.t == T_INT || n->v.t == T_FLT)) {
            if (n->v.t == T_INT && num->tag <= T_U64) {
                static const u8 w[T_TAGS] = {
                    [T_I8] = 7, [T_I16] = 15, [T_I32] = 31, [T_U8] = 8, [T_U16] = 16, [T_U32] = 32
                };
                i64 i = n->v.i, hi = w[num->tag] ? (1ll << w[num->tag]) - 1 : INT64_MAX,
                    lo = num->tag >= T_U8 ? 0 : -hi - 1;
                if (w[num->tag] && (i > hi || i < lo)) {
                    if (num->tag >= T_U8 && i < 0)
                        ERR_AT(n->line, "cannot apply unary operator `-` to type `%s`", type_str(num));
                    ERR_AT(n->line, "literal out of range for `%s`", type_str(num));
                }

                n->v = mk(num->tag, i);
            } else if (num->tag >= T_F32 && n->v.t == T_FLT) n->v = cast_num(n->v, num->tag);
        } else if (IS_NAME(t, N_i128) || IS_NAME(t, N_u128)) {
            if (n->v.t == T_INT) n->v = big_new(NID(t) == N_u128 ? (__int128)n->v.u : (__int128)n->v.i, NID(t));
        }
        return;
    case E_LREF:
    case E_CAP: {
        struct node **o;
        struct type **v = var_ty(n, &o);
        if (!v || !open_inside(*v)) return;
        struct node *init = *o;
        *o = NULL;
        *v = t->k == TY_PRIM && (*v)->k == TY_PRIM ? t : (*v)->k == TY_PRIM ? *v : t;
        if (init) settle(init, t);
        return;
    }
    case E_COPY:
    case E_NEG:
    case E_POS:
    case E_TEMP:
    case E_NOT: settle(n->a, t); return;
    case E_ADDR: settle(n->a, t); return;
    case E_DEREF: settle(n->a, t); return;
    case E_ADD:
    case E_SUB:
    case E_MUL:
    case E_DIV:
    case E_MOD:
    case E_BAND:
    case E_BOR:
    case E_BXOR:
        if (!num && !IS_NAME(t, N_i128) && !IS_NAME(t, N_u128)) return;
        if (!stype(n->a) || is_open(st(n->a))) settle(n->a, t);
        if (!stype(n->b) || is_open(st(n->b))) settle(n->b, t);
        return;
    case E_SHL:
    case E_SHR: settle(n->a, t); return;
    case E_INDEX:
        if (n->b->op == E_RANGE) settle(n->a, t);
        else settle(n->a, tyname(N_Vec, 1, t, NULL));
        return;
    case E_IF: settle(n->b, t), settle(n->c, t); return;
    case E_BLOCK: settle(n->b, t); return;
    case E_MATCH:
        for (struct node *a = n->b; a; a = a->next) {
            settle(a->a, t);
            struct node *p = a->c, *b = a->a->op == E_COPY ? a->a->a : a->a;  // Ok(n) => n
            if (p->op == E_PSTRUCT && (p->p == C_ok || p->p == C_some) && p->a && !p->a->next && p->a->op == E_PBIND &&
                b->op == E_LREF && b->slot == p->a->slot)
                settle(n->a, p->p == C_ok ? tyname(N_Result, 1, t, NULL) : opt_ty(t));
        }
        return;
    case E_LOOP:
    case E_LABEL: n->ty = t; return;
    case E_RANGE:
        if ((e = elem_type(t)) != NULL) settle(n->a, e), settle(n->b, e);
        return;
    case E_LIST:
    case E_ARRAY:
        if ((e = elem_type(t)) != NULL)
            for (struct node *x = n->b; x; x = x->next) settle(x, e);
        return;
    case E_REPEAT: settle(n->a, elem_type(t)); return;
    case E_TUPLE:
        if (t->k == TY_TUPLE) {
            int i = 0;
            for (struct node *x = n->b; x && i < t->narg; x = x->next) settle(x, t->arg[i++]);
        }
        return;
    case E_MAKE: {
        struct cls *c = n->p;
        if ((c == C_some || c == C_ok) && t->narg) settle(n->b, t->arg[0]);
        else if (c == C_err && t->narg > 1) settle(n->b, t->arg[1]);
        else if (c->ntp && t->narg && t->c && (t->c == c || t->c == c->super)) {
            int i = 0;
            for (struct node *x = n->b; x && i < c->nf; x = x->next) settle(x, field_type(c, i++, t));
        }
        return;
    }
    case E_STRUCT: {
        struct cls *c = n->p;
        if (c && c->ntp && t->narg && t->c) {
            n->ty = t;
            for (struct node *x = n->b; x; x = x->next) settle(x->a, field_type(c, x->slot, t));
        }
        return;
    }
    case E_TRY: settle(n->a, tyname(N_Result, 1, t, NULL)); return;
    case E_CALL:
    case E_SCALL: {
        struct rcall *rc = n->d ? n->d->p : NULL;
        if (n->op == E_CALL && !n->p) return;
        if (!rc) n->d = mknode(E_NOP, 0), n->d->p = rc = mem(sizeof *rc);
        if (!rc->hint) rc->hint = hash_ty(t);
        if (n->op == E_SCALL && n->q == SC_STD) {
            int p = (int)n->v.i, id = n->s->id;
            if (id == N_new && n->b && (p == N_Rc || p == N_RefCell || p == N_Cell || p == N_Mutex || p == N_RwLock) &&
                t->narg)
                settle(n->b, t->arg[0]);
            if (id == N_from && n->b && !n->ty && t->narg) settle(n->b, t);
            if ((id == N_min || id == N_max) && n->b) settle(n->b, t), settle(n->b->next, t);
            if ((id == N_default || id == N_new || id == N_take || id == N_from || id == N_with_capacity ||
                    id == N_try_from) &&
                !n->ty && (!rc->self || !rc->self->narg))
                n->ty = hash_ty(t);
        }
        return;
    }
    case E_LAMBDA:
        if (t->k == TY_FN) {
            struct func *fn = n->p;
            for (int i = 0; i < fn->np && i < t->narg - 1; i++)
                if (!fn->ps[i].ty) fn->ps[i].ty = conv_type(t->arg[i]);
            if (!fn->ret && !RF(fn)->ret)
                settle(fn->body, t->arg[t->narg - 1]), fn->ret = conv_type(t->arg[t->narg - 1]);
        }
        return;
    case E_METHOD: {
        struct type *a0 = t->narg && (t->c == C_opt || t->c == C_res || IS_NAME(t, N_Result)) ? t->arg[0] : NULL;
        switch (n->s->id) {
        case N_parse:
        case N_try_into:
            if (!n->ty && a0 && a0->k != TY_AUTO) n->ty = hash_ty(strip(a0));
            return;
        case N_into:
        case N_unwrap_or_default:
            if (!n->ty) n->ty = hash_ty(t);
            if (n->s->id == N_unwrap_or_default) settle(n->a, tyname(N_Result, 1, t, NULL));
            return;
        case N_collect:
        case N_partition:
        case N_unzip:
            if (!n->ty) n->ty = hash_ty(t);
            e = elem_type(a0 ? a0 : t);
            if (IS_NAME(t, N_String)) return;
            if (a0) e = e ? tyname(N_Result, 1, e, NULL) : NULL;
            settle_iter(n->a, e);
            return;
        case N_sum:
        case N_product:
            if (!n->ty) n->ty = hash_ty(t);
            if (num) settle_iter(n->a, t);
            return;
        case N_unwrap:
        case N_expect:
        case N_unwrap_or_else:
        case N_unwrap_or:
            settle(n->a, tyname(N_Result, 1, t, NULL));
            if (n->s->id == N_unwrap_or) settle(n->b, t);
            return;
        case N_map_err:
        case N_or_else:
        case N_cloned:
        case N_copied:
        case N_or: settle(n->a, t); return;
        case N_ok:
        case N_ok_or:
        case N_ok_or_else:
            if (a0) settle(n->a, tyname(N_Result, 1, a0, NULL));
            return;
        case N_fold: {
            settle(n->b, t);
            struct node *f = n->b ? n->b->next : NULL;
            if (f && f->op == E_LAMBDA) settle(((struct func *)f->p)->body, t);
            return;
        }
        case N_max:
        case N_min:
        case N_next:
        case N_last:
        case N_nth:
        case N_reduce:
            if (n->b && n->s->id != N_nth && n->s->id != N_reduce) settle(n->a, t), settle(n->b, t);
            else if (a0) settle_iter(n->a, a0);
            return;
        case N_abs:
        case N_pow:
        case N_clamp:
        case N_wrapping_add:
        case N_wrapping_sub:
        case N_wrapping_mul:
        case N_saturating_sub:
        case N_saturating_add:
        case N_saturating_mul:
        case N_rem_euclid:
        case N_sqrt:
        case N_powi:
        case N_powf:
        case N_floor:
        case N_ceil:
        case N_round:
        case N_sin:
        case N_cos:
        case N_exp:
        case N_ln:
        case N_clone:
            settle(n->a, t);
            if (n->s->id != N_pow && n->s->id != N_powi && num)
                for (struct node *x = n->b; x; x = x->next) settle(x, t);
            return;
        case N_iter:
        case N_into_iter:
        case N_map:
        case N_filter:
        case N_rev:
        case N_chain:
        case N_take:
        case N_skip:
        case N_enumerate:
        case N_zip:
        case N_flat_map:
        case N_filter_map:
        case N_step_by:
            if ((e = elem_type(t)) != NULL && !t->c) settle_iter(n, e);
            else if (n->s->id == N_map && a0 && n->b && n->b->op == E_LAMBDA)
                settle(((struct func *)n->b->p)->body, a0);
            return;
        }
        if (!n->d) n->d = mknode(E_NOP, 0), n->d->p = mem(sizeof(struct rcall));
        if (!((struct rcall *)n->d->p)->hint) ((struct rcall *)n->d->p)->hint = hash_ty(t);
        return;
    }
    }
}

static void agree(struct node *a, struct node *b)  // both sides have the same type

{
    struct type *t = st(a), *u = st(b);
    if (t && !open_inside(t)) {
        if (!u || open_inside(u)) settle(b, t);
    } else if (u && !open_inside(u)) settle(a, u);
}

// ---- patterns -----------------------------------------------------------------------------------
static struct cls *path_class(struct rpath *p, bool pat)  // a struct or a variant

{
    int used;
    if (p->n && p->s[0]->id == N_Self) {
        struct type *s = p->g ? strip(p->g->self) : NULL;
        if (s) fix(s);
        if (!s || !s->c) ERR_AT(p->pos, "cannot find struct, variant or union type `Self` in this scope");
        if (p->n == 1) return s->c;
        struct cls *v = variant_of(s->c, p->s[1]);
        if (!v && !pat) return NULL;
        if (!v) ERR_AT(p->pos, "no variant named `%s` found for enum `%s`", p->s[1]->s, s->c->name->s);
        return v;
    }
    struct item *it = walk(p, &used, false);
    if (it && it->kind == D_TYPE) {
        fix(it->ty);
        struct type *s = strip(it->ty);
        if (s && s->c && used == p->n) return s->c;
        if (s && s->c && used == p->n - 1) return variant_of(s->c, p->s[used]);
    }
    if (it && it->kind == D_CLS && used == p->n) return it->p;
    if (it && it->kind == D_CLS && ((struct cls *)it->p)->kind == C_ENUM && pat)
        ERR_AT(p->pos, "no variant or associated item named `%s` found for enum `%s` in the current scope",
            p->s[used]->s, ((struct cls *)it->p)->name->s);
    return NULL;
}

static struct node *lk_value(struct node *n);

static void lk_pat(struct node *p, struct type *t) {
    t = strip(t);
    switch (p->op) {
    case E_PBIND:
        if (LC->vt) LC->vt[p->slot] = t && !(t->dep) ? t : NULL, LC->open[p->slot] = NULL;
        if (p->a) lk_pat(p->a, t);
        p->lin = 1;
        break;
    case E_PCONST: {
        if (p->a->op == E_NAME) {
            struct cls *c = path_class(p->a->p, false);
            if (c) {
                if (RC(c)->shape == 1)
                    ERR_AT(p->line, "expected unit struct, unit variant or constant, found tuple %s `%s`",
                        c->kind == C_VARIANT ? "variant" : "struct", c->name->s);
                p->op = E_PSTRUCT, p->p = c, p->a = NULL;
                break;
            }
            struct rpath *rp = p->a->p;
            int used;
            struct item *it = walk(rp, &used, true);
            if (!it && rp->n == 1)
                ERR_AT(p->line, "cannot find unit struct, unit variant or constant `%s` in this scope", rp->s[0]->s);
            p->a = lk_value(p->a);
        }
        settle(p->a, t);
        if (p->a->op == E_CONST) p->v = p->a->v, p->a = NULL;
        break;
    }
    case E_PRANGE:
        if (p->a) p->a = p->a->op == E_NAME ? lk_value(p->a) : p->a, settle(p->a, t);
        if (p->b) p->b = p->b->op == E_NAME ? lk_value(p->b) : p->b, settle(p->b, t);
        break;
    case E_PTUPLE: {
        int i = 0, n = 0, k = 0;
        for (struct node *x = p->a; x; x = x->next) n++;
        for (struct node *x = p->a; x; x = x->next, i++) {
            if (i == p->slot) {
                k = t && t->k == TY_TUPLE ? t->narg - (n - i - 1) : 0;
                continue;
            }
            lk_pat(x, t && t->k == TY_TUPLE && k < t->narg && k >= 0 ? t->arg[k] : NULL);
            k++, p->lin |= x->lin;
        }
        break;
    }
    case E_PSTRUCT: {
        struct cls *c = path_class(p->p2, true);
        struct rpath *rp = p->p2;
        if (!c) ERR_AT(p->line, "cannot find struct, variant or union type `%s` in this scope", rp->s[rp->n - 1]->s);
        p->p = c;
        if (p->q == 1) {
            int i = 0, n = 0, k = 0;
            for (struct node *x = p->a; x; x = x->next) n++;
            if (RC(c)->shape != 1)
                ERR_AT(p->line, "expected tuple struct or tuple variant, found %s `%s`",
                    RC(c)->shape == 2 ? "struct" : "unit", c->name->s);
            if (p->slot < 0 ? n != c->nf : n - 1 > c->nf)
                ERR_AT(p->line, "this pattern has %d field%s, but the corresponding tuple %s has %d field%s", n,
                    n == 1 ? "" : "s", c->kind == C_VARIANT ? "variant" : "struct", c->nf, c->nf == 1 ? "" : "s");
            for (struct node *x = p->a; x; x = x->next, i++) {
                if (i == p->slot) {
                    k = c->nf - (n - i - 1);
                    continue;
                }
                lk_pat(x, field_type(c, k, t));
                k++, p->lin |= x->lin;
            }
        } else
            for (struct node *x = p->a; x; x = x->next) {
                x->slot = field_index(c, x->s);
                if (x->slot < 0)
                    ERR_AT(x->line, "%s `%s` does not have a field named `%s`",
                        c->kind == C_VARIANT ? "variant" : "struct", c->name->s, x->s->s);
                lk_pat(x->a, field_type(c, x->slot, t));
                p->lin |= x->a->lin;
            }
        break;
    }
    case E_PSLICE: {
        int i = 0;
        for (struct node *x = p->a; x; x = x->next, i++) {
            if (x->op == E_PREST) continue;
            if (i == p->slot) {
                if (LC->vt) LC->vt[x->slot] = t;
            } else lk_pat(x, elem_type(t));
            p->lin |= x->lin;
        }
        break;
    }
    case E_POR:
        for (struct node *x = p->a; x; x = x->next) lk_pat(x, t), p->lin |= x->lin;
        break;
    case E_PREF: lk_pat(p->a, t), p->lin = p->a->lin; break;
    }
}

static bool wants_ref(struct node *p)  // "ref mut" somewhere inside

{
    if (!p) return false;
    if (p->op == E_PBIND && p->q == 2) return true;
    if (p->op == E_FIELD) return wants_ref(p->a);
    for (struct node *x = p->a; x; x = x->next)
        if (wants_ref(x)) return true;
    return false;
}

// ---- values with a name -------------------------------------------------------------------------
static struct type *prefix_type(struct rpath *p)  // Type::name: the type

{
    if (p->self && p->n == 1) {
        fix(p->self);
        return p->self;
    }
    struct rpath *q = mem(sizeof *q);
    *q = *p, q->n--;
    struct type *t = mktype(TY_NAME);
    t->name = q->s[q->n - 1], t->size = (struct node *)q;
    fix(t);
    return t;
}

static struct item *assoc_const(struct cls *c, struct sym *s, struct cls *trait) {
    for (struct cls *k = c; k; k = k->super)
        for (struct item *i = k->lang ? RC(k)->assoc : NULL; i; i = i->next)
            if (i->name == s && i->kind == D_CONST && i->p) return i;
    for (struct cls *k = c; k; k = k->super)
        for (int j = 0; j < k->nifs; j++) {
            struct item *i = k->ifs[j] ? assoc_const(k->ifs[j], s, trait) : NULL;
            if (i) return i;
        }
    return NULL;
}

struct item *rust_assoc(struct type *t, struct sym *s) {
    struct cls *c = type_class(t);
    return c ? assoc_const(c, s, NULL) : NULL;
}

// the first one with this name; trait: only from there
static struct func *assoc_fn(struct cls *c, struct sym *s, struct cls *trait) {
    if (!c) return NULL;
    if (trait) return trait_method(c, trait->name, s);
    return find_method(c, s);
}

static int same_name(struct cls *c, struct sym *s)  // how many functions of this name are there?

{
    int n = 0;
    for (struct func *f = c->m; f; f = f->next) n += f->name == s;
    return n;
}

static struct node *scall(int q, int parent, struct sym *name, struct type *self, struct type **ga, int nga, int pos) {
    struct node *n = mknode(E_SCALL, pos);
    struct rcall *rc = mem(sizeof *rc);
    n->q = (u8)q, n->s = name, n->v.i = parent, n->d = mknode(E_NOP, 0), n->d->p = rc;
    rc->self = self, rc->ga = ga, rc->nga = nga;
    bool open = q == SC_DYN || q == SC_CONST;
    for (int i = 0; i < nga; i++) open |= ga[i] && ga[i]->dep;
    for (struct lctx *c = LC; c && open; c = c->up) c->fn->gen = 1;
    return n;
}

static val fn_value(struct fun *me, val *a, int n)  // a function of the library, or a method, as a value

{
    struct node *x = (struct node *)me->fn;
    if (x->op == E_MAKE) {
        struct cls *c = x->p;
        struct inst *in = new_inst(c, NULL);
        for (int i = 0; i < n && i < c->nf; i++) in->f[i] = conv(a[i], c->f[i].ty, NULL);
        return vobj(T_OBJ, in);
    }
    if (x->op == E_METHOD) return n ? call_method(a[0].t == T_REF ? a[0] : a[0], x->s, a + 1, n - 1, x) : NILV;
    return std_call((int)x->v.i, x->s->id, x, a, n, x->d->p);
}

static struct node *value_node(struct node *x) {
    struct fun *f = fun_nat(fn_value, 0, NILV);
    f->fn = (struct func *)x;
    return konst(vobj(T_FUN, f), x->line);
}

static struct node *fn_node(struct func *fn, int pos) {
    struct fun *f = gc_new(K_FUN, sizeof *f);
    f->fn = fn;
    return konst(vobj(T_FUN, f), pos);
}

static struct node *const_node(struct field *f, int pos) {
    struct node *n = mknode(E_SFIELD, pos);
    n->p = f, n->q = 1, n->s = f->name;
    return n;
}

static struct node *lk_value(struct node *n)  // a path that is not called

{
    struct rpath *p = n->p;
    int used = 0, pos = n->line;
    struct sym *s = p->n ? p->s[p->n - 1] : NULL;
    struct node *r;
    bool self = p->n && p->s[0]->id == N_Self, par = p->n && !self && !p->self && param_type(p->g, p->s[0]);
    struct item *it = p->self || self || par ? NULL : walk(p, &used, true);
    if (it && used == p->n) {
        switch (it->kind) {
        case D_FN: return fn_node(it->p, pos);
        case D_CONST: return const_node(it->p, pos);
        case D_CLS: {
            struct cls *c = it->p;
            if (c->kind != C_CLASS && c->kind != C_VARIANT)
                ERR_AT(pos, "expected value, found %s `%s`", c->kind == C_ENUM ? "enum" : "trait", c->name->s);
            if (RC(c)->shape == 0) return konst(unit_of(c), pos);
            if (RC(c)->shape == 2)
                ERR_AT(pos, "expected value, found struct %s`%s`", c->kind == C_VARIANT ? "variant " : "", c->name->s);
            r = mknode(E_MAKE, pos), r->p = c;
            return value_node(r);
        }
        case D_STD: {
            struct sym *par = it->p;
            s = it->name;
            val v = std_const(par->id, s->id);
            if (v.t != T_TAGS) return konst(v, pos);
            if (std_known(par->id, s->id))
                return value_node(scall(SC_STD, par->id, s, NULL, p->ga[p->n - 1], p->nga[p->n - 1], pos));
            break;
        }
        }
        ERR_AT(pos, "expected value, found %s `%s`", it->kind == D_MOD || it->kind == D_STD ? "module" : "type", s->s);
    }
    // a const parameter
    if (par && p->n == 1)
        return scall(SC_CONST, 0, s,
            prefix_type(&(struct rpath){ .n = 2, .pos = p->pos, .s = { s, s }, .m = p->m, .g = p->g }), NULL, 0, pos);
    if (self && p->n == 1) {
        struct type *t = strip(p->g->self);
        if (t && t->c && RC(t->c)->shape == 0) return konst(unit_of(t->c), pos);
        r = mknode(E_MAKE, pos), r->p = t ? t->c : NULL;
        return value_node(r);
    }
    if (p->n == 1 && !p->self) {
        if (std_known(s->id, N_new)) ERR_AT(pos, "use of undeclared type `%s`; it has to be imported with `use`", s->s);
        ERR_AT(pos, "cannot find value `%s` in this scope", s->s);
    }
    struct type *t = prefix_type(p);
    struct cls *c = type_class(t), *trait = NULL;
    if (p->as) {
        fix(p->as);
        trait = p->as->c;
    }
    if (t->dep && !c) return scall(SC_CONST, 0, s, t, p->ga[p->n - 1], p->nga[p->n - 1], pos);
    if (!c) ERR_AT(pos, "cannot find `%s`", s->s);
    if (c->kind == C_ENUM) {
        struct cls *v = variant_of(c, s);
        if (v) {
            if (RC(v)->shape == 0) return konst(unit_of(v), pos);
            r = mknode(E_MAKE, pos), r->p = v;
            return value_node(r);
        }
    }
    it = assoc_const(c, s, trait);
    if (it) return const_node(it->p, pos);
    struct func *fn = assoc_fn(c, s, trait);
    if (fn && fn->noself && !fn->abstr) {
        if (fn->gen || (fn->c && fn->c->kind == C_IFACE)) return value_node(scall(SC_STD, 0, s, t, NULL, 0, pos));
        return fn_node(fn, pos);
    }
    if (!fn) {
        int id = t->k == TY_PRIM || !t->c ? t->k == TY_PRIM ? N_int : NID(t) : NID(t);
        val v = t->k == TY_PRIM ? std_const(-t->tag, s->id) : std_const(id, s->id);
        if (v.t != T_TAGS) return konst(v, pos);
        if (t->k == TY_PRIM ? std_known(-t->tag, s->id) : std_known(id, s->id))
            return value_node(scall(SC_STD, t->k == TY_PRIM ? -t->tag : id, s, t, NULL, 0, pos));
        if (t->c && !t->c->lib && c->kind != C_IFACE && s->id != N_to_string && s->id != N_clone &&
            s->id != N_default && s->id != N_from && s->id != N_into && s->id != N_cmp && s->id != N_partial_cmp)
            ERR_AT(pos, "no %s named `%s` found for %s `%s` in the current scope",
                c->kind == C_ENUM ? "variant or associated item" : "associated item", s->s,
                c->kind == C_ENUM ? "enum" : "struct", c->name->s);
        if (s->id == N_default || s->id == N_from) return value_node(scall(SC_STD, id, s, t, NULL, 0, pos));
    }
    r = mknode(E_METHOD, pos), r->s = s;  // a method: its object is the first argument
    return value_node(r);
}

// ---- the tree -----------------------------------------------------------------------------------
static struct node *owned(struct node *n)  // a value is taken out of a place: moved, or copied

{
    switch (n->op) {
    case E_LREF:
    case E_CAP:
    case E_THIS:
    case E_FIELD:
    case E_TFIELD:
    case E_INDEX:
    case E_DEREF:
    case E_SFIELD: break;
    default: return n;
    }
    struct type *r = stype(n), *t = strip(r);
    if (t && t->k == TY_PRIM) return n;
    if (n->op != E_SFIELD && !raii && t) {
        if (r->k == TY_REF && n->op != E_DEREF) return n;
        if (t->k == TY_NAME && !t->c && !t->dep) return n;
        if (t->k == TY_NAME && t->c && !t->c->copy && t->c != C_opt && t->c != C_res && t->c->kind != C_IFACE) return n;
        if (t->k == TY_FN) return n;
    }
    return bin(E_COPY, n, NULL, n->line);
}

static struct node *lk_list(struct node *x, int fl) {
    struct node *first = NULL, **t = &first, *nx;
    for (; x; x = nx) {
        nx = x->next, x->next = NULL;
        *t = lk(x, fl);

        t = &(*t)->next;
    }
    return first;
}

static void link_lambda(struct node *n, struct type **pt, int npt, struct type *ret) {
    struct func *fn = n->p;
    struct rfn *r = RF(fn);
    struct lctx c = { .up = LC, .fn = fn, .self = LC ? LC->self : NULL, .g = r->g };
    fn->linked = 1;
    c.vt = mem((fn->nslots + 2) * sizeof *c.vt), c.open = mem((fn->nslots + 2) * sizeof *c.open);
    LC = &c;
    for (int i = 0; i < fn->np; i++) {
        struct type *t = fn->ps[i].ty;
        if (t) fix(t), fn->ps[i].ty = conv_type(t);
        else if (i < npt && pt[i] && !pt[i]->dep && pt[i]->k != TY_AUTO)
            t = pt[i], fn->ps[i].ty = open_inside(t) ? NULL : conv_type(t);
        c.vt[fn->ps[i].slot] = t;
    }
    if (r->ret) fix(r->ret), ret = r->ret;
    fn->body = lk(fn->body, RS | OWN);
    if (ret && !ret->dep) settle(fn->body, ret);
    if (r->ret) fn->ret = conv_type(r->ret);
    fn->te = (struct tenv *)stype(fn->body);  // for lambda_ret
    if (raii && fn->np) {
        struct node *o = mknode(E_OWNERS, fn->line);
        o->slot = fn->np;
        fn->inits = o;
    }
    LC = c.up;
}

static struct type *bound_fn(struct type *t, struct func *fn)  // F with "F: Fn(i32) -> i32"

{
    t = strip(t);
    if (!t) return NULL;
    if (t->k == TY_FN) return t;
    if (t->k == TY_NAME && !t->c && t->dep && !t->narg) {
        struct type *b = param_type(RF(fn)->g, t->name);
        if (b && b->k == TY_FN) return b;
    }
    if (t->k == TY_NAME && t->c == C_opt && t->narg) return bound_fn(t->arg[0], fn);
    return NULL;
}

// arguments of a function that is known
static struct node *lk_args(struct node *b, struct func *fn, struct type *self) {
    struct node *first = NULL, **t = &first, *nx;
    int i = 0;
    for (struct node *x = b; x; x = nx, i++) {
        nx = x->next, x->next = NULL;
        struct type *p = i < fn->np ? subst(RF(fn)->pty[i], fn, self) : NULL,
                    *f = i < fn->np ? bound_fn(RF(fn)->pty[i], fn) : NULL;
        if (x->op == E_LAMBDA && f) link_lambda(x, f->arg, f->narg - 1, f->arg[f->narg - 1]);
        else x = lk(x, OWN);
        if (p) settle(x, p);
        *t = x, t = &x->next;
    }
    return first;
}

static struct node *deep_jump(struct node *n, int fl)  // ? and return

{
    n->q = !(fl & RS);
    if (n->q) LC->fn->deep = 1;
    return n;
}

static bool is_droppy(struct type *t) { return !(t && (t->k == TY_PRIM || IS_NAME(t, N_String) || t->k == TY_VOID)); }

static void count_check(int pos, int want, int got, const char *what, const char *name) {
    if (want != got)
        ERR_AT(pos, "this %s takes %d argument%s but %d argument%s supplied", what, want, want == 1 ? "" : "s", got,
            got == 1 ? " was" : "s were");
    (void)name;
}

static struct node *lk_call(struct node *n, int fl) {
    struct node *f = n->a;
    int pos = n->line;
    if (f->op != E_NAME) {  // a closure in a variable, a field …
        n->a = lk(f, 0);
        struct type *ft = st(n->a);
        n->b = lk_list(n->b, OWN);
        if (ft && ft->k == TY_FN && ft->narg - 1 == n->slot) {
            int i = 0;
            for (struct node *x = n->b; x; x = x->next) settle(x, ft->arg[i++]);
        } else if (n->a->op == E_LREF && LC->open && LC->open[n->a->slot] && LC->open[n->a->slot]->op == E_LAMBDA) {
            struct func *fn = LC->open[n->a->slot]->p;
            if (n->slot != fn->np)
                ERR_AT(pos, "this function takes %d argument%s but %d argument%s supplied", fn->np,
                    fn->np == 1 ? "" : "s", n->slot, n->slot == 1 ? " was" : "s were");
        }
        return n;
    }
    struct rpath *p = f->p;
    struct sym *s = p->n ? p->s[p->n - 1] : NULL;
    struct type **ga = p->n ? p->ga[p->n - 1] : NULL;
    int nga = p->n ? p->nga[p->n - 1] : 0, used = 0;
    for (int i = 0; i < nga; i++) fix(ga[i]);
    bool self = p->n && p->s[0]->id == N_Self, par = p->n && !self && !p->self && param_type(p->g, p->s[0]);
    struct item *it = p->self || self || par ? NULL : walk(p, &used, true);
    struct cls *c = NULL, *trait = NULL;
    struct type *t = NULL;
    n->a = NULL;
    if (it && used == p->n) {
        switch (it->kind) {
        case D_FN: {
            struct func *fn = it->p;
            count_check(pos, fn->np, n->slot, "function", fn->name->s);
            n->p = fn, n->q = 1, n->s = fn->name;
            if (fn->ntp) {
                struct rcall *rc = mem(sizeof *rc);
                rc->ga = ga, rc->nga = nga;
                n->d = mknode(E_NOP, 0), n->d->p = rc;
            }
            n->b = lk_args(n->b, fn, NULL);
            return n;
        }
        case D_CONST: n->a = const_node(it->p, pos), n->b = lk_list(n->b, OWN); return n;
        case D_CLS: c = it->p; goto make;
        case D_STD: {
            struct sym *par = it->p;
            s = it->name;  // "use … as …"
            if (!std_known(par->id, s->id))
                ERR_AT(pos, "cannot find function `%s`%s%s%s", s->s,
                    par != stdmod->name ? " in module `" : " in this scope", par != stdmod->name ? par->s : "",
                    par != stdmod->name ? "`" : "");
            struct node *r = scall(SC_STD, par->id, s, NULL, ga, nga, pos);
            r->slot = n->slot, r->b = lk_list(n->b, OWN);
            if ((s->id == N_min || s->id == N_max) && r->b && r->b->next) agree(r->b, r->b->next);
            if (s->id == N_swap && r->b && r->b->next) agree(r->b, r->b->next);
            return r;
        }
        }
        ERR_AT(pos, "expected function, found %s `%s`", it->kind == D_MOD ? "module" : "type", s->s);
    }
    if (self && p->n == 1) {
        t = strip(p->g->self);
        c = t ? t->c : NULL;
        if (!c) ERR_AT(pos, "cannot find `Self`");
    make:
        if (c->kind == C_ENUM || c->kind == C_IFACE)
            ERR_AT(pos, "expected function, tuple struct or tuple variant, found %s `%s`",
                c->kind == C_ENUM ? "enum" : "trait", c->name->s);
        if (RC(c)->shape != 1)
            ERR_AT(pos, "expected function, tuple struct or tuple variant, found %s `%s`",
                c->kind == C_VARIANT ? "variant" : "struct", c->name->s);
        count_check(pos, c->nf, n->slot, c->kind == C_VARIANT ? "enum variant" : "struct", c->name->s);
        n->op = E_MAKE, n->p = c, n->s = c->name;
        n->b = lk_list(n->b, (fl & (RS | LS)) | OWN);
        int i = 0;
        for (struct node *x = n->b; x; x = x->next, i++) settle(x, c->f[i].ty && !c->f[i].ty->dep ? c->f[i].ty : NULL);
        return n;
    }
    if (p->n == 1 && !p->self) {
        if (std_known(s->id, N_new)) ERR_AT(pos, "use of undeclared type `%s`; it has to be imported with `use`", s->s);
        ERR_AT(pos, "cannot find function `%s` in this scope", s->s);
    }
    t = prefix_type(p);
    if (p->as) fix(p->as), trait = p->as->c;
    c = type_class(t);
    if (c && c->kind == C_ENUM && !trait) {
        struct cls *v = variant_of(c, s);
        if (v) {
            c = v;
            goto make;
        }
    }
    if (!c && t->dep) {  // T::new()
        struct node *r = scall(SC_DYN, 0, s, t, ga, nga, pos);
        r->slot = n->slot, r->b = lk_list(n->b, OWN), r->p = trait;
        return r;
    }
    if (c && c->kind == C_IFACE) {  // Trait::method(x)
        struct func *fn = find_method(c, s);
        bool noself = c->lib &&
            (s->id == N_from || s->id == N_try_from || s->id == N_from_str || s->id == N_from_iter ||
                s->id == N_default);
        if (n->b && !noself && (!fn || !fn->noself)) {
            struct node *r = scall(SC_TRAIT, 0, s, t, ga, nga, pos);
            r->slot = n->slot, r->p = c, r->b = lk_list(n->b, OWN);
            return r;
        }
        struct node *r = scall(SC_STD, c->name->id, s, NULL, ga, nga, pos);
        r->slot = n->slot, r->b = lk_list(n->b, OWN);
        return r;
    }
    struct func *fn = c ? assoc_fn(c, s, trait) : NULL;
    if (fn) {
        int many = same_name(c, s);
        if (fn->noself || many > 1) {
            struct rcall *rc = mem(sizeof *rc);
            rc->self = t, rc->ga = ga, rc->nga = nga;
            n->d = mknode(E_NOP, 0), n->d->p = rc, n->s = s;
            if (fn->c && fn->c->kind == C_IFACE) {  // the default of a trait: Self has to be known
                struct node *r = scall(SC_DYN, 0, s, t, ga, nga, pos);
                r->slot = n->slot, r->b = lk_args(n->b, fn, t), r->p = trait;
                return r;
            }
            if (many > 1) {
                struct node *r = scall(SC_DYN, 0, s, t, ga, nga, pos);
                r->slot = n->slot, r->b = lk_list(n->b, OWN), r->p = trait;
                return r;
            }
            count_check(pos, fn->np, n->slot, "function", s->s);
            n->p = fn, n->q = 1;
            n->b = lk_args(n->b, fn, t);
            return n;
        }
        if (trait || (fn->c && fn->c->kind == C_IFACE)) {
            struct node *r = scall(SC_TRAIT, 0, s, t, ga, nga, pos);
            r->slot = n->slot, r->p = trait ? trait : fn->c, r->b = lk_list(n->b, OWN);
            return r;
        }
        struct node *self1 = n->b;  // Type::method(x, …) is x.method(…)
        if (!self1) ERR_AT(pos, "this function takes %d arguments but 0 arguments were supplied", fn->np + 1);
        struct node *m = mknode(E_METHOD, pos);
        n->b = self1->next, self1->next = NULL;
        m->a = lk(self1, PLACE), m->s = s, m->slot = n->slot - 1, m->b = lk_args(n->b, fn, t);
        return m;
    }
    int parent = !t ? 0 : t->k == TY_PRIM ? -t->tag : t->k == TY_ARR ? N_Vec : NID(t);
    if (t->k == TY_NAME && t->c && !t->c->lib && !RC(t->c)->wrap && s->id != N_default && s->id != N_clone &&
        s->id != N_from && s->id != N_try_from && s->id != N_from_str && s->id != N_from_iter &&
        !(n->b && n->slot >= 1 && find_method(C_any, s)))
        ERR_AT(pos, "no function or associated item named `%s` found for %s `%s` in the current scope", s->s,
            t->c->kind == C_ENUM ? "enum" : "struct", t->c->name->s);
    if (IS_NAME(t, N_Box) || (t->boxed && s->id == N_new) || (parent == N_Box))
        return n->b ? lk(n->b, OWN | (fl & (RS | LS))) : n;
    if (std_known(parent, s->id)) {
        struct node *r = scall(SC_STD, parent, s, t, ga, nga, pos);
        r->slot = n->slot, r->b = lk_list(n->b, OWN);
        if (r->b && t->k == TY_NAME && t->narg && s->id == N_new) settle(r->b, t->arg[0]);
        if (r->b && t->k == TY_NAME && t->narg && s->id == N_from) settle(r->b, t);
        return r;
    }
    // derived, or for every type
    if (t->k == TY_NAME && t->c &&
        (s->id == N_default || s->id == N_from || s->id == N_try_from || s->id == N_from_str || s->id == N_from_iter)) {
        struct node *r = scall(SC_DYN, 0, s, t, ga, nga, pos);
        r->slot = n->slot, r->b = lk_list(n->b, OWN), r->p = trait;
        return r;
    }
    if (n->b) {  // String::len(&s), i32::pow(2, 5)
        struct node *m = mknode(E_METHOD, pos), *self1 = n->b;
        n->b = self1->next, self1->next = NULL;
        m->a = lk(self1, PLACE), m->s = s, m->slot = n->slot - 1, m->b = lk_list(n->b, OWN);
        if (t->k == TY_PRIM) settle(m->a, t);
        return m;
    }
    ERR_AT(
        pos, "no function or associated item named `%s` found for type `%s` in the current scope", s->s, type_str(t));
}

static struct node *lk_method(struct node *n, int fl) {
    int id = n->s->id;
    struct rcall *rc = n->d ? n->d->p : NULL;
    (void)fl;
    for (int i = 0; rc && i < rc->nga; i++) fix(rc->ga[i]);
    n->a = lk(n->a, PLACE);
    struct type *t = st(n->a), *e;
    if (t && t->k == TY_NAME && !t->c && NID(t) == N_Rc && t->narg && (e = strip(t->arg[0])) != NULL && e->c)
        t = id == N_clone ? t : e;
    struct cls *c = t ? t->k == TY_NAME && t->c ? t->c : type_class(t) : NULL;
    struct func *fn = c ? find_method(c, n->s) : NULL;
    if (fn && fn->noself) fn = NULL;
    if (fn && (same_name(c, n->s) > 1 || !RF(fn))) fn = NULL;
    if (rc && rc->nga && rc->ga[0]->k != TY_AUTO) {
        switch (id) {
        case N_parse:
        case N_collect:
        case N_sum:
        case N_product:
        case N_into:
        case N_try_into:
        case N_partition: n->ty = hash_ty(rc->ga[0]);
        }
        if (rc->ga[0]->dep) LC->fn->gen = 1;
    }
    if (fn) {
        count_check(n->line, fn->np, n->slot, "method", n->s->s);
        n->p2 = fn;  // for method_type; p stays empty until it runs
        n->b = lk_args(n->b, fn, t);
        return n;
    }
    e = elem_type(t);
    struct type *ref[4] = { 0 };
    int np = 0;
    struct node *first = NULL, **tail = &first, *nx;

    for (struct node *x = n->b; x; x = nx) {
        nx = x->next, x->next = NULL;
        if (x->op == E_LAMBDA) {
            struct func *l = x->p;
            struct type *ret = NULL;
            np = 1, ref[0] = e, ref[1] = NULL;
            switch (id) {
            case N_sort_by:
            case N_max_by:
            case N_min_by:
            case N_reduce:
            case N_sort_unstable_by:
            case N_dedup_by: np = 2, ref[1] = e; break;
            case N_fold:
            case N_try_fold:
                np = 2, ref[1] = e, ref[0] = first ? st(first) : NULL;
                if (ref[0] && open_inside(ref[0])) ref[0] = NULL;
                break;
            case N_scan:
                np = 2, ref[1] = e, ref[0] = first ? st(first) : NULL;
                if (ref[0] && open_inside(ref[0])) ref[0] = NULL;
                break;
            case N_map:
            case N_and_then:
            case N_filter:
            case N_for_each:
            case N_any:
            case N_all:
            case N_find:
            case N_position:
            case N_flat_map:
            case N_filter_map:
            case N_take_while:
            case N_skip_while:
            case N_inspect:
            case N_max_by_key:
            case N_min_by_key:
            case N_partition:
            case N_sort_by_key:
            case N_retain:
            case N_find_map:
            case N_map_while:
            case N_sum:
            case N_is_some_and:
            case N_sort_unstable_by_key:
            case N_sort_by_cached_key:
            case N_map_or:
            case N_map_or_else:
            case N_rposition: break;
            case N_binary_search_by:
            case N_binary_search_by_key:
            case N_partition_point: break;
            default: np = 0;
            }
            if (id == N_retain && t && t->narg == 2) np = 2, ref[0] = t->arg[0], ref[1] = t->arg[1];
            if (id == N_and_modify && n->a->op == E_METHOD && n->a->s->id == N_entry && (t = st(n->a->a)) &&
                t->narg > 1)
                np = 1, ref[0] = t->arg[1];
            if (l->np != np) np = 0;
            link_lambda(x, ref, np, ret);
            if ((id == N_sort_by || id == N_sort_unstable_by) && l->np != 2)
                ERR_AT(x->line, "expected closure to take 2 arguments, but it takes %d argument%s", l->np,
                    l->np == 1 ? "" : "s");
        } else x = lk(x, OWN);
        *tail = x, tail = &x->next;
    }
    n->b = first;
    if (n->b) {
        switch (id) {  // the argument has the type of the object
        case N_min:
        case N_max:
        case N_clamp:
        case N_wrapping_add:
        case N_wrapping_sub:
        case N_wrapping_mul:
        case N_saturating_add:
        case N_saturating_sub:
        case N_saturating_mul:
        case N_checked_add:
        case N_checked_sub:
        case N_checked_mul:
        case N_checked_div:
        case N_checked_rem:
        case N_rem_euclid:
        case N_div_euclid:
        case N_abs_diff:
        case N_eq:
        case N_cmp:
        case N_partial_cmp:
        case N_total_cmp:
        case N_overflowing_add:
        case N_overflowing_sub:
        case N_overflowing_mul:
        case N_atan2:
        case N_hypot:
        case N_powf:
        case N_wrapping_div:
            agree(n->a, n->b);
            if (id == N_clamp) agree(n->a, n->b->next);
            break;
        case N_pow:
        case N_wrapping_pow:
        case N_checked_pow:
        case N_saturating_pow: settle(n->b, prim(T_U32)); break;
        case N_push:
        case N_push_back:
        case N_push_front:
        case N_contains:
        case N_insert:
        case N_remove:
        case N_get:
        case N_fill:
        case N_entry:
        case N_contains_key:
        case N_get_mut:
        case N_resize: {
            struct type *k = t && t->narg ? strip(t->arg[0]) : NULL, *v = t && t->narg > 1 ? t->arg[1] : NULL;
            bool map = t && (NID(t) == N_HashMap || NID(t) == N_BTreeMap),
                 vec = t && !t->c && (NID(t) == N_Vec || NID(t) == N_VecDeque),
                 idx = vec && (id == N_remove || id == N_get || id == N_insert || id == N_get_mut || id == N_resize);
            if (IS_NAME(t, N_String)) break;
            if (idx) settle(n->b, ty_usize), n->b->next ? settle(n->b->next, k) : (void)0;
            else if (k && !open_inside(k)) settle(n->b, k);
            else if (k && vec && (e = st(n->b)) && !open_inside(e)) settle(n->a, tyname(N_Vec, 1, e, NULL));
            if (map && n->b->next) settle(n->b->next, v);
            break;
        }
        case N_or_insert:
            if (n->a->op == E_METHOD && n->a->s->id == N_entry && (t = st(n->a->a)) && t->narg > 1)
                settle(n->b, t->arg[1]);
            break;
        case N_unwrap_or:
            if (t && t->narg) settle(n->b, t->arg[0]);
            break;
        // text.parse().map(Token::Number)
        case N_map:
        case N_and_then:
        case N_for_each:
        case N_is_some_and:
        case N_filter:
        case N_map_or:
        case N_filter_map:
        case N_flat_map:
        case N_any:
        case N_all:
            if (!(e = takes(id == N_map_or ? n->b->next : n->b))) break;
            if (!t && n->a->op == E_METHOD && (n->a->s->id == N_parse || n->a->s->id == N_try_into))
                settle(n->a, tyname(N_Result, 1, e, NULL));
            else if (t && open_inside(t) && t->k == TY_NAME) {
                if (t->c == C_opt || t->c == C_res)
                    settle(n->a, t->c == C_opt ? opt_ty(e) : tyname(N_Result, 1, e, NULL));
                else if (NID(t) == N_Iterator) settle_iter(n->a, e);
            }
            break;
        }
    }
    if ((id == N_or_default || id == N_or_insert_with) && !n->ty && n->a->op == E_METHOD && n->a->s->id == N_entry &&
        (t = st(n->a->a)) && t->narg > 1)
        n->ty = conv_type(t->arg[1]) ? hash_ty(strip(t->arg[1])) : hash_ty(strip(t->arg[1]));
    if (id == N_unwrap_or_default && !n->ty && t && t->narg && !t->arg[0]->dep) n->ty = hash_ty(strip(t->arg[0]));
    return n;
}

static bool gives_guard(struct node *n)  // let g = cell.borrow_mut(): the end of g matters, also when an i32 is inside

{
    while (n && (n->op == E_COPY || n->op == E_TEMP || n->op == E_TRY)) n = n->a;
    if (!n || n->op != E_METHOD) return false;
    switch (n->s->id) {
    case N_borrow:
    case N_borrow_mut:
    case N_lock:
    case N_read:
    case N_write:
    case N_try_borrow:
    case N_try_borrow_mut:
    case N_try_lock:
    case N_try_read:
    case N_try_write: return true;
    case N_unwrap:
    case N_expect:
    case N_unwrap_or_else: return gives_guard(n->a);
    }
    return false;
}

static struct node *held(struct node *n)  // raii: a new value that is only looked at ends with the statement

{
    if (!raii || !n) return n;
    if (n->op != E_CALL && n->op != E_METHOD && n->op != E_SCALL && n->op != E_STRUCT && n->op != E_MAKE &&
        n->op != E_LIST && n->op != E_TUPLE && n->op != E_ARRAY)
        return n;
    return is_droppy(st(n)) ? bin(E_TEMP, n, NULL, n->line) : n;
}

static bool makes(struct node *n)  // can there be temporary values in it?

{
    if (!n) return false;
    switch (n->op) {
    case E_CONST:
    case E_LREF:
    case E_CAP:
    case E_THIS:
    case E_TFIELD:
    case E_SFIELD:
    case E_LAMBDA: return false;
    case E_FIELD:
    case E_COPY:
    case E_NEG:
    case E_NOT:
    case E_CAST:
    case E_DEREF: return makes(n->a);
    case E_INDEX:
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
    case E_AND:
    case E_OR: return makes(n->a) || makes(n->b);
    }
    return true;
}

static void extend(struct node *n, bool amp)  // let x = &f(): this one lives as long as x

{
    if (!n) return;
    switch (n->op) {
    case E_ADDR:
        n->w = 1;  // and what is below it
        extend(n->a, true);
        return;
    case E_FIELD:
    case E_INDEX:
        if (amp) extend(n->a, true);
        return;
    case E_CAST: extend(n->a, amp); return;
    case E_TEMP: n->w = amp; return;
    case E_TUPLE:
    case E_ARRAY:
    case E_MAKE:
        for (struct node *x = n->b; x; x = x->next) extend(x, false);
        return;
    case E_STRUCT:
        for (struct node *x = n->b; x; x = x->next) extend(x->a, false);
        return;
    case E_BLOCK: extend(n->b, false); return;
    case E_IF: extend(n->b, false), extend(n->c, false); return;
    case E_MATCH:
        for (struct node *x = n->b; x; x = x->next) extend(x->a, false);
    }
}

static struct node *lk_block(struct node *n, int fl) {
    n->a = lk_list(n->a, fl & (RS | LS));
    if (raii)
        for (struct node **p = &n->a; *p; p = &(*p)->next) {
            struct node *s = *p;
            switch (s->op) {
            case E_DECL:
            case E_DECLN:
            case E_LOOP:
            case E_WHILE:
            case E_RETURN:
            case E_BREAK:
            case E_CONTINUE:
            case E_BLOCK:
            case E_SEQ:
            case E_NOP:
            case E_CONST:
            case E_EXPR: continue;
            }
            *p = bin(E_EXPR, s, NULL, s->line);
            // is its value new?
            (*p)->q = s->op == E_CALL || s->op == E_METHOD || s->op == E_SCALL || s->op == E_MATCH || s->op == E_IF ||
                s->op == E_TRY;
            (*p)->next = s->next, s->next = NULL;
        }
    if (n->b) n->b = lk(n->b, fl);
    if (!raii && !n->a && n->b && !(fl & PLACE)) return n->b;
    return n;
}

static struct node *lk_loop_body(struct node *b, struct node *loop, int fl) {
    struct loopctx l = { LC->loop, loop->s, false };
    LC->loop = &l;
    b = lk(b, (fl & RS) | LS);
    LC->loop = l.up;
    if (l.deep) b = bin(E_DEEPB, b, NULL, b->line);
    return b;
}

static void open_var(int slot, struct type *t, struct node *init) {
    if (!LC->vt) return;
    LC->vt[slot] = t && t->dep ? NULL : t;
    LC->open[slot] = init && ((t && open_inside(t)) || init->op == E_LAMBDA) ? init : NULL;
}

static struct node *lk(struct node *n, int fl) {
    struct type *t, *u;
    switch (n->op) {
    case E_NOP:
    case E_CONST: return n;
    case E_LREF:
    case E_CAP:
    case E_THIS:
        if (n->op == E_THIS && (!LC || (!LC->self && !LC->g))) ERR_AT(n->line, "expected value, found module `self`");
        return fl & OWN ? owned(n) : n;
    case E_NAME: n = lk_value(n); return fl & OWN ? owned(n) : n;
    case E_FIELD:
        n->a = lk(n->a, fl & PLACE);
        t = st(n->a);
        if (IS_NAME(t, N_Rc) && t->narg) t = strip(t->arg[0]);
        if (t && t->k == TY_NAME && t->c && t->c->kind == C_CLASS && !t->c->lib) {
            int i = field_index(t->c, n->s);
            if (i >= 0) {
                n->p = t->c, n->slot = i;
                if (n->a->op == E_THIS && LC->self && strip(LC->self)->c == t->c) n->op = E_TFIELD;
            } else if (!find_method(t->c, intern("deref", 5))) {
                if (find_method(t->c, n->s))
                    ERR_AT(n->line, "attempted to take value of method `%s` on type `%s`", n->s->s, type_str(t));
                ERR_AT(n->line, "no field `%s` on type `%s`", n->s->s, type_str(t));
            }
        } else if (t && t->k == TY_PRIM)
            ERR_AT(n->line, "`%s` is a primitive type and therefore doesn't have fields", type_str(t));
        if (raii) n->a = held(n->a);
        return fl & OWN ? owned(n) : n;
    case E_INDEX: {
        n->a = held(lk(n->a, fl & PLACE)), n->b = lk(n->b, 0);
        t = st(n->a);
        // s.as_bytes()[i]: no copy of the text
        if (n->a->op == E_METHOD && n->a->s->id == N_as_bytes && !n->a->b && n->b->op != E_RANGE && (u = st(n->b)) &&
            u->k == TY_PRIM) {
            struct node *m = n->a;
            m->s = intern("byte_at", 7), m->b = n->b, m->slot = 1;
            settle(m->b, ty_usize);
            return m;
        }
        if (!t || (t->k == TY_ARR || (t->k == TY_NAME && !t->c && (NID(t) == N_Vec || NID(t) == N_VecDeque)))) {
            u = st(n->b);
            if (n->b->op == E_RANGE) settle(n->b->a, ty_usize), settle(n->b->b, ty_usize);
            else if (t && (is_open(u) || !u)) settle(n->b, ty_usize);
            if (t && u && u->k == TY_PRIM && !is_open(u) && u->tag != T_U64)
                ERR_AT(n->line, "the type `[%s]` cannot be indexed by `%s`", t->narg ? type_str(t->arg[0]) : "_",
                    type_str(u));
        } else if (t->k == TY_NAME && (NID(t) == N_HashMap || NID(t) == N_BTreeMap) && t->narg) settle(n->b, t->arg[0]);
        if (n->col && (!t || t->k != TY_ARR || n->b->op == E_RANGE)) n->line = n->col;
        return fl & OWN ? owned(n) : n;
    }
    case E_CALL: return lk_call(n, fl);
    case E_METHOD: return lk_method(n, fl);
    case E_LAMBDA:
        if (!((struct func *)n->p)->linked) link_lambda(n, NULL, 0, NULL);
        return n;
    case E_MAKE: return n;
    case E_AND:
    case E_OR: n->a = lk(n->a, fl & (RS | LS)), n->b = lk(n->b, fl & (RS | LS)); return n;
    case E_ADD:
    case E_SUB:
    case E_MUL:
    case E_DIV:
    case E_MOD:
    case E_BAND:
    case E_BOR:
    case E_BXOR:
    case E_LT:
    case E_LE:
    case E_GT:
    case E_GE:
    case E_EQ:
    case E_NE:
        n->a = lk(n->a, n->op <= E_BXOR ? OWN : 0), n->b = lk(n->b, n->op <= E_BXOR ? OWN : 0);
        t = st(n->a), u = st(n->b);
        if ((is_open(t) || !t || (t && open_inside(t))) && u) agree(n->a, n->b);
        else if (t) agree(n->a, n->b);
        t = st(n->a), u = st(n->b);
        if (t && u && t->k == TY_PRIM && u->k == TY_PRIM && t->tag != u->tag && !is_open(t) && !is_open(u)) {
            if (n->op >= E_LT)
                ERR_AT(n->b->line, "mismatched types: expected `%s`, found `%s`", type_str(t), type_str(u));
            static const char *const what[] = { [E_ADD] = "add `%s` to `%s`",
                [E_SUB] = "subtract `%s` from `%s`",
                [E_MUL] = "multiply `%s` by `%s`",
                [E_DIV] = "divide `%s` by `%s`",
                [E_MOD] = "calculate and assign the remainder of `%s` divided by `%s`" };
            char b[200];
            char x1[60];
            snprintf(x1, sizeof x1, "%s", type_str(t));
            if (n->op <= E_MOD)
                snprintf(
                    b, sizeof b, what[n->op], n->op >= E_MUL ? x1 : type_str(u), n->op >= E_MUL ? type_str(u) : x1);
            else snprintf(b, sizeof b, "combine `%s` and `%s`", x1, type_str(u));
            ERR_AT(n->line, "cannot %s", b);
        }
        if (n->op >= E_LT) n->a = held(n->a), n->b = held(n->b);
        if (t && u && t->k == TY_PRIM && u->k == TY_PRIM &&
            ((t->tag == T_FLT && IS_INT(mk(u->tag, 0)) && u->tag != T_INT) ||
                (u->tag == T_FLT && IS_INT(mk(t->tag, 0))) || (u->tag == T_INT && t->tag >= T_F32) ||
                (t->tag == T_INT && u->tag >= T_F32)) &&
            t->tag != T_CHAR && u->tag != T_CHAR) {
            char x1[60];
            snprintf(x1, sizeof x1, "%s", t->tag == T_INT ? "{integer}" : t->tag == T_FLT ? "{float}" : type_str(t));
            const char *x2 = u->tag == T_INT ? "{integer}" : u->tag == T_FLT ? "{float}" : type_str(u);
            if (n->op >= E_LT) ERR_AT(n->line, "can't compare `%s` with `%s`", x1, x2);
            if (n->op <= E_MOD)
                ERR_AT(n->line,
                    n->op == E_ADD       ? "cannot add `%s` to `%s`"
                        : n->op == E_SUB ? "cannot subtract `%s` from `%s`"
                        : n->op == E_MUL ? "cannot multiply `%2$s` by `%1$s`"
                                         : "cannot divide `%2$s` by `%1$s`",
                    x2, x1);
        }
        return n;
    case E_SHL:
    case E_SHR: n->a = lk(n->a, OWN), n->b = lk(n->b, OWN); return n;
    case E_NEG:
    case E_NOT: n->a = lk(n->a, OWN); return n;
    case E_CAST:
        fix(n->ty);
        n->a = lk(n->a, 0);
        t = strip(n->ty);
        if (n->a->op == E_CONST && t->k == TY_PRIM && IS_NUM(n->a->v) && t->tag != T_BOOL && t->tag != T_CHAR)
            return konst(cast_num(n->a->v, t->tag), n->line);
        n->ty = hash_ty(n->ty);
        return n;
    case E_ADDR: n->a = lk(n->a, n->q ? PLACE : 0); return n;
    case E_DEREF: n->a = lk(n->a, fl & PLACE); return fl & OWN ? owned(n) : n;
    case E_SET: {
        n->b = lk(n->b, (fl & (RS | LS)) | OWN);
        n->a = lk(n->a, PLACE);
        agree(n->a, n->b);
        if ((t = st(n->a)) != NULL && !t->dep) settle(n->b, t);
        struct type **v = n->a->op == E_LREF ? var_ty(n->a, NULL) : NULL;
        if (v && !*v && (t = st(n->b)) != NULL) open_var(n->a->slot, t, n->b);  // "let x;" gets its value here
        if (n->a->op == E_CONST || n->a->op == E_CALL || n->a->op == E_MAKE)
            ERR_AT(n->line, "invalid left-hand side of assignment");
        return n;
    }
    case E_OPSET:
        n->b = lk(n->b, OWN), n->a = lk(n->a, PLACE);
        if (n->q != E_SHL && n->q != E_SHR) agree(n->a, n->b);
        t = st(n->a), u = st(n->b);
        if (t && u && t->k == TY_PRIM && u->k == TY_PRIM && t->tag != u->tag && !is_open(t) && !is_open(u) &&
            n->q != E_SHL && n->q != E_SHR)
            ERR_AT(n->b->line, "mismatched types: expected `%s`, found `%s`", type_str(t), type_str(u));
        if (n->a->op == E_CONST) ERR_AT(n->line, "invalid left-hand side of assignment");
        return n;
    case E_SETN: {
        n->b = lk(n->b, (fl & (RS | LS)) | OWN);
        if (n->a->op == E_TUPLE || n->a->op == E_ARRAY) {
            struct node *nx, **tail = &n->a->b;
            for (struct node *x = n->a->b; x; x = nx) {
                nx = x->next, x->next = NULL;
                if (x->op == E_TUPLE || x->op == E_ARRAY) {
                    struct node *s = bin(E_SETN, x, mknode(E_NOP, x->line), x->line);
                    s = lk(s, 0), x = s->a;
                } else if (x->op != E_PANY && !(x->op == E_RANGE && !x->a && !x->b)) x = lk(x, PLACE);
                *tail = x, tail = &x->next;
            }
            if (n->a->op == E_TUPLE && n->b->op == E_TUPLE) {
                struct node *y = n->b->b;
                for (struct node *x = n->a->b; x && y; x = x->next, y = y->next)
                    if (x->op != E_PANY) agree(x, y);
            }
        } else if (n->a->op != E_PANY) ERR_AT(n->line, "this kind of assignment is not a part of Micro Rust");
        return n;
    }
    case E_TUPLE:
    case E_ARRAY:
    case E_LIST:
        n->b = lk_list(n->b, (fl & (RS | LS)) | OWN);
        if (n->op != E_TUPLE && n->b) {
            struct node *k = NULL;  // one element with a type is enough
            for (struct node *x = n->b; x && !k; x = x->next)
                if ((t = st(x)) != NULL && !open_inside(t)) k = x;
            if (k)
                for (struct node *x = n->b; x; x = x->next) settle(x, st(k));
        }
        return n;
    case E_REPEAT: n->a = lk(n->a, (fl & (RS | LS)) | OWN), n->b = lk(n->b, 0), settle(n->b, ty_usize); return n;
    case E_RANGE:
        if (n->a) n->a = lk(n->a, 0);
        if (n->b) n->b = lk(n->b, 0);
        if (n->a && n->b) agree(n->a, n->b);
        return n;
    case E_STRUCT: {
        struct rpath *p = n->p2;
        struct cls *c = path_class(p, false);
        if (!c) ERR_AT(n->line, "cannot find struct, variant or union type `%s` in this scope", p->s[p->n - 1]->s);
        if (c->kind == C_ENUM || c->kind == C_IFACE)
            ERR_AT(n->line, "expected struct, variant or union type, found %s `%s`",
                c->kind == C_ENUM ? "enum" : "trait", c->name->s);
        n->p = c;
        bool have[256] = { 0 };
        for (struct node *x = n->b; x; x = x->next) {
            x->slot = field_index(c, x->s);
            if (x->slot < 0)
                ERR_AT(x->line, "%s `%s%s%s` has no field named `%s`", c->kind == C_VARIANT ? "variant" : "struct",
                    c->kind == C_VARIANT ? c->super->name->s : "", c->kind == C_VARIANT ? "::" : "", c->name->s,
                    x->s->s);
            if (have[x->slot & 255]) ERR_AT(x->line, "field `%s` specified more than once", x->s->s);
            have[x->slot & 255] = true;
            t = c->f[x->slot].ty;
            u = bound_fn(t, &(struct func){ .lang = &(struct rfn){ .g = RC(c)->g } });
            if (x->a->op == E_LAMBDA && u) link_lambda(x->a, u->arg, u->narg - 1, u->arg[u->narg - 1]);
            else x->a = lk(x->a, (fl & (RS | LS)) | OWN);
            if (t && !t->dep) settle(x->a, t);
            x->ty = conv_type(t);
        }
        if (n->c) n->c = lk(n->c, 0), settle(n->c, c->self);
        else {
            struct str *o = str_room(40);
            int miss = 0;
            for (int i = 0; i < c->nf; i++)
                if (!have[i & 255]) str_fmt(o, "%s`%s`", miss ? ", " : "", c->f[i].name->s), miss++;
            if (miss)
                ERR_AT(n->line, "missing field%s %s in initializer of `%s`", miss == 1 ? "" : "s", o->s, c->name->s);
        }
        int k = p->n - (c->kind == C_VARIANT && p->n > 1 ? 2 : 1);
        if (p->nga[k]) {
            struct type *a = mktype(TY_NAME);
            for (int i = 0; i < p->nga[k]; i++) fix(p->ga[k][i]);
            a->c = c->kind == C_VARIANT ? c->super : c, a->name = a->c->name, a->arg = p->ga[k], a->narg = p->nga[k];
            for (int i = 0; i < a->narg; i++) a->dep |= a->arg[i]->dep;
            settle(n, hash_ty(a));
            if (a->dep) LC->fn->gen = 1;
        }
        return n;
    }
    case E_FMT:
        if (n->a) n->a = lk(n->a, PLACE);
        n->b = lk_list(n->b, 0);
        if (raii)
            for (struct node **p = &n->b, *x, *nx; (x = *p) != NULL; p = &(*p)->next)
                nx = x->next, x->next = NULL, *p = held(x), (*p)->next = nx;
        {
            struct rfmt *r = n->p;  // width and precision are usize
            for (int i = 0; i < r->n; i++) {
                int k = 0;
                for (struct node *x = n->b; x; x = x->next, k++)
                    if (k == r->p[i].warg || k == r->p[i].parg) settle(x, ty_usize);
            }
        }
        return n;
    case E_ASSERT:
        if (n->a) n->a = lk(n->a, 0);
        if (n->q == AS_MATCHES) lk_pat(n->c, stype(n->a));
        if (n->b) n->b = lk(n->b, 0);
        if (n->q == AS_EQ || n->q == AS_NE) agree(n->a, n->b), n->a = held(n->a), n->b = held(n->b);
        if (n->c && n->q != AS_MATCHES) n->c = lk(n->c, 0);
        return n;
    case E_TRY:
        n->a = lk(n->a, (fl & (RS | LS)) | (raii ? OWN : 0));
        if (!(fl & RS)) LC->fn->deep = 1;
        n->q = !(fl & RS);
        return n;
    case E_LET:
        n->a = lk(n->a, fl & (RS | LS));
        n->q = wants_ref(n->c);
        lk_pat(n->c, stype(n->a));
        return n;
    case E_MATCH:
        n->a = lk(n->a, fl & (RS | LS));
        t = stype(n->a);
        for (struct node *a = n->b; a; a = a->next) {
            if (wants_ref(a->c)) n->q = 1;
            lk_pat(a->c, t);
            if (a->b) a->b = lk(a->b, 0);
            a->a = lk(a->a, fl & (RS | LS | OWN));
        }
        if (is_open(t))  // a pattern may show the type
            for (struct node *a = n->b; a; a = a->next)
                if (a->c->op == E_PCONST && a->c->v.t != T_INT && a->c->v.t != T_FLT && IS_NUM(a->c->v))
                    settle(n->a, prim(a->c->v.t));
        t = NULL;
        for (struct node *a = n->b; a && !t; a = a->next)
            if ((t = st(a->a)) != NULL && (open_inside(t) || t->k == TY_VOID)) t = NULL;
        if (t) settle(n, t);
        return n;
    case E_IF:
        n->a = lk(n->a, fl & (RS | LS));
        n->b = lk(n->b, fl & (RS | LS | OWN));
        if (n->c) {
            n->c = lk(n->c, fl & (RS | LS | OWN));
            if (st(n->b) && st(n->c) && (is_open(st(n->b)) || is_open(st(n->c)))) agree(n->b, n->c);
        }
        t = st(n->a);
        if (t && t->k == TY_PRIM && t->tag != T_BOOL)
            ERR_AT(
                n->a->line, "mismatched types: expected `bool`, found `%s`", t->tag == T_INT ? "integer" : type_str(t));
        return n;
    case E_BLOCK: return lk_block(n, fl);
    case E_SEQ: n->a = lk_list(n->a, fl & (RS | LS)); return n;
    case E_DECL:
        if (n->ty) fix(n->ty);
        if (n->a) {
            t = n->ty ? strip(n->ty) : NULL;
            if (t && t->k == TY_FN && n->a->op == E_LAMBDA) link_lambda(n->a, t->arg, t->narg - 1, t->arg[t->narg - 1]);
            else n->a = lk(n->a, (fl & (RS | LS)) | OWN);
            if (n->ty && !n->ty->dep) settle(n->a, n->ty);
            else if (n->ty) settle(n->a, n->ty), LC->fn->gen = 1;
            u = stype(n->a);
            if (n->ty && t && t->k == TY_PRIM && strip(u) && strip(u)->k == TY_PRIM && !is_open(strip(u)) &&
                strip(u)->tag != t->tag)
                ERR_AT(n->a->line, "mismatched types: expected `%s`, found `%s`", type_str(t), type_str(strip(u)));
            if (n->ty && t &&
                ((t->k == TY_PRIM && IS_NAME(strip(u), N_String)) ||
                    (IS_NAME(t, N_String) && strip(u) && strip(u)->k == TY_PRIM && n->a->op == E_CONST)))
                ERR_AT(n->a->line, "mismatched types: expected `%s`, found `%s`", type_str(t),
                    t->k == TY_PRIM              ? "&str"
                        : strip(u)->tag == T_INT ? "integer"
                                                 : type_str(strip(u)));
            open_var(n->slot,
                n->ty ? n->ty->k == TY_AUTO || (n->ty->narg && n->ty->arg[0] && n->ty->arg[0]->k == TY_AUTO) ? u : n->ty
                      : u,
                n->a);
        } else open_var(n->slot, n->ty, NULL);
        n->ty = n->ty ? conv_type(n->ty) : NULL;
        if (raii && n->a) extend(n->a, false);
        if (raii && n->a && (is_droppy(st(n->a)) || gives_guard(n->a) || makes(n->a))) {
            struct node *p = mknode(E_PBIND, n->line);
            p->slot = n->slot, p->s = n->s, p->w = 0, p->lin = 1;
            n->op = E_DECLN, n->c = p, n->b = NULL;
        }
        return n;
    case E_DECLN:
        if (n->ty) fix(n->ty);
        if (n->a) {
            n->a = lk(n->a, (fl & (RS | LS)) | (wants_ref(n->c) ? PLACE : 0));
            if (raii) extend(n->a, false);
            n->q = wants_ref(n->c);
            if (n->ty) settle(n->a, n->ty);
        }
        // let (mut a, mut b) = (0, 1): each has its own type
        if (n->a && n->a->op == E_TUPLE && n->c->op == E_PTUPLE && n->c->slot < 0) {
            struct node *x = n->a->b, *p = n->c->a;
            lk_pat(n->c, n->ty ? n->ty : stype(n->a));
            for (; x && p; x = x->next, p = p->next)
                if (p->op == E_PBIND) open_var(p->slot, st(x), x);
        } else lk_pat(n->c, n->ty ? n->ty : n->a ? stype(n->a) : NULL);
        if (n->b) n->b = lk(n->b, fl & (RS | LS));
        n->ty = n->ty ? conv_type(n->ty) : NULL;
        return n;
    case E_WHILE:
        n->a = lk(n->a, fl & RS);
        n->b = lk_loop_body(n->b, n, fl);
        return n;
    case E_LOOP: n->b = lk_loop_body(n->b, n, fl); return n;
    case E_EACH: {
        n->a = lk(n->a, raii ? OWN : 0);
        t = elem_type(st(n->a));
        struct node *src = n->a;
        while (src->op == E_METHOD && (src->s->id == N_rev || src->s->id == N_step_by)) src = src->a;
        if (n->c->op == E_PBIND && !n->c->a && !n->c->q) {
            if (LC->vt)
                open_var(n->slot, t, NULL), LC->open[n->slot] = t && open_inside(t) && src->op == E_RANGE ? src : NULL;
            if (!raii) n->c = NULL;
        } else lk_pat(n->c, t);
        n->d = lk_loop_body(n->d, n, fl);
        return n;
    }
    case E_LABEL: {
        struct loopctx l = { LC->loop, n->s, false };
        LC->loop = &l;
        n->b = lk(n->b, (fl & RS) | LS | (fl & OWN));
        LC->loop = l.up;
        n->q = l.deep;
        return n;
    }
    case E_RETURN:
        if (n->a) {
            n->a = lk(n->a, (fl & (RS | LS)) | OWN);
            struct type *r = LC->fn->lang ? RF(LC->fn)->ret : NULL;
            if (r) settle(n->a, r);
        }
        return deep_jump(n, fl);
    case E_BREAK:
    case E_CONTINUE:
        if (!LC->loop)
            ERR_AT(n->line, "`%s` outside of a loop%s", n->op == E_BREAK ? "break" : "continue",
                n->op == E_BREAK ? " or labeled block" : "");
        if (n->s) {
            struct loopctx *l = LC->loop;
            while (l && l->label != n->s) l = l->up;
            if (!l) ERR_AT(n->line, "use of undeclared label `%s`", n->s->s);
        }
        if (n->a) n->a = lk(n->a, (fl & (RS | LS)) | OWN);
        n->q = !(fl & LS);
        if (n->q) LC->loop->deep = true;
        return n;
    case E_PANY: ERR_AT(n->line, "in expressions, `_` can only be used on the left-hand side of an assignment");
    }
    return n;
}

// ---- everything ---------------------------------------------------------------------------------
static void add_iface(struct cls *c, struct cls *t) {
    for (int i = 0; i < c->nifs; i++)
        if (c->ifs[i] == t) return;
    struct cls **a = mem((c->nifs + 1) * sizeof *a);
    if (c->nifs) memcpy(a, c->ifs, c->nifs * sizeof *a);
    a[c->nifs++] = t, c->ifs = a;
}

static void link_impl(struct impl *im) {
    fix(im->target);
    if (im->trait) fix(im->trait);
    struct type *t = strip(im->target);
    struct cls *tr = im->trait ? im->trait->c : NULL;
    if (im->trait && (!tr || tr->kind != C_IFACE))
        ERR_AT(im->pos, "expected trait, found %s `%s`", tr ? "struct" : "type", type_str(im->trait));
    bool param = t && t->k == TY_NAME && !t->c && t->dep && !t->narg;
    // impl<T: Tr> Tr for &T, Box<T>, impl Tr for Box<dyn Tr>: they are the same here
    if ((param || (tr && t && t->c == tr)) && (im->target->k == TY_REF || t->boxed)) return;
    struct cls *c = param ? C_any : type_class(t);
    if (!c) return;
    if (!tr && c->kind == C_BUILTIN) ERR_AT(im->pos, "cannot define inherent `impl` for primitive types");
    if (tr) {
        add_iface(c, tr);
        if (tr->name->id == N_Drop) c->dtor = 1;
        if (tr->name->id == N_Copy) c->copy = 1;
        for (struct func *f = tr->m; f; f = f->next) {
            if (!f->abstr || tr->lib) continue;
            bool there = false;
            for (struct func *g = im->fns; g && !there; g = g->next) there = g->name == f->name;
            if (!there) ERR_AT(im->pos, "not all trait items implemented, missing: `%s`", f->name->s);
        }
        for (struct func *g = im->fns; g && !tr->lib; g = g->next) {
            bool there = false;
            for (struct func *f = tr->m; f && !there; f = f->next) there = g->name == f->name;
            if (!there) ERR_AT(g->line, "method `%s` is not a member of trait `%s`", g->name->s, tr->name->s);
        }
    }
    for (struct func *f = im->fns, *nx; f; f = nx) {
        nx = f->next, f->next = NULL;
        if (tr) f->trait = tr->name;
        else
            for (struct func *g = c->m; g; g = g->next)
                if (g->name == f->name && !g->trait && !(t->narg && !t->dep))
                    ERR_AT(f->line, "duplicate definitions with name `%s`", f->name->s);
        RF(f)->traitty = im->trait, RF(f)->self = RF(f)->self ? RF(f)->self : im->target;
        add_method(c, f);
    }
    for (struct item *i = im->assoc, *nx; i; i = nx) nx = i->next, i->next = RC(c)->assoc, RC(c)->assoc = i;
}

static void link_fn(struct func *fn) {
    struct rfn *r = RF(fn);
    struct lctx c = { .up = NULL, .fn = fn, .g = r->g };
    c.self = r->g ? r->g->self : NULL;
    if (fn->c && fn->c->kind == C_IFACE) c.self = NULL;
    c.vt = mem((fn->nslots + 2) * sizeof *c.vt), c.open = mem((fn->nslots + 2) * sizeof *c.open);
    if (fn->noself) c.self = fn->c ? c.self : NULL;
    LC = &c;
    for (int i = 0; i < fn->np; i++) c.vt[i] = r->pty[i] && !r->pty[i]->dep ? r->pty[i] : NULL;
    fn->body = lk(fn->body, RS | OWN);
    if (r->ret) settle(fn->body, r->ret);
    if (raii) {  // parameters are cleaned up, too
        struct node *o = mknode(E_OWNERS, fn->line);
        o->slot = fn->np;
        fn->inits = o;
    }
    LC = NULL;
}

struct func *rust_main(void) {
    struct item *it = real(find_item(root, intern("main", 4), false, true));
    if (!it || it->kind != D_FN) {
        struct str *o = str_room(80);
        str_fmt(o, "error[E0601]: `main` function not found in crate `%s`\n", file_name);
        err_out(o->s, (int)o->len);
        leave(1);
    }
    return it->p;
}

void link_all(void) {
    static struct fctx none;
    static struct func dummy;
    static struct type *vt[4];
    static struct node *op[4];
    struct lctx c = { .fn = &dummy, .vt = vt, .open = op };
    dummy.lang = mem(sizeof(struct rfn));
    if (!C) fctx_push(&none, &dummy);
    LC = &c;
    for (int i = 0; i < nrtypes; i++) fix(rtypes[i]);
    int n = nclasses;
    for (int i = 0; i < n; i++) {
        struct cls *k = classes[i];
        if (!k->lang) continue;
        struct rcls *r = RC(k);
        for (int b = 0; b < r->nb; b++)
            if (r->bounds[b]->c && r->bounds[b]->c->kind == C_IFACE) add_iface(k, r->bounds[b]->c);
        if (k->derive & DV_COPY) k->copy = 1;
    }
    for (struct item *i = root->items; i; i = i->next) real(i);
    for (int pass = 0; pass < 2; pass++)  // the methods of the type itself come first
        for (struct impl *im = impls; im; im = im->next)
            if ((im->trait != NULL) == pass) link_impl(im);
    n = nclasses;
    for (int i = 0; i < n; i++) {
        struct cls *k = classes[i];
        if (k->super && k->super->copy) k->copy = 1;
        for (int j = 0; j < k->nf; j++)
            if (k->f[j].ty) k->f[j].ty = strip(k->f[j].ty);
        finish_class(k);
    }
    for (int i = 0; i < nrfns; i++) {
        struct func *fn = rfns[i];
        struct rfn *r = RF(fn);
        if (r->self) fix(r->self);
        for (int k = 0; k < fn->np; k++)
            fn->ps[k].ty = r->pty[k] && r->pty[k]->k == TY_REF && r->pty[k]->mut ? NULL : conv_type(r->pty[k]);
        fn->ret = r->ret && r->ret->k != TY_REF ? conv_type(r->ret) : NULL;
    }
    for (int i = 0; i < nrfns; i++) link_fn(rfns[i]);
    i64 disc = 0;  // numbers of the variants
    for (int i = 0; i < nclasses; i++) {
        struct cls *k = classes[i];
        if (k->kind == C_ENUM) disc = 0;
        if (k->kind != C_VARIANT) continue;
        struct node *x = RC(k)->discx;
        if (x) {
            x = ((struct func *)x->p)->body;
            if (x->op == E_COPY) x = x->a;
            RC(k)->special = x->op != E_CONST;  // worked out when it is needed
            if (x->op == E_CONST) disc = to_i(x->v);
        }
        RC(k)->disc = disc++;
    }
    for (int i = 0; i < nrfns; i++) {
        struct func *fn = rfns[i];
        for (int k = 0; k < fn->np; k++)
            if (fn->ps[k].ty && fn->ps[k].ty->k == TY_PRIM) fn->ps[k].tag = fn->ps[k].ty->tag;
        // does it have to know its type parameters?
        if (fn->ntp || (fn->c && (fn->c->ntp || fn->c->kind == C_IFACE || fn->c->kind == C_BUILTIN))) {
            if (fn->ret && fn->ret->dep) fn->gen = 1;
            for (int k = 0; k < fn->np; k++)
                if (fn->ps[k].ty && fn->ps[k].ty->dep) fn->gen |= 0, fn->ps[k].ty = NULL;
            if (!fn->gen && fn->ret && fn->ret->dep) fn->ret = NULL;
        }
    }
    LC = NULL;
    nrfns = 0;
}

// ---- what is there from the start ---------------------------------------------------------------
static struct cls *lib_class(const char *s, int kind, int shape) {
    struct cls *c = rclass(intern(s, (int)strlen(s)), kind);
    c->lib = 1, RC(c)->shape = (u8)shape;
    if (kind != C_VARIANT || true) add_item(stdmod, c->name, D_CLS, c);
    return c;
}

static struct cls *lib_variant(struct cls *e, const char *s, struct sym *field) {
    struct cls *v = lib_class(s, C_VARIANT, field != NULL);
    v->super = e, e->nconsts++;
    v->tp = e->tp, v->ntp = e->ntp;
    if (field) {
        struct type *t = named(field);
        t->dep = 1, t->rval = 1;
        add_field(v, intern("0", 1), t, false, 0);
    }
    return v;
}

void rust_builtins(void) {
    struct sym *T1 = intern("T", 1), *E1 = intern("E", 1);
    ty_str = tyname(N_String, 0, NULL, NULL), ty_auto = mktype(TY_AUTO), ty_usize = prim(T_U64), ty_bool = prim(T_BOOL),
    ty_char = prim(T_CHAR), ty_void = mktype(TY_VOID);
    ty_void->rval = 1;
    struct param *tp = mem(2 * sizeof *tp);
    tp[0].name = T1, tp[1].name = E1;
    int all = DV_DEBUG | DV_CLONE | DV_EQ | DV_ORD | DV_HASH;
    C_opt = lib_class("Option", C_ENUM, 0), C_opt->tp = tp, C_opt->ntp = 1;
    C_none = lib_variant(C_opt, "None", NULL), C_some = lib_variant(C_opt, "Some", T1);
    C_res = lib_class("Result", C_ENUM, 0), C_res->tp = tp, C_res->ntp = 2;
    C_ok = lib_variant(C_res, "Ok", T1), C_err = lib_variant(C_res, "Err", E1);
    C_ordering = lib_class("Ordering", C_ENUM, 0);
    struct cls *l = lib_variant(C_ordering, "Less", NULL), *e = lib_variant(C_ordering, "Equal", NULL),
               *g = lib_variant(C_ordering, "Greater", NULL);
    for (struct cls **p = (struct cls *[]){ C_opt, C_none, C_some, C_res, C_ok, C_err, C_ordering, l, e, g, NULL }; *p;
        p++)
        (*p)->derive = all;
    C_ordering->copy = 1;
    RC(l)->disc = -1, RC(e)->disc = 0, RC(g)->disc = 1;
    struct node *m1 = konst(vint(-1), 0);
    RC(l)->discx = mknode(E_CALL, 0), RC(l)->discx->p = mem(sizeof(struct func)),
    ((struct func *)RC(l)->discx->p)->body = m1;
    C_any = rclass(intern("(any)", 5), C_BUILTIN);
    static const char traits[] =
        "Display Debug Binary LowerHex UpperHex Octal LowerExp UpperExp Pointer Clone Copy PartialEq Eq PartialOrd Ord Hash Hasher BuildHasher Default Drop Iterator IntoIterator DoubleEndedIterator ExactSizeIterator FusedIterator FromIterator Extend Sum Product "
        "From Into TryFrom TryInto FromStr AsRef AsMut ToString ToOwned Borrow BorrowMut Deref DerefMut Index IndexMut Add Sub Mul Div Rem Neg Not BitAnd BitOr BitXor Shl Shr AddAssign SubAssign MulAssign DivAssign RemAssign BitAndAssign BitOrAssign BitXorAssign ShlAssign ShrAssign "
        "Fn FnMut FnOnce RangeBounds Any Send Sync Sized Unpin Write Read BufRead Seek Termination Pattern SliceIndex ToSocketAddrs UnwindSafe RefUnwindSafe";
    for (const char *s = traits; *s;) {
        int n = (int)strcspn(s, " ");
        char b[40];
        snprintf(b, sizeof b, "%.*s", n, s);
        struct cls *c = lib_class(b, C_IFACE, 0);
        if (!strcmp(b, "Display")) C_display = c;
        if (!strcmp(b, "Debug")) C_debug = c;
        s += n, s += *s == ' ';
    }
}
