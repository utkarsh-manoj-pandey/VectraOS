// SPDX-License-Identifier: GPL-3.0-or-later
// Micro C++, part 5: containers, iterators and views. Sequences are arrays of core.c, maps and sets its trees and hash
// tables, std::list a chain of the same entries. An iterator is a pointer to an element or an entry; end() of a map is
// an entry of its own, "top".
#include "cpp.h"

extern bool sampling;
#define BRACE(v) ((v).t == T_ARR && (v).a->h.flag == A_BRACE)
static int tid(struct type *t) { return t && t->k == TY_NAME && !t->c && t->name ? t->name->id : 0; }

// ---- elements -----------------------------------------------------------------------------------
void misuse(const char *f, ...)  // what is undefined in C++ stops here with a reason

{
    char b[300], c[500];
    va_list ap;
    if (trying) leave(134);
    va_start(ap, f);
    vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    out_flush(), streams_flush();
    int n = snprintf(c, sizeof c, "%s:%d: %s\n", file_name, cur_line(), b);
    err_out(c, MIN(n, (int)sizeof c - 1));
    leave(134);
}

void drop_val(val v) {
    if (raii && v.t >= T_STR && v.t != T_REF && v.t != T_PTR && cpp_ends(v)) cpp_destroy(v);
}

bool loud_val(val v)  // can the program notice that it is copied or moved?

{
    switch (v.t) {
    case T_OBJ:
        if (CC(v.in->c)->loud) return true;
        for (int i = 0; i < v.in->c->nf; i++)
            if (v.in->f[i].t == T_OBJ && loud_val(v.in->f[i])) return true;
        return false;
    case T_ARR:
        if (v.a->h.ek || (v.a->h.flag != A_TUPLE && v.a->h.flag != A_ARRAY)) return false;
        for (u32 i = 0; i < v.a->n && i < 4; i++)
            if (loud_val(RAW(v.a)[i])) return true;
        return false;
    case T_NAT: return (v.na->type == R_OPT || v.na->type == R_VARIANT) && loud_val(v.na->a);
    }
    return false;
}

// a temporary value as T&&: it is moved and ends later
val arg_ref(val v) { return v.t >= T_STR && v.t != T_REF && v.t != T_PTR && loud_val(v) ? rv(ref_obj(v)) : v; }
val at_ref(struct arr *a, u32 i)  // element i; what a reference in the array refers to

{
    if (!a->h.ek && i < a->n && RAW(a)[i].t == T_REF) return RAW(a)[i];
    return ref_elem(a, i);
}

val lib_sample(struct type *t)  // an element for an expression of which only the type is wanted

{
    struct arr *a = arr_new(A_ARRAY, 0, 1);
    RAW(a)[0] = t ? zero_of(t) : vint(0);
    return ref_elem(a, 0);
}

static bool moves(val v)  // its move constructor is noexcept, or it cannot be copied

{
    if (v.t == T_OBJ) {
        struct ccls *c = CC(v.in->c);
        if (c->move && !c->move->deleted && c->move->body) return FN(c->move)->noexc || !c->copy || c->copy->deleted;
        if (c->copy && c->copy->body && !c->move) return false;
        for (int i = 0; i < v.in->c->nf; i++)
            if (v.in->f[i].t == T_OBJ && !moves(v.in->f[i])) return false;
    } else if (v.t == T_ARR && v.a->h.flag == A_TUPLE)
        for (u32 i = 0; i < v.a->n; i++)
            if (!v.a->h.ek && !moves(RAW(v.a)[i])) return false;
    return true;
}

void vgrow(struct arr *a, u32 n)  // the elements of a vector move into a bigger place: objects of the program notice it

{
    if (a->h.flag != A_LIST || a->h.ek || !a->n || (a->b && a->off + n <= a->cap) || !loud_val(RAW(a)[0])) return;
    u32 k = a->n;
    if (moves(RAW(a)[0]))
        for (u32 i = 0; i < k; i++) {
            val old = RAW(a)[i], v = cpp_moved(old);
            RAW(a)[i] = v;
            drop_val(old);
        }
    else {
        struct arr *t = arr_new(A_LIST, 0, k);
        for (u32 i = 0; i < k; i++) RAW(t)[i] = cpp_copy(RAW(a)[i]);
        for (u32 i = 0; i < k; i++) {
            val old = RAW(a)[i];
            RAW(a)[i] = RAW(t)[i];
            drop_val(old);
        }
    }
}

static val new_elem(struct arr *a, val v)  // a value for an element

{
    struct type *t = a->h.ek ? NULL : cpp_elem_type(a);
    if (a->h.ek) {
        val w = follow(v);
        if (LIKELY(w.t == a->h.ek)) return w;
        return cpp_init(prim(a->h.ek), NULL, v);
    }
    return t ? cpp_init(t, NULL, arg_ref(v)) : cpp_take(arg_ref(v));
}

void vpush(struct arr *a, val v) {
    v = new_elem(a, v);
    vgrow(a, a->n + 1);
    apush(a, v);
}

static void vinsert(struct arr *a, u32 i, val v) {
    if (!a->h.ek && a->n && loud_val(RAW(a)[0]) && i < a->n && a->off + a->n < a->cap) {
        val x = v;
        if (v.t == T_REF && !is_rv(v)) x = cpp_take(v);
        else if (v.t != T_REF && !loud_val(v)) x = new_elem(a, v);
        else if (v.t == T_REF) x = follow(v);
        apush(a, cpp_moved(RAW(a)[a->n - 1]));
        for (u32 j = a->n - 2; j > i; j--) cpp_assign(ref_elem(a, j), rv(ref_elem(a, j - 1)));
        cpp_assign(ref_elem(a, i), rv(ref_obj(x)));
        if (v.t == T_REF && !is_rv(v)) drop_val(x);
        return;
    }
    v = new_elem(a, v);
    vgrow(a, a->n + 1);
    ainsert(a, i, v);
}

void verase(struct arr *a, u32 i, u32 k) {
    if (!k) return;
    if (i + k > a->n) misuse("erase() behind the end of the container");
    if (!a->h.ek && loud_val(RAW(a)[0])) {
        for (u32 j = i; j + k < a->n; j++) cpp_assign(ref_elem(a, j), rv(ref_elem(a, j + k)));
        for (u32 j = a->n - k; j < a->n; j++) drop_val(RAW(a)[j]);
        a->n -= k, a->mod++;
        return;
    }
    if (raii && !a->h.ek)
        for (u32 j = i; j < i + k; j++) drop_val(RAW(a)[j]);
    adel(a, i, k);
}

static void vclear(struct arr *a) {
    if (raii && !a->h.ek)
        for (u32 j = 0; j < a->n; j++) drop_val(RAW(a)[j]);
    a->n = 0, a->off = 0, a->mod++;
}

// ---- functions that compare and count -----------------------------------------------------------
static val functor(struct fun *me, val *a, int n)  // std::less, std::plus …

{
    static const struct {
        int id, op;
    } ops[] = {
        { N_less, E_LT },
        { N_greater, E_GT },
        { N_less_equal, E_LE },
        { N_greater_equal, E_GE },
        { N_equal_to, E_EQ },
        { N_not_equal_to, E_NE },
        { N_plus, E_ADD },
        { N_minus, E_SUB },
        { N_multiplies, E_MUL },
        { N_divides, E_DIV },
        { N_modulus, E_MOD },
        { N_bit_and, E_BAND },
        { N_bit_or, E_BOR },
        { N_bit_xor, E_BXOR },
        { N_compare_three_way, E_CMP3 },
    };
    val r;
    if (n == 2)
        for (int i = 0; i < LEN(ops); i++)
            if (ops[i].id == me->m) return cpp_oper2(ops[i].op, a[0], a[1]);
    switch (me->m) {
    case N_logical_and: return vbool(truthy(follow(a[0])) && truthy(follow(a[1])));
    case N_logical_or: return vbool(truthy(follow(a[0])) || truthy(follow(a[1])));
    case N_logical_not: return vbool(!truthy(follow(a[0])));
    case N_negate: return cpp_oper(E_NEG, a[0], NILV, &r) ? r : unary(E_NEG, follow(a[0]));
    case N_bit_not: return unary(E_BNOT, follow(a[0]));
    case N_identity: return a[0];
    case N_hash: return vsize(std_hash(follow(a[0])));
    }
    bad_type("this function object was called with a wrong number of arguments");
}

val functor_new(int id) { return vobj(T_FUN, fun_nat(functor, id, NILV)); }

bool less_val(val cmp, val a, val b) {
    if (cmp.t == T_FUN && cmp.f->nat == functor) {
        if (cmp.f->m == N_less) return cmp_val(a, b) < 0;
        if (cmp.f->m == N_greater)
            return a.t == T_OBJ && b.t == T_OBJ ? truthy(follow(compare(E_GT, a, b))) : cmp_val(b, a) < 0;
    }
    return before(cmp, a, b);
}

int functor_id(val f) { return f.t == T_FUN && f.f->nat == functor ? f.f->m : 0; }
static struct fun **closures;  // what "decltype(lambda)" can be made of

void closure_seen(struct fun *f) {
    if (!closures) closures = mem(20000 * sizeof *closures);
    if (f->fn->id < 20000) closures[f->fn->id] = f;
}

val closure_like(struct type *t)  // something that can be called, of this type

{
    if (t->k == TY_FN && t->num >= 1000000) return functor_new((int)t->num - 1000000);
    if (t->k == TY_FN && t->num > 0)
        return closures && t->num < 20000 && closures[t->num] ? vobj(T_FUN, closures[t->num]) : NILV;
    if (t->k == TY_NAME) return zero_of(t);
    return NILV;
}

val cmp_of(struct type *t, int i) {
    if (i >= t->narg) return NILV;
    struct type *u = t->arg[i];
    switch (tid(u)) {
    case N_less:
    case N_hash:
    case N_equal_to:
    case N_allocator: return NILV;
    }
    if (u->k == TY_PTR || (u->k == TY_NAME && is_a(u, N_function))) return NILV;
    if (u->k == TY_FN) return closure_like(u);
    return cpp_make(u, NULL, NULL, 0, false);
}

// ---- iterators ----------------------------------------------------------------------------------
val ent_ref(struct ent *e, bool key) {
    return (key ? e->k : e->v).t == T_REF ? key ? e->k : e->v : (val){ .t = T_REF, .k = AT_ENT, .x = key, .e = e };
}

static val ent_it(struct map *m, struct ent *e)  // NULL: the end

{
    if (!e) e = m->top;
    return m->set || m->kind == M_LIST ? (val){ .t = T_PTR, .k = AT_ENT, .x = 1, .e = e }
                                       : (val){ .t = T_PTR, .k = AT_OBJ, .e = e };
}

static val elem_it(void *o, u32 i) { return (val){ .t = T_PTR, .k = AT_ELEM, .n = i, .o = o }; }
static bool on_ent(val v) { return v.t == T_PTR && v.o && v.k != AT_SLOT && v.o->kind == K_ENT; }
// a pointer to a single value: bit 0 of n says that "new" made it, the others count the steps from there
static int one_step(val v) { return (i32)v.n >> 1; }

struct type *iter_type(struct ent *e) {
    struct map *m = owner_of(e);
    struct type *t = m && m->ty ? std_member_type(m->ty, intern("value_type", 10), NULL) : NULL;
    return lib_type(0, "iterator", &t, t != NULL);
}

val more_get(val v), more_begin(val v, bool end);

static val wrap_it(int type, val a) {
    struct nat *n = nat_new(type);
    n->a = a;
    n->ty = lib_type(
        0, type == R_RITER ? "reverse_iterator" : "move_iterator", (struct type *[]){ decayed(cpp_type_of(a)) }, 1);
    return vobj(T_NAT, n);
}

static val slice_new(val a, val b)  // std::ranges::subrange

{
    struct nat *n = nat_new(R_SLICE);
    n->a = a, n->b = b;
    n->ty = lib_type(0, "subrange", (struct type *[]){ decayed(cpp_type_of(a)) }, 1);
    return vobj(T_NAT, n);
}

val subrange_new(val a, val b) { return slice_new(a, b); }
static void siter_read(struct nat *n)  // the next value of an istream_iterator

{
    if (n->i == 2) {
        int c = stream_peek(n->a.na);
        n->j = c < 0, n->b = mk(T_CHAR, (char)c);
        return;
    }
    struct arr *h = arr_new(A_ARRAY, 0, 1);
    val r;
    RAW(h)[0] = cpp_dflt(n->ty->arg[0], NULL);
    if (!cpp_oper(E_SHR, ref_obj(n->a), ref_elem(h, 0), &r)) bad_type("no match for 'operator>>'");
    n->j = !stream_ok(n->a.na), n->b = RAW(h)[0];
}

val it_get(val it) {
    it = follow(it);
    switch (it.t) {
    case T_PTR:
        if (UNLIKELY(sampling)) {
            if (!it.o) return lib_sample(NULL);
            if (it.k == AT_ELEM && it.o->kind == K_ARR && it.n >= it.a->n) return lib_sample(cpp_elem_type(it.a));
            if (it.k == AT_ELEM && it.o->kind == K_STR) return lib_sample(prim(T_CHAR));
            struct map *m = on_ent(it) ? owner_of(it.e) : NULL;
            if (m && m->top == it.e)
                return lib_sample(m->ty ? std_member_type(m->ty, intern("value_type", 10), NULL) : NULL);
        }
        if (it.k == AT_ELEM && it.o->kind == K_ARR) return it.n < it.a->n ? at_ref(it.a, it.n) : ref_elem(it.a, it.n);
        if (it.k == AT_ENT && it.e->k.t == T_REF && it.x) return it.e->k;
        if (it.k == AT_ENT && it.e->h.flag && (struct obj *)it.e->up[it.e->h.flag - 1] &&
            ((struct obj *)it.e->up[it.e->h.flag - 1])->kind == K_MAP)
            misuse("the end() of a container was dereferenced");
        return cpp_deref(it);
    case T_OBJ: return cpp_deref(it);
    case T_ARR: return at_ref(it.a, 0);
    case T_NAT:
        switch (it.na->type) {
        case R_RITER: return it_get(it_inc(it.na->a, -1));
        case R_MVITER: return rv(it_get(it.na->a));
        case R_INSERT: return it;
        case R_SITER: return it.na->i & 1 ? it : it.na->b;
        case R_RXIT: return it.na->b.t == T_NIL ? lib_sample(NULL) : ref_obj(it.na->b);
        }
        return more_get(it);
    }
    bad_type("no match for 'operator*' (operand type is '%s')", type_str(cpp_type_of(it)));
}

bool regex_step(struct nat *it);

val it_inc(val it, i64 n) {
    it = follow(it);
    switch (it.t) {
    case T_PTR:
        if (on_ent(it)) {
            struct ent *e = it.e;
            struct map *m = n < 0 || !e->next ? owner_of(e) : NULL;
            for (; n > 0; n--) {
                if (m && e == m->top) e = it.n && m->head ? m->head : e;  // before_begin() of a forward_list
                else {
                    if (!e->next && !m) m = owner_of(e);
                    e = e->next ? e->next : m->top;
                }
                it.n = 0;
            }
            for (; n < 0; n++) e = m && e == m->top ? m->tail ? m->tail : e : e->prev ? e->prev : e;
            it.e = e;
            return it;
        }
        it.n += it.k == AT_ELEM ? (u32)n : (u32)n * 2;
        return it;
    case T_ARR: return elem_it(it.o, (u32)n);
    case T_NAT: {
        if (it.na->type == R_INSERT || (it.na->type == R_SITER && (it.na->i & 1))) return it;
        struct nat *r = nat_new(it.na->type);
        struct obj h = r->h;
        *r = *it.na, r->h = h;
        if (r->type == R_RITER) r->a = it_inc(r->a, -n);
        else if (r->type == R_MVITER) r->a = it_inc(r->a, n);
        else if (r->type == R_SITER)
            for (; n > 0; n--) {
                if (r->i == 2) stream_getc(r->a.na);
                siter_read(r);
            }
        else if (r->type == R_RXIT)
            for (; n > 0; n--) regex_step(r);
        else bad_type("no match for 'operator++' (operand type is '%s')", type_str(cpp_type_of(it)));
        return vobj(T_NAT, r);
    }
    case T_OBJ: {
        val c = cpp_copy(it), r = ref_obj(c), x;
        if (n > 1 && has_method(it, intern("operator+=", 10)))
            return user_call(r, intern("operator+=", 10), (val[]){ vlong(n) }, 1), c;
        for (; n > 0; n--)
            if (!cpp_oper(E_INCPRE, r, NILV, &x)) break;
        for (; n < 0; n++)
            if (!cpp_oper(E_DECPRE, r, NILV, &x)) break;
        if (n)
            bad_type(
                "no match for 'operator%s' (operand type is '%s')", n > 0 ? "++" : "--", type_str(cpp_type_of(it)));
        return c;
    }
    }
    if (IS_NUM(it)) return arith(E_ADD, it, vint(n));
    bad_type("no match for 'operator++' (operand type is '%s')", type_str(cpp_type_of(it)));
}

bool it_eq(val a, val b) {
    val x = follow(a), y = follow(b), r;
    if (x.t == T_PTR && y.t == T_PTR) {
        if (x.k == AT_ELEM && y.k == AT_ELEM && x.o == y.o) return x.n == y.n;
        if (on_ent(x) && on_ent(y)) return x.e == y.e;
        if (x.o == y.o && x.k == y.k && x.k != AT_ELEM) return one_step(x) == one_step(y);
        return std_eq(x, y);
    }
    if (y.t == T_NAT && y.na->type == R_NONE && y.na->i == N_unreachable_sentinel) return false;
    if (x.t == T_NAT && y.t == T_NAT) {
        if (y.na->type == R_NONE) return x.na->j;
        if (x.na->type == R_SITER) return x.na->j == y.na->j && (x.na->j || x.na->a.o == y.na->a.o);
        if (x.na->type == R_RXIT) return x.na->j == y.na->j;
        if (x.na->type == y.na->type && (x.na->type == R_RITER || x.na->type == R_MVITER))
            return it_eq(x.na->a, y.na->a);
    }
    if (x.t == T_OBJ || y.t == T_OBJ) {
        if (cpp_oper(E_NE, x.t == T_OBJ ? ref_obj(x) : x, y.t == T_OBJ ? ref_obj(y) : y, &r)) return !truthy(follow(r));
        bad_type("no match for 'operator!=' (operand types are '%s' and '%s')", type_str(cpp_type_of(x)),
            type_str(cpp_type_of(y)));
    }
    return eq_val(x, y);
}

i64 it_diff(val a, val b)  // steps from a to b

{
    a = follow(a), b = follow(b);
    if (a.t == T_PTR && b.t == T_PTR && a.k == AT_ELEM && b.k == AT_ELEM) {
        if (a.o == b.o) return (i64)(i32)b.n - (i64)(i32)a.n;
        if (a.o->kind == K_ARR && b.o->kind == K_ARR && a.a->b == b.a->b)
            return ((i64)b.a->off + (i32)b.n) - ((i64)a.a->off + (i32)a.n);
    }
    if (a.t == T_NAT && b.t == T_NAT && a.na->type == R_RITER && b.na->type == R_RITER)
        return it_diff(b.na->a, a.na->a);
    if (a.t == T_PTR && b.t == T_PTR && !on_ent(a))
        return a.o == b.o ? one_step(b) - one_step(a) : ((i64)a.u - (i64)b.u) / -16;
    val r;
    if (a.t == T_OBJ && has_method(a, op_sym(E_SUB)) && cpp_oper(E_SUB, ref_obj(b), ref_obj(a), &r))
        return to_i(follow(r));
    if (IS_NUM(a) && IS_NUM(b)) return to_i(b) - to_i(a);
    i64 n = 0;
    for (; !it_eq(a, b); a = it_inc(a, 1)) n++;
    return n;
}

static val e_copy(val v, bool move)  // for a new owner

{
    if (v.t < T_STR || v.t == T_REF || v.t == T_PTR) return v;
    return move ? cpp_moved(v) : cpp_copy(v);
}

static val coll_nat(val x)  // an iterator with the same content

{
    struct nat *n = nat_new(x.na->type);
    struct obj h = n->h;
    *n = *x.na, n->h = h;
    return vobj(T_NAT, n);
}

bool is_range(val v) {
    v = follow(v);
    return v.t == T_ARR || v.t == T_STR || v.t == T_MAP || v.t == T_IT ||
        (v.t == T_NAT &&
            (v.na->type == R_SLICE || v.na->type == R_RITEM || v.na->type == R_DIR || v.na->type == R_MATCH ||
                v.na->type == R_PATH)) ||
        (v.t == T_OBJ && has_method(v, intern("begin", 5)));
}

static val edge(val v, bool end) {
    val o = follow(v);
    switch (o.t) {
    case T_ARR: return elem_it(o.a, end ? o.a->n : 0);
    case T_STR: return elem_it(o.s, end ? o.s->len : 0);
    case T_MAP: return ent_it(o.m, end ? NULL : o.m->head);
    case T_IT:
        if (!end || o.it->all.t != T_ARR) o.it->all = view_list(o);
        return elem_it(o.it->all.a, end ? o.it->all.a->n : 0);
    case T_OBJ: {
        struct sym *s = end ? intern("end", 3) : intern("begin", 5);
        val r = user_call(v.t == T_REF ? v : ref_obj(v), s, NULL, 0);
        if (r.t != T_TAGS) return cpp_take(r);
        if (pool_of(s)) {  // begin(x) next to the class
            struct node n = {
                .op = E_CALL, .s = s, .p = pool_of(s), .w = 1, .b = konst(v, 0), .slot = 1, .line = cur_line()
            };
            return cpp_take(pv(&n, F));
        }
        break;
    }
    case T_NAT:
        if (o.na->type == R_SLICE) return end ? o.na->b : o.na->a;
        return more_begin(v, end);
    case T_PTR:
        if (is_cstr(o)) return elem_it(o.o, end ? (u32)strlen(o.s->s + o.n) + o.n + 1 : o.n);
    }
    bad_type("'begin' was not declared in this scope; '%s' is no range", type_str(cpp_type_of(o)));
}

val it_begin(val v) { return edge(v, false); }
val it_end(val v) { return edge(v, true); }

bool arr_range(val a, val b, struct arr **r, u32 *from, u32 *to) {
    a = follow(a), b = follow(b);
    if (a.t != T_PTR || b.t != T_PTR || a.k != AT_ELEM || b.k != AT_ELEM || a.o != b.o || a.o->kind != K_ARR)
        return false;
    *r = a.a, *from = a.n, *to = b.n;
    return a.n <= b.n && b.n <= a.a->n;
}

static val insert_it(int how, val cont, val at) {
    struct nat *n = nat_new(R_INSERT);
    n->i = how, n->a = follow(cont), n->b = at;
    n->ty = lib_type(0,
        how == 0       ? "back_insert_iterator"
            : how == 1 ? "front_insert_iterator"
                       : "insert_iterator",
        (struct type *[]){ cpp_type_of(cont) }, 1);
    return vobj(T_NAT, n);
}

static val siter_make(struct type *t, int kind, val *a, int n) {
    struct nat *r = nat_new(R_SITER);
    r->i = kind, r->ty = t, r->j = 1;
    if (n) {
        r->a = follow(a[0]);
        if (r->a.t != T_NAT || r->a.na->type != R_STREAM) bad_type("a stream iterator needs a stream");
        r->j = 0;
        if (kind == 1) r->b = n > 1 ? follow(a[1]) : NILV;
        else if (kind != 3) siter_read(r);
    }
    return vobj(T_NAT, r);
}

// ---- a part of a container, for the algorithms --------------------------------------------------
void rng_of(struct rng *r, val first, val last) {
    first = follow(first), last = follow(last);
    if (first.t == T_ARR) first = elem_it(first.o, 0);
    // (istream_iterator<int>(in), {})
    if (BRACE(last) && !last.a->n) last = follow(cpp_make(cpp_type_of(first), NULL, NULL, 0, true));
    if (last.t == T_ARR) last = elem_it(last.o, 0);
    *r = (struct rng){ .first = first, .last = last };
    val a = first, b = last;
    if (a.t == T_NAT && b.t == T_NAT && a.na->type == R_RITER && b.na->type == R_RITER)
        a = last.na->a, b = first.na->a, r->rev = true;
    if (a.t == T_PTR && b.t == T_PTR && a.k == AT_ELEM && b.k == AT_ELEM && a.o->kind == K_ARR && b.o->kind == K_ARR &&
        (a.o != b.o || b.n > b.a->n || a.n > a.a->n)) {
        struct arr w;  // through several rows of an array of arrays
        val x = a, y = b;
        if (a.a->b == b.a->b && a.a->h.flag == A_ARRAY && b.a->h.flag == A_ARRAY && (beside(&x, &w) || x.n == w.n) &&
            (beside(&y, &w) || y.n == w.n)) {
            struct arr *all = aslice(a.a, 0, 0);
            all->off = 0, all->n = all->cap = w.cap;
            a = x, b = y, a.o = b.o = &all->h;
        }
    }
    if (a.t == T_PTR && b.t == T_PTR && a.k == AT_ELEM && b.k == AT_ELEM && a.o == b.o) {
        r->o = a.o, r->from = a.n, r->n = MAX((i64)(i32)b.n - (i64)(i32)a.n, 0);
        if (r->n && (u64)a.n + (u64)r->n > (a.o->kind == K_ARR ? a.a->n : a.s->len + 1))
            misuse("the range goes behind the end of the container");
        return;
    }
    r->rev = false;
    struct arr *l = r->refs = arr_new(A_LIST, 0, 0);
    if (on_ent(first) && on_ent(last)) {
        struct ent *e = first.e;
        if (e == owner_of(e)->top) e = last.e;
        for (; e && e != last.e; e = e->next) apush(l, first.k == AT_ENT ? ent_ref(e, true) : ref_obj(vobj(T_ENT, e)));
    } else
        for (val it = first; !it_eq(it, last); it = it_inc(it, 1)) apush(l, it_get(it));
    r->n = l->n;
}

void rng_all(struct rng *r, val v)  // everything in v

{
    val o = follow(v);
    if (o.t == T_IT) {
        *r = (struct rng){ .refs = view_list(o).a };
        o.it->all = vA(r->refs);
        r->first = elem_it(r->refs, 0), r->last = elem_it(r->refs, r->refs->n), r->n = r->refs->n;
        return;
    }
    val a = it_begin(v);
    rng_of(r, a, it_end(v));
}

static inline u32 rng_at(const struct rng *r, i64 i) {
    return r->rev ? (u32)(r->from + r->n - 1 - i) : (u32)(r->from + i);
}

val rng_ref(struct rng *r, i64 i) {
    if (r->refs) return RAW(r->refs)[i];
    u32 j = rng_at(r, i);
    if (r->o->kind == K_ARR) {
        struct arr *a = (struct arr *)r->o;
        if (!a->h.ek && RAW(a)[j].t == T_REF) return RAW(a)[j];
    }
    return ref_elem(r->o, j);
}

val rng_get(struct rng *r, i64 i) {
    if (r->refs) return follow(RAW(r->refs)[i]);
    u32 j = rng_at(r, i);
    if (r->o->kind == K_STR) return mk(T_CHAR, ((struct str *)r->o)->s[j]);
    val v = aget((struct arr *)r->o, j);
    return v.t == T_REF ? follow(v) : v;
}

void rng_put(struct rng *r, i64 i, val v)  // puts a value into the place of another one, without copying it

{
    val p = r->refs ? RAW(r->refs)[i] : ref_elem(r->o, rng_at(r, i));
    if (!r->refs && r->o->kind == K_ARR && !((struct arr *)r->o)->h.ek && RAW((struct arr *)r->o)[p.n].t == T_REF)
        p = RAW((struct arr *)r->o)[p.n];
    if (p.t != T_REF) return;
    switch (p.k) {
    case AT_SLOT: *p.p = v; break;
    case AT_ELEM:
        if (p.o->kind == K_ARR) aset(p.a, p.n, v);
        else store(p, v);
        break;
    case AT_ENT: *(p.x ? &p.e->k : &p.e->v) = v; break;
    default: cpp_assign(p, v);
    }
}

val rng_it(struct rng *r, i64 i) { return i == r->n ? r->last : it_inc(r->first, i); }

// ---- arrays: vector, deque, stack, queue, priority_queue, array, span, initializer_list ---------
static struct arr *arr_typed(int flag, struct type *t, struct type *et, u32 n) {
    struct arr *a = arr_new(flag, et && et->k == TY_PRIM ? et->tag : 0, n);
    a->ty = t;
    return a;
}

// new elements behind "from"; v NULL: with their first value
static void fill_new(struct arr *a, u32 from, struct type *et, const val *v) {
    if (a->h.ek && (!v || !a->n)) return;
    if (a->h.ek) {
        val w = new_elem(a, *v);
        for (u32 i = from; i < a->n; i++) aset(a, i, w);
        return;
    }
    if (!v) {
        for (u32 i = from; i < a->n; i++) {
            val x = cpp_dflt(et, NULL);
            RAW(a)[i] = x;
        }
        return;
    }
    val w = follow(*v);
    bool own = false;
    if (et && cpp_fit(*v, et, NULL) != 0) w = cpp_init(et, NULL, *v), own = true;  // converted once
    for (u32 i = from; i < a->n; i++) {
        val x =
            own && i + 1 == a->n && !loud_val(w) ? w : cpp_init(et, NULL, w.t < T_STR || w.t == T_PTR ? w : ref_obj(w));
        RAW(a)[i] = x;
    }
    if (own && loud_val(w)) cpp_temp(w);
}

static void append_rng(struct arr *a, struct rng *r) {
    if (!r->n) return;
    if (a->h.ek && !r->refs && !r->rev && r->o->kind == K_ARR && ((struct arr *)r->o)->h.ek == a->h.ek) {
        u32 at = a->n, w = tag_size[a->h.ek];
        struct arr *src = aslice((struct arr *)r->o, r->from, (u32)r->n);
        areserve(a, a->n + (u32)r->n);
        a->n += (u32)r->n, a->mod++;
        memmove((char *)adata(a) + at * w, adata(src), (size_t)r->n * w);
        return;
    }
    if (r->o == &a->h) {  // a part of itself
        struct arr *t = arr_new(A_LIST, 0, 0);
        for (i64 i = 0; i < r->n; i++) apush(t, cpp_copy(rng_get(r, i)));
        *r = (struct rng){ .o = &t->h, .n = t->n };
    }
    if (a->h.flag == A_LIST) vgrow(a, a->n + (u32)r->n), areserve(a, a->n + (u32)r->n);
    for (i64 i = 0; i < r->n; i++) {
        val v = new_elem(a, rng_ref(r, i));
        apush(a, v);
    }
}

static void turn(struct arr *a, u32 from, u32 mid)  // what was added behind the end moves in front of "from"

{
    if (from >= mid || mid >= a->n) return;
    struct arr *t = acopy(aslice(a, from, a->n - from));
    u32 k = a->n - mid, n = a->n - from;
    for (u32 i = 0; i < n; i++) {
        val v = aget(t, (i + mid - from) % n);
        aset(a, from + i, v);
    }
    (void)k;
}

static bool all_fit(val *a, int n, struct type *t) {
    for (int i = 0; i < n; i++) {
        val v = follow(a[i]);
        if (t->k == TY_PRIM && v.t == t->tag) continue;
        if (t->k == TY_PRIM ? !(v.t <= T_FLT && v.t != T_NIL) && !(v.t == T_OBJ && cpp_fit(a[i], t, NULL) >= 0) &&
                    !(BRACE(v) && v.a->n <= 1)
                            : cpp_fit(a[i], t, NULL) < 0)
            return false;
    }
    return true;
}

static struct type *of_elem(struct type *t, struct type *et)  // vector -> vector<int>

{
    return t->narg ? t : lib_type(0, t->name->s, &et, 1);
}

static struct type *it_value(val it) { return hashed(cpp_type_of(it_get(it))); }

static bool is_iter(val v) {
    v = follow(v);
    return (v.t == T_PTR && v.o) ||
        (v.t == T_NAT &&
            (v.na->type == R_RITER || v.na->type == R_SITER || v.na->type == R_MVITER || v.na->type == R_RXIT)) ||
        (v.t == T_OBJ && has_method(v, op_sym(E_DEREF)));
}

void heap_make(struct arr *a, val cmp), heap_push(struct arr *a, val cmp), heap_pop(struct arr *a, val cmp);

static val seq_make(struct type *t, int id, val *a, int n, bool braces) {
    int flag = id == N_vector    ? A_LIST
        : id == N_deque          ? A_DEQUE
        : id == N_stack          ? A_STACK
        : id == N_queue          ? A_QUEUE
        : id == N_priority_queue ? A_HEAP
                                 : A_ILIST;
    struct type *et = t->narg ? hashed(t->arg[0]) : NULL;
    val w = n ? follow(a[0]) : NILV;
    if (n == 1 && w.t == T_ARR && w.a->h.flag == flag &&
        (!et || (cpp_elem_type(w.a) && hashed(cpp_elem_type(w.a)) == et)))
        return cpp_take(a[0]);
    if (n && w.t == T_NAT && w.na->type == R_NONE && w.na->ty && w.na->i == N_from_range) {
        struct rng r;
        rng_all(&r, a[1]);
        if (!et) et = r.n ? hashed(cpp_type_of(rng_ref(&r, 0))) : prim(T_I32), t = of_elem(t, et);
        struct arr *x = arr_typed(flag, t, et, 0);
        append_rng(x, &r);
        return vA(x);
    }
    if (n && !braces && BRACE(w) && id != N_initializer_list)
        a = RAW(w.a), n = (int)w.a->n, braces = true, w = n ? follow(a[0]) : NILV;
    else if (n == 1 && BRACE(w) && id == N_initializer_list) a = RAW(w.a), n = (int)w.a->n;
    val cmp = NILV;
    if (id == N_priority_queue) {
        cmp = cmp_of(t, 2);
        if (n && !is_iter(a[0]) && !(braces && et && all_fit(a, n, et))) {  // (compare, container)
            struct arr *x = arr_typed(flag, t, et, 0);
            for (int i = 0; i < n; i++) {
                val v = follow(a[i]);
                if (v.t == T_ARR) {
                    struct rng r;
                    rng_all(&r, a[i]);
                    if (!et)
                        et = cpp_elem_type(v.a), x->ty = of_elem(t, et), arepack(x, et->k == TY_PRIM ? et->tag : 0);
                    append_rng(x, &r);
                } else cmp = cpp_take(a[i]);
            }
            x->cmp = cmp;
            heap_make(x, cmp);
            return vA(x);
        }
        if (n > 2) cmp = cpp_take(a[2]);
    }
    if (!et && n) {  // std::vector v{1, 2}
        if (w.t == T_ARR && n == 1) et = cpp_elem_type(w.a);
        else if (!braces && n >= 2 && is_iter(a[0])) et = it_value(a[0]);
        else if (!braces && n >= 2 && IS_NUM(w)) et = decayed(cpp_type_of(a[1]));
        else et = decayed(cpp_type_of(a[0]));
        t = of_elem(t, et);
    }
    if (!et) bad_type("class template argument deduction failed for '%s'", t->name->s);
    if (!t->narg) t = of_elem(t, et);
    struct arr *r = arr_typed(flag, t, et, 0);
    r->cmp = cmp;
    if (!n) return vA(r);
    if (id == N_initializer_list) {  // the values themselves
        areserve(r, (u32)n);
        for (int i = 0; i < n; i++) {
            val v = r->h.ek ? new_elem(r, a[i]) : cpp_init(et, NULL, a[i]);
            apush(r, raii ? cpp_own(v) : v);
        }
        return vA(r);
    }
    if (n == 1 && w.t == T_ARR && (id == N_stack || id == N_queue)) {  // from the container
        struct rng g;
        rng_all(&g, a[0]);
        append_rng(r, &g);
        return vA(r);
    }
    if (braces && all_fit(a, n, et)) {
        r->cap = (u32)n;
        areserve(r, (u32)n);
        if (raii && !r->h.ek)  // all elements of the list exist before the first one is copied
            for (int i = 0; i < n; i++) {
                val x = follow(a[i]);
                if ((x.t >= T_STR && x.t != T_PTR && loud_val(x)) || cpp_fit(a[i], et, NULL) == 0) continue;
                x = cpp_init(et, NULL, a[i]);
                if (loud_val(x)) cpp_temp(x);
                a[i] = x;
            }
        for (int i = 0; i < n; i++) {
            val v = a[i], x = follow(v);
            if (r->h.ek) v = new_elem(r, v);
            else if (x.t >= T_STR && x.t != T_PTR && loud_val(x) && cpp_fit(v, et, NULL) == 0) v = cpp_copy(x);
            else v = cpp_init(et, NULL, v);
            apush(r, v);
        }
        return vA(r);
    }
    if (n >= 2 && is_iter(a[0]) && !IS_NUM(follow(a[1]))) {
        struct rng g;
        rng_of(&g, a[0], a[1]);
        append_rng(r, &g);
        if (id == N_priority_queue) heap_make(r, cmp);
        return vA(r);
    }
    if (IS_NUM(w) || w.t == T_BOOL || (w.t == T_I32 && w.x)) {
        i64 k = to_i(w);
        if (k < 0 || k > 1ll << 31) throw_new("length_error", "cannot create std::vector larger than max_size()");
        if (sampling) k = MIN(k, 1);
        *r = *arr_typed(flag, t, et, (u32)k), r->h.kind = K_ARR;
        fill_new(r, 0, et, n > 1 ? &a[1] : NULL);
        return vA(r);
    }
    if (n >= 1 && w.t == T_NAT && w.na->ty && is_a(w.na->ty, N_allocator)) return vA(r);
    return NOVAL;
}

static int flat_count(struct type *t)  // numbers in an array of arrays

{
    if (is_a(t, N_array)) return (int)t->arg[1]->num * flat_count(t->arg[0]);
    if (t->k == TY_ARR) return (int)MAX(t->num, 1) * flat_count(t->arg[0]);
    return 1;
}

static val array_make(struct type *t, val *a, int n) {
    struct type *et = t->narg ? hashed(t->arg[0]) : NULL;
    i64 want = t->narg > 1 ? t->arg[1]->num : n;
    val w = n ? follow(a[0]) : NILV;
    if (n == 1 && w.t == T_ARR && w.a->h.flag == A_ARRAY && is_a(w.a->ty, N_array) && (!et || w.a->ty == hashed(t)))
        return cpp_take(a[0]);
    if (n == 1 && BRACE(w) &&
        !(et && want == 1 && et->k != TY_PRIM && cpp_fit(a[0], et, NULL) >= 0 &&
            !(w.a->n == 1 && cpp_fit(aget(w.a, 0), et, NULL) >= 0)))
        a = RAW(w.a), n = (int)w.a->n;
    if (!et) {
        if (!n) bad_type("class template argument deduction failed for 'array'");
        et = decayed(cpp_type_of(a[0])), want = n;
        t = lib_type(0, "array", (struct type *[]){ et, mk_num(vsize((u64)want)) }, 2);
    }
    struct arr *r = arr_typed(A_ARRAY, t, et, (u32)want);
    int k = 0;
    for (i64 i = 0; i < want; i++) {
        val v;
        // the inner brackets were left out
        if (k < n && (is_a(et, N_array) || et->k == TY_ARR) && follow(a[k]).t != T_ARR) {
            int m = MIN(n - k, flat_count(et));
            v = cpp_make(et, NULL, a + k, m, true), k += m;
        } else if (k < n) v = r->h.ek ? new_elem(r, a[k++]) : cpp_init(et, NULL, a[k++]);
        else if (r->h.ek) break;
        else v = cpp_dflt(et, NULL);
        aset(r, (u32)i, raii ? cpp_own(v) : v);
    }
    if (k < n) bad_type("too many initializers for '%s'", type_str(t));
    return vA(r);
}

static val tuple_of(struct type **t, val *a, int n, bool ispair)  // t NULL: what the values are

{
    struct arr *r = arr_new(A_TUPLE, 0, (u32)n);
    struct type *own[60];
    if (!n) r->ty = lib_type(0, "tuple", NULL, 0);
    for (int i = 0; i < n; i++) {
        val v = arg_ref(a[i]);
        if (!t) {
            val w = follow(v);
            own[i] = is_a(w.t == T_NAT ? w.na->ty : NULL, N_reference_wrapper) ? mk_ref(w.na->ty->arg[0], false)
                                                                               : decayed(cpp_type_of(v));
            v = own[i]->k == TY_REF ? w.na->a : cpp_init(NULL, NULL, v);
        } else v = cpp_init(t[i], NULL, v);
        RAW(r)[i] = raii ? cpp_own(v) : v;
    }
    if (n) r->ty = lib_type(0, ispair ? "pair" : "tuple", t ? t : own, n);
    return vA(r);
}

val tuple_new(val *a, int n) { return tuple_of(NULL, a, n, false); }
val pair_new(val a, val b) { return tuple_of(NULL, (val[]){ a, b }, 2, true); }

static val tuple_make(struct type *t, int id, val *a, int n) {
    val w = n ? follow(a[0]) : NILV;
    struct type *types[60];
    bool isp = id == N_pair;
    if (n == 1 && w.t == T_ARR && w.a->h.flag == A_TUPLE && (!t->narg || w.a->ty == hashed(t))) return cpp_take(a[0]);
    // from another pair
    if (n == 1 && (w.t == T_ENT || (w.t == T_ARR && (w.a->h.flag == A_TUPLE || BRACE(w)))) &&
        !(id == N_tuple && t->narg == 1 && !(w.t == T_ARR && w.a->n == 1))) {
        val x[60];
        bool move = is_rv(a[0]);
        n = w.t == T_ENT ? 2 : (int)w.a->n;
        for (int i = 0; i < n && i < 60; i++) {
            x[i] = w.t == T_ENT ? ent_ref(w.e, !i) : BRACE(w) ? RAW(w.a)[i] : at_ref(w.a, (u32)i);
            if (move && !BRACE(w)) x[i] = rv(x[i]);
        }
        return tuple_make(t, id, x, n);
    }
    if (n == 3 && w.t == T_NAT && w.na->type == R_NONE && w.na->i == N_piecewise_construct) {
        struct arr *x = follow(a[1]).a, *y = follow(a[2]).a, *r = arr_new(A_TUPLE, 0, 2);
        RAW(r)[0] = cpp_make(t->arg[0], NULL, x->n ? RAW(x) : NULL, (int)x->n, false);
        RAW(r)[1] = cpp_make(t->arg[1], NULL, y->n ? RAW(y) : NULL, (int)y->n, false);
        r->ty = hashed(t);
        return vA(r);
    }
    if (!t->narg) return tuple_of(NULL, a, n, isp);
    int m = t->narg;
    if (n && n != m)
        bad_type("no matching function for call to 'std::%s::%s' with %d arguments", type_str(t), t->name->s, n);
    for (int i = 0; i < m; i++) types[i] = t->arg[i];
    if (n) {
        val r = tuple_of(types, a, n, isp);
        r.a->ty = hashed(t);
        return r;
    }
    struct arr *r = arr_new(A_TUPLE, 0, (u32)m);
    for (int i = 0; i < m; i++) RAW(r)[i] = cpp_dflt(types[i], NULL);
    r->ty = hashed(t);
    return vA(r);
}

static val span_make(struct type *t, val *a, int n) {
    struct arr *r;
    u32 from = 0, k = 0;
    val w = n ? follow(a[0]) : NILV;
    struct arr *src = NULL;
    if (w.t == T_ARR) src = w.a, k = n > 1 ? (u32)to_i(a[1]) : src->n;
    else if (w.t == T_PTR && w.o && w.k == AT_ELEM && w.o->kind == K_ARR) {
        val e = follow(a[n - 1]);
        src = w.a, from = w.n, k = n < 2 ? src->n - from : e.t == T_PTR ? e.n - w.n : (u32)to_i(e);
    } else if (w.t == T_NAT || w.t == T_STR) src = NULL;
    if (n && !src) return NOVAL;
    struct type *et = src ? cpp_elem_type(src) : NULL;
    if (src) r = aslice(src, from, MIN(k, src->n - from));
    else r = arr_new(A_SPAN, t->narg && t->arg[0]->k == TY_PRIM ? t->arg[0]->tag : 0, 0);
    r->h.flag = A_SPAN, r->ty = t->narg ? hashed(t) : lib_type(0, "span", &et, et != NULL);
    return vA(r);
}

val cpp_slice(struct arr *a, u32 from, u32 n)  // a part of an array that belongs to somebody else

{
    struct arr *r = aslice(a, from, n);
    struct type *et = cpp_elem_type(a);
    if (!et && n) et = cpp_type_of(aget(r, 0));
    r->h.flag = A_SPAN, r->ty = lib_type(0, "span", &et, et != NULL);
    return vA(r);
}

static val bits_make(struct type *t, val *a, int n) {
    struct arr *r = arr_typed(A_BITS, t, NULL, 0);
    u32 k = (u32)t->arg[0]->num;
    val w = n ? follow(a[0]) : NILV;
    r = arr_new(A_BITS, T_BOOL, k), r->ty = hashed(t);
    if (w.t == T_ARR && w.a->h.flag == A_BITS) return cpp_take(a[0]);
    if (is_text(w)) {
        struct str *s = to_str(w);
        u32 from = n > 1 ? (u32)to_i(a[1]) : 0, len = MIN(n > 2 ? (u32)to_i(a[2]) : s->len, s->len - from);
        for (u32 i = 0; i < len; i++) {
            char c = s->s[from + len - 1 - i];
            if (c != '0' && c != '1') throw_new("invalid_argument", "bitset::_M_copy_from_ptr");
            if (i < k) aset(r, i, vbool(c == '1'));
        }
    } else if (n) {
        u64 u = (u64)to_i(w);
        for (u32 i = 0; i < k && i < 64; i++) aset(r, i, vbool(u >> i & 1));
    }
    return vA(r);
}

static val bits_method(val at, struct sym *s, val *a, int n) {
    struct arr *b = follow(at).a;
    u8 *d = adata(b);
    i64 i = n ? to_i(a[0]) : 0;
    u32 c = 0;
    if (n && (s->id == N_set || s->id == N_reset || s->id == N_flip || s->id == N_test) && (u64)i >= b->n)
        throw_new(
            "out_of_range", "bitset::%s: __position (which is %lld) >= _Nb (which is %u)", s->s, (long long)i, b->n);
    switch (s->id) {
    case N_set:
        if (n) d[i] = n > 1 ? truthy(follow(a[1])) : 1;
        else memset(d, 1, b->n);
        return at.t == T_REF ? at : ref_obj(at);
    case N_reset:
        if (n) d[i] = 0;
        else memset(d, 0, b->n);
        return at.t == T_REF ? at : ref_obj(at);
    case N_flip:
        if (n) d[i] ^= 1;
        else
            for (u32 j = 0; j < b->n; j++) d[j] ^= 1;
        return at.t == T_REF ? at : ref_obj(at);
    case N_test: return vbool(d[i]);
    case N_size: return vsize(b->n);
    case N_count:
    case N_any:
    case N_none:
    case N_all:
        for (u32 j = 0; j < b->n; j++) c += d[j];
        return s->id == N_count ? vsize(c) : vbool(s->id == N_any ? c > 0 : s->id == N_none ? !c : c == b->n);
    case N_to_ulong:
    case N_to_ullong: {
        u64 u = 0;
        for (u32 j = 0; j < b->n; j++) {
            if (d[j] && j >= 64) throw_new("overflow_error", "_Base_bitset::_M_do_to_ulong");
            if (d[j]) u |= 1ull << j;
        }
        return vsize(u);
    }
    case N_to_string: {
        struct str *o = str_room((int)b->n + 1);
        char zero = n ? (char)to_i(a[0]) : '0', one = n > 1 ? (char)to_i(a[1]) : '1';
        for (u32 j = b->n; j-- > 0;) str_add(o, d[j] ? &one : &zero, 1);
        return vS(o);
    }
    }
    return NOVAL;
}

static val erase_result(struct arr *a, u32 i) { return elem_it(a, i); }

static val arr_method(val at, struct sym *s, val *a, int n, struct node *site) {
    val o = follow(at), v;
    struct arr *b = o.a;
    struct type *et = cpp_elem_type(b);
    struct rng r;
    u32 i;
    bool move = is_rv(at);
    (void)site;
    switch (s->id) {
    case N_size: return vsize(b->n);
    case N_ssize: return vlong(b->n);
    case N_empty: return vbool(!b->n);
    case N_begin:
    case N_cbegin: return elem_it(b, 0);
    case N_end:
    case N_cend: return elem_it(b, b->n);
    case N_rbegin:
    case N_crbegin: return wrap_it(R_RITER, elem_it(b, b->n));
    case N_rend:
    case N_crend: return wrap_it(R_RITER, elem_it(b, 0));
    case N_data: return elem_it(b, 0);
    case N_max_size: return vsize(b->h.flag == A_ARRAY ? b->n : INT64_MAX / 4);
    case N_front:
    case N_back:
    case N_top:
        if (!b->n) {
            if (sampling) return lib_sample(et);
            misuse("%s() of an empty container", s->s);
        }
        v = at_ref(b, s->id == N_front || b->h.flag == A_HEAP ? 0 : b->n - 1);
        if (b->h.flag == A_HEAP) v = rset(v, rflags(v) | KONST);
        return move ? rv(v) : v;
    case N_at:
        if (sampling && !b->n) return lib_sample(et);
        if ((u64)to_i(a[0]) >= b->n) {
            if (b->h.flag == A_ARRAY)
                throw_new("out_of_range", "array::at: __n (which is %llu) >= _Nm (which is %u)",
                    (unsigned long long)to_i(a[0]), b->n);
            throw_new("out_of_range", "%s::_M_range_check: __n (which is %llu) >= this->size() (which is %u)",
                b->h.flag == A_DEQUE ? "deque" : "vector", (unsigned long long)to_i(a[0]), b->n);
        }
        v = at_ref(b, (u32)to_i(a[0]));
        return move ? rv(v) : v;
    case N_push_back:
    case N_push:
        vpush(b, a[0]);
        if (b->h.flag == A_HEAP) heap_push(b, b->cmp);
        return NILV;
    case N_emplace_back:
    case N_emplace:
        if (s->id == N_emplace && (b->h.flag == A_LIST || b->h.flag == A_DEQUE)) {
            i = follow(a[0]).n;
            v = cpp_make(et, NULL, a + 1, n - 1, false);
            if (i < b->n && loud_val(v)) cpp_temp(v);
            vinsert(b, i, v);
            return elem_it(b, i);
        }
        if (n == 1 && !b->h.ek && et && follow(a[0]).t == T_OBJ && cpp_fit(a[0], et, NULL) == 0)
            v = cpp_take(arg_ref(a[0]));
        else v = cpp_make(et, NULL, a, n, false);
        vgrow(b, b->n + 1);
        apush(b, raii ? cpp_own(v) : v);
        if (b->h.flag == A_HEAP) heap_push(b, b->cmp);
        return b->h.flag == A_HEAP ? NILV : ref_elem(b, b->n - 1);
    case N_push_front: afront(b, new_elem(b, a[0])); return NILV;
    case N_emplace_front: afront(b, cpp_make(et, NULL, a, n, false)); return ref_elem(b, 0);
    case N_pop_back:
        if (!b->n) misuse("pop_back() of an empty container");
        b->n--, b->mod++;
        if (raii && !b->h.ek) drop_val(RAW(b)[b->n]);
        return NILV;
    case N_pop_front:
        if (!b->n) misuse("pop_front() of an empty container");
        v = aget(b, 0);
        adel(b, 0, 1);
        drop_val(v);
        return NILV;
    case N_pop:
        if (!b->n) misuse("pop() of an empty container");
        if (b->h.flag == A_QUEUE) {
            v = aget(b, 0);
            adel(b, 0, 1);
        } else {
            if (b->h.flag == A_HEAP) heap_pop(b, b->cmp);
            v = aget(b, --b->n);
        }
        drop_val(v);
        return NILV;
    case N_clear: vclear(b); return NILV;
    case N_capacity: return vsize(b->b ? b->cap : 0);
    case N_reserve:
        i = (u32)to_i(a[0]);
        if (to_i(a[0]) < 0 || to_i(a[0]) > 1ll << 31) throw_new("length_error", "vector::reserve");
        if (i > (b->b ? b->cap : 0)) {
            vgrow(b, i), b->cap = b->b ? b->cap : 0;
            areserve(b, b->off + i);
        }
        return NILV;
    case N_shrink_to_fit:
        if (b->b && b->cap > b->n && b->h.flag == A_LIST) {
            struct arr *c = acopy(b);
            b->b = c->b, b->off = 0, b->cap = b->n;
        }
        return NILV;
    case N_resize:
        i = (u32)to_i(a[0]);
        if (to_i(a[0]) < 0 || to_i(a[0]) > 1ll << 31) throw_new("length_error", "vector::_M_default_append");
        if (i < b->n) {
            if (raii && !b->h.ek)
                for (u32 j = i; j < b->n; j++) drop_val(RAW(b)[j]);
            b->n = i, b->mod++;
        } else if (i > b->n) {
            u32 old = b->n;
            if (n > 1 && a[1].t == T_REF && a[1].k == AT_ELEM && a[1].o == &b->h) a[1] = cpp_copy(a[1]);
            // the new ones first, then the old ones move
            if (raii && !b->h.ek && old && b->h.flag == A_LIST && i > (b->b ? b->cap : 0)) {
                struct arr *x = arr_new(A_LIST, 0, i - old);
                fill_new(x, 0, et, n > 1 ? &a[1] : NULL);
                vgrow(b, i);
                areserve(b, MAX(i, old * 2));
                for (u32 j = 0; j < x->n; j++) apush(b, RAW(x)[j]);
                return NILV;
            }
            vgrow(b, i);
            if (b->b && b->off + i > b->cap) areserve(b, MAX(i, b->h.flag == A_LIST ? b->n * 2 : i));
            else areserve(b, i);
            if (b->h.ek)
                memset((char *)b->b->data + (size_t)(b->off + old) * tag_size[b->h.ek], 0,
                    (size_t)(i - old) * tag_size[b->h.ek]);
            b->n = i, b->mod++;
            fill_new(b, old, et, n > 1 ? &a[1] : NULL);
        }
        return NILV;
    case N_insert:
    case N_insert_range: {
        if (b->h.flag != A_LIST && b->h.flag != A_DEQUE) break;
        i = follow(a[0]).n;
        if (i > b->n) misuse("insert() at a place that is not in the container");
        u32 old = b->n;
        if (s->id == N_insert_range) rng_all(&r, a[1]), append_rng(b, &r);
        else if (n == 2 && !BRACE(follow(a[1]))) {
            if (a[1].t == T_REF && !is_rv(a[1]) && a[1].k == AT_ELEM && a[1].o == &b->h) a[1] = cpp_copy(follow(a[1]));
            vinsert(b, i, a[1]);
            return elem_it(b, i);
        } else if (n == 2) {
            struct arr *l = follow(a[1]).a;
            if (et && cpp_fit(a[1], et, NULL) >= 0 && !(l->n && cpp_fit(aget(l, 0), et, NULL) >= 0)) {
                vinsert(b, i, cpp_init(et, NULL, a[1]));
                return elem_it(b, i);
            }
            for (u32 j = 0; j < l->n; j++) vpush(b, aget(l, j));
        } else if (IS_NUM(follow(a[1]))) {
            val x = cpp_init(et, NULL, a[2]);
            for (i64 k = to_i(a[1]); k > 0; k--) vpush(b, x.t < T_STR ? x : lv(ref_obj(x)));
        } else rng_of(&r, a[1], a[2]), append_rng(b, &r);
        turn(b, i, old);
        return elem_it(b, i);
    }
    case N_append_range: rng_all(&r, a[0]), append_rng(b, &r); return NILV;
    case N_prepend_range: i = b->n, rng_all(&r, a[0]), append_rng(b, &r), turn(b, 0, i); return NILV;
    case N_push_range:
        rng_all(&r, a[0]);
        for (i64 k = 0; k < r.n; k++) {
            vpush(b, rng_ref(&r, k));
            if (b->h.flag == A_HEAP) heap_push(b, b->cmp);
        }
        return NILV;
    case N_erase:
        if (b->h.flag != A_LIST && b->h.flag != A_DEQUE) break;
        i = follow(a[0]).n;
        if (n > 1) verase(b, i, follow(a[1]).n - i);
        else {
            if (i >= b->n) misuse("erase(end())");
            verase(b, i, 1);
        }
        return erase_result(b, i);
    case N_assign:
    case N_assign_range: {
        struct arr *t = arr_typed(b->h.flag, b->ty, et, 0);
        if (s->id == N_assign_range) rng_all(&r, a[0]), append_rng(t, &r);
        else {
            v = seq_make(b->ty, b->h.flag == A_DEQUE ? N_deque : N_vector, a, n, false);
            if (v.t == T_TAGS) return v;
            t = v.a;
        }
        vclear(b);
        if (b->cap < t->n || !b->b) b->b = t->b, b->cap = t->cap, b->off = t->off, b->n = t->n;
        else {
            b->n = t->n;
            for (u32 j = 0; j < t->n; j++) aset(b, j, aget(t, j));
        }
        return NILV;
    }
    case N_fill:
        for (u32 j = 0; j < b->n; j++) cpp_assign(ref_elem(b, j), lv(a[0]));
        return NILV;
    case N_swap: {
        extern void swap_vals(val a, val b);
        swap_vals(at.t == T_REF ? at : ref_obj(at), a[0]);
        return NILV;
    }
    case N_first:
    case N_last:
    case N_subspan: {
        if (b->h.flag != A_SPAN) break;
        i64 k = n                ? to_i(a[0])
            : call_targ(site, 0) ? call_targ(site, 0)->num
                                 : 0,
            from = s->id == N_subspan ? k
            : s->id == N_last         ? b->n - k
                                      : 0;
        if (s->id == N_subspan) k = n > 1 ? to_i(a[1]) : call_targ(site, 1) ? call_targ(site, 1)->num : b->n - from;
        if (from < 0 || k < 0 || from + k > b->n) misuse("a part of a std::span that is not in it");
        v = vA(aslice(b, (u32)from, (u32)k));
        return v;
    }
    case N_size_bytes: return vsize((u64)b->n * (et ? (u64)type_size(et, &(int){ 0 }) : 1));
    case N_get_allocator: return more_make(lib_type(0, "allocator", NULL, 0), NULL, 0, false);
    case N_value_comp: return b->cmp;
    }
    return NOVAL;
}

// ---- std::list and std::forward_list ------------------------------------------------------------
static struct ent *list_link(struct map *m, struct ent *at, struct ent *e)  // e in front of at; NULL or top: at the end

{
    if (at == m->top) at = NULL;
    e->next = at, e->prev = at ? at->prev : m->tail;
    if (at) at->prev = e;
    else m->tail = e;
    if (e->prev) e->prev->next = e;
    else m->head = e;
    e->up[0] = m->top;
    m->n++, m->mod++;
    return e;
}

static struct ent *list_add(struct map *m, struct ent *at, val v) {
    struct ent *e = gc_new(K_ENT, sizeof *e + sizeof(struct ent *));
    e->h.flag = 1, e->k = v;
    return list_link(m, at, e);
}

static void list_cut(struct map *m, struct ent *e)  // e itself still knows where it was

{
    if (e->prev) e->prev->next = e->next;
    else m->head = e->next;
    if (e->next) e->next->prev = e->prev;
    else m->tail = e->prev;
    m->n--, m->mod++;
}

static struct type *key_type(struct map *m) { return m->ty && m->ty->narg ? m->ty->arg[0] : NULL; }
static struct type *val_type(struct map *m) { return m->ty && m->ty->narg > 1 && !m->set ? m->ty->arg[1] : NULL; }

static val list_elem(struct map *m, val v) {
    struct type *t = key_type(m);
    v = t ? cpp_init(t, NULL, arg_ref(v)) : cpp_take(arg_ref(v));
    return raii ? cpp_own(v) : v;
}

static void list_clear(struct map *m) {
    struct ent *e = m->head;
    m->n = 0, m->mod++, m->head = m->tail = NULL;
    if (raii)
        for (; e; e = e->next) drop_val(e->k);
}

static bool ent_less(val cmp, struct ent *a, struct ent *b) { return less_val(cmp, a->k, b->k); }

static void ent_sort(struct ent **v, struct ent **t, int n, val cmp) {
    if (n < 2) return;
    int h = n / 2, i = 0, j = h, k = 0;
    ent_sort(v, t, h, cmp), ent_sort(v + h, t, n - h, cmp);
    memcpy(t, v, (size_t)h * sizeof *v);
    while (i < h && j < n) v[k++] = ent_less(cmp, v[j], t[i]) ? v[j++] : t[i++];
    while (i < h) v[k++] = t[i++];
}

static val list_new(struct type *t) {
    struct map *m = map_new(M_LINKED, true);
    m->kind = M_LIST, m->ty = t;
    return vobj(T_MAP, m);
}

static val list_make(struct type *t, val *a, int n, bool braces) {
    val w = n ? follow(a[0]) : NILV;
    if (n == 1 && w.t == T_MAP && w.m->kind == M_LIST && (!t->narg || w.m->ty == hashed(t))) return cpp_take(a[0]);
    val s = seq_make(t->narg ? lib_type(0, "initializer_list", t->arg, 1) : lib_type(0, "initializer_list", NULL, 0),
        !braces && n && !BRACE(w) ? N_vector : N_initializer_list, a, n, braces);
    if (s.t == T_TAGS) return s;
    struct type *et = cpp_elem_type(s.a);
    val r = list_new(t->narg ? hashed(t) : lib_type(0, t->name->s, &et, 1));
    for (u32 i = 0; i < s.a->n; i++) list_add(r.m, NULL, aget(s.a, i));
    return r;
}

static val list_method(val at, struct sym *s, val *a, int n) {
    struct map *m = follow(at).m, *o;
    struct ent *e = n && on_ent(follow(a[0])) ? follow(a[0]).e : NULL, *f;
    struct type *et = key_type(m);
    val v, cmp;
    switch (s->id) {
    case N_front:
    case N_back:
        if (!m->n) {
            if (sampling) return lib_sample(et);
            misuse("%s() of an empty list", s->s);
        }
        return ent_ref(s->id == N_front ? m->head : m->tail, true);
    case N_push_back: list_add(m, NULL, list_elem(m, a[0])); return NILV;
    case N_push_front: list_add(m, m->head, list_elem(m, a[0])); return NILV;
    case N_emplace_back:
        v = cpp_make(et, NULL, a, n, false);
        return ent_ref(list_add(m, NULL, raii ? cpp_own(v) : v), true);
    case N_emplace_front:
        v = cpp_make(et, NULL, a, n, false);
        return ent_ref(list_add(m, m->head, raii ? cpp_own(v) : v), true);
    case N_pop_back:
    case N_pop_front:
        if (!m->n) misuse("%s() of an empty list", s->s);
        e = s->id == N_pop_back ? m->tail : m->head;
        list_cut(m, e), drop_val(e->k);
        return NILV;
    case N_clear: list_clear(m); return NILV;
    case N_before_begin:
    case N_cbefore_begin: v = ent_it(m, NULL), v.n = 1; return v;
    case N_emplace:
    case N_emplace_after:
        if (s->id == N_emplace_after) e = e == m->top ? m->head : e->next;
        v = cpp_make(et, NULL, a + 1, n - 1, false);
        return ent_it(m, list_add(m, e, raii ? cpp_own(v) : v));
    case N_insert:
    case N_insert_after: {
        if (s->id == N_insert_after) e = e == m->top ? m->head : e->next;
        struct arr *l = NULL;
        f = NULL;
        if (n == 2 && !BRACE(follow(a[1]))) return ent_it(m, list_add(m, e, list_elem(m, a[1])));
        v = seq_make(lib_type(0, "vector", m->ty->arg, 1), N_vector, a + 1, n - 1, n == 2);
        if (v.t == T_TAGS) return v;
        l = v.a;
        for (u32 i = 0; i < l->n; i++) {
            struct ent *x = list_add(m, e, aget(l, i));
            if (!f) f = x;
        }
        return ent_it(m, f ? f : e);
    }
    case N_erase:
    case N_erase_after:
        if (s->id == N_erase_after) {
            e = e == m->top ? m->head : e->next;
            f = n > 1 ? follow(a[1]).e : e ? e->next : NULL;
        } else f = n > 1 ? follow(a[1]).e : e->next;
        if (e == m->top && n == 1) misuse("erase(end())");
        if (f == m->top) f = NULL;
        while (e && e != f && e != m->top) {
            struct ent *next = e->next;
            list_cut(m, e), drop_val(e->k);
            e = next;
        }
        return ent_it(m, f);
    case N_remove:
    case N_remove_if: {
        u64 k = 0;
        v = s->id == N_remove ? cpp_copy(follow(a[0])) : a[0];
        for (e = m->head; e; e = f) {
            f = e->next;
            if (s->id == N_remove ? eq_val(e->k, follow(v)) : truthy(follow(fcall1(v, ent_ref(e, true)))))
                list_cut(m, e), drop_val(e->k), k++;
        }
        return vsize(k);
    }
    case N_unique: {
        u64 k = 0;
        for (e = m->head; e && e->next;) {
            f = e->next;
            if (n ? truthy(follow(fcall2(a[0], ent_ref(e, true), ent_ref(f, true)))) : eq_val(e->k, f->k))
                list_cut(m, f), drop_val(f->k), k++;
            else e = f;
        }
        return vsize(k);
    }
    case N_reverse:
        for (e = m->head; e; e = e->prev) f = e->next, e->next = e->prev, e->prev = f;
        f = m->head, m->head = m->tail, m->tail = f;
        return NILV;
    case N_sort: {
        if (m->n < 2) return NILV;
        struct buf *b = gc_new(K_BUF, sizeof *b + 2 * (size_t)m->n * sizeof(struct ent *));
        b->h.ek = B_PTRS, b->n = m->n * 2;
        struct ent **l = (struct ent **)b->data;
        u32 k = 0;
        for (e = m->head; e; e = e->next) l[k++] = e;
        ent_sort(l, l + k, (int)k, n ? follow(a[0]) : NILV);
        for (u32 i = 0; i < k; i++) l[i]->prev = i ? l[i - 1] : NULL, l[i]->next = i + 1 < k ? l[i + 1] : NULL;
        m->head = l[0], m->tail = l[k - 1];
        return NILV;
    }
    case N_merge:
        o = follow(a[0]).m, cmp = n > 1 ? follow(a[1]) : NILV;
        for (e = m->head; o->head;) {
            f = o->head;
            if (e && !ent_less(cmp, f, e)) {
                e = e->next;
                continue;
            }
            list_cut(o, f), list_link(m, e, f);
        }
        return NILV;
    case N_splice:
    case N_splice_after: {
        if (s->id == N_splice_after) e = e == m->top ? m->head : e->next;
        o = follow(a[1]).t == T_MAP ? follow(a[1]).m : NULL;
        if (!o) break;
        struct ent *x = n > 2 ? follow(a[2]).e : o->head, *end = n > 3 ? follow(a[3]).e : n > 2 ? x->next : NULL;
        if (s->id == N_splice_after && n > 2)
            x = x == o->top ? o->head : x->next, end = n > 3 ? end : x ? x->next : NULL;
        if (end == o->top) end = NULL;
        for (struct ent *next; x && x != end && x != o->top; x = next) {
            next = x->next;
            if (x == e) break;
            list_cut(o, x), list_link(m, e, x);
        }
        return NILV;
    }
    case N_resize: {
        u64 k = (u64)to_i(a[0]);
        while (m->n > k) e = m->tail, list_cut(m, e), drop_val(e->k);
        while (m->n < k) list_add(m, NULL, n > 1 ? list_elem(m, lv(a[1])) : cpp_dflt(et, NULL));
        return NILV;
    }
    case N_assign:
        v = list_make(m->ty, a, n, false);
        if (v.t == T_TAGS) return v;
        list_clear(m);
        for (e = v.m->head; e; e = f) f = e->next, list_link(m, NULL, e);
        return NILV;
    case N_append_range:
    case N_prepend_range:
    case N_assign_range:
    case N_insert_range: {
        struct rng r;
        rng_all(&r, a[n - 1]);
        if (s->id == N_assign_range) list_clear(m);
        f = s->id == N_prepend_range ? m->head : s->id == N_insert_range ? e : NULL;
        for (i64 i = 0; i < r.n; i++) list_add(m, f, list_elem(m, rng_ref(&r, i)));
        return NILV;
    }
    }
    return NOVAL;
}

// ---- maps and sets ------------------------------------------------------------------------------
static val as_key(struct map *m, val k)  // a key to look for

{
    struct type *t = key_type(m);
    val w = follow(k);
    if (!t) return w;
    if (t->k == TY_PRIM) {
        if (w.t != t->tag) return cpp_init(t, NULL, k);
        w.x = 0;
        return w;
    }
    if (w.t == T_STR && (is_a(t, N_string) || is_a(t, N_string_view))) return w;
    if (w.t == T_PTR && t->k == TY_PTR) return w;
    if (w.t >= T_STR && !BRACE(w) && cpp_type_of(w) == hashed(t)) return w;
    // std::less<> and the like
    if (m->cmp.t != T_NIL &&
        (w.t == T_OBJ ||
            (m->cmp.t == T_OBJ && has_method(m->cmp, intern("operator()", 10)) &&
                find_member(m->cmp.in->c, intern("is_transparent", 14)))) &&
        cpp_fit(k, t, NULL) < 0)
        return w;
    if (cpp_fit(k, t, NULL) < 0 && !BRACE(w)) return w;
    return follow(cpp_temp(cpp_init(t, NULL, k)));
}

static val own_key(struct map *m, val given, val k)  // … and one to keep

{
    val w = follow(given);
    if (k.t < T_STR || k.t == T_PTR) return k;
    if (k.o != w.o) return raii ? cpp_own(k) : k;  // it was converted: a value of its own
    (void)m;
    return cpp_take(arg_ref(given));
}

struct ent *map_at(struct map *m, val k, bool make) {
    val w = as_key(m, k);
    struct ent *e = map_find(m, w);
    if (e || !make) return e;
    w = own_key(m, k, w);
    struct type *vt = val_type(m);
    val v = vt ? cpp_dflt(vt, NULL) : NILV;
    return map_put(m, w, v, NULL);
}

static struct type *pair_of(struct map *m) {
    return m->ty && m->ty->narg > 1 ? lib_type(0, "pair", m->ty->arg, 2) : NULL;
}

static struct ent *map_insert(struct map *m, val x, bool *isnew)  // a pair, an entry of a map, or the key of a set

{
    struct ent *e;
    bool nw = false;
    if (!isnew) isnew = &nw;
    *isnew = false;
    if (m->set) {
        val k = as_key(m, x);
        if (!m->multi && (e = map_find(m, k)) != NULL) return e;
        k = own_key(m, x, k);
        return map_put(m, k, NILV, isnew);
    }
    val w = follow(x), k, v;
    if (!(w.t == T_ENT || (w.t == T_ARR && w.a->h.flag == A_TUPLE && w.a->n == 2)))
        x = cpp_temp(cpp_init(pair_of(m), NULL, x)), w = x;
    bool move = is_rv(x);
    if (w.t == T_ENT) k = ent_ref(w.e, true), v = ent_ref(w.e, false);
    else k = at_ref(w.a, 0), v = at_ref(w.a, 1);
    if (move) k = rv(k), v = rv(v);
    val key = as_key(m, k);
    if (!m->multi && (e = map_find(m, key)) != NULL) return e;
    key = key.t >= T_STR && key.t != T_PTR && key.o == follow(k).o ? cpp_take(k) : key;
    v = cpp_init(val_type(m), NULL, v);
    return map_put(m, key, v, isnew);
}

static void map_drop(struct map *m, struct ent *e) {
    map_del(m, e);
    if (raii) drop_val(e->v), drop_val(e->k);
}

static void map_empty(struct map *m) {
    if (raii && m->n) cpp_destroy(vobj(T_MAP, m));
    map_clear(m);
}

extern u32 cpp_buckets(u32 n);

static struct map *map_typed(struct type *t, int id) {
    bool hash =
             id == N_unordered_map || id == N_unordered_multimap || id == N_unordered_set || id == N_unordered_multiset,
         set =
             id == N_set || id == N_multiset || id == N_unordered_set || id == N_unordered_multiset || id == N_flat_set;
    struct map *m = map_new(hash ? M_HASH : M_TREE, set);
    m->ty = t,
    m->multi = id == N_multimap || id == N_multiset || id == N_unordered_multimap || id == N_unordered_multiset;
    int i = set ? 1 : 2;
    if (hash) m->dflt = cmp_of(t, i), m->cmp = cmp_of(t, i + 1);
    else m->cmp = cmp_of(t, i);
    return m;
}

static val map_make(struct type *t, int id, val *a, int n, bool braces) {
    val w = n ? follow(a[0]) : NILV;
    if (n == 1 && w.t == T_MAP && w.m->kind != M_LIST && (!t->narg || hashed(w.m->ty) == hashed(t)))
        return cpp_take(a[0]);
    if (n && !braces && BRACE(w)) {
        val r = map_make(t, id, RAW(w.a), (int)w.a->n, true);  // ({…}, compare)
        for (int i = 1; i < n; i++)
            if (!IS_NUM(follow(a[i]))) {
                struct map *m = map_typed(r.m->ty, id);
                *(m->kind == M_HASH && i <= 2 ? &m->dflt : &m->cmp) = cpp_take(a[i]);
                for (u32 k = 0; k < w.a->n; k++) map_insert(m, RAW(w.a)[k], NULL);
                r = vobj(T_MAP, m);
            }
        return r;
    }
    if (!t->narg && n) {  // the types come from the first element
        struct type *et = braces ? NULL : is_iter(a[0]) ? it_value(a[0]) : NULL, *l[2];
        bool set = id == N_set || id == N_multiset || id == N_unordered_set || id == N_unordered_multiset;
        if (braces) {
            val f = follow(a[0]);
            if (!set && BRACE(f) && f.a->n == 2)
                et = lib_type(0, "pair",
                    (struct type *[]){ decayed(cpp_type_of(aget(f.a, 0))), decayed(cpp_type_of(aget(f.a, 1))) }, 2);
            else et = decayed(cpp_type_of(a[0]));
        }
        if (!et) bad_type("class template argument deduction failed for '%s'", t->name->s);
        l[0] = set ? et : hashed(et->arg[0]), l[1] = set ? NULL : hashed(et->arg[1]);
        t = lib_type(0, t->name->s, l, set ? 1 : 2);
    }
    if (!t->narg) bad_type("class template argument deduction failed for '%s'", t->name->s);
    struct map *m = map_typed(t, id);
    val r = vobj(T_MAP, m);
    struct rng g = { 0 };
    if (braces) {
        if (m->kind == M_HASH && m->multi) m->want = cpp_buckets((u32)n);
        for (int i = 0; i < n; i++) map_insert(m, a[i], NULL);
        return r;
    }
    int k = 0;
    if (n && w.t == T_NAT && w.na->type == R_NONE && w.na->i == N_from_range) rng_all(&g, a[1]), k = 2;
    else if (n >= 2 && is_iter(a[0]) && !(w.t == T_OBJ && has_method(w, intern("operator()", 10))))
        rng_of(&g, a[0], a[1]), k = 2;
    for (; k < n; k++) {
        val f = follow(a[k]);
        if (IS_NUM(f)) {
            if (m->kind == M_HASH && to_i(f) > 0) map_room(m, m->want = cpp_buckets((u32)to_i(f)));
        } else if (f.t == T_NAT) continue;
        else if (m->kind == M_HASH && m->dflt.t == T_NIL && !(k == n - 1 && t->narg > (m->set ? 2 : 3) && n > 2))
            m->dflt = cpp_take(a[k]);
        else if (m->kind == M_HASH && k + 1 < n) m->dflt = cpp_take(a[k]);
        else m->cmp = cpp_take(a[k]);
    }
    if (m->kind == M_HASH && m->multi && g.n) m->want = cpp_buckets((u32)g.n);
    for (i64 i = 0; i < g.n; i++) map_insert(m, rng_ref(&g, i), NULL);
    return r;
}

static val node_new(struct map *m, struct ent *e)  // what extract() gives

{
    struct nat *n = nat_new(R_NODE);
    n->a = e ? vobj(T_ENT, e) : NILV, n->i = m->set, n->ty = lib_type(0, "node_type", NULL, 0);
    return vobj(T_NAT, n);
}

static val found(struct map *m, struct ent *e, bool isnew) { return pair(ent_it(m, e), vbool(isnew)); }

static val map_method(val at, struct sym *s, val *a, int n) {
    struct map *m = follow(at).m;
    struct ent *e, *f;
    bool nw = false;
    val v, k;
    switch (s->id) {
    case N_size: return vsize(m->n);
    case N_empty: return vbool(!m->n);
    case N_max_size: return vsize(INT64_MAX / 32);
    case N_begin:
    case N_cbegin: return ent_it(m, m->head);
    case N_end:
    case N_cend: return ent_it(m, NULL);
    case N_rbegin:
    case N_crbegin: return wrap_it(R_RITER, ent_it(m, NULL));
    case N_rend:
    case N_crend: return wrap_it(R_RITER, ent_it(m, m->head));
    case N_swap: {
        extern void swap_vals(val a, val b);
        swap_vals(at.t == T_REF ? at : ref_obj(at), a[0]);
        return NILV;
    }
    case N_get_allocator: return more_make(lib_type(0, "allocator", NULL, 0), NULL, 0, false);
    }
    if (m->kind == M_LIST) return list_method(at, s, a, n);
    if (sampling && !m->n && (s->id == N_at)) return lib_sample(val_type(m));
    switch (s->id) {
    case N_clear: map_empty(m); return NILV;
    case N_find: e = map_at(m, a[0], false); return ent_it(m, e);
    case N_contains: return vbool(map_at(m, a[0], false) != NULL);
    case N_count:
        k = as_key(m, a[0]);
        e = map_find(m, k);
        if (!e || !m->multi) return vsize(e != NULL);
        {
            u64 c = 0;
            for (; e &&
                (m->kind == M_TREE ? !less_val(m->cmp, k, e->k)
                        : m->cmp.t ? less_val(m->cmp, e->k, k)
                                   : eq_val(e->k, k));
                e = e->next)
                c++;
            return vsize(c);
        }
    case N_at:
        e = map_at(m, a[0], false);
        if (!e) throw_new("out_of_range", m->kind == M_HASH ? "unordered_map::at" : "map::at");
        v = ent_ref(e, false);
        return v;
    case N_lower_bound: return ent_it(m, m->kind == M_TREE ? map_bound(m, as_key(m, a[0]), false) : NULL);
    case N_upper_bound: return ent_it(m, m->kind == M_TREE ? map_bound(m, as_key(m, a[0]), true) : NULL);
    case N_equal_range:
        k = as_key(m, a[0]);
        if (m->kind == M_TREE) return pair(ent_it(m, map_bound(m, k, false)), ent_it(m, map_bound(m, k, true)));
        for (f = e = map_find(m, k); f && (m->cmp.t ? less_val(m->cmp, f->k, k) : eq_val(f->k, k)); f = f->next) {}
        return pair(ent_it(m, e), ent_it(m, e ? f : NULL));
    case N_insert:
    case N_insert_range: {
        val w = n ? follow(a[0]) : NILV;
        struct rng r;
        if (w.t == T_NAT && w.na->type == R_NODE) {
            if (w.na->a.t == T_NIL) return m->multi ? ent_it(m, NULL) : found(m, NULL, false);
            e = w.na->a.e;
            if (!m->multi && (f = map_find(m, e->k)) != NULL) return found(m, f, false);
            f = map_put(m, e->k, e->v, &nw), w.na->a = NILV;
            return m->multi ? ent_it(m, f) : found(m, f, nw);
        }
        if (s->id == N_insert_range) rng_all(&r, a[0]);
        else if (n == 1 && BRACE(w) &&
            !(!m->set && w.a->n == 2 && !BRACE(follow(aget(w.a, 0))) &&
                cpp_fit(aget(w.a, 0), key_type(m), NULL) >= 0) &&
            !(m->set && cpp_fit(a[0], key_type(m), NULL) >= 0 &&
                !(w.a->n && cpp_fit(aget(w.a, 0), key_type(m), NULL) >= 0))) {
            for (u32 i = 0; i < w.a->n; i++) map_insert(m, RAW(w.a)[i], NULL);
            return NILV;
        } else if (n == 2 && is_iter(a[0]) && is_iter(a[1]) &&
            !(m->set && key_type(m)->k == TY_PTR && cpp_fit(a[1], key_type(m), NULL) >= 0 && on_ent(w)))
            rng_of(&r, a[0], a[1]);
        else {
            e = map_insert(m, a[n - 1], &nw);  // (hint, value)
            return n == 1 && !m->multi ? found(m, e, nw) : ent_it(m, e);
        }
        for (i64 i = 0; i < r.n; i++) map_insert(m, rng_ref(&r, i), NULL);
        return NILV;
    }
    case N_emplace_hint:
        a++, n--;
        e = NULL;
        goto emplace;
    case N_emplace:
        e = NULL;
    emplace:
        {
            val key, x = NILV;
            bool piece = !m->set && n == 3 && follow(a[0]).t == T_NAT && follow(a[0]).na->i == N_piecewise_construct;
            if (m->set) {
                key = n == 1 ? as_key(m, a[0]) : cpp_make(key_type(m), NULL, a, n, false);
                if (!m->multi && (e = map_find(m, key)) != NULL) {
                    if (n != 1) drop_val(key);
                } else {
                    if (n == 1) key = own_key(m, a[0], key);
                    e = map_put(m, key, NILV, &nw);
                }
            } else if (n == 1) e = map_insert(m, a[0], &nw);
            else {
                if (piece) {
                    struct arr *p = follow(a[1]).a;
                    key = cpp_make(key_type(m), NULL, p->n ? RAW(p) : NULL, (int)p->n, false);
                } else key = as_key(m, a[0]);
                if (!m->multi && (e = map_find(m, key)) != NULL) goto have;
                if (!piece) key = own_key(m, a[0], key);
                if (piece) {
                    struct arr *p = follow(a[2]).a;
                    x = cpp_make(val_type(m), NULL, p->n ? RAW(p) : NULL, (int)p->n, false);
                } else x = cpp_init(val_type(m), NULL, arg_ref(a[1]));
                e = map_put(m, raii ? cpp_own(key) : key, raii ? cpp_own(x) : x, &nw);
            }
        have:
            return s->id == N_emplace_hint || m->multi ? ent_it(m, e) : found(m, e, nw);
        }
    case N_try_emplace:
    case N_insert_or_assign: {
        int h = n && on_ent(follow(a[0])) && key_type(m)->k != TY_PTR ? 1 : 0;
        a += h, n -= h;
        k = as_key(m, a[0]);
        e = map_find(m, k);
        if (e) {
            if (s->id == N_insert_or_assign) cpp_assign(ent_ref(e, false), a[1]);
        } else {
            k = own_key(m, a[0], k);
            v = s->id == N_insert_or_assign ? cpp_init(val_type(m), NULL, arg_ref(a[1]))
                                            : cpp_make(val_type(m), NULL, a + 1, n - 1, false);
            e = map_put(m, k, raii ? cpp_own(v) : v, &nw);
        }
        return h ? ent_it(m, e) : found(m, e, nw);
    }
    case N_erase: {
        val w = follow(a[0]);
        if (on_ent(w) && !(key_type(m)->k == TY_PTR && owner_of(w.e) != m)) {
            f = n > 1 ? follow(a[1]).e : w.e->next;
            if (f == m->top) f = NULL;
            if (w.e == m->top && n == 1) misuse("erase(end())");
            for (e = w.e; e && e != f && e != m->top;) {
                struct ent *next = e->next;
                map_drop(m, e);
                e = next;
            }
            return ent_it(m, f);
        }
        k = as_key(m, a[0]);
        u64 c = 0;
        if (k.t >= T_STR && m->multi) k = cpp_copy(k);
        while ((e = map_find(m, k)) != NULL) {
            map_drop(m, e), c++;
            if (!m->multi) break;
        }
        return vsize(c);
    }
    case N_extract:
        e = on_ent(follow(a[0])) ? follow(a[0]).e : map_at(m, a[0], false);
        if (e) map_del(m, e);
        return node_new(m, e);
    case N_merge: {
        struct map *o = follow(a[0]).m;
        for (e = o->head; e; e = f) {
            f = e->next;
            if (!m->multi && map_find(m, e->k)) continue;
            map_del(o, e);
            map_put(m, e->k, e->v, NULL);
        }
        return NILV;
    }
    case N_key_comp: return m->cmp.t ? m->cmp : functor_new(N_less);
    case N_value_comp: return m->cmp.t ? m->cmp : functor_new(N_less);
    case N_key_eq: return m->cmp.t ? m->cmp : functor_new(N_equal_to);
    case N_hash_function: return m->dflt.t ? m->dflt : functor_new(N_hash);
    case N_bucket_count: return vsize(m->nb ? m->nb : 1);
    case N_max_bucket_count: return vsize(INT64_MAX / 16);
    case N_bucket: return vsize(cpp_hash(m, as_key(m, a[0])) % (m->nb ? m->nb : 1));
    case N_bucket_size: {
        u64 c = 0;
        for (e = m->head; e; e = e->next) c += e->hash % m->nb == (u64)to_i(a[0]);
        return vsize(c);
    }
    case N_load_factor: return (val){ .t = T_F32, .d = (float)m->n / (float)(m->nb ? m->nb : 1) };
    case N_max_load_factor: return n ? NILV : (val){ .t = T_F32, .d = 1 };
    case N_reserve:
    case N_rehash: {
        u32 w = cpp_buckets(MAX((u32)to_i(a[0]), m->n + (s->id == N_reserve ? 1 : 0)));
        if (w != m->nb) map_room(m, m->want = w);
        return NILV;
    }
    }
    return NOVAL;
}

// ---- views --------------------------------------------------------------------------------------
enum { V_CUR, V_ZIP, V_PROD, V_JOINW, V_SPLIT, V_CHUNKBY, V_ADJ, V_ISTREAM };
val cpp_view_of(val v)  // everything in v, one after the other, by reference

{
    val o = follow(v);
    struct iter *it;
    if (o.t == T_IT) return o;
    if (o.t == T_ARR) {
        it = iter_new(I_ARR, o, NILV), it->mode = IT_REF;
        return vI(it);
    }
    if (o.t == T_MAP) return vI(iter_new(I_MAP, o, NILV));
    val b = it_begin(v);
    it = iter_new(I_CPP, b, NILV), it->mode = V_CUR, it->x = it_end(v);
    return vI(it);
}

val view_list(val v) {
    val o = follow(v), x;
    if (o.t == T_ARR) return o;
    struct arr *r = arr_new(A_LIST, 0, 0);
    val it = vI(iter_copy(cpp_view_of(v).it));
    while (iter_next(it.it, &x)) {
        if (r->n > 50000000) misuse("this view has no end");
        apush(r, x);
    }
    if (r->n && !r->ty) r->ty = lib_type(0, "vector", (struct type *[]){ hashed(cpp_type_of(aget(r, 0))) }, 1);
    return vA(r);
}

static bool cpp_view_part(struct iter *it, val *v)  // split and chunk_by: src is a subrange

{
    struct rng r;
    rng_of(&r, it->src.na->a, it->src.na->b);
    if (it->step || (it->mode == V_CHUNKBY && it->i >= r.n) || !r.n) return false;
    i64 i = it->i, from = i;
    if (it->mode == V_CHUNKBY) {
        for (i++; i < r.n && truthy(follow(fcall2(it->fn, rng_ref(&r, i - 1), rng_ref(&r, i)))); i++) {}
        it->i = i;
        *v = slice_new(rng_it(&r, from), rng_it(&r, i));
        return true;
    }
    val d = follow(it->fn);
    struct rng p = { 0 };
    if (d.t >= T_STR && is_range(d)) rng_all(&p, d);
    else if (is_cstr(d))
        p = (struct rng){ // with the zero behind it, as in C++
            .o = d.o,
            .from = d.n,
            .n = strlen(d.s->s + d.n) + 1
        };
    i64 k = p.n;
    for (; i < r.n; i++) {
        if (!p.o && !p.refs) {
            if (eq_val(rng_get(&r, i), d)) break;
            continue;
        }
        if (!k && i == from) continue;
        i64 j = 0;
        while (j < k && i + j < r.n && eq_val(rng_get(&r, i + j), rng_get(&p, j))) j++;
        if (j == k) break;
    }
    if (i >= r.n) it->step = 1;
    it->i = i + (p.o || p.refs ? k : 1);
    *v = slice_new(rng_it(&r, from), rng_it(&r, MIN(i, r.n)));
    return true;
}

bool cpp_view_next(struct iter *it, val *v) {
    val a;
    switch (it->mode) {
    case V_CUR:
        if (it_eq(it->src, it->x)) return false;
        *v = it_get(it->src);
        it->src = it_inc(it->src, 1);
        return true;
    case V_ZIP: {
        struct arr *l = it->src.a, *r = arr_new(A_TUPLE, 0, l->n);
        if (!l->n) return false;
        for (u32 i = 0; i < l->n; i++) {
            if (!iter_next(RAW(l)[i].it, &a)) return false;
            RAW(r)[i] = a;
        }
        *v = it->fn.t ? fcall(it->fn, RAW(r), (int)l->n) : vA(r);
        return true;
    }
    case V_PROD: {
        struct arr *l = it->src.a, *x = it->x.a, *c = it->fn.a;
        u32 n = l->n;
        if (!it->i) {
            for (u32 i = 0; i < n; i++)
                if (!iter_next(RAW(x)[i].it, &RAW(c)[i])) return false;
            it->i = 1;
        } else {
            u32 i = n;
            while (i-- > 0) {
                if (iter_next(RAW(x)[i].it, &RAW(c)[i])) break;
                if (!i) return false;
                RAW(x)[i] = vI(iter_copy(RAW(l)[i].it));
                iter_next(RAW(x)[i].it, &RAW(c)[i]);
            }
        }
        *v = vA(acopy(c));
        return true;
    }
    case V_JOINW:
        for (;;) {
            if (it->peek.t == T_IT) {
                if (iter_next(it->peek.it, v)) return true;
                it->peek = NILV;
            }
            if (it->x.t == T_IT) {
                if (iter_next(it->x.it, v)) return true;
                it->x = NILV;
            }
            if (!iter_next(it->src.it, &a)) return false;
            it->x = vI(iter_copy(cpp_view_of(a).it));
            if (it->i++) {
                val d = follow(it->fn);
                if (is_cstr(d)) d = vS(to_str(d));
                if (!is_range(d)) return *v = d, true;
                it->peek = vI(iter_copy(cpp_view_of(d).it));
            }
        }
    case V_SPLIT:
    case V_CHUNKBY: return cpp_view_part(it, v);
    case V_ADJ: {
        if (it->i + it->step > it->src.a->n) return false;
        struct arr *r = arr_new(A_TUPLE, 0, (u32)it->step);
        for (i64 i = 0; i < it->step; i++) RAW(r)[i] = at_ref(it->src.a, (u32)(it->i + i));
        it->i++;
        *v = it->fn.t ? fcall(it->fn, RAW(r), (int)it->step) : vA(r);
        return true;
    }
    case V_ISTREAM: {
        struct arr *h = arr_new(A_ARRAY, 0, 1);
        val r;
        RAW(h)[0] = cpp_copy(it->x);
        if (!cpp_oper(E_SHR, ref_obj(it->src), ref_elem(h, 0), &r) || !stream_ok(it->src.na)) return false;
        *v = ref_elem(h, 0);
        return true;
    }
    }
    return false;
}

static val copy_iters(val l) {
    struct arr *r = arr_new(A_LIST, 0, l.a->n);
    for (u32 i = 0; i < l.a->n; i++) RAW(r)[i] = vI(iter_copy(RAW(l.a)[i].it));
    return vA(r);
}

void cpp_view_copy(struct iter *it) {
    if (it->mode == V_ZIP) it->src = copy_iters(it->src);
    else if (it->mode == V_PROD) it->x = copy_iters(it->x), it->fn = vA(acopy(it->fn.a));
}

i64 cpp_view_len(struct iter *it) {
    if (it->mode == V_CUR && follow(it->src).t == T_PTR && !on_ent(follow(it->src))) return it_diff(it->src, it->x);
    if (it->mode == V_ADJ) return MAX((i64)it->src.a->n - it->i - it->step + 1, 0);
    if (it->mode == V_ZIP) {
        i64 n = -1;
        for (u32 i = 0; i < it->src.a->n; i++) {
            i64 k = iter_len(RAW(it->src.a)[i].it);
            if (k >= 0 && (n < 0 || k < n)) n = k;
        }
        return n;
    }
    return -1;
}

static val nth(struct fun *me, val *a, int n)  // std::views::keys and values

{
    val w = follow(a[0]), r;
    (void)n;
    if (w.t == T_ENT) return ent_ref(w.e, me->m == 0);
    if (w.t == T_ARR && (u32)me->m < w.a->n) return r = at_ref(w.a, (u32)me->m), a[0].t == T_REF ? r : follow(r);
    bad_type("this element has no part %d", me->m);
}

static val new_iter(int kind, val src, val fn, i64 n, i64 step) {
    struct iter *it = iter_new(kind, src, fn);
    if (n >= 0) it->n = n;
    it->step = step;
    return vI(it);
}

static val cpp_iter(int mode, val src, val fn, i64 step) {
    struct iter *it = iter_new(I_CPP, src, fn);
    it->mode = (u8)mode, it->step = step;
    return vI(it);
}

static val apply_view(int id, val r, val *a, int n, struct node *site)  // r | std::views::id(a…)

{
    val f = n ? cpp_take(a[0]) : NILV, w = follow(r);
    i64 k = n && IS_NUM(f) ? to_i(f) : 0;
    struct type *t = call_targ(site, 0);
    if (w.t != T_REF && r.t != T_REF && raii) cpp_own(w);
#define SRC cpp_view_of(r)
    switch (id) {
    case N_all:
    case N_common:
    case N_as_const: return SRC;
    case N_filter: return new_iter(I_FILTER, SRC, f, -1, 0);
    case N_transform: return new_iter(I_MAPF, SRC, f, -1, 0);
    case N_take: return new_iter(I_TAKE, SRC, NILV, k, 0);
    case N_drop: return new_iter(I_SKIP, SRC, NILV, k, 0);
    case N_take_while: return new_iter(I_TAKEW, SRC, f, -1, 0);
    case N_drop_while: return new_iter(I_SKIPW, SRC, f, -1, 0);
    case N_reverse: return new_iter(I_REV, SRC, NILV, -1, 0);
    case N_keys:
    case N_values: return new_iter(I_MAPF, SRC, vobj(T_FUN, fun_nat(nth, id == N_values, NILV)), -1, 0);
    case N_elements: return new_iter(I_MAPF, SRC, vobj(T_FUN, fun_nat(nth, t ? (int)t->num : 0, NILV)), -1, 0);
    case N_enumerate: return new_iter(I_ENUM, SRC, NILV, -1, 0);
    case N_join: return new_iter(I_FLAT, SRC, NILV, -1, 0);
    case N_join_with: return cpp_iter(V_JOINW, SRC, f, 0);
    case N_as_rvalue: {
        struct arr *l = view_list(r).a, *q = arr_new(A_LIST, 0, 0);
        for (u32 i = 0; i < l->n; i++) apush(q, rv(at_ref(l, i)));
        return cpp_view_of(vA(q));
    }
    case N_stride: return new_iter(I_STEP, SRC, NILV, -1, MAX(k, 1));
    case N_chunk:
    case N_slide: {
        val l = view_list(r);
        if (k <= 0) misuse("std::views::%s needs a number above 0", id == N_chunk ? "chunk" : "slide");
        return new_iter(id == N_chunk ? I_CHUNK : I_WINDOW, l, NILV, l.a->n, k);
    }
    case N_adjacent:
    case N_pairwise:
    case N_adjacent_transform:
    case N_pairwise_transform:
        return cpp_iter(V_ADJ, view_list(r), f, id == N_pairwise || id == N_pairwise_transform || !t ? 2 : t->num);
    case N_split:
    case N_lazy_split:
    case N_chunk_by: {
        if (w.t == T_IT) w = r = view_list(w);
        val b = it_begin(r);
        return cpp_iter(id == N_chunk_by ? V_CHUNKBY : V_SPLIT, slice_new(b, it_end(r)), f, 0);
    }
    }
    bad_type("std::views::%s is not supported by Micro C++", site && site->s ? site->s->s : "…");
}

static val fill_from(struct type *t, val range)  // std::ranges::to<T>(range)

{
    struct rng r;
    rng_all(&r, range);
    if (t->k == TY_NAME && t->c) return cpp_make(t, NULL, (val[]){ r.first, r.last }, 2, false);
    int id = t->name->id;
    if (id == N_string) {
        struct str *o = str_room((int)r.n + 1);
        for (i64 i = 0; i < r.n; i++) {
            char c = (char)to_i(rng_get(&r, i));
            str_add(o, &c, 1);
        }
        return vS(o);
    }
    if (!r.n && !t->narg)
        t = lib_type(
            0, t->name->s, (struct type *[]){ prim(T_I32), prim(T_I32) }, id == N_map || id == N_unordered_map ? 2 : 1);
    // to<vector<vector<int>>>
    if (r.n && t->narg && t->arg[0]->k == TY_NAME && !t->arg[0]->c && is_range(rng_ref(&r, 0)) &&
        cpp_fit(rng_ref(&r, 0), t->arg[0], NULL) < 0) {
        struct arr *l = arr_new(A_LIST, 0, 0);
        for (i64 i = 0; i < r.n; i++) apush(l, fill_from(t->arg[0], rng_ref(&r, i)));
        r = (struct rng){ .o = &l->h, .n = l->n, .first = elem_it(l, 0), .last = elem_it(l, l->n) };
    }
    val a[2] = { r.first, r.last };
    if (r.refs) a[0] = elem_it(r.refs, 0), a[1] = elem_it(r.refs, r.refs->n);
    if (!t->narg && r.n) {  // to<std::vector>()
        struct type *et = hashed(cpp_type_of(rng_ref(&r, 0)));
        if (id == N_map || id == N_unordered_map || id == N_multimap)
            t = lib_type(
                0, t->name->s, (struct type *[]){ hashed(bare_type(et->arg[0])), hashed(bare_type(et->arg[1])) }, 2);
        else {
            if (et->k == TY_NAME && !et->c && et->name->id == N_tuple)  // the references become values
                for (int i = 0; i < et->narg; i++)
                    if (et->arg[i]->k == TY_REF) {
                        struct type *l[60];
                        for (int j = 0; j < et->narg; j++) l[j] = hashed(bare_type(et->arg[j]));
                        et = lib_type(0, "tuple", l, et->narg);
                        break;
                    }
            t = lib_type(0, t->name->s, &et, 1);
        }
    }
    val v = coll_make(t, a, 2, false);
    if (v.t == T_TAGS) bad_type("std::ranges::to<%s> is not supported by Micro C++", type_str(t));
    return v;
}

static val pipe_new(int id, val *a, int n, struct node *site)  // std::views::filter(f) without a range

{
    struct nat *v = nat_new(R_VIEW);
    struct arr *l = arr_new(A_LIST, 0, 0);
    for (int i = 0; i < n; i++) apush(l, cpp_take(a[i]));
    v->i = id, v->a = vA(l), v->p = site, v->ty = lib_type(0, "view_adaptor", NULL, 0);
    if (id == N_to) v->b = (val){ .t = T_TYPE, .ty = call_targ(site, 0) };
    return vobj(T_NAT, v);
}

static val pipe_run(val range, struct nat *v) {
    if (v->b.t == T_NAT) return pipe_run(pipe_run(range, v->a.na), v->b.na);  // f | g
    if (v->i == N_to) return fill_from(v->b.ty, range);
    struct arr *l = v->a.a;
    return apply_view((int)v->i, range, l->n ? RAW(l) : NULL, (int)l->n, v->p);
}

static val as_pipe(val f)  // the adaptor that f is, or NIL

{
    if (f.t == T_NAT && f.na->type == R_VIEW) return f;
    if (f.t == T_FUN && f.f->nat && f.f->self.t == T_I32 && f.f->self.i == SP_VIEWS)
        return pipe_new(f.f->m, NULL, 0, (struct node *)f.f->iface);
    return NILV;
}

val view_call(int id, val *a, int n, struct node *site)  // std::views::id(…)

{
    int want = 0;
    val w = n ? follow(a[0]) : NILV;
    struct type *t = call_targ(site, 0);
    switch (id) {
    case N_iota: {
        val e = n > 1 ? follow(a[1]) : NILV;
        if (!IS_NUM(w)) {  // iterators
            struct arr *l = arr_new(A_LIST, 0, 0);
            for (val i = w; !it_eq(i, e); i = it_inc(i, 1)) apush(l, i);
            return cpp_view_of(vA(l));
        }
        struct iter *it = iter_new(I_RANGE, NILV, NILV);
        it->x = mk(w.t, 0), it->i = to_i(w), it->n = n > 1 ? to_i(e) : INT64_MAX;
        return vI(it);
    }
    case N_single: {
        struct iter *it = iter_new(I_ONCE, NILV, NILV);
        it->x = cpp_take(a[0]);
        return vI(it);
    }
    case N_empty: return cpp_view_of(vA(arr_typed(A_LIST, lib_type(0, "vector", &t, t != NULL), t, 0)));
    case N_repeat: {
        struct iter *it = iter_new(I_REPEAT, NILV, NILV);
        it->x = cpp_take(a[0]);
        return n > 1 ? new_iter(I_TAKE, vI(it), NILV, to_i(a[1]), 0) : vI(it);
    }
    case N_istream: {
        val r = cpp_iter(V_ISTREAM, w, NILV, 0);
        r.it->x = cpp_dflt(t ? t : prim(T_I32), NULL);
        return r;
    }
    case N_counted: {
        struct arr *l = arr_new(A_LIST, 0, 0);
        for (i64 i = 0; i < to_i(a[1]); i++) apush(l, it_get(it_inc(w, i)));
        return cpp_view_of(vA(l));
    }
    case N_zip:
    case N_zip_transform:
    case N_cartesian_product: {
        struct arr *l = arr_new(A_LIST, 0, 0);
        for (int i = id == N_zip_transform; i < n; i++) apush(l, vI(iter_copy(cpp_view_of(a[i]).it)));
        val r = cpp_iter(
            id == N_cartesian_product ? V_PROD : V_ZIP, vA(l), id == N_zip_transform ? cpp_take(a[0]) : NILV, 0);
        if (id == N_cartesian_product) r.it->x = copy_iters(vA(l)), r.it->fn = vA(arr_new(A_TUPLE, 0, l->n));
        return r;
    }
    case N_concat: {
        val r = cpp_view_of(a[0]);
        for (int i = 1; i < n; i++) {
            r = new_iter(I_CHAIN, r, NILV, -1, 0);
            r.it->x = cpp_view_of(a[i]);
        }
        return r;
    }
    case N_filter:
    case N_transform:
    case N_take:
    case N_drop:
    case N_take_while:
    case N_drop_while:
    case N_join_with:
    case N_split:
    case N_lazy_split:
    case N_chunk:
    case N_chunk_by:
    case N_slide:
    case N_stride:
    case N_adjacent_transform:
    case N_pairwise_transform: want = 1; break;
    }
    if (n > want) return apply_view(id, a[0], a + 1, n - 1, site);
    return pipe_new(id, a, n, site);
}

// ---- everything together ------------------------------------------------------------------------
val coll_make(struct type *t, val *a, int n, bool braces) {
    int id = tid(t);
    val w = n ? follow(a[0]) : NILV;
    switch (id) {
    case N_vector:
    case N_deque:
    case N_stack:
    case N_queue:
    case N_priority_queue:
    case N_initializer_list: return seq_make(t, id, a, n, braces);
    case N_array: return array_make(t, a, n);
    case N_list:
    case N_forward_list: return list_make(t, a, n, braces);
    case N_map:
    case N_multimap:
    case N_set:
    case N_multiset:
    case N_unordered_map:
    case N_unordered_multimap:
    case N_unordered_set:
    case N_unordered_multiset:
    case N_flat_map:
    case N_flat_set: return map_make(t, id, a, n, braces);
    case N_pair:
    case N_tuple: return tuple_make(t, id, a, n);
    case N_span: return span_make(t, a, n);
    case N_bitset: return bits_make(t, a, n);
    case N_iterator:
        if (n && w.t == T_NAT && w.na->type == R_RITER) return w;
        return n ? w : (val){ .t = T_PTR, .k = AT_SLOT };
    case N_reverse_iterator:
        return n && w.t == T_NAT && w.na->type == R_RITER ? w
                                                          : wrap_it(R_RITER, n ? w : (val){ .t = T_PTR, .k = AT_SLOT });
    case N_move_iterator: return n && w.t == T_NAT && w.na->type == R_MVITER ? w : wrap_it(R_MVITER, w);
    case N_istream_iterator:
    case N_ostream_iterator:
    case N_istreambuf_iterator:
    case N_ostreambuf_iterator:
        if (n == 1 && w.t == T_NAT && w.na->type == R_SITER) return cpp_take(a[0]);
        return siter_make(t,
            id == N_istream_iterator          ? 0
                : id == N_ostream_iterator    ? 1
                : id == N_istreambuf_iterator ? 2
                                              : 3,
            a, n);
    case N_back_insert_iterator: return w.t == T_NAT && w.na->type == R_INSERT ? w : insert_it(0, w, NILV);
    case N_front_insert_iterator: return w.t == T_NAT && w.na->type == R_INSERT ? w : insert_it(1, w, NILV);
    case N_insert_iterator: return n > 1 ? insert_it(2, w, follow(a[1])) : w;
    case N_subrange: return n > 1 ? slice_new(w, follow(a[1])) : slice_new(it_begin(a[0]), it_end(a[0]));
    case N_less:
    case N_greater:
    case N_less_equal:
    case N_greater_equal:
    case N_equal_to:
    case N_not_equal_to:
    case N_plus:
    case N_minus:
    case N_multiplies:
    case N_divides:
    case N_modulus:
    case N_negate:
    case N_logical_and:
    case N_logical_or:
    case N_logical_not:
    case N_bit_and:
    case N_bit_or:
    case N_bit_xor:
    case N_bit_not:
    case N_identity: return functor_new(id);
    }
    if (t->k == TY_NAME && !strcmp(t->name->s, "view") && n) return cpp_take(a[0]);
    return NOVAL;
}

val coll_method(val at, struct sym *s, val *a, int n, struct node *site) {
    val o = follow(at);
    switch (o.t) {
    case T_ARR:
        if (o.a->h.flag == A_BITS) return bits_method(at, s, a, n);
        if (o.a->h.flag == A_TUPLE) {
            if (s->id == N_swap) {
                extern void swap_vals(val a, val b);
                swap_vals(at, a[0]);
                return NILV;
            }
            return s->id == N_size ? vsize(o.a->n) : NOVAL;
        }
        return arr_method(at, s, a, n, site);
    case T_MAP: return map_method(at, s, a, n);
    case T_IT: {
        val l;
        switch (s->id) {
        case N_begin:
        case N_cbegin: return it_begin(o);
        case N_end:
        case N_cend: return it_end(o);
        case N_size: {
            i64 k = iter_len(iter_copy(o.it));
            return vsize(k >= 0 ? (u64)k : view_list(o).a->n);
        }
        case N_empty: return vbool(!iter_next(iter_copy(o.it), &l));
        case N_front:
            if (iter_next(iter_copy(o.it), &l)) return l;
            if (sampling) return lib_sample(NULL);
            misuse("front() of an empty view");
        case N_base: return cpp_take(o);
        case N_back:
        case N_rbegin:
        case N_rend:
        case N_data: return arr_method(view_list(o), s, a, n, site);
        }
        break;
    }
    }
    return NOVAL;
}

val coll_attr(val o, struct sym *s) {
    val w = follow(o);
    int i = -1;
    switch (s->id) {
    case N_first:
    case N_min:
    case N_in:
    case N_in1:
    case N_begin: i = 0; break;
    case N_second:
    case N_max:
    case N_out:
    case N_in2:
    case N_fun:
    case N_end: i = 1; break;
    case N_third: i = 2; break;
    // of what format_to_n gives
    case N_size:
        if (w.t == T_ARR && w.a->n == 2) i = 1;
        break;
    case N_npos:
        if (w.t == T_STR) return vsize(UINT64_MAX);
        break;
    }
    if (i < 0) return NOVAL;
    if (w.t == T_ENT && i < 2) return ent_ref(w.e, !i);
    if (w.t == T_NAT && w.na->type == R_SLICE && i < 2) return i ? w.na->b : w.na->a;
    if (w.t == T_ARR && w.a->h.flag == A_TUPLE && (u32)i < w.a->n) return at_ref(w.a, (u32)i);
    return NOVAL;
}

val cpp_nat_method(val at, struct sym *s, val *a, int n)  // iterators, subranges and nodes

{
    struct nat *o = follow(at).na;
    (void)n;
    switch (o->type) {
    case R_RITER:
    case R_MVITER:
        if (s->id == N_base) return o->a;
        break;
    case R_SLICE: {
        struct rng r;
        switch (s->id) {
        case N_begin:
        case N_cbegin: return o->a;
        case N_end:
        case N_cend: return o->b;
        case N_empty: return vbool(it_eq(o->a, o->b));
        case N_size: return vsize((u64)it_diff(o->a, o->b));
        case N_front: return it_get(o->a);
        case N_back: return it_get(it_inc(o->b, -1));
        case N_data: return o->a;
        case N_next: return slice_new(it_inc(o->a, n ? to_i(a[0]) : 1), o->b);
        case N_rbegin:
        case N_rend: rng_of(&r, o->a, o->b); return wrap_it(R_RITER, s->id == N_rbegin ? o->b : o->a);
        }
        break;
    }
    case R_NODE:
        switch (s->id) {
        case N_empty: return vbool(o->a.t == T_NIL);
        case N_key:
        case N_value: return ent_ref(o->a.e, true);
        case N_mapped: return ent_ref(o->a.e, false);
        }
        break;
    }
    return NOVAL;
}

val coll_copy(val v, bool move) {
    switch (v.t) {
    case T_ARR: {
        struct arr *a = v.a, *r;
        if (a->h.flag == A_SPAN || a->h.flag == A_ILIST) {
            r = aslice(a, 0, a->n), r->ty = a->ty;
            return vA(r);
        }
        if (move && a->h.flag != A_ARRAY && a->h.flag != A_TUPLE && a->h.flag != A_BITS) {
            r = arr_new(a->h.flag, a->h.ek, 0);
            r->b = a->b, r->off = a->off, r->cap = a->cap, r->n = a->n, r->ty = a->ty, r->cmp = a->cmp;
            a->b = NULL, a->off = a->cap = a->n = 0, a->mod++;
            return vA(r);
        }
        r = acopy(a);
        if (!a->h.ek)
            for (u32 i = 0; i < a->n; i++) {
                val x = RAW(a)[i];
                if (x.t >= T_STR && x.t != T_REF && x.t != T_PTR && x.t != T_TYPE)
                    x = move ? cpp_moved(x) : cpp_copy(x), RAW(r)[i] = x;
            }
        if (a->ty && a->ty->k == TY_ARR) one_block(r);
        return vA(r);
    }
    case T_MAP: {
        struct map *m = v.m, *r;
        if (move) {
            r = map_new(m->kind == M_LIST ? M_LINKED : m->kind, m->set);
            r->kind = m->kind, r->ty = m->ty, r->multi = m->multi, r->cmp = m->cmp, r->dflt = m->dflt;
            struct ent *top = r->top;
            r->top = m->top, r->head = m->head, r->tail = m->tail, r->n = m->n, r->nb = m->nb, r->b = m->b,
            r->want = m->want;
            m->top = top, m->head = m->tail = NULL, m->n = m->nb = m->want = 0, m->b = NULL, m->mod++;
            r->top->up[r->top->h.flag - 1] = (struct ent *)r, m->top->up[m->top->h.flag - 1] = (struct ent *)m;
            return vobj(T_MAP, r);
        }
        if (m->kind == M_LIST) {
            val l = list_new(m->ty);
            for (struct ent *e = m->head; e; e = e->next) list_add(l.m, NULL, cpp_copy(e->k));
            return l;
        }
        r = map_copy(m);
        for (struct ent *e = r->head; e; e = e->next) {
            if (e->k.t >= T_STR) e->k = cpp_copy(e->k);
            if (e->v.t >= T_STR) e->v = cpp_copy(e->v);
        }
        return vobj(T_MAP, r);
    }
    case T_ENT: {  // auto p = *it
        val r = pair(e_copy(v.e->k, false), e_copy(v.e->v, move));
        r.a->ty = std_type_of(v);
        return r;
    }
    case T_IT: return vI(iter_copy(v.it));
    }
    return v;
}

static void steal(struct arr *a, struct arr *b)  // the elements of b go into a

{
    a->b = b->b, a->off = b->off, a->cap = b->cap, a->n = b->n, a->h.ek = b->h.ek, a->cmp = b->cmp, a->mod++;
}

void coll_assign(val to, val v, bool move) {
    val w = follow(v);
    if (w.o == to.o) return;
    if (to.t == T_ARR) {
        struct arr *a = to.a, *b;
        if (BRACE(w)) {
            val x = a->h.flag == A_ARRAY && a->ty && a->ty->k == TY_ARR
                ? cpp_init(a->ty, NULL, w)
                : std_make(a->ty ? a->ty : cpp_type_of(to), w.a->n ? RAW(w.a) : NULL, (int)w.a->n, true);
            coll_assign(to, x, true);
            return;
        }
        if (w.t == T_ENT || (w.t == T_ARR && a->h.flag == A_TUPLE)) {
            if (a->h.flag != A_TUPLE)
                bad_type("no match for 'operator=' (operand types are '%s' and '%s')", type_str(cpp_type_of(to)),
                    type_str(cpp_type_of(w)));
            u32 n = w.t == T_ENT ? 2 : w.a->n;
            if (n != a->n)
                bad_type("no match for 'operator=' (operand types are '%s' and '%s')", type_str(cpp_type_of(to)),
                    type_str(cpp_type_of(w)));
            for (u32 i = 0; i < n; i++) {
                val x = w.t == T_ENT ? ent_ref(w.e, !i) : at_ref(w.a, i), d = at_ref(a, i), o = follow(d);
                if (o.t == T_NAT && o.na->type == R_NONE && o.na->i == N_ignore) continue;
                cpp_assign(d, move ? rv(x) : x);
            }
            return;
        }
        if (w.t != T_ARR) {
            val x = std_make(cpp_type_of(to), &v, 1, false);
            coll_assign(to, x, true);
            return;
        }
        b = w.a;
        if (a->h.flag == A_SPAN || a->h.flag == A_ILIST) {
            u8 fl = a->h.flag;
            steal(a, b), a->h.flag = fl;
            return;
        }
        if (a->h.flag == A_ARRAY || a->h.flag == A_BITS) {
            for (u32 i = 0; i < a->n && i < b->n; i++) {
                if (a->h.ek) aset(a, i, aget(b, i));
                else cpp_assign(at_ref(a, i), move ? rv(at_ref(b, i)) : at_ref(b, i));
            }
            return;
        }
        if (move) {
            struct arr old = *a;
            steal(a, b);
            b->b = NULL, b->off = b->cap = b->n = 0, b->mod++;
            if (raii && !old.h.ek)
                for (u32 i = 0; i < old.n; i++) drop_val(RAW(&old)[i]);
            return;
        }
        if (!a->h.ek && b->n && a->n && loud_val(RAW(b)[0]) && b->n <= a->cap) {  // the objects are used again
            u32 k = MIN(a->n, b->n);
            for (u32 i = 0; i < k; i++) cpp_assign(ref_elem(a, i), at_ref(b, i));
            for (u32 i = k; i < b->n; i++) apush(a, cpp_copy(RAW(b)[i]));
            for (u32 i = b->n; i < a->n; i++) drop_val(RAW(a)[i]);
            a->n = b->n;
            return;
        }
        if (a->h.ek && a->h.ek == b->h.ek && a->b && b->n <= a->cap) {
            a->off = 0, a->n = b->n, a->mod++;
            if (b->n) memmove(a->b->data, adata(b), (size_t)b->n * tag_size[a->h.ek]);
            return;
        }
        val c = coll_copy(w, false);
        vclear(a);
        steal(a, c.a);
        return;
    }
    if (to.t == T_MAP) {
        struct map *m = to.m;
        if (BRACE(w)) w = std_make(m->ty, w.a->n ? RAW(w.a) : NULL, (int)w.a->n, true), move = true;
        else if (w.t != T_MAP) w = std_make(m->ty, &v, 1, false), move = true;
        val x = coll_copy(w, move), old = coll_copy(to, true);
        struct map *n = x.m;
        struct ent *top = m->top;
        m->top = n->top, m->head = n->head, m->tail = n->tail, m->n = n->n, m->nb = n->nb, m->b = n->b,
        m->want = n->want, m->cmp = n->cmp, m->dflt = n->dflt, m->mod++;
        n->top = top, m->top->up[m->top->h.flag - 1] = (struct ent *)m;
        if (raii) cpp_destroy(old);
        return;
    }
    if (to.t == T_IT && w.t == T_IT) {
        struct iter *n = iter_copy(w.it);
        struct obj h = to.it->h;
        *to.it = *n, to.it->h = h;
        return;
    }
    bad_type("no match for 'operator=' (operand types are '%s' and '%s')", type_str(cpp_type_of(to)),
        type_str(cpp_type_of(w)));
}

void insert_out(struct nat *it, val v)  // *it = v, for the iterators that write

{
    if (it->type == R_SITER) {
        val r, d = it->b;
        if (it->i == 3) {
            char c = (char)to_i(follow(v));
            stream_text(it->a.na, &c, 1);
            return;
        }
        if (it->ty->narg && it->ty->arg[0]->k == TY_PRIM && follow(v).t != it->ty->arg[0]->tag)
            v = cpp_init(it->ty->arg[0], NULL, v);
        if (!cpp_oper(E_SHL, ref_obj(it->a), v, &r))
            bad_type("no match for 'operator<<' (operand types are 'std::ostream' and '%s')", type_str(cpp_type_of(v)));
        if (d.t != T_NIL) stream_text(it->a.na, to_str(d)->s, (int)to_str(d)->len);
        return;
    }
    val c = it->a;
    if (it->i == 2) {
        val a[2] = { it->b, v }, r = std_method(ref_obj(c), intern("insert", 6), a, 2, NULL);
        it->b = it_inc(r, 1);
        return;
    }
    if (c.t == T_ARR && !it->i) {
        vpush(c.a, v);
        return;
    }
    struct sym *s = it->i ? intern("push_front", 10) : intern("push_back", 9);
    if (c.t == T_OBJ) user_call(ref_obj(c), s, &v, 1);
    else std_method(ref_obj(c), s, &v, 1, NULL);
}

bool coll_oper(int op, val a, val b, val *r) {
    val x = follow(a), y = follow(b);
    if (op == E_BOR && (y.t == T_NAT || y.t == T_FUN)) {
        val p = as_pipe(y), q = as_pipe(x);
        if (p.t) {
            if (q.t) {
                struct nat *n = nat_new(R_VIEW);
                n->a = q, n->b = p, n->i = 0, n->ty = p.na->ty;
                return *r = vobj(T_NAT, n), true;
            }
            if (is_range(a)) return *r = pipe_run(a, p.na), true;
        }
    }
    if (op == E_INDEX) {
        if (x.t == T_MAP) {
            if (x.m->kind == M_LIST || x.m->set || x.m->multi) return false;
            if (sampling) return *r = lib_sample(val_type(x.m)), true;
            *r = ent_ref(map_at(x.m, b, true), false);
            return true;
        }
        if (!(IS_NUM(y) || y.t == T_BOOL)) {
            if (y.t == T_OBJ && x.t == T_ARR) {
                bool ok;
                y = cpp_conv_op(y, prim(T_U64), &ok);
                if (!ok) return false;
            } else return false;
        }
        i64 i = to_i(y);
        if (x.t == T_ARR) {
            if (sampling && (u64)i >= x.a->n) return *r = lib_sample(cpp_elem_type(x.a)), true;
            if ((u64)i >= x.a->n) bad_element(x.a, y);
            return *r = at_ref(x.a, (u32)i), true;
        }
        if (x.t == T_IT) {
            val l = view_list(x);
            if (sampling && !l.a->n) return *r = lib_sample(NULL), true;
            if ((u64)i >= l.a->n) bad_element(l.a, y);
            *r = at_ref(l.a, (u32)i);
            return true;
        }
        if (x.t == T_NAT && (x.na->type == R_RITER || x.na->type == R_SLICE))
            return *r = it_get(it_inc(x.na->type == R_SLICE ? x.na->a : x, i)), true;
        return false;
    }
    if (op >= E_LT && op <= E_CMP3 && x.t != T_NAT && y.t != T_NAT) {
        bool t1 = x.t == T_ARR || x.t == T_MAP || x.t == T_ENT, t2 = y.t == T_ARR || y.t == T_MAP || y.t == T_ENT;
        if (!t1 || !t2) return false;
        if (op == E_EQ || op == E_NE) return *r = vbool(std_eq(x, y) == (op == E_EQ)), true;
        int c = std_cmp(x, y);
        *r = op == E_LT  ? vbool(c < 0)
            : op == E_LE ? vbool(c <= 0)
            : op == E_GT ? vbool(c > 0)
            : op == E_GE ? vbool(c >= 0)
                         : compare(E_CMP3, vint(c), vint(0));
        return true;
    }
    if (x.t == T_ARR && x.a->h.flag == A_BITS) {
        struct arr *q = y.t == T_ARR ? y.a : NULL, *o;
        bool set = op >= 256;
        int p = set ? op >> 8 : op;
        if (p == E_BNOT || p == E_SHL || p == E_SHR || (q && (p == E_BAND || p == E_BOR || p == E_BXOR))) {
            u8 *d = adata(x.a), *e = q ? adata(q) : NULL, *f;
            i64 k = q || p == E_BNOT ? 0 : to_i(y);
            o = arr_new(A_BITS, T_BOOL, x.a->n), o->ty = x.a->ty, f = adata(o);
            for (i64 i = 0; i < x.a->n; i++)
                f[i] = p == E_BNOT ? !d[i]
                    : p == E_SHL   ? i >= k && d[i - k]
                    : p == E_SHR   ? i + k < x.a->n && d[i + k]
                    : p == E_BAND  ? d[i] & e[i]
                    : p == E_BOR   ? d[i] | e[i]
                                   : d[i] ^ e[i];
            if (set) memcpy(d, f, x.a->n), *r = a;
            else *r = vA(o);
            return true;
        }
    }
    if (x.t == T_NAT &&
        (x.na->type == R_RITER || x.na->type == R_MVITER || x.na->type == R_INSERT || x.na->type == R_SITER ||
            x.na->type == R_RXIT)) {
        i64 d;
        switch (op) {
        case E_INCPRE:
        case E_DECPRE:
        case E_INCPOST:
        case E_DECPOST:
            if (x.na->type == R_INSERT) return *r = a, true;
            y = it_inc(x, op == E_INCPRE || op == E_INCPOST ? 1 : -1);
            if (op == E_INCPOST || op == E_DECPOST) *r = coll_nat(x);
            {
                struct obj h = x.na->h;
                *x.na = *y.na, x.na->h = h;
            }
            if (op == E_INCPRE || op == E_DECPRE) *r = a;
            return true;
        case E_ADD:
        case E_SUB:
            if (y.t == T_NAT) return *r = vlong(it_diff(y, x)), true;
            return *r = it_inc(x, op == E_ADD ? to_i(y) : -to_i(y)), true;
        case E_ADD << 8:
        case E_SUB << 8: cpp_assign(a, it_inc(x, op == E_ADD << 8 ? to_i(y) : -to_i(y))), *r = a; return true;
        case E_EQ: return *r = vbool(it_eq(x, y)), true;
        case E_NE: return *r = vbool(!it_eq(x, y)), true;
        case E_LT:
        case E_GT:
        case E_LE:
        case E_GE:
            d = it_diff(y, x), *r = vbool(op == E_LT ? d < 0 : op == E_GT ? d > 0 : op == E_LE ? d <= 0 : d >= 0);
            return true;
        }
    }
    return false;
}

static bool open_fits(struct type *p, struct type *a)  // p can contain parameters of a template

{
    if (!p->dep) return hashed(p) == hashed(a);
    if (p->k == TY_NAME) {
        if (p->boxed || (!p->c && !p->narg)) return true;
        if (a->k != TY_NAME || p->name != a->name) return false;
        for (int i = 0; i < p->narg && i < a->narg; i++)
            if (!open_fits(p->arg[i], a->arg[i])) return false;
        return true;
    }
    if (p->k == TY_PTR || p->k == TY_ARR) return a->k == p->k && open_fits(p->arg[0], a->arg[0]);
    return true;
}

static bool fits_all(struct arr *l, struct type *t) {
    for (u32 i = 0; i < l->n; i++)
        if (!t->dep ? cpp_fit(aget(l, i), t, NULL) < 0 : !open_fits(t, decayed(cpp_type_of(aget(l, i))))) return false;
    return true;
}

int coll_fits(val v, struct type *t) {
    int id = t->name->id;
    v = follow(v);
    struct type *et = t->narg ? t->arg[0] : NULL;
    if (BRACE(v)) {
        struct arr *l = v.a;
        switch (id) {
        case N_vector:
        case N_deque:
        case N_list:
        case N_forward_list:
        case N_set:
        case N_multiset:
        case N_unordered_set:
        case N_unordered_multiset:
        case N_initializer_list:
        case N_flat_set:
            if (!et || fits_all(l, et)) return id == N_initializer_list ? 1 : 400;
            return id == N_vector && l->n == 2 && is_iter(aget(l, 0)) ? 420 : -1;
        case N_array:
            return !et || (t->arg[1]->k == TY_NUM && l->n <= (u32)t->arg[1]->num && fits_all(l, et)) ||
                    (l->n == 1 && BRACE(follow(aget(l, 0))))
                ? 400
                : -1;
        case N_pair:
        case N_tuple:
            if (l->n && l->n != (u32)t->narg) return -1;
            for (u32 i = 0; i < l->n; i++)
                if (!t->arg[i]->dep && cpp_fit(aget(l, i), t->arg[i], NULL) < 0) return -1;
            return 400;
        case N_map:
        case N_multimap:
        case N_unordered_map:
        case N_unordered_multimap:
        case N_flat_map:
            for (u32 i = 0; i < l->n; i++) {
                val e = follow(aget(l, i));
                if (e.t == T_ENT) continue;
                if (e.t != T_ARR || e.a->n != 2) return -1;
                for (int j = 0; j < 2 && t->narg > 1; j++)
                    if (!t->arg[j]->dep && cpp_fit(aget(e.a, (u32)j), t->arg[j], NULL) < 0) return -1;
            }
            return 400;
        case N_bitset:
        case N_stack:
        case N_queue:
        case N_priority_queue: return l->n ? -1 : 400;
        }
        return -1;
    }
    struct type *h = cpp_type_of(v);
    if (h->k == TY_NAME && h->name == t->name && !h->c) {
        bool ok = true;
        if (hashed(t) == h) return 0;
        for (int i = 0; i < t->narg && i < h->narg && ok; i++) ok = open_fits(t->arg[i], h->arg[i]);
        if (ok && (t->narg <= h->narg || t->dep || id != N_array)) return t->dep || !t->narg ? 1 : 0;
    }
    switch (id) {
    case N_pair:
    case N_tuple: {
        u32 n = v.t == T_ENT ? 2 : v.t == T_ARR && v.a->h.flag == A_TUPLE ? v.a->n : 0;
        if (!n || (t->narg && n != (u32)t->narg && !t->dep)) return -1;
        bool same = true;
        for (u32 i = 0; i < n && i < (u32)t->narg; i++) {
            val x = v.t == T_ENT ? i ? v.e->v : v.e->k : aget(v.a, i);
            if (t->arg[i]->dep) continue;
            int f = cpp_fit(x.t == T_REF ? x : x, t->arg[i]->k == TY_REF ? t->arg[i]->arg[0] : t->arg[i], NULL);
            if (f < 0) return -1;
            same &= f == 0;
        }
        return same ? 5 : 500;
    }
    case N_span:
        if (v.t != T_ARR || (v.a->h.flag != A_LIST && v.a->h.flag != A_ARRAY && v.a->h.flag != A_SPAN)) return -1;
        return !et || et->dep || !cpp_elem_type(v.a) || hashed(et) == hashed(cpp_elem_type(v.a)) ? 200 : -1;
    case N_iterator: return v.t == T_PTR ? 0 : -1;
    case N_reverse_iterator: return v.t == T_NAT && v.na->type == R_RITER ? 0 : -1;
    case N_subrange: return v.t == T_NAT && v.na->type == R_SLICE ? 0 : -1;
    }
    if (v.t == T_IT && !strcmp(t->name->s, "view")) return 0;
    return -1;
}

val to_container(struct type *t, val range) { return fill_from(t, range); }
val iter_new_insert(int how, val cont, val at) { return insert_it(how, cont, at); }
val iter_wrap(int type, val a) { return wrap_it(type, a); }
