// SPDX-License-Identifier: GPL-3.0-or-later
// Micro C++, part 7: smart pointers, optional, variant, any, expected, function objects, exceptions and threads, and
// the tables that send every call to its part. Formats, time, random numbers, regular expressions and files are in
// cpptext.c.
#include "cpp.h"

#define BRACE(v) ((v).t == T_ARR && (v).a->h.flag == A_BRACE)
#define IS(v, r) ((v).t == T_NAT && (v).na->type == (r))
#define NUL      ((val){ .t = T_PTR, .k = AT_SLOT })
static bool none(val v) { return v.t == T_NIL || (v.t == T_PTR && !v.o); }
static struct type *targ_of(struct type *t, int i) { return i < t->narg ? t->arg[i] : NULL; }

static val nat_val(int type, struct type *ty, val a) {
    struct nat *n = nat_new(type);
    n->ty = ty, n->a = a;
    return vobj(T_NAT, n);
}

static bool tag_is(val v, int id) { return IS(v, R_NONE) && v.na->i == id; }
// the value inside of an optional and the like
static val inner(val o, bool move) { return move ? rv(ref_slot(&o.na->a)) : ref_slot(&o.na->a); }
static val value_from(struct type *t, val v) { return cpp_init(t, NULL, arg_ref(v)); }

// ---- pointers that own something ----------------------------------------------------------------
static val ptr_as(struct type *t, val p)  // p as the pointer inside of a unique_ptr<T> or shared_ptr<T>

{
    struct type *u = targ_of(t, 0);
    if (u && u->k == TY_ARR) u = u->arg[0];
    if (none(p)) return NUL;
    if (!u || u->k == TY_VOID || p.t != T_PTR) return p;
    val r = cpp_init(mk_ptr(u), NULL, p);
    if (r.t == T_PTR && p.k == AT_OBJ) r.n = p.n;
    return r;
}

static void end_ptr(val p, val del) {
    if (none(p)) return;
    if (del.t != T_NIL) {
        fcall1(del.t == T_OBJ ? ref_obj(del) : del, p);
        return;
    }
    if (raii) cpp_end_object(p);
}

static val deleter_of(struct type *d) {
    if (!d || d->k == TY_PTR || is_a(d, N_default_delete) || is_a(d, N_function)) return NILV;
    if (d->k == TY_FN) return closure_like(d);
    if (d->k == TY_REF) d = d->arg[0];
    return d->k == TY_NAME ? cpp_make(d, NULL, NULL, 0, false) : NILV;
}

static val unique_make(struct type *t, val *a, int n) {
    val w = n ? follow(a[0]) : NILV, p = NUL, del = NILV;
    if (IS(w, R_UNIQUE)) {
        if (!is_rv(a[0]))
            bad_type("use of deleted function 'std::unique_ptr<%s>::unique_ptr(const std::unique_ptr<%s>&)'",
                type_str(targ_of(t, 0)), type_str(targ_of(t, 0)));
        p = w.na->a, del = w.na->c, w.na->a = NUL;
    } else if (n && w.t != T_ARR) p = w;
    if (n > 1) del = a[1].t == T_REF ? cpp_take(a[1]) : cpp_own(a[1]);
    else if (t->narg > 1 && del.t == T_NIL) del = deleter_of(t->arg[1]);
    if (!t->narg && p.t == T_PTR && p.o)
        t = lib_type(0, "unique_ptr", (struct type *[]){ hashed(cpp_type_of(load(p))) }, 1);
    val r = nat_val(R_UNIQUE, hashed(t), ptr_as(t, p));
    r.na->c = del;
    return r;
}

static val shared_of(struct type *t, val p, val ctrl) {
    val r = nat_val(R_SHARED, hashed(t), p);
    r.na->b = ctrl;
    if (ctrl.t) ctrl.na->i++;
    return r;
}

val shared_new(struct type *t, val p, val del)  // from now on p belongs to it

{
    if (none(p) && del.t == T_NIL) return shared_of(t, NUL, NILV);
    val c = nat_val(R_CTRL, NULL, p), r;
    c.na->c = del;
    r = shared_of(t, ptr_as(t, p), c);
    val o = p.t == T_PTR && p.k == AT_OBJ ? load(p) : NILV;
    int i = o.t == T_OBJ ? field_index(o.in->c, intern("_M_weak_this", 12)) : -1;
    if (i >= 0 && IS(o.in->f[i], R_WEAK) && !o.in->f[i].na->b.t) {  // enable_shared_from_this
        struct nat *w = o.in->f[i].na;
        w->a = ptr_as(w->ty, p), w->b = c, c.na->j++;
    }
    return r;
}

static bool gone(struct nat *p) { return !p->b.t || (raii && p->b.na->i <= 0); }  // the object of a weak_ptr

static val shared_make(struct type *t, val *a, int n) {
    val w = n ? follow(a[0]) : NILV;
    if (!t->narg && n && w.t == T_NAT) t = lib_type(0, "shared_ptr", w.na->ty->arg, w.na->ty->narg ? 1 : 0);
    else if (!t->narg && w.t == T_PTR && w.o)
        t = lib_type(0, "shared_ptr", (struct type *[]){ hashed(cpp_type_of(load(w))) }, 1);
    if (IS(w, R_SHARED)) {
        // two arguments: an own pointer, but the counter of the first one
        val p = n > 1 ? follow(a[1]) : w.na->a, r = shared_of(t, ptr_as(t, p), w.na->b);
        if (is_rv(a[0])) {
            if (w.na->b.t) w.na->b.na->i--;
            w.na->a = NUL, w.na->b = NILV;
        }
        return r;
    }
    if (IS(w, R_WEAK)) {
        if (gone(w.na)) throw_new("bad_weak_ptr", NULL);
        return shared_of(t, ptr_as(t, w.na->a), w.na->b);
    }
    if (IS(w, R_UNIQUE)) {
        val p = w.na->a, d = w.na->c;
        w.na->a = NUL;
        return shared_new(t, p, d);
    }
    if (n > 1) return shared_new(t, w, a[1].t == T_REF ? cpp_take(a[1]) : cpp_own(a[1]));
    return shared_new(t, n && w.t != T_ARR ? w : NUL, NILV);
}

static val weak_make(struct type *t, val *a, int n) {
    val w = n ? follow(a[0]) : NILV;
    if (!t->narg && w.t == T_NAT) t = lib_type(0, "weak_ptr", w.na->ty->arg, w.na->ty->narg ? 1 : 0);
    val r = nat_val(R_WEAK, hashed(t), NUL);
    if (w.t == T_NAT && (w.na->type == R_SHARED || w.na->type == R_WEAK) && w.na->b.t)
        r.na->a = ptr_as(t, w.na->a), r.na->b = w.na->b, r.na->b.na->j++;
    return r;
}

static void let_go(struct nat *p)  // one owner less

{
    val c = p->b;
    p->a = NUL, p->b = NILV;
    if (!c.t) return;
    if (p->type == R_WEAK) c.na->j--;
    else if (--c.na->i == 0) {
        val o = c.na->a, d = c.na->c;
        c.na->a = NUL;
        end_ptr(o, d);
    }
}

static val new_ptr(struct type *t, val *a, int n, bool braces)  // new T(a…)

{
    if (t->k == TY_ARR) {  // T[]: a[0] is the number
        struct type at = { .k = TY_ARR, .narg = 1, .arg = t->arg, .num = n ? to_i(a[0]) : MAX(t->num, 0) };
        return (val){ .t = T_PTR, .k = AT_ELEM, .o = cpp_dflt(&at, NULL).o };
    }
    val v = cpp_own(cpp_make(t, NULL, a, n, braces));
    if (v.t >= T_STR && v.t != T_PTR && v.t != T_FUN && v.t != T_REF) {
        val p = ptr_to(v, v.t == T_OBJ ? v.in->c : NULL);
        p.n = 1;
        return p;
    }
    struct arr *b = arr_new(A_ARRAY, v.t <= T_FLT && !v.x && v.t ? v.t : 0, 1);
    aset(b, 0, v);
    return (val){ .t = T_PTR, .k = AT_ELEM, .o = &b->h };
}

static val pointer_method(val at, struct sym *s, val *a, int n)  // unique_ptr, shared_ptr, weak_ptr

{
    struct nat *o = follow(at).na;
    val p = o->a, w = n ? follow(a[0]) : NILV;
    switch (s->id) {
    case N_get:
        if (o->type == R_WEAK) break;
        return p;
    case N_release: o->a = NUL; return p;
    case N_reset:
        if (o->type == R_UNIQUE) {
            o->a = ptr_as(o->ty, w);
            end_ptr(p, o->c);
            return NILV;
        }
        if (n && o->type == R_SHARED) {
            val f = shared_new(o->ty, w, n > 1 ? cpp_take(a[1]) : NILV);
            struct nat old = *o;
            o->a = f.na->a, o->b = f.na->b;
            let_go(&old);
        } else let_go(o);
        return NILV;
    case N_swap: swap_vals(at, a[0]); return NILV;
    case N_get_deleter:
        return o->c.t ? ref_slot(&o->c) : nat_val(R_NONE, lib_type(0, "default_delete", o->ty->arg, 1), NILV);
    case N_use_count: return vlong(o->b.t ? o->b.na->i : 0);
    case N_unique: return vbool(o->b.t && o->b.na->i == 1);
    case N_expired: return vbool(gone(o));
    case N_lock: {
        struct type *t = lib_type(0, "shared_ptr", o->ty->arg, o->ty->narg ? 1 : 0);
        return gone(o) ? shared_of(t, NUL, NILV) : shared_of(t, o->a, o->b);
    }
    case N_owner_before: return vbool(o->b.p < w.na->b.p);
    }
    return NOVAL;
}

static val cast_ptr(int id, struct type *t, val *a)  // static_pointer_cast<T>(p) …

{
    val w = follow(a[0]), p = w.na->a;
    struct type *r = lib_type(0, "shared_ptr", &t, 1);
    if (none(p)) return shared_of(r, NUL, NILV);
    if (id == N_dynamic_pointer_cast) {
        val o = load(p);
        struct cls *c = t->c ? cls_for(t, NULL) : NULL;
        if (o.t != T_OBJ || !c || !(o.in->c == c || part_off(o.in->c, c) >= 0)) return shared_of(r, NUL, NILV);
    }
    if (p.t == T_PTR && t->k == TY_NAME && t->c && t->c->kind != C_ENUM) p.x = (u16)(cls_for(t, NULL)->id + 1);
    return shared_of(r, p, w.na->b);
}

// ---- optional, variant, any, expected -----------------------------------------------------------
val opt_new(val v)  // an optional with v, which is taken over; NIL: an empty one

{
    return nat_val(
        R_OPT, lib_type(0, "optional", (struct type *[]){ v.t ? hashed(cpp_type_of(v)) : prim(T_I32) }, 1), v);
}

static val opt_of(struct type *e, val v) { return nat_val(R_OPT, lib_type(0, "optional", &e, 1), v); }

static val opt_make(struct type *t, val *a, int n) {
    val w = n ? follow(a[0]) : NILV;
    struct type *e = targ_of(t, 0);
    if (!e) return IS(w, R_OPT) ? cpp_take(a[0]) : opt_new(cpp_init(NULL, NULL, arg_ref(a[0])));
    val r = nat_val(R_OPT, hashed(t), NILV);
    if (!n || tag_is(w, N_nullopt)) return r;
    if (tag_is(w, N_in_place)) r.na->a = cpp_own(cpp_make(e, NULL, a + 1, n - 1, false));
    else if (IS(w, R_OPT) && !is_a(e, N_optional)) {
        if (w.na->a.t) r.na->a = value_from(e, inner(w, is_rv(a[0])));
    } else r.na->a = n > 1 ? cpp_make(e, NULL, a, n, true) : value_from(e, a[0]);
    return r;
}

static struct type *call_gives(val f, val v)  // the type of f(v), without calling it

{
    bool was = sampling, ok;
    struct node c = { .op = E_CALL, .a = konst(f, 0), .b = konst(NILV, 0), .slot = 1 };
    c.b->v = v;
    sampling = true;
    val r = cpp_trial(&c, NULL, &ok);
    sampling = was;
    return ok && follow(r).t ? hashed(cpp_type_of(r)) : prim(T_I32);
}

static val opt_method(val at, struct sym *s, val *a, int n) {
    val o = follow(at), v = o.na->a;
    bool move = is_rv(at);
    struct type *e = targ_of(o.na->ty, 0);
    switch (s->id) {
    case N_has_value: return vbool(v.t != T_NIL);
    case N_value:
        if (sampling && !v.t) return lib_sample(e);
        if (!v.t) throw_new("bad_optional_access", NULL);
        return inner(o, move);
    case N_value_or: return v.t ? cpp_take(inner(o, move)) : value_from(e, a[0]);
    case N_reset: o.na->a = NILV, drop_val(v); return NILV;
    case N_emplace:
        o.na->a = NILV, drop_val(v);
        v = cpp_own(cpp_make(e, NULL, a, n, false));
        o.na->a = v;
        return inner(o, false);
    case N_swap: swap_vals(at, a[0]); return NILV;
    case N_and_then: {
        if (v.t && !sampling) return fcall1(a[0], inner(o, move));
        struct type *t = call_gives(follow(a[0]), lib_sample(e));
        return is_a(t, N_optional) ? nat_val(R_OPT, t, NILV) : opt_new(NILV);
    }
    case N_transform:
        if (v.t && !sampling) return opt_new(cpp_take(fcall1(a[0], inner(o, move))));
        return opt_of(call_gives(follow(a[0]), lib_sample(e)), NILV);
    case N_or_else: return v.t ? cpp_take(at) : fcall(a[0], NULL, 0);
    }
    return NOVAL;
}

static int alt_fits(val v, struct type *t)  // how well a value fits an alternative of a variant

{
    val w = follow(v);
    if (t->k == TY_PRIM && w.t <= T_FLT && w.t) {  // no conversion that could lose something
        if (w.t == t->tag && !w.x) return 0;
        if (w.x || t->tag == T_BOOL || w.t == T_BOOL) return -1;
        bool fa = w.t >= T_F32, fb = t->tag >= T_F32;
        if (fa || fb) return fa && fb && tag_size[w.t] < tag_size[t->tag] ? 10 : -1;
        bool ua = w.t >= T_U8, ub = t->tag >= T_U8;
        return tag_size[t->tag] > tag_size[w.t] && (ua || !ub) ? 10 + tag_size[t->tag] : -1;
    }
    if (t->k == TY_PRIM && t->tag == T_BOOL && w.t != T_NAT) return -1;
    return cpp_fit(v, t, NULL);
}

static int best_alt(struct type *t, val v) {
    int best = -1, low = 1 << 30;
    for (int i = 0; i < t->narg; i++) {
        int f = alt_fits(v, t->arg[i]);
        if (f >= 0 && f < low) low = f, best = i;
    }
    if (best < 0) bad_type("no match for the conversion from '%s' to '%s'", type_str(cpp_type_of(v)), type_str(t));
    return best;
}

static int alt_index(struct type *t, struct type *want)  // of get<T> and get<I>

{
    if (!want) return -1;
    if (want->k == TY_NUM) return (int)to_i(num_val(want));
    for (int i = 0; i < t->narg; i++)
        if (hashed(t->arg[i]) == hashed(want)) return i;
    bad_type("'%s' is no alternative of '%s'", type_str(want), type_str(t));
}

static val alt_new(struct type *t, int i, val v) {
    val r = nat_val(R_VARIANT, hashed(t), v);
    r.na->i = i;
    return r;
}

static val variant_make(struct type *t, val *a, int n, bool braces) {
    val w = n ? follow(a[0]) : NILV;
    if (!n) return alt_new(t, 0, cpp_dflt(t->arg[0], NULL));
    if (IS(w, R_VARIANT) && hashed(w.na->ty) == hashed(t)) return cpp_take(a[0]);
    if (IS(w, R_NONE) && (w.na->i == N_in_place_type || w.na->i == N_in_place_index)) {
        int i = alt_index(t, w.na->ty->arg[0]);
        return alt_new(t, i, cpp_own(cpp_make(t->arg[i], NULL, a + 1, n - 1, false)));
    }
    if (n > 1 || (braces && n > 1)) bad_type("could not convert the list to '%s'", type_str(t));
    int i = best_alt(t, a[0]);
    return alt_new(t, i, value_from(t->arg[i], a[0]));
}

static val variant_get(val at, struct type *want) {
    val o = follow(at);
    int i = alt_index(o.na->ty, want);
    if (o.na->i != i) {
        if (sampling) return lib_sample(o.na->ty->arg[i]);
        throw_new(
            "bad_variant_access", o.na->i < 0 ? "std::get: variant is valueless" : "std::get: wrong index for variant");
    }
    return inner(o, is_rv(at));
}

static val variant_method(val at, struct sym *s, val *a, int n, struct node *site) {
    val o = follow(at), v = o.na->a;
    switch (s->id) {
    case N_index: return vsize(o.na->i < 0 ? UINT64_MAX : (u64)o.na->i);
    case N_valueless_by_exception: return vbool(o.na->i < 0);
    case N_swap: swap_vals(at, a[0]); return NILV;
    case N_emplace: {
        int i = alt_index(o.na->ty, call_targ(site, 0));
        if (i < 0) break;
        o.na->i = -1, o.na->a = NILV, drop_val(v);
        o.na->a = cpp_own(cpp_make(o.na->ty->arg[i], NULL, a, n, false)), o.na->i = i;
        return inner(o, false);
    }
    }
    return NOVAL;
}

static val visit(val *a, int n, struct node *site) {
    val v[16];
    for (int i = 1; i < n && i < 16; i++) {
        val o = follow(a[i]);
        if (o.t == T_OBJ) {  // a class made from std::variant
            bool ok;
            val c = cpp_conv_op(o, lib_type(0, "variant", NULL, 0), &ok);
            if (ok) o = follow(c);
        }
        if (!IS(o, R_VARIANT)) bad_type("std::visit needs a std::variant, not '%s'", type_str(cpp_type_of(a[i])));
        if (o.na->i < 0) throw_new("bad_variant_access", "std::visit: variant is valueless");
        v[i - 1] = inner(o, is_rv(a[i]));
    }
    val r = fcall(a[0], v, n - 1);
    struct type *t = call_targ(site, 0);
    return t && t->k != TY_VOID ? cpp_init(t, NULL, r) : r;
}

static struct type *any_type(void) {
    static struct type *t;
    return t ? t : (t = lib_type(0, "any", NULL, 0));
}

static val any_make(val *a, int n) {
    val w = n ? follow(a[0]) : NILV;
    if (IS(w, R_ANY)) return cpp_take(a[0]);
    if (IS(w, R_NONE) && w.na->i == N_in_place_type)
        return nat_val(R_ANY, any_type(), cpp_own(cpp_make(w.na->ty->arg[0], NULL, a + 1, n - 1, false)));
    return nat_val(R_ANY, any_type(), n && !BRACE(w) ? cpp_init(NULL, NULL, arg_ref(a[0])) : NILV);
}

static val any_cast(val at, struct type *t) {
    val o = follow(at);
    bool ptr = o.t == T_PTR;
    if (ptr && none(o)) return NUL;
    if (ptr) o = load(o);
    if (!IS(o, R_ANY) || !t) return NOVAL;
    struct type *want = t->k == TY_REF ? t->arg[0] : t;
    bool same = o.na->a.t && hashed(cpp_type_of(o.na->a)) == hashed(want);
    if (!same && o.na->a.t == T_PTR && want->k == TY_PTR)
        same = cpp_fit(o.na->a, want, NULL) == 0 ||
            (is_cstr(o.na->a) && want->arg[0]->k == TY_PRIM && want->arg[0]->tag == T_CHAR);
    if (!same) {
        if (sampling) return ptr ? NUL : lib_sample(want);
        if (ptr) return NUL;
        throw_new("bad_any_cast", NULL);
    }
    val r = inner(o, is_rv(at) || (t->k == TY_REF && t->rval));
    if (ptr) return cpp_ptr(r);
    return t->k == TY_REF ? r : cpp_take(r);
}

static val any_method(val at, struct sym *s, val *a, int n, struct node *site) {
    val o = follow(at), v = o.na->a;
    switch (s->id) {
    case N_has_value: return vbool(v.t != T_NIL);
    case N_type: return type_info(v.t ? cpp_type_of(v) : mktype(TY_VOID));
    case N_reset: o.na->a = NILV, drop_val(v); return NILV;
    case N_swap: swap_vals(at, a[0]); return NILV;
    case N_emplace:
        o.na->a = NILV, drop_val(v);
        o.na->a = cpp_own(cpp_make(call_targ(site, 0), NULL, a, n, false));
        return inner(o, false);
    }
    return NOVAL;
}

static val exp_of(struct type *t, bool fine, val v) {
    val r = nat_val(R_EXPECT, hashed(t), v);
    r.na->i = fine;
    return r;
}

static val exp_make(struct type *t, val *a, int n) {
    val w = n ? follow(a[0]) : NILV;
    struct type *e = targ_of(t, 0), *err = targ_of(t, 1);
    if (IS(w, R_EXPECT)) {
        if (hashed(w.na->ty) == hashed(t)) return cpp_take(a[0]);
        return exp_of(t, w.na->i, w.na->a.t ? value_from(w.na->i ? e : err, inner(w, is_rv(a[0]))) : NILV);
    }
    if (IS(w, R_UNEXP)) return exp_of(t, false, value_from(err, inner(w, is_rv(a[0]))));
    if (tag_is(w, N_unexpect)) return exp_of(t, false, cpp_own(cpp_make(err, NULL, a + 1, n - 1, false)));
    if (!e || e->k == TY_VOID) return exp_of(t, true, NILV);
    if (tag_is(w, N_in_place)) return exp_of(t, true, cpp_own(cpp_make(e, NULL, a + 1, n - 1, false)));
    return exp_of(t, true, n == 1 ? value_from(e, a[0]) : cpp_own(cpp_make(e, NULL, a, n, false)));
}

static _Noreturn void bad_expected(val o) {
    struct dcl *d = find_in(cpp_std, intern("bad_expected_access", 19));
    struct type *e = targ_of(o.na->ty, 1);
    val v = cpp_copy(o.na->a);
    throw_val(cpp_make(mk_name(d->s, d->c, &e, 1), NULL, &v, 1, false));
}

static val exp_method(val at, struct sym *s, val *a, int n) {
    val o = follow(at), v = o.na->a, r;
    bool fine = o.na->i, move = is_rv(at), id = s->id == N_transform || s->id == N_transform_error;
    struct type *t = o.na->ty, *e = targ_of(t, 0), *err = targ_of(t, 1);
    switch (s->id) {
    case N_has_value: return vbool(fine);
    case N_value:
        if (!fine && sampling) return lib_sample(e);
        if (!fine) bad_expected(o);
        return v.t ? inner(o, move) : NILV;
    case N_error:
        if (fine && sampling) return lib_sample(err);
        if (fine) misuse("error() of a std::expected that has a value");
        return inner(o, move);
    case N_value_or: return fine ? cpp_take(inner(o, move)) : value_from(e, a[0]);
    case N_error_or: return !fine ? cpp_take(inner(o, move)) : value_from(err, a[0]);
    case N_emplace:
        o.na->a = NILV, drop_val(v), o.na->i = 1;
        o.na->a = cpp_own(cpp_make(e, NULL, a, n, false));
        return inner(o, false);
    case N_swap: swap_vals(at, a[0]); return NILV;
    case N_and_then:
    case N_transform:
        if (!fine || sampling) {
            struct type *g = call_gives(follow(a[0]), lib_sample(e)),
                        *q = id ? lib_type(0, "expected", (struct type *[]){ g, err }, 2) : g;
            return exp_of(q, false, fine ? zero_of(err) : cpp_take(inner(o, move)));
        }
        r = inner(o, move);
        r = fcall(a[0], &r, v.t != T_NIL);
        if (!id) return r;
        r = cpp_take(r);
        return exp_of(
            lib_type(0, "expected", (struct type *[]){ r.t ? hashed(cpp_type_of(r)) : mktype(TY_VOID), err }, 2), true,
            r);
    case N_or_else:
    case N_transform_error:
        if (fine) return cpp_take(at);
        r = fcall1(a[0], inner(o, move));
        if (!id) return r;
        r = cpp_take(r);
        return exp_of(lib_type(0, "expected", (struct type *[]){ e, hashed(cpp_type_of(r)) }, 2), false, r);
    }
    return NOVAL;
}

// ---- functions as values ------------------------------------------------------------------------
static val typed_call(struct fun *me, val *a, int n)  // std::function whose function gives another type

{
    struct type *r = (struct type *)me->iface;
    val f = me->self.t == T_OBJ ? ref_obj(me->self) : me->self, v = fcall(f, a, n);
    return r->k == TY_VOID ? NILV : cpp_init(r, NULL, v);
}

static val function_make(struct type *t, val *a, int n) {
    val w = n ? follow(a[0]) : NILV;
    if (none(w) || BRACE(w)) return NILV;
    struct type *f = targ_of(t, 0);
    if (f && f->k == TY_PTR) f = f->arg[0];
    if (w.t != T_FUN && w.t != T_OBJ && w.t != T_NAT)
        bad_type("no matching function for call to 'std::function<%s>::function(%s)'", f ? type_str(f) : "",
            type_str(cpp_type_of(a[0])));
    val g = cpp_take(arg_ref(a[0]));
    struct type *r = f && f->k == TY_FN && f->narg ? hashed(f->arg[0]) : NULL;
    if (!r || r->k == TY_VOID || r->k == TY_AUTO || r->dep || sampling) return g;
    if (g.t == T_FUN && g.f->fn && g.f->fn->ret && g.f->fn->ret->k != TY_AUTO) {
        if (hashed(cpp_resolve(g.f->fn->ret, g.f->te)) == r) return g;
    } else if (g.t == T_FUN && g.f->nat == typed_call && (struct type *)g.f->iface == r) return g;
    else {  // what does it give?
        struct node c = { .op = E_CALL, .a = konst(g, 0) }, *tail = NULL;
        bool was = sampling, ok;
        for (int i = 1; i < f->narg; i++) {
            struct node *x = konst(NILV, 0);
            val z = zero_of(f->arg[i]);
            x->v = z.t >= T_STR && z.t != T_PTR ? ref_obj(z) : z;
            if (tail) tail->next = x;
            else c.b = x;
            tail = x, c.slot++;
        }
        sampling = true;
        val v = cpp_trial(&c, NULL, &ok);
        sampling = was;
        if (ok && follow(v).t && hashed(cpp_type_of(v)) == (r->k == TY_REF ? hashed(r->arg[0]) : r)) return g;
    }
    val c = vobj(T_FUN, fun_nat(typed_call, 0, g));
    c.f->iface = (struct cls *)r, c.f->h.flag = 7;  // 7: it owns the function in self
    return c;
}

static val as_arg(val v)  // a stored argument, for the call

{
    if (IS(v, R_REFW)) return v.na->a;
    return v.t >= T_STR && v.t < T_REF ? ref_obj(v) : v;
}

// std::bind and its brothers; self: the function and what is given
static val bound_call(struct fun *me, val *a, int n) {
    struct arr *b = me->self.a;
    val v[64];
    int k = 0;
    if (me->m == N_bind_back)
        for (int i = 0; i < n && k < 32; i++) v[k++] = a[i];
    for (u32 i = 1; i < b->n && k < 32; i++) {
        val x = RAW(b)[i];
        if (tag_is(x, N_placeholders)) {
            if (x.na->j > n) bad_type("the function made by std::bind was called with too few arguments");
            v[k++] = a[x.na->j - 1];
        } else if (me->m == N_bind && x.t == T_FUN && x.f->nat == bound_call && x.f->m == N_bind)
            v[k++] = fcall(x, a, n);
        else if (x.t < T_STR) v[k++] = ref_elem(b, i);
        else v[k++] = as_arg(x);
    }
    if (me->m == N_bind_front)
        for (int i = 0; i < n && k < 64; i++) v[k++] = a[i];
    val f = RAW(b)[0];
    val r = fcall(f.t == T_OBJ ? ref_obj(f) : f, v, k);
    if (me->iface) r = cpp_init((struct type *)me->iface, NULL, r);
    return r;
}

static val not_call(struct fun *me, val *a, int n) {
    val f = me->self;
    return vbool(!truthy(follow(fcall(f.t == T_OBJ ? ref_obj(f) : f, a, n))));
}

static val ref_wrap(val v) {
    val w = follow(v);
    if (IS(w, R_REFW)) return w;
    if (v.t != T_REF) v = ref_obj(v);
    return nat_val(R_REFW, lib_type(0, "reference_wrapper", (struct type *[]){ hashed(cpp_type_of(v)) }, 1), lv(v));
}

static val invoke_any(val f, val *a, int n) { return fcall(f, a, n); }

// ---- exceptions as values -----------------------------------------------------------------------
static val exc_ptr(val e) { return nat_val(R_EXC, lib_type(0, "exception_ptr", NULL, 0), e); }

// throw_with_nested: what was being handled at that time
static struct nested {
    struct obj *o;
    val in;
    struct nested *next;
} *nested;

static NOINLINE bool guarded(val fn, val *a, int n, val *r)  // false: it threw *r

{
    struct handler h = { .up = H, .f = F, .sp = SP, .nclean = nclean };
    val *volatile out = r;
    if (setjmp(h.jb)) {
        F = h.f, SP = h.sp, *out = h.exc;
        return false;
    }
    H = &h;
    val x = fcall(fn, a, n);
    *out = x.t == T_REF ? x : cpp_own(x);
    H = h.up;
    return true;
}

// ---- threads ------------------------------------------------------------------------------------
// The state of a thread or a future: R_STATE with i = 1 when it is over, a the result, b the exception (R_EXC) and c
// what is to be called with its arguments.
i64 dur_ns(val d), time_left(val t);
static i64 next_id = 1;

static struct nat *state_new(val f) {
    struct nat *s = nat_new(R_STATE);
    s->c = f, s->j = next_id++;
    return s;
}

static val pack_call(val *a, int n)  // the function and copies of its arguments

{
    struct arr *l = arr_new(A_LIST, 0, (u32)n);
    for (int i = 0; i < n; i++) RAW(l)[i] = cpp_init(NULL, NULL, arg_ref(a[i]));
    return vA(l);
}

static bool run_state(struct nat *s, struct nat *result)  // false: it ended with an exception

{
    struct arr *l = s->c.a;
    val v[32], r;
    for (u32 i = 1; i < l->n && i < 32; i++)
        v[i - 1] = RAW(l)[i].t < T_STR ? rv(ref_elem(l, i))
            : IS(RAW(l)[i], R_REFW)    ? RAW(l)[i].na->a
                                       : rv(ref_obj(RAW(l)[i]));
    val f = RAW(l)[0];
    bool ok = guarded(f.t == T_OBJ ? ref_obj(f) : f, v, (int)l->n - 1, &r);
    if (ok) result->a = r;
    else result->b = exc_ptr(r);
    if (raii)
        for (u32 i = 0; i < l->n; i++) drop_val(RAW(l)[i]);
    return ok;
}

static void finish(struct nat *s) {
    s->i = 1;
    thr_wake(s, 1 << 20);
}

static _Noreturn void uncaught_now(val e) {
    cpp_exc = e;
    L->uncaught(e);
    leave(134);
}

static void thread_body(val s) {
    if (!run_state(s.na, s.na)) uncaught_now(s.na->b.na->a);
    s.na->a = NILV;
    finish(s.na);
}

static void task_body(val s)  // of std::async: the result is kept

{
    run_state(s.na, s.na);
    finish(s.na);
}

static void wait_state(struct nat *s) {
    if (s->x == 1 && !s->i) {  // launch::deferred: the first one who asks runs it
        s->x = 2;
        run_state(s, s);
        finish(s);
    }
    while (!s->i) thr_block(s, -1);
}

static val stop_token(val state) { return nat_val(R_STOP, lib_type(0, "stop_token", NULL, 0), state); }
static bool stop_now(struct nat *s)  // request_stop

{
    if (s->i) return false;
    s->i = 1;
    for (u32 i = 0; s->a.t == T_ARR && i < s->a.a->n; i++) fcall(RAW(s->a.a)[i], NULL, 0);
    thr_wake(s, 1 << 20);
    return true;
}

static val thread_make(struct type *t, val *a, int n) {
    val w = n ? follow(a[0]) : NILV, r = nat_val(R_THREAD, hashed(t), NILV);
    if (IS(w, R_THREAD)) {
        if (!is_rv(a[0])) bad_type("use of deleted function 'std::thread::thread(const std::thread&)'");
        r.na->a = w.na->a, r.na->b = w.na->b, w.na->a = NILV;
        return r;
    }
    if (!n) return r;
    val v[33];
    int k = 0;
    bool token = false;
    if (is_a(t, N_jthread)) {
        r.na->b = vobj(T_NAT, nat_new(R_STOP));
        struct func *f = w.t == T_FUN ? w.f->fn : NULL;
        if (w.t == T_OBJ) f = find_named(w.in->c, intern("operator()", 10), &(struct cls *){ NULL });
        token = f && f->np >= n && f->ps[0].ty && is_a(bare_type(f->ps[0].ty), N_stop_token);
    }
    v[k++] = a[0];
    if (token) v[k++] = stop_token(r.na->b);
    for (int i = 1; i < n && k < 33; i++) v[k++] = a[i];
    r.na->a = vobj(T_NAT, state_new(pack_call(v, k)));
    thr_new(thread_body, r.na->a, true);
    return r;
}

static val thread_id(i64 id) {
    val r = nat_val(R_NONE, lib_type(0, "thread::id", NULL, 0), NILV);
    r.na->i = N_id, r.na->j = id;
    return r;
}

static i64 my_id(void) {
    val s = thr_arg();
    return IS(s, R_STATE) ? s.na->j : 0;
}

static void join(struct nat *t) {
    if (!t->a.t) throw_new("system_error", "Invalid argument");
    if (t->a.na->j == my_id()) throw_new("system_error", "Resource deadlock avoided");
    wait_state(t->a.na);
    t->a = NILV;
}

static void lock_one(val m, bool shared)  // mutexes: i the kind, j how many read, x whether somebody writes

{
    if (m.t == T_OBJ) {
        user_call(ref_obj(m), intern(shared ? "lock_shared" : "lock", shared ? 11 : 4), NULL, 0);
        return;
    }
    if (IS(m, R_LOCK)) m = m.na->a;
    if (!IS(m, R_MUTEX)) bad_type("'%s' cannot be locked", type_str(cpp_type_of(m)));
    struct nat *o = m.na;
    if (o->i == N_shared_mutex || o->i == N_shared_timed_mutex) {
        while (o->x != 0 || (!shared && o->j)) thr_block(o, -1);
        if (shared) o->j++;
        else o->x = 1;
        return;
    }
    if (o->i != N_recursive_mutex && o->i != N_recursive_timed_mutex && lock_held(o) > 0)
        misuse("a mutex is locked twice by the same thread (deadlock)");
    lock_enter(o);
}

static bool try_one(val m, bool shared) {
    if (m.t == T_OBJ) return truthy(follow(user_call(ref_obj(m), intern("try_lock", 8), NULL, 0)));
    if (IS(m, R_LOCK)) m = m.na->a;
    struct nat *o = m.na;
    if (o->i == N_shared_mutex || o->i == N_shared_timed_mutex) {
        if (o->x != 0 || (!shared && o->j)) return false;
        if (shared) o->j++;
        else o->x = 1;
        return true;
    }
    if (o->i != N_recursive_mutex && o->i != N_recursive_timed_mutex && lock_held(o) > 0) return false;
    return lock_try(o);
}

static void unlock_one(val m, bool shared) {
    if (m.t == T_OBJ) {
        user_call(ref_obj(m), intern(shared ? "unlock_shared" : "unlock", shared ? 13 : 6), NULL, 0);
        return;
    }
    if (IS(m, R_LOCK)) m = m.na->a;
    struct nat *o = m.na;
    if (o->i == N_shared_mutex || o->i == N_shared_timed_mutex) {
        if (shared) o->j = MAX(o->j - 1, 0);
        else o->x = 0;
        if (!o->j) thr_wake(o, 1 << 20);
        return;
    }
    if (!lock_leave(o)) misuse("a mutex is unlocked by a thread that has not locked it");
}

static bool try_until(val m, bool shared, i64 ns)  // with a limit of time

{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    i64 end = t.tv_sec * 1000000000ll + t.tv_nsec + MAX(ns, 0);
    while (!try_one(m, shared)) {
        clock_gettime(CLOCK_MONOTONIC, &t);
        i64 left = end - (t.tv_sec * 1000000000ll + t.tv_nsec);
        if (left <= 0) return false;
        thr_block(&next_id, MIN(left, 1000000));
    }
    return true;
}

static void lock_all(val *m, int n)  // std::lock and scoped_lock: all or none

{
    if (n == 1) {
        lock_one(m[0], false);
        return;
    }
    for (int first = 0;; thr_yield()) {
        lock_one(m[first], false);
        int i = 0;
        for (; i < n; i++)
            if (i != first && !try_one(m[i], false)) break;
        if (i == n) return;
        for (int j = 0; j < i; j++)
            if (j != first) unlock_one(m[j], false);
        unlock_one(m[first], false);
        first = i;
        thr_block(&next_id, 100000);
    }
}

static val lock_make(struct type *t, int id, val *a, int n) {
    val w = n ? follow(a[0]) : NILV, r = nat_val(R_LOCK, hashed(t), NILV), how = n > 1 ? follow(a[1]) : NILV;
    struct nat *o = r.na;
    o->j = id == N_shared_lock;
    if (!n) return r;
    if (IS(w, R_LOCK) && id != N_lock_guard) {  // moved
        *o = *w.na, w.na->a = NILV, w.na->i = 0;
        o->h.kind = K_NAT;
        return r;
    }
    if (id == N_scoped_lock) {
        struct arr *l = arr_new(A_LIST, 0, (u32)n);
        for (int i = 0; i < n; i++) RAW(l)[i] = follow(a[i]);
        lock_all(RAW(l), n);
        o->a = vA(l), o->i = 1;
        return r;
    }
    if (!t->narg) o->ty = lib_type(0, t->name->s, (struct type *[]){ hashed(cpp_type_of(w)) }, 1);
    o->a = w, o->i = 1;
    if (tag_is(how, N_defer_lock)) o->i = 0;
    else if (tag_is(how, N_try_to_lock)) o->i = try_one(w, o->j);
    else if (IS(how, R_DUR)) o->i = try_until(w, o->j, dur_ns(how));
    else if (!tag_is(how, N_adopt_lock)) lock_one(w, o->j);
    return r;
}

static void lock_end(struct nat *o) {
    if (!o->i) return;
    o->i = 0;
    if (o->a.t == T_ARR)
        for (u32 i = 0; i < o->a.a->n; i++) unlock_one(RAW(o->a.a)[i], false);
    else unlock_one(o->a, o->j);
}

static val lock_method(val at, struct sym *s, val *a, int n) {
    struct nat *o = follow(at).na;
    (void)n;
    switch (s->id) {
    case N_lock:
        if (!o->a.t) throw_new("system_error", "Operation not permitted");
        if (o->i) throw_new("system_error", "Resource deadlock avoided");
        lock_one(o->a, o->j), o->i = 1;
        return NILV;
    case N_unlock:
        if (!o->i) throw_new("system_error", "Operation not permitted");
        unlock_one(o->a, o->j), o->i = 0;
        return NILV;
    case N_try_lock: return vbool((o->i = try_one(o->a, o->j)) != 0);
    case N_try_lock_for: return vbool((o->i = try_until(o->a, o->j, dur_ns(follow(a[0])))) != 0);
    case N_try_lock_until: return vbool((o->i = try_until(o->a, o->j, time_left(follow(a[0])))) != 0);
    case N_owns_lock: return vbool(o->i);
    case N_release: {
        val m = o->a;
        o->a = NILV, o->i = 0;
        return m.t ? cpp_ptr(ref_obj(m)) : NUL;
    }
    case N_mutex: return o->a.t ? cpp_ptr(ref_obj(o->a)) : NUL;
    case N_swap: swap_vals(at, a[0]); return NILV;
    }
    return NOVAL;
}

static val status(const char *type, const char *name)  // cv_status::timeout …

{
    struct dcl *d = find_in(cpp_std, intern(type, (int)strlen(type)));
    return find_in(d->c, intern(name, (int)strlen(name)))->v;
}

static bool cond_sleep(struct nat *c, val lock, i64 ns)  // waits once; false: the time was over

{
    val m = IS(lock, R_LOCK) ? lock.na->a : lock;
    if (IS(m, R_MUTEX) && m.na->i != N_shared_mutex && m.na->i != N_shared_timed_mutex) {
        if (lock_held(m.na) <= 0) misuse("a condition variable waits without a locked mutex");
        return lock_wait(m.na, c, ns);
    }
    unlock_one(lock, false);
    bool w = thr_block(c, ns);
    lock_one(lock, false);
    return w;
}

static val cond_method(val at, struct sym *s, val *a, int n) {
    struct nat *c = follow(at).na;
    i64 ns = -1, left = 0;
    val lock = n ? follow(a[0]) : NILV, pred = NILV;
    struct timespec t;
    switch (s->id) {
    case N_notify_one: thr_wake(c, 1); return NILV;
    case N_notify_all: thr_wake(c, 1 << 20); return NILV;
    case N_wait: {
        if (n > 1 && IS(follow(a[1]), R_STOP)) {  // condition_variable_any with a stop_token
            struct nat *st = follow(a[1]).na->a.na;
            for (;;) {
                if (truthy(follow(fcall(a[2], NULL, 0)))) return vbool(true);
                if (st->i) return vbool(false);
                cond_sleep(c, lock, 1000000);
            }
        }
        if (n > 1) pred = a[1];
        break;
    }
    case N_wait_for: ns = MAX(dur_ns(follow(a[1])), 0), pred = n > 2 ? a[2] : NILV; break;
    case N_wait_until: ns = MAX(time_left(follow(a[1])), 0), pred = n > 2 ? a[2] : NILV; break;
    default: return NOVAL;
    }
    clock_gettime(CLOCK_MONOTONIC, &t);
    i64 end = t.tv_sec * 1000000000ll + t.tv_nsec + ns;
    left = ns;
    if (!pred.t) {
        bool woken = cond_sleep(c, lock, left);
        return s->id == N_wait ? NILV : status("cv_status", woken ? "no_timeout" : "timeout");
    }
    while (!truthy(follow(fcall(pred, NULL, 0)))) {
        if (ns >= 0) {
            clock_gettime(CLOCK_MONOTONIC, &t);
            left = end - (t.tv_sec * 1000000000ll + t.tv_nsec);
            if (left <= 0) return vbool(false);
        }
        cond_sleep(c, lock, left);
    }
    return s->id == N_wait ? NILV : vbool(true);
}

static val atomic_new(struct type *t, val v) {
    struct type *e = targ_of(t, 0);
    if (!e) e = v.t ? hashed(cpp_type_of(v)) : prim(T_I32), t = lib_type(0, "atomic", &e, 1);
    return nat_val(R_ATOMIC, hashed(t), v.t ? cpp_init(e, NULL, v) : cpp_dflt(e, NULL));
}

static val atomic_op(struct nat *o, int op, val by)  // the new value

{
    val v = o->a;
    if (v.t == T_PTR) return o->a = it_inc(v, op == E_ADD ? to_i(by) : -to_i(by));
    return o->a = cast_num(arith(op, v, cast_num(follow(by), v.t)), v.t);
}

static val atomic_method(val at, struct sym *s, val *a, int n) {
    struct nat *o = follow(at).na;
    val old = o->a, w = n ? follow(a[0]) : NILV;
    int op = 0;
    if (o->b.t == T_REF) old = load(o->b);  // atomic_ref
    switch (s->id) {
    case N_load:
    case N_test: return cpp_copy(old);
    case N_store: o->a = cpp_init(cpp_type_of(old), NULL, a[0]); goto changed;
    case N_exchange: o->a = cpp_init(cpp_type_of(old), NULL, a[0]); goto old_value;
    case N_test_and_set: o->a = vbool(true); goto old_value;
    case N_clear: o->a = vbool(false); goto changed;
    case N_fetch_add: op = E_ADD; break;
    case N_fetch_sub: op = E_SUB; break;
    case N_fetch_and: op = E_BAND; break;
    case N_fetch_or: op = E_BOR; break;
    case N_fetch_xor: op = E_BXOR; break;
    case N_compare_exchange_weak:
    case N_compare_exchange_strong:
        if (!eq_val(old, w)) return cpp_assign(a[0], old), vbool(false);
        o->a = cpp_init(cpp_type_of(old), NULL, a[1]);
        if (o->b.t == T_REF) store(o->b, o->a);
        return vbool(true);
    case N_is_lock_free: return vbool(true);
    case N_wait:
        while (eq_val(o->a, w)) thr_block(o, -1);
        return NILV;
    case N_notify_one: thr_wake(o, 1); return NILV;
    case N_notify_all: thr_wake(o, 1 << 20); return NILV;
    default: return NOVAL;
    }
    atomic_op(o, op, w);
old_value:
    if (o->b.t == T_REF) store(o->b, o->a);
    return old;

changed:
    if (o->b.t == T_REF) store(o->b, o->a);
    return NILV;
}

static val future_of(val state, bool shared, struct type *e) {
    val r = nat_val(R_FUTURE, lib_type(0, shared ? "shared_future" : "future", &e, 1), state);
    r.na->j = shared;
    return r;
}

static _Noreturn void future_fault(const char *s) { throw_new("future_error", "std::future_error: %s", s); }

static val future_method(val at, struct sym *s, val *a, int n) {
    struct nat *o = follow(at).na, *st = o->a.t ? o->a.na : NULL;
    struct type *e = targ_of(o->ty, 0);
    (void)n;
    if (s->id == N_valid) return vbool(st != NULL);
    if (!st) future_fault("No associated state");
    switch (s->id) {
    case N_wait: wait_state(st); return NILV;
    case N_wait_for:
    case N_wait_until: {
        if (st->x == 1 && !st->i) return status("future_status", "deferred");
        i64 ns = s->id == N_wait_for ? dur_ns(follow(a[0])) : time_left(follow(a[0]));
        if (!st->i && ns > 0) thr_block(st, ns);
        else if (!st->i) thr_yield();
        return status("future_status", st->i ? "ready" : "timeout");
    }
    case N_share: {
        val r = future_of(o->a, true, e);
        o->a = NILV;
        return r;
    }
    case N_get:
        if (sampling) return lib_sample(e);
        wait_state(st);
        if (!o->j) o->a = NILV;
        if (st->b.t) throw_val(st->b.na->a);
        if (o->j) return st->a.t ? ref_slot(&st->a) : NILV;
        if (st->a.t == T_REF && e && e->k != TY_REF) return cpp_init(e, NULL, st->a);
        return st->a.t == T_NIL || !e || e->k == TY_VOID ? NILV
            : e->k == TY_REF                             ? st->a
                                                         : cpp_init(e, NULL, rv(ref_slot(&st->a)));
    }
    return NOVAL;
}

static val async(val *a, int n, struct node *site) {
    val w = follow(a[0]);
    int how = 3;
    (void)site;
    if (w.t == T_I32 && w.x) how = (int)w.i, a++, n--;
    struct nat *s = state_new(pack_call(a, n));
    val v[32];
    for (int i = 1; i < n && i < 32; i++) v[i - 1] = IS(follow(a[i]), R_REFW) ? follow(a[i]).na->a : a[i];
    struct node c = { .op = E_CALL, .a = konst(follow(a[0]), 0) }, *tail = NULL;  // the type of the result
    for (int i = 0; i < n - 1; i++) {
        struct node *x = konst(NILV, 0);
        x->v = v[i].t >= T_STR && v[i].t < T_REF ? ref_obj(v[i]) : v[i];
        if (tail) tail->next = x;
        else c.b = x;
        tail = x, c.slot++;
    }
    bool was = sampling, ok;
    sampling = true;
    val r = cpp_trial(&c, NULL, &ok);
    sampling = was;
    struct type *e = !ok || follow(r).t == T_NIL ? mktype(TY_VOID) : hashed(cpp_type_of(r));
    val st = vobj(T_NAT, s);
    if (how == 2) s->x = 1;
    else thr_new(task_body, st, true);
    val f = future_of(st, false, e);
    f.na->i = how != 2;  // its end waits for the thread
    return f;
}

static val task_run(struct nat *o, val *a, int n)  // a packaged_task is called

{
    if (!o->b.t) future_fault("No associated state");
    if (o->b.na->i) future_fault("Promise already satisfied");
    val r;
    if (guarded(o->a.t == T_OBJ ? ref_obj(o->a) : o->a, a, n, &r)) {
        struct type *f = targ_of(o->ty, 0), *e = f && f->k == TY_FN ? f->arg[0] : NULL;
        o->b.na->a = r.t && e && e->k != TY_VOID ? cpp_init(e, NULL, r) : r;
    } else o->b.na->b = exc_ptr(r);
    finish(o->b.na);
    return NILV;
}

static val promise_method(val at, struct sym *s, val *a, int n)  // promise and packaged_task

{
    struct nat *o = follow(at).na, *st = o->b.t ? o->b.na : NULL;
    struct type *e = targ_of(o->ty, 0);
    if (e && e->k == TY_FN) e = e->arg[0];
    switch (s->id) {
    case N_get_future:
        if (o->i++) future_fault("Future already retrieved");
        return future_of(o->b, false, e ? e : prim(T_I32));
    case N_valid: return vbool(o->a.t != T_NIL);
    case N_reset: o->b = vobj(T_NAT, state_new(NILV)), o->i = 0; return NILV;
    case N_swap: swap_vals(at, a[0]); return NILV;
    case N_set_value:
    case N_set_exception:
    case N_set_value_at_thread_exit:
        if (!st) future_fault("No associated state");
        if (st->i) future_fault("Promise already satisfied");
        if (s->id == N_set_exception) st->b = follow(a[0]);
        else st->a = n ? e && e->k == TY_REF ? lv(a[0]) : cpp_init(e, NULL, arg_ref(a[0])) : NILV;
        finish(st);
        return NILV;
    }
    return NOVAL;
}

static val sync_method(val at, struct sym *s, val *a, int n)  // mutex, latch, barrier, semaphore, stop_token

{
    val me = follow(at);
    struct nat *o = me.na;
    i64 k = n ? to_i(a[0]) : 1;
    switch (o->type) {
    case R_MUTEX:
        switch (s->id) {
        case N_lock:
        case N_lock_shared: lock_one(me, s->id == N_lock_shared); return NILV;
        case N_unlock:
        case N_unlock_shared: unlock_one(me, s->id == N_unlock_shared); return NILV;
        case N_try_lock:
        case N_try_lock_shared: return vbool(try_one(me, s->id == N_try_lock_shared));
        case N_try_lock_for:
        case N_try_lock_shared_for: return vbool(try_until(me, s->id == N_try_lock_shared_for, dur_ns(follow(a[0]))));
        case N_try_lock_until: return vbool(try_until(me, false, time_left(follow(a[0]))));
        case N_native_handle: return NUL;
        }
        break;
    case R_LATCH:  // i: still missing; barriers: j the full number, a what runs at the end of a round, x the round
        switch (s->id) {
        case N_count_down: o->i -= k; break;
        case N_try_wait: return vbool(o->i <= 0);
        case N_arrive_and_wait:
            if (o->j) {
                double round = o->x;
                if (--o->i <= 0) {
                    if (o->a.t) fcall(o->a.t == T_OBJ ? ref_obj(o->a) : o->a, NULL, 0);
                    o->i = o->j, o->x++;
                    thr_wake(o, 1 << 20);
                }
                while (o->x == round) thr_block(o, -1);
                return NILV;
            }
            o->i -= k;
            if (o->i <= 0) thr_wake(o, 1 << 20);
            // fall through
        case N_wait:
            while (o->i > 0) thr_block(o, -1);
            return NILV;
        case N_arrive_and_drop: o->j--, o->i--; break;
        default: return NOVAL;
        }
        if (o->i <= 0) thr_wake(o, 1 << 20);
        return NILV;
    case R_SEM:
        switch (s->id) {
        case N_acquire:
            while (o->i <= 0) thr_block(o, -1);
            o->i--;
            return NILV;
        case N_release: o->i += k, thr_wake(o, (int)k); return NILV;
        case N_try_acquire: return o->i > 0 ? o->i--, vbool(true) : vbool(false);
        case N_try_acquire_for:
        case N_try_acquire_until:
            if (o->i <= 0)
                thr_block(o, MAX(s->id == N_try_acquire_for ? dur_ns(follow(a[0])) : time_left(follow(a[0])), 0));
            return o->i > 0 ? o->i--, vbool(true) : vbool(false);
        case N_max: return vlong(INT32_MAX);
        }
        break;
    case R_STOP: {
        struct nat *st = o->a.t ? o->a.na : o;
        switch (s->id) {
        case N_stop_requested: return vbool(st->i);
        case N_stop_possible: return vbool(o->a.t != T_NIL);
        case N_request_stop: return vbool(stop_now(st));
        case N_get_token: return stop_token(vobj(T_NAT, st));
        }
        break;
    }
    }
    return NOVAL;
}

static val thread_method(val at, struct sym *s, val *a, int n) {
    struct nat *o = follow(at).na;
    (void)n;
    switch (s->id) {
    case N_join: join(o); return NILV;
    case N_joinable: return vbool(o->a.t != T_NIL);
    case N_detach:
        if (!o->a.t) throw_new("system_error", "Invalid argument");
        o->a = NILV;
        return NILV;
    case N_get_id: return thread_id(o->a.t ? o->a.na->j : -1);
    case N_native_handle: return vsize(o->a.t ? (u64)o->a.na->j : 0);
    case N_swap: swap_vals(at, a[0]); return NILV;
    case N_request_stop: return vbool(o->b.t && stop_now(o->b.na));
    case N_get_stop_token: return stop_token(o->b.t ? o->b : vobj(T_NAT, nat_new(R_STOP)));
    case N_get_stop_source: return nat_val(R_STOP, lib_type(0, "stop_source", NULL, 0), o->b);
    }
    return NOVAL;
}

// ---- everything together ------------------------------------------------------------------------
val text_call(int id, int space, val *a, int n, struct node *site, bool *ok),
    text_method(val at, struct sym *s, val *a, int n, struct node *site),
    text_make(struct type *t, int id, val *a, int n), text_static(struct type *t, int id, struct sym *s, val *a, int n);
val text_attr(struct nat *o, struct sym *s), text_get(val v), text_begin(val v, bool end);
bool text_oper(int op, val a, val b, val *r), text_out(struct str *o, val v);
int text_fits(val v, struct type *t), text_cmp(val a, val b);

val more_call(int id, int space, val *a, int n, struct node *site, bool *ok) {
    val x = n ? follow(a[0]) : NILV, r;
    struct type *t = call_targ(site, 0);
    *ok = true;
    if (space == SP_THREAD) {
        switch (id) {
        case N_yield: thr_yield(); return NILV;
        case N_sleep_for: thr_block(&next_id, MAX(dur_ns(x), 0)); return NILV;
        case N_sleep_until: thr_block(&next_id, MAX(time_left(x), 0)); return NILV;
        case N_get_id: return thread_id(my_id());
        }
    }
    if (space <= SP_STD) {
        switch (id) {
        case N_make_unique:
        case N_make_unique_for_overwrite:
            if (!t) break;
            return unique_make(
                lib_type(0, "unique_ptr", &t, 1), (val[]){ sampling ? NUL : new_ptr(t, a, n, false) }, 1);
        case N_make_shared:
        case N_allocate_shared: {
            if (!t) break;
            int from = id == N_allocate_shared;
            return shared_new(
                lib_type(0, "shared_ptr", &t, 1), sampling ? NUL : new_ptr(t, a + from, n - from, false), NILV);
        }
        case N_static_pointer_cast:
        case N_dynamic_pointer_cast:
        case N_const_pointer_cast:
        case N_reinterpret_pointer_cast: return cast_ptr(id, t, a);
        case N_make_optional:
            return t ? opt_of(t, cpp_own(cpp_make(t, NULL, a, n, false)))
                     : opt_new(cpp_init(NULL, NULL, arg_ref(a[0])));
        case N_make_any: return nat_val(R_ANY, any_type(), cpp_own(cpp_make(t, NULL, a, n, false)));
        case N_any_cast: r = any_cast(a[0], t); return r.t == T_TAGS ? (*ok = false, NILV) : r;
        case N_get:
            if (!IS(x, R_VARIANT)) break;
            return variant_get(a[0], t);
        case N_get_if: {
            if (none(x)) return NUL;
            val o = load(x);
            if (!IS(o, R_VARIANT)) break;
            if (sampling) return zero_of(mk_ptr(o.na->ty->arg[alt_index(o.na->ty, t)]));
            return o.na->i == alt_index(o.na->ty, t) ? cpp_ptr(inner(o, false)) : NUL;
        }
        case N_holds_alternative: return vbool(IS(x, R_VARIANT) && x.na->i == alt_index(x.na->ty, t));
        case N_visit: return visit(a, n, site);
        case N_ref:
        case N_cref: r = ref_wrap(a[0]); return r;
        case N_as_const: return a[0].t == T_REF ? rset(a[0], rflags(a[0]) | KONST) : a[0];
        case N_move_if_noexcept: return rv(a[0]);
        case N_declval: r = lib_sample(t); return t->k == TY_REF && !t->rval ? r : rv(r);
        case N_addressof: return cpp_ptr(a[0]);
        case N_to_address: return x.t == T_NAT ? x.na->a : x;
        case N_invoke: return invoke_any(a[0], a + 1, n - 1);
        case N_invoke_r: r = invoke_any(a[0], a + 1, n - 1); return t->k == TY_VOID ? NILV : cpp_init(t, NULL, r);
        case N_bind:
        case N_bind_front:
        case N_bind_back: {
            val f = vobj(T_FUN, fun_nat(bound_call, id, pack_call(a, n)));
            f.f->iface = (struct cls *)t;
            return f;
        }
        case N_not_fn: return vobj(T_FUN, fun_nat(not_call, 0, cpp_init(NULL, NULL, arg_ref(a[0]))));
        case N_mem_fn: return x;
        case N_current_exception: return exc_ptr(cpp_exc);
        case N_make_exception_ptr: return exc_ptr(cpp_init(NULL, NULL, arg_ref(a[0])));
        case N_rethrow_exception:
            if (!x.na->a.t) terminate_now();
            throw_val(x.na->a);
        case N_throw_with_nested: {
            val e = cpp_init(NULL, NULL, arg_ref(a[0]));
            struct nested *k = mem(sizeof *k);
            *k = (struct nested){ .o = e.o, .in = exc_ptr(cpp_exc), .next = nested };
            struct arr *keep = arr_new(A_LIST, 0, 0);
            static val all;
            if (!all.t) {
                extern void global_ends(val * slot);
                all = vA(keep), global_ends(&all);
            }
            apush(all.a, k->in), apush(all.a, e);
            nested = k;
            throw_val(e);
        }
        case N_rethrow_if_nested:
        case N_rethrow_nested:
            for (struct nested *k = nested; k; k = k->next)
                if (k->o == x.o && k->in.na->a.t) throw_val(k->in.na->a);
            return NILV;
        case N_uncaught_exceptions: {
            extern bool unwinding;
            return vint(unwinding);
        }
        case N_set_terminate: r = term_handler, term_handler = x; return r.t ? r : NUL;
        case N_get_terminate: return term_handler.t ? term_handler : NUL;
        case N_terminate: terminate_now();
        case N_unreachable: misuse("std::unreachable() was reached");
        case N_assume: return NILV;
        case N_async: return async(a, n, site);
        case N_call_once:
            while (x.na->i == 1) thr_block(x.na, -1);
            if (x.na->i) return NILV;
            x.na->i = 1;
            {
                val v;
                bool fine = guarded(a[1], a + 2, n - 2, &v);
                x.na->i = fine ? 2 : 0;
                thr_wake(x.na, 1 << 20);
                if (!fine) throw_val(v);
            }
            return NILV;
        case N_lock: {
            val m[16];
            for (int i = 0; i < n && i < 16; i++) m[i] = follow(a[i]);
            lock_all(m, MIN(n, 16));
            for (int i = 0; i < n && i < 16; i++)
                if (IS(m[i], R_LOCK)) m[i].na->i = 1;
            return NILV;
        }
        case N_try_lock:
            for (int i = 0; i < n; i++)
                if (!try_one(follow(a[i]), false)) {
                    for (int j = 0; j < i; j++) unlock_one(follow(a[j]), false);
                    return vint(i);
                }
            return vint(-1);
        case N_atomic_load:
        case N_atomic_store:
        case N_atomic_fetch_add: {
            val o = load(x);
            return atomic_method(o,
                id == N_atomic_load        ? intern("load", 4)
                    : id == N_atomic_store ? intern("store", 5)
                                           : intern("fetch_add", 9),
                a + 1, n - 1);
        }
        case N_atomic_thread_fence: return NILV;
        case N_make_ready_future: {
            struct nat *s = state_new(NILV);
            s->i = 1, s->a = n ? cpp_init(NULL, NULL, arg_ref(a[0])) : NILV;
            return future_of(vobj(T_NAT, s), false, n ? hashed(cpp_type_of(s->a)) : mktype(TY_VOID));
        }
        case N_construct_at: {
            struct type *t =
                x.k == AT_ELEM && x.o && x.o->kind == K_ARR && x.a->ty ? cpp_elem_type(x.a) : cpp_type_of(load(x));
            return cpp_put_at(x, cpp_own(cpp_make(hashed(t), NULL, a + 1, n - 1, false)));
        }
        case N_destroy_at:
            if (raii) cpp_destroy(load(x));
            return NILV;
        case N_destroy:
        case N_destroy_n:
            if (raii) {
                i64 k = id == N_destroy_n ? to_i(follow(a[1])) : it_diff(x, follow(a[1]));
                for (i64 i = 0; i < k; i++) cpp_destroy(follow(it_get(it_inc(x, i))));
            }
            return NILV;
        case N_is_constant_evaluated: return vbool(false);
        }
    }
    return text_call(id, space, a, n, site, ok);
}

val more_method(val at, struct sym *s, val *a, int n, struct node *site) {
    val o = follow(at);
    if (o.t == T_NIL) {  // an empty std::function
        if (!s) throw_new("bad_function_call", NULL);
        return NOVAL;
    }
    if (o.t == T_FUN) {
        if (s && s->id == N_target_type) return type_info(cpp_type_of(o));
        if (s && s->id == N_swap) return put_raw(at, load(a[0])), put_raw(a[0], o), NILV;
        if (s && !strcmp(s->s, "operator()")) return fcall(o, a, n);
        return NOVAL;
    }
    if (o.t != T_NAT) return NOVAL;
    if (!s) {  // the object itself is called
        switch (o.na->type) {
        case R_REFW: return fcall(o.na->a, a, n);
        case R_TASK: return task_run(o.na, a, n);
        }
        return text_method(at, NULL, a, n, site);
    }
    switch (o.na->type) {
    case R_NONE:
        if (!o.na->ty || !is_a(o.na->ty, N_allocator)) break;
        switch (s->id) {
        case N_allocate: return cpp_alloc(targ_of(o.na->ty, 0), to_i(follow(a[0])));
        case N_deallocate: return NILV;
        case N_construct:
            return cpp_put_at(follow(a[0]), cpp_own(cpp_make(targ_of(o.na->ty, 0), NULL, a + 1, n - 1, false)));
        case N_destroy:
            if (raii) cpp_destroy(load(follow(a[0])));
            return NILV;
        case N_max_size: return vsize((u64)INT64_MAX / 8);
        }
        break;
    case R_UNIQUE:
    case R_SHARED:
    case R_WEAK: return pointer_method(at, s, a, n);
    case R_OPT: return opt_method(at, s, a, n);
    case R_VARIANT: return variant_method(at, s, a, n, site);
    case R_ANY: return any_method(at, s, a, n, site);
    case R_EXPECT: return exp_method(at, s, a, n);
    case R_UNEXP: return s->id == N_error ? inner(o, is_rv(at)) : NOVAL;
    case R_REFW: return s->id == N_get ? o.na->a : NOVAL;
    case R_THREAD: return thread_method(at, s, a, n);
    case R_LOCK: return lock_method(at, s, a, n);
    case R_COND: return cond_method(at, s, a, n);
    case R_ATOMIC: return atomic_method(at, s, a, n);
    case R_FUTURE: return future_method(at, s, a, n);
    case R_PROMISE:
    case R_TASK: return promise_method(at, s, a, n);
    case R_MUTEX:
    case R_LATCH:
    case R_SEM:
    case R_STOP: return sync_method(at, s, a, n);
    case R_RITER:
    case R_MVITER:
    case R_SLICE:
    case R_NODE: return cpp_nat_method(at, s, a, n);
    }
    return text_method(at, s, a, n, site);
}

// ---- numbers of 128 bits ------------------------------------------------------------------------
typedef __int128 i128;
typedef unsigned __int128 u128;

static val big_new(u128 x, bool uns) {
    static struct type *kinds[2];
    if (!kinds[uns]) kinds[uns] = hashed(lib_type(0, uns ? "__uint128_t" : "__int128_t", NULL, 0));
    val v = nat_val(R_BIG, kinds[uns], NILV);
    v.na->i = (i64)(u64)x, v.na->j = (i64)(u64)(x >> 64);
    return v;
}

static bool big_uns(val v) { return IS(v, R_BIG) ? is_a(v.na->ty, N___uint128_t) : v.t == T_U64; }

static u128 big_of(val v) {
    if (IS(v, R_BIG)) return (u128)(u64)v.na->i | (u128)(u64)v.na->j << 64;
    if (IS_FLT(v)) return v.d < 0 ? (u128)(i128)v.d : (u128)v.d;
    return v.t == T_U64 ? (u128)v.u : (u128)(i128)v.i;
}

static double big_dbl(val v) { return big_uns(v) ? (double)big_of(v) : (double)(i128)big_of(v); }

static int big_cmp(val a, val b) {
    u128 x = big_of(a), y = big_of(b);
    if ((IS(a, R_BIG) && big_uns(a)) || (IS(b, R_BIG) && big_uns(b))) return x < y ? -1 : x > y;
    return (i128)x<(i128)y ? -1 : (i128)x>(i128) y;
}

static bool big_oper(int op, val x, val y, val *r) {
    if (y.t == T_NIL || (op >= E_INCPRE && op <= E_DECPOST)) {
        if (!IS(x, R_BIG)) return false;
        u128 v = big_of(x);
        bool u = big_uns(x), up = op == E_INCPRE || op == E_INCPOST;
        switch (op) {
        case E_NEG: *r = big_new(-v, u); return true;
        case E_BNOT: *r = big_new(~v, u); return true;
        case E_POS: *r = big_new(v, u); return true;
        case E_NOT: *r = vbool(!v); return true;
        case E_INCPOST:
        case E_DECPOST:
        case E_INCPRE:
        case E_DECPRE:
            *r = op == E_INCPOST || op == E_DECPOST ? big_new(v, u) : ref_obj(x);
            v = up ? v + 1 : v - 1;
            x.na->i = (i64)(u64)v, x.na->j = (i64)(u64)(v >> 64);
            return true;
        }
        return false;
    }
    if (x.t == T_BOOL) x.t = T_I32;
    if (y.t == T_BOOL) y.t = T_I32;
    if (op >= 256 || !(IS(x, R_BIG) || IS_NUM(x)) || !(IS(y, R_BIG) || IS_NUM(y))) return false;
    if (IS_FLT(x) || IS_FLT(y))
        return *r = cpp_oper2(op, IS_FLT(x) ? x : vdbl(big_dbl(x)), IS_FLT(y) ? y : vdbl(big_dbl(y))), true;
    if (op >= E_LT && op <= E_CMP3) return *r = compare(op, vint(big_cmp(x, y)), vint(0)), true;
    u128 a = big_of(x), b = big_of(y);
    if (op == E_SHL || op == E_SHR) {
        if (!IS(x, R_BIG)) return *r = arith(op, x, vint((int)b)), true;
        return *r = big_new(op == E_SHL ? a << (b & 127)
                       : big_uns(x)     ? a >> (b & 127)
                                        : (u128)((i128)a >> (b & 127)),
                   big_uns(x)),
               true;
    }
    bool u = (IS(x, R_BIG) && big_uns(x)) || (IS(y, R_BIG) && big_uns(y));
    if ((op == E_DIV || op == E_MOD) && !b) return *r = arith(op, vint(1), vint(0)), true;
    switch (op) {
    case E_ADD: a += b; break;
    case E_SUB: a -= b; break;
    case E_MUL: a *= b; break;
    case E_DIV: a = u ? a / b : (u128)((i128)a / (i128)b); break;
    case E_MOD: a = u ? a % b : (u128)((i128)a % (i128)b); break;
    case E_BAND: a &= b; break;
    case E_BOR: a |= b; break;
    case E_BXOR: a ^= b; break;
    default: return false;
    }
    return *r = big_new(a, u), true;
}

static void big_text(struct str *o, val v) {
    u128 x = big_of(v);
    bool neg = !big_uns(v) && (i128)x < 0;
    char b[48], *p = b + sizeof b;
    if (neg) x = -x;
    do *--p = (char)('0' + (int)(x % 10)), x /= 10;
    while (x);
    if (neg) *--p = '-';
    str_add(o, p, (int)(b + sizeof b - p));
}

static val same_nat(val v);

val more_make(struct type *t, val *a, int n, bool braces) {
    int id = t->name->id;
    val w = n ? follow(a[0]) : NILV, r;
    switch (id) {
    case N_unique_ptr: return unique_make(t, a, n);
    case N_shared_ptr: return shared_make(t, a, n);
    case N_weak_ptr: return weak_make(t, a, n);
    case N_optional: return opt_make(t, a, n);
    case N_variant: return variant_make(t, a, n, braces);
    case N_any: return any_make(a, n);
    case N_expected: return exp_make(t, a, n);
    case N_unexpected:
        r = cpp_init(targ_of(t, 0), NULL, arg_ref(a[0]));
        return nat_val(R_UNEXP, lib_type(0, "unexpected", (struct type *[]){ hashed(cpp_type_of(r)) }, 1), r);
    case N_function:
    case N_move_only_function: return function_make(t, a, n);
    case N_reference_wrapper: return ref_wrap(a[0]);
    case N_thread:
    case N_jthread: return thread_make(t, a, n);
    case N_mutex:
    case N_recursive_mutex:
    case N_timed_mutex:
    case N_recursive_timed_mutex:
    case N_shared_mutex:
    case N_shared_timed_mutex: r = nat_val(R_MUTEX, hashed(t), NILV), r.na->i = id; return r;
    case N_lock_guard:
    case N_unique_lock:
    case N_scoped_lock:
    case N_shared_lock: return lock_make(t, id, a, n);
    case N_condition_variable:
    case N_condition_variable_any: return nat_val(R_COND, hashed(t), NILV);
    case N_atomic: return atomic_new(t, w);
    case N_va_list: return n && IS(w, R_VARGS) ? same_nat(w) : nat_val(R_VARGS, hashed(t), NILV);
    case N___int128_t:
    case N___uint128_t:
        return big_new(w.t == T_OBJ ? big_of(cpp_init(prim(T_I64), NULL, a[0]))
                : n                 ? big_of(w)
                                    : 0,
            id == N___uint128_t);
    case N_atomic_flag: return nat_val(R_ATOMIC, hashed(t), vbool(false));
    case N_atomic_ref:
        r = atomic_new(lib_type(0, "atomic", (struct type *[]){ hashed(cpp_type_of(w)) }, 1), w), r.na->b = a[0];
        return r;
    case N_promise: r = nat_val(R_PROMISE, hashed(t), vbool(true)); goto state;
    case N_packaged_task:
        if (IS(w, R_TASK)) return cpp_take(a[0]);
        r = nat_val(R_TASK, hashed(t), n ? cpp_init(NULL, NULL, arg_ref(a[0])) : NILV);
    state:
        if (IS(w, R_PROMISE)) return cpp_take(a[0]);
        r.na->b = vobj(T_NAT, state_new(NILV));
        return r;
    case N_future:
    case N_shared_future:
        if (IS(w, R_FUTURE)) {
            r = future_of(w.na->a, id == N_shared_future, targ_of(w.na->ty, 0));
            r.na->i = w.na->i;
            if (is_rv(a[0]) || id == N_future) w.na->a = NILV;
            return r;
        }
        return future_of(NILV, id == N_shared_future, targ_of(t, 0));
    case N_once_flag: return nat_val(R_ONCE, hashed(t), NILV);
    case N_latch: r = nat_val(R_LATCH, hashed(t), NILV), r.na->i = to_i(w); return r;
    case N_barrier:
        r = nat_val(R_LATCH, hashed(t), n > 1 ? cpp_init(NULL, NULL, arg_ref(a[1])) : NILV),
        r.na->i = r.na->j = to_i(w);
        return r;
    case N_counting_semaphore:
    case N_binary_semaphore: r = nat_val(R_SEM, hashed(t), NILV), r.na->i = to_i(w); return r;
    case N_stop_source:
        if (IS(w, R_STOP)) return cpp_take(a[0]);
        return nat_val(R_STOP, hashed(t), vobj(T_NAT, nat_new(R_STOP)));
    case N_stop_token: return IS(w, R_STOP) ? cpp_take(a[0]) : stop_token(NILV);
    case N_stop_callback: {
        struct nat *st = w.na->a.t ? w.na->a.na : NULL;
        val f = cpp_init(NULL, NULL, arg_ref(a[1]));
        if (st && st->i) fcall(f, NULL, 0);
        else if (st) {
            if (st->a.t != T_ARR) st->a = vA(arr_new(A_LIST, 0, 0));
            apush(st->a.a, f);
        }
        return nat_val(R_NONE, hashed(t), f);
    }
    case N_exception_ptr: return IS(w, R_EXC) ? cpp_take(a[0]) : exc_ptr(NILV);
    case N_hash: return functor_new(N_hash);
    case N_nullopt_t: return cpp_std_const(N_nullopt, SP_STD);
    case N_monostate: return nat_val(R_NONE, hashed(t), NILV);
    case N_nullptr_t: return NUL;
    case N_in_place_type_t:
    case N_in_place_index_t:
        r = nat_val(R_NONE, hashed(t), NILV), r.na->i = id == N_in_place_type_t ? N_in_place_type : N_in_place_index;
        return r;
    case N_defer_lock_t: return cpp_std_const(N_defer_lock, SP_STD);
    case N_adopt_lock_t: return cpp_std_const(N_adopt_lock, SP_STD);
    case N_try_to_lock_t: return cpp_std_const(N_try_to_lock, SP_STD);
    case N_in_place_t: return cpp_std_const(N_in_place, SP_STD);
    case N_default_sentinel_t: return cpp_std_const(N_default_sentinel, SP_STD);
    case N_memory_order: return n ? w : cpp_std_const(N_memory_order_seq_cst, SP_STD);
    case N_allocator:
    case N_default_delete:
    case N_locale:
    case N_char_traits:
    case N_index_sequence:
    case N_integer_sequence:
    case N_input_iterator_tag:
    case N_output_iterator_tag:
    case N_forward_iterator_tag:
    case N_bidirectional_iterator_tag:
    case N_random_access_iterator_tag:
    case N_contiguous_iterator_tag:
    case N_numeric_limits:
    case N_ratio:
    case N_type_identity:
    case N_allocator_traits: return nat_val(R_NONE, hashed(t), NILV);
    }
    val y;
    if (std_trait(id, t->arg, t->narg, &y)) {  // std::is_same<A, B>{}
        struct dcl *d = find_in(cpp_std, intern("integral_constant", 17));
        struct type *g[2] = { prim(y.t), mk_num(y) };
        return cpp_make(mk_name(d->s, d->c, g, 2), NULL, NULL, 0, false);
    }
    return text_make(t, id, a, n);
}

struct type *more_type(val v) {
    (void)v;
    return lib_type(0, "object", NULL, 0);
}

val more_static(struct type *t, struct sym *s, val *a, int n, bool call) {
    int id = t->name->id;
    (void)call;
    switch (id) {
    case N_thread:
    case N_jthread:
        if (s->id == N_hardware_concurrency) return mk(T_U32, sysconf(_SC_NPROCESSORS_ONLN));
        break;
    case N_atomic:
        if (s->id == N_is_always_lock_free) return vbool(true);
        break;
    case N_allocator_traits:
        if (!call || !n) break;
        switch (s->id) {
        case N_allocate:
        case N_deallocate:
        case N_construct:
        case N_destroy:
        case N_max_size:
            return s->id == N_construct || follow(a[0]).t == T_NAT ? more_method(a[0], s, a + 1, n - 1, NULL) : NOVAL;
        }
        break;
    }
    return text_static(t, id, s, a, n);
}

val more_get(val v)  // *v

{
    val o = follow(v);
    if (o.t != T_NAT) return NOVAL;
    switch (o.na->type) {
    case R_UNIQUE:
    case R_SHARED:
        if (sampling &&
            (none(o.na->a) || (o.na->a.k == AT_ELEM && o.na->a.o->kind == K_ARR && o.na->a.n >= o.na->a.a->n))) {
            struct type *e = targ_of(o.na->ty, 0);
            return lib_sample(e && e->k == TY_ARR ? e->arg[0] : e);
        }
        return cpp_deref(o.na->a);
    case R_OPT:
    case R_EXPECT:
        if (o.na->type == R_OPT ? o.na->a.t != T_NIL : o.na->i) return inner(o, is_rv(v));
        if (sampling) return lib_sample(targ_of(o.na->ty, 0));
        misuse("the value of an empty std::%s was used", o.na->type == R_OPT ? "optional" : "expected");
    }
    return text_get(v);
}

val more_begin(val v, bool end) { return text_begin(v, end); }

val more_attr(val o, struct sym *s) {
    val w = follow(o), r = coll_attr(o, s);
    if (r.t != T_TAGS) return r;
    return w.t == T_NAT ? text_attr(w.na, s) : NOVAL;
}

static val same_nat(val v)  // a new object with the same content

{
    struct nat *n = nat_new(v.na->type);
    struct obj h = n->h;
    *n = *v.na, n->h = h;
    return vobj(T_NAT, n);
}

static _Noreturn void no_copy(val v) {
    const char *s = type_str(cpp_type_of(v));
    int n = (int)strcspn(s, "<");
    bad_type("use of deleted function 'std::%s::%.*s(const std::%s&)'", s, n, s, s);
}

val more_copy(val v, bool move) {
    struct nat *o = v.na;
    val r;
    switch (o->type) {
    case R_NONE:
    case R_STREAM:
    case R_MANIP:
    case R_TYPE:
    case R_REFW:
    case R_REGEX:
    case R_EXC:
    case R_STATE:
        if (o->type == R_STREAM && !move) no_copy(v);
        return v;
    case R_UNIQUE:
        if (!move) no_copy(v);
        r = same_nat(v), o->a = NUL;
        return r;
    case R_SHARED:
    case R_WEAK:
        r = same_nat(v);
        if (move) o->a = NUL, o->b = NILV;
        else if (o->b.t) o->type == R_SHARED ? o->b.na->i++ : o->b.na->j++;
        return r;
    case R_OPT:
    case R_VARIANT:
    case R_ANY:
    case R_EXPECT:
    case R_UNEXP:
        r = same_nat(v);
        r.na->a = NILV;
        r.na->a = o->a.t >= T_STR ? move ? cpp_moved(o->a) : cpp_copy(o->a) : o->a;
        return r;
    case R_THREAD:
    case R_LOCK:
    case R_PROMISE:
    case R_TASK:
    case R_FUTURE:
        if (!move && !(o->type == R_FUTURE && o->j)) no_copy(v);
        r = same_nat(v);
        if (move) o->a = NILV, o->i = 0, o->b = o->type == R_THREAD || o->type == R_LOCK ? o->b : NILV;
        return r;
    case R_MUTEX:
    case R_COND:
    case R_ATOMIC:
    case R_LATCH:
    case R_SEM:
    case R_ONCE: no_copy(v);
    case R_RNG: {
        r = same_nat(v);
        if (o->p) {
            struct buf *b = o->p, *c = gc_new(K_BUF, sizeof *c + b->n);
            c->h.ek = B_DATA, c->n = b->n;
            memcpy(c->data, b->data, b->n);
            r.na->p = c;
        }
        return r;
    }
    }
    return same_nat(v);
}

void more_assign(val to, val v, bool move) {
    struct nat *o = to.na;
    val w = follow(v), old = o->a;
    if (w.t == T_NAT && w.na == o) return;
    switch (o->type) {
    case R_INSERT:
    case R_SITER:
        if (w.t == T_NAT && w.na->type == o->type) break;
        insert_out(o, v);
        return;
    case R_REFW: o->a = IS(w, R_REFW) ? w.na->a : lv(v); return;
    case R_UNIQUE:
        if (IS(w, R_UNIQUE)) {
            if (!move) no_copy(w);
            o->a = ptr_as(o->ty, w.na->a), w.na->a = NUL;
            val d = o->c;
            if (w.na->c.t) o->c = w.na->c;
            end_ptr(old, d);
            return;
        }
        if (!none(w) && !BRACE(w))
            bad_type("no match for 'operator=' (operand types are '%s' and '%s')", type_str(o->ty),
                type_str(cpp_type_of(v)));
        o->a = NUL;
        end_ptr(old, o->c);
        return;
    case R_SHARED:
    case R_WEAK: {
        struct nat was = *o;
        val n = none(w) || BRACE(w) ? NILV : o->type == R_SHARED ? shared_make(o->ty, &v, 1) : weak_make(o->ty, &v, 1);
        o->a = n.t ? n.na->a : NUL, o->b = n.t ? n.na->b : NILV;
        let_go(&was);
        return;
    }
    case R_OPT: {
        struct type *e = targ_of(o->ty, 0);
        if (tag_is(w, N_nullopt) || (BRACE(w) && !w.a->n)) {
            o->a = NILV, drop_val(old);
            return;
        }
        if (IS(w, R_OPT) && !is_a(e, N_optional)) {
            if (!w.na->a.t) {
                o->a = NILV, drop_val(old);
                return;
            }
            v = inner(w, move);
        }
        if (old.t && old.t >= T_STR && old.t != T_PTR && !BRACE(follow(v))) cpp_assign(ref_slot(&o->a), arg_ref(v));
        else o->a = value_from(e, v);
        return;
    }
    case R_VARIANT: {
        int i;
        if (IS(w, R_VARIANT) && hashed(w.na->ty) == hashed(o->ty)) i = (int)w.na->i, v = inner(w, move);
        else i = best_alt(o->ty, v);
        if (i == o->i && old.t >= T_STR && old.t != T_PTR) {
            cpp_assign(ref_slot(&o->a), arg_ref(v));
            return;
        }
        val x = i < 0 ? NILV : value_from(o->ty->arg[i], v);
        o->a = NILV, drop_val(old);
        o->a = x, o->i = i;
        return;
    }
    case R_ANY:
        w = any_make(&v, 1);
        o->a = w.na->a, drop_val(old);
        return;
    case R_EXPECT:
        w = exp_make(o->ty, &v, 1);
        o->a = w.na->a, o->i = w.na->i, drop_val(old);
        return;
    case R_ATOMIC: o->a = cpp_init(cpp_type_of(old), NULL, IS(w, R_ATOMIC) ? w.na->a : v); return;
    case R_THREAD:
        if (o->a.t) terminate_now();
        // fall through
    case R_LOCK:
    case R_FUTURE:
    case R_PROMISE:
    case R_TASK:
        if (w.t == T_NAT && w.na->type == o->type) {
            if (!move && !(o->type == R_FUTURE && o->j)) no_copy(w);
            more_destroy(to);
            o->a = w.na->a, o->b = w.na->b, o->i = w.na->i;
            if (o->type == R_LOCK || o->type == R_THREAD) o->ty = w.na->ty;
            if (move || !o->j) w.na->a = NILV, w.na->i = 0;
            return;
        }
        break;
    case R_EXC: o->a = IS(w, R_EXC) ? w.na->a : NILV; return;
    }
    if (o->type == R_NONE && o->i == N_ignore) return;
    if (w.t != T_NAT || w.na->type != o->type) {
        val x = std_init(o->ty, v);
        if (x.t != T_NAT)
            bad_type("no match for 'operator=' (operand types are '%s' and '%s')", type_str(o->ty),
                type_str(cpp_type_of(v)));
        w = x;
    } else w = more_copy(w, move);
    struct obj h = o->h;
    struct type *ty = o->ty;
    *o = *w.na, o->h = h;
    if (o->type == R_DUR || o->type == R_TIME) o->ty = ty;
}

void more_destroy(val v) {
    if (v.t != T_NAT) return;
    struct nat *o = v.na;
    val a = o->a;
    switch (o->type) {
    case R_UNIQUE: o->a = NUL, end_ptr(a, o->c); return;
    case R_SHARED:
    case R_WEAK: let_go(o); return;
    case R_OPT:
    case R_VARIANT:
    case R_ANY:
    case R_EXPECT: o->a = NILV, drop_val(a); return;
    case R_LOCK: lock_end(o); return;
    case R_THREAD:
        if (!a.t) return;
        if (is_a(o->ty, N_jthread)) {
            if (o->b.t) stop_now(o->b.na);
            join(o);
        } else {
            cpp_exc = NILV;
            terminate_now();
        }
        return;
    case R_FUTURE:
        if (a.t && o->i) wait_state(a.na);
        o->a = NILV;
        return;
    case R_PROMISE:
    case R_TASK:
        if (o->b.t && !o->b.na->i && o->i && a.t) {
            struct dcl *d = find_in(cpp_std, intern("future_error", 12));
            val m = vstr("std::future_error: Broken promise");
            if (d) o->b.na->b = exc_ptr(cpp_make(d->c->self, NULL, &m, 1, false));
            finish(o->b.na);
        }
        o->b = NILV;
        return;
    case R_STREAM: stream_close(o); return;
    case R_NODE: return;
    }
}

bool more_truth(val v) {
    if (v.t != T_NAT) return v.t != T_NIL && (v.t != T_PTR || v.o);
    switch (v.na->type) {
    case R_UNIQUE:
    case R_SHARED: return !none(v.na->a);
    case R_OPT:
    case R_NODE:
    case R_EXC: return v.na->a.t != T_NIL;
    case R_EXPECT: return v.na->i;
    case R_LOCK: return v.na->i;
    case R_ATOMIC:
    case R_REFW: return truthy(follow(v.na->a));
    case R_SLICE: return !it_eq(v.na->a, v.na->b);
    case R_BIG: return v.na->i || v.na->j;
    }
    bad_type("could not convert '%s' to 'bool'", type_str(cpp_type_of(v)));
}

static val plain(val v)  // what an object is compared by

{
    if (v.t != T_NAT) return v;
    switch (v.na->type) {
    case R_UNIQUE:
    case R_SHARED: return v.na->a;
    case R_ATOMIC:
    case R_REFW: return follow(v.na->a);
    }
    return v;
}

int more_cmp(val a, val b) {
    val x = plain(a), y = plain(b);
    if ((IS(x, R_BIG) && !IS_FLT(y)) || (IS(y, R_BIG) && !IS_FLT(x))) return big_cmp(x, y);
    if (x.t != T_NAT || y.t != T_NAT) {
        if (IS(x, R_OPT)) return !x.na->a.t ? tag_is(y, N_nullopt) ? 0 : -1 : cmp_val(x.na->a, y);
        if (IS(y, R_OPT)) return !y.na->a.t ? 1 : cmp_val(x, y.na->a);
        if (x.t != T_NAT && y.t != T_NAT) return cmp_val(x, y);
        return text_cmp(x, y);
    }
    struct nat *p = x.na, *q = y.na;
    if (p->type == R_OPT || q->type == R_OPT) {
        val u = p->type == R_OPT ? p->a : NILV, w = q->type == R_OPT ? q->a : NILV;
        return !u.t || !w.t ? (u.t != T_NIL) - (w.t != T_NIL) : cmp_val(u, w);
    }
    if (p->type == R_VARIANT && q->type == R_VARIANT) return p->i != q->i ? p->i < q->i ? -1 : 1 : cmp_val(p->a, q->a);
    if (p->type == R_NONE && q->type == R_NONE) return p->j < q->j ? -1 : p->j > q->j;
    return text_cmp(x, y);
}

bool more_eq(val a, val b) {
    val x = plain(a), y = plain(b);
    if (x.t != T_NAT && y.t != T_NAT) return eq_val(x, y);
    if (IS(x, R_EXPECT) || IS(y, R_EXPECT)) {
        if (IS(x, R_EXPECT) && IS(y, R_EXPECT)) return x.na->i == y.na->i && (!x.na->a.t || eq_val(x.na->a, y.na->a));
        val e = IS(x, R_EXPECT) ? x : y, o = IS(x, R_EXPECT) ? y : x;
        return IS(o, R_UNEXP) ? !e.na->i && eq_val(e.na->a, o.na->a) : e.na->i && eq_val(e.na->a, o);
    }
    if (IS(x, R_EXC)) return IS(y, R_EXC) ? x.na->a.o == y.na->a.o : !x.na->a.t;
    if (none(x) || none(y)) return false;
    return more_cmp(x, y) == 0;
}

u64 more_hash(val v) {
    v = plain(v);
    if (v.t != T_NAT) return std_hash(v);
    if (v.na->type == R_NONE) return v.na->i == N_id ? (u64)v.na->j * 0x9E3779B97F4A7C15ull : (u64)-7777;
    if (v.na->type == R_OPT || v.na->type == R_VARIANT)
        return v.na->a.t ? std_hash(v.na->a) + (v.na->type == R_VARIANT ? (u64)v.na->i : 0) : (u64)-3333;
    if (v.na->type == R_TYPE) return std_hash(vstr(mangled(v.na->p)));
    if (v.na->type == R_PATH) return std_hash(v.na->a);
    if (v.na->type == R_BIG) return (u64)v.na->i * 0x9E3779B97F4A7C15ull ^ (u64)v.na->j;
    bad_type("use of deleted function 'std::hash<%s>::hash()'", type_str(cpp_type_of(v)));
}

val more_number(val v, struct type *t) {
    switch (v.na->type) {
    case R_ATOMIC:
    case R_REFW: return cpp_init(t, NULL, v.na->a);
    case R_BIG:
        if (t->k != TY_PRIM) return NOVAL;
        return t->tag == T_BOOL ? vbool(v.na->i || v.na->j)
            : t->tag >= T_F32   ? cast_num(vdbl(big_dbl(v)), t->tag)
                                : cast_num(vlong(v.na->i), t->tag);
    }
    return NOVAL;
}

int more_fits(val v, struct type *t) {
    if (t->k != TY_NAME) return IS(v, R_ATOMIC) || IS(v, R_REFW) ? 0 : IS(v, R_BIG) && t->k == TY_PRIM ? 120 : -1;
    int id = t->name->id, f;
    struct type *e = targ_of(t, 0);
    if (v.t == T_NAT && v.na->ty && v.na->ty->name == t->name) {  // the same template
        struct type *h = v.na->ty;
        if (hashed(h) == hashed(t)) return 0;
        if (t->dep || !t->narg) return 1;
        switch (id) {
        case N_unique_ptr:
        case N_shared_ptr:
        case N_weak_ptr: break;
        case N_optional: return e && v.na->a.t ? cpp_fit(v.na->a, e, NULL) >= 0 ? 500 : -1 : 500;
        case N_expected: return 500;
        case N_duration:
        case N_time_point: return text_fits(v, t);
        default: return -1;
        }
    }
    switch (id) {
    case N_unique_ptr:
    case N_shared_ptr:
    case N_weak_ptr:
        if (none(v) || (BRACE(v) && !v.a->n)) return 300;
        if (v.t == T_PTR) return -1;
        if (v.t != T_NAT || (v.na->type != R_UNIQUE && v.na->type != R_SHARED && v.na->type != R_WEAK)) return -1;
        if (id == N_unique_ptr     ? v.na->type != R_UNIQUE
                : id == N_weak_ptr ? v.na->type == R_UNIQUE
                                   : v.na->type == R_WEAK)
            return -1;
        if (!e || e->dep || none(v.na->a))
            return none(v.na->a) && e && !e->dep && e->c && v.na->ty->narg && v.na->ty->arg[0]->c &&
                    e->c != v.na->ty->arg[0]->c && part_off(cls_for(v.na->ty->arg[0], NULL), cls_for(e, NULL)) < 0
                ? -1
                : 500;
        f = v.na->a.t == T_PTR ? cpp_fit(v.na->a, e->k == TY_ARR ? mk_ptr(e->arg[0]) : mk_ptr(e), NULL) : 0;
        return f < 0 ? -1 : 500 + f;
    case N_optional:
        if (tag_is(v, N_nullopt)) return 200;
        if (BRACE(v) && !v.a->n) return 400;
        return !e || e->dep ? -1 : (f = cpp_fit(v, e, NULL)) >= 0 ? 600 + f : -1;
    case N_variant:
        for (int i = 0; i < t->narg; i++)
            if (!t->arg[i]->dep && alt_fits(v, t->arg[i]) >= 0) return 600;
        return -1;
    case N_any: return 900;
    case N_expected:
        if (IS(v, R_UNEXP)) return 200;
        return e && e->k != TY_VOID && !e->dep && (f = cpp_fit(v, e, NULL)) >= 0 ? 600 + f : -1;
    case N_function:
    case N_move_only_function: {
        if (none(v)) return 200;
        int want = e && e->k == TY_FN ? e->narg - 1 : -1;
        if (v.t == T_FUN) {
            struct func *g = v.f->fn;
            return g && want >= 0 && (want < g->nreq || (want > g->np && !g->vari)) ? -1 : 500;
        }
        if (v.t == T_OBJ) return has_method(v, intern("operator()", 10)) ? 500 : -1;
        return IS(v, R_REFW) || IS(v, R_TASK) ? 500 : -1;
    }
    case N_reference_wrapper: return v.t == T_NAT && v.na->type == R_REFW ? 0 : 300;
    case N_atomic: return v.t <= T_FLT ? 300 : -1;
    case N_monostate: return -1;
    case N___int128_t:
    case N___uint128_t: return IS_NUM(v) || v.t == T_BOOL || IS(v, R_BIG) ? 110 : -1;
    case N_exception_ptr: return none(v) ? 200 : IS(v, R_EXC) ? 0 : -1;
    }
    return text_fits(v, t);
}

bool more_oper(int op, val a, val b, val *r) {
    val x = follow(a), y = follow(b);
    if (IS(x, R_REFW) && !(op >= E_LT && op <= E_CMP3 && y.t == T_NAT)) {
        val u = x.na->a, w = IS(y, R_REFW) ? y.na->a : b;
        if (op == E_INCPRE || op == E_DECPRE || op == E_INCPOST || op == E_DECPOST || op >= 256 || op == E_NEG ||
            op == E_NOT)
            return false;
        return *r = cpp_oper2(op, u, w), true;
    }
    if (IS(y, R_REFW)) return *r = cpp_oper2(op, a, y.na->a), true;
    if (IS(x, R_ATOMIC)) {
        struct nat *o = x.na;
        val old = o->a;
        switch (op) {
        case E_INCPRE:
        case E_DECPRE: *r = atomic_op(o, op == E_INCPRE ? E_ADD : E_SUB, vint(1)); goto wrote;
        case E_INCPOST:
        case E_DECPOST: atomic_op(o, op == E_INCPOST ? E_ADD : E_SUB, vint(1)), *r = old; goto wrote;
        case E_ADD << 8:
        case E_SUB << 8:
        case E_BAND << 8:
        case E_BOR << 8:
        case E_BXOR << 8: *r = atomic_op(o, op >> 8, y); goto wrote;
        }
        *r = b.t == T_NIL && op >= E_NEG ? unary(op, old) : cpp_oper2(op, old, IS(y, R_ATOMIC) ? y.na->a : y);
        return true;
    wrote:
        if (o->b.t == T_REF) store(o->b, o->a);
        return true;
    }
    if (IS(y, R_ATOMIC)) return *r = cpp_oper2(op, x, y.na->a), true;
    if ((IS(x, R_BIG) || IS(y, R_BIG)) && big_oper(op, x, y, r)) return true;
    if (op == E_NOT && x.t == T_NAT) return *r = vbool(!std_truth(x)), true;
    if (op == E_INDEX && IS(x, R_UNIQUE)) return *r = cpp_deref(it_inc(x.na->a, to_i(y))), true;
    if (op == E_INDEX && IS(x, R_SHARED)) return *r = cpp_deref(it_inc(x.na->a, to_i(y))), true;
    if (text_oper(op, a, b, r)) return true;
    if (op >= E_LT && op <= E_CMP3 && (x.t == T_NAT || y.t == T_NAT || (x.t == T_FUN && none(y)))) {
        if (op == E_EQ || op == E_NE) return *r = vbool(more_eq(x, y) == (op == E_EQ)), true;
        if (IS(x, R_OPT) && x.na->a.t && y.t == T_NAT && y.na->type == R_OPT && y.na->a.t)
            return *r = cpp_oper2(op, x.na->a, y.na->a), true;
        int c = more_cmp(x, y);
        *r = op == E_LT  ? vbool(c < 0)
            : op == E_LE ? vbool(c <= 0)
            : op == E_GT ? vbool(c > 0)
            : op == E_GE ? vbool(c >= 0)
                         : compare(E_CMP3, vint(c), vint(0));
        return true;
    }
    if ((op == E_EQ || op == E_NE) && x.t == T_NIL && y.t == T_NIL) return *r = vbool(op == E_EQ), true;
    return false;
}

void more_text(struct str *o, val v) {
    if (text_out(o, v)) return;
    switch (v.na->type) {
    case R_BIG: big_text(o, v); return;
    case R_UNIQUE:
    case R_SHARED: std_text(o, v.na->a); return;
    case R_ATOMIC:
    case R_REFW: std_text(o, follow(v.na->a)); return;
    case R_NONE:
        if (v.na->i == N_id) {
            if (v.na->j < 0) str_fmt(o, "thread::id of a non-executing thread");
            else str_fmt(o, "%llu", 140000000000000ull + (unsigned long long)v.na->j * 8392704);
            return;
        }
    }
    bad_type("no match for 'operator<<' (operand types are 'std::ostream' and '%s')", type_str(cpp_type_of(v)));
}
