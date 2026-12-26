// SPDX-License-Identifier: GPL-3.0-or-later
// Micro C++, part 6: <algorithm>, <numeric> and std::ranges. Where the order of equal elements can be seen (sort,
// heaps, shuffle …) every step is the one that libstdc++ takes, so that a program prints the same as when it is
// compiled by g++.
#include "cpp.h"

extern bool sampling;
#define BRACE(v) ((v).t == T_ARR && (v).a->h.flag == A_BRACE)

// a comparison, and what is taken of its two sides
struct ord {
    val cmp, p1, p2;
};

static val part(val f, val v) { return follow(fcall1(f, v.t >= T_STR && v.t < T_REF ? ref_obj(v) : v)); }

static bool lt(const struct ord *o, val a, val b) {
    if (a.t == T_REF) a = follow(a);
    if (b.t == T_REF) b = follow(b);
    if (UNLIKELY(o->p1.t)) a = part(o->p1, a);
    if (UNLIKELY(o->p2.t)) b = part(o->p2, b);
    return less_val(o->cmp, a, b);
}

static bool same(const struct ord *o, val a, val b)  // cmp: a predicate for two, or nothing for ==

{
    if (UNLIKELY(o->p1.t)) a = part(o->p1, follow(a));
    if (UNLIKELY(o->p2.t)) b = part(o->p2, follow(b));
    if (!o->cmp.t) return eq_val(follow(a), follow(b));
    if (a.t >= T_STR && a.t < T_REF) a = ref_obj(a);
    if (b.t >= T_STR && b.t < T_REF) b = ref_obj(b);
    return truthy(follow(fcall2(o->cmp, a, b)));
}

static bool test(val f, val proj, val x)  // pred(proj(x))

{
    if (proj.t) x = fcall1(proj, x);
    return truthy(follow(fcall1(f, x)));
}

static val fn_arg(val *a, int n, int i)  // a function, by value; left out or {}: NIL

{
    if (i >= n) return NILV;
    val f = follow(a[i]);
    if (f.t == T_ARR || f.t == T_NIL) return NILV;
    if (a[i].t == T_REF && (f.t == T_FUN || f.t == T_OBJ)) f = cpp_copy(f);
    return f;
}

static bool is_it(val v) {
    v = follow(v);
    return v.t == T_PTR || (v.t == T_ARR && v.a->h.flag == A_ARRAY) ||
        (v.t == T_NAT && v.na->type != R_NONE && v.na->type != R_OPT) ||
        (v.t == T_OBJ && has_method(v, op_sym(E_DEREF)));
}

static int take_range(struct rng *r, val *a, int n, bool rg)  // how many arguments the range was

{
    val x = follow(a[0]);
    if (rg && is_range(x) && !(n > 1 && x.t == T_ARR && follow(a[1]).t == T_PTR && follow(a[1]).o == x.o)) {
        rng_all(r, a[0]);
        return 1;
    }
    if (n < 2) bad_type("an algorithm needs two iterators");
    rng_of(r, a[0], a[1]);
    return 2;
}

static void take_n(struct rng *r, val first, i64 n)  // n elements from an iterator on

{
    first = follow(first);
    if (first.t == T_ARR) first = (val){ .t = T_PTR, .k = AT_ELEM, .o = first.o };
    *r = (struct rng){ .first = first, .n = n };
    if (first.t == T_PTR && first.k == AT_ELEM) {
        r->o = first.o, r->from = first.n, r->last = it_inc(first, n);
        if (first.n + (u64)n > (first.o->kind == K_ARR ? first.a->n : first.s->len))
            misuse("the second range is shorter than the first one");
        return;
    }
    struct arr *l = r->refs = arr_new(A_LIST, 0, 0);
    for (i64 i = 0; i < n; i++) {
        apush(l, it_get(first));
        first = it_inc(first, 1);
    }
    r->last = first;
}

static void put_out(val *o, val v)  // *o++ = v

{
    if (o->t == T_NAT && (o->na->type == R_INSERT || o->na->type == R_SITER)) {
        insert_out(o->na, v);
        return;
    }
    cpp_assign(it_get(*o), v);
    *o = it_inc(*o, 1);
}

static val out_arg(val v)  // an iterator that is written to

{
    v = follow(v);
    if (v.t == T_ARR) return (val){ .t = T_PTR, .k = AT_ELEM, .o = v.o };
    if (v.t == T_NAT && v.na->type == R_INSERT && v.na->i == 2) return std_copy(v);
    return v;
}

void put_raw(val p, val v)  // changes the place of a value, not the value

{
    val old = load(p);
    if (old.t == T_REF) {
        put_raw(old, v);
        return;
    }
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

void swap_vals(val a, val b)  // std::swap

{
    val x = follow(a), y = follow(b);
    if (x.t < T_STR || x.t == T_PTR || x.t == T_FUN || x.t == T_TYPE || x.t == T_IT || x.t != y.t) {
        if (a.t != T_REF || b.t != T_REF)
            bad_type(
                "no matching function for call to 'swap(%s, %s)'", type_str(cpp_type_of(a)), type_str(cpp_type_of(b)));
        put_raw(a, y), put_raw(b, x);
        return;
    }
    if (x.o == y.o) return;
    switch (x.t) {
    case T_STR: cpp_str_method(a, intern("swap", 4), &b, 1, NULL); return;
    case T_ARR:
        if ((x.a->h.flag == A_TUPLE || x.a->h.flag == A_ARRAY) && !x.a->h.ek) {
            for (u32 i = 0; i < x.a->n && i < y.a->n; i++) swap_vals(at_ref(x.a, i), at_ref(y.a, i));
            return;
        }
        // pointers to the elements stay valid
        if (x.a->h.flag == A_ARRAY && x.a->h.ek == y.a->h.ek && x.a->n == y.a->n) {
            u8 *p = adata(x.a), *q = adata(y.a);
            for (size_t i = 0, k = (size_t)x.a->n * tag_size[x.a->h.ek]; i < k; i++) {
                u8 h = p[i];
                p[i] = q[i], q[i] = h;
            }
            return;
        }
        {
            struct arr h = *x.a, *p = x.a, *q = y.a;
            p->b = q->b, p->off = q->off, p->cap = q->cap, p->n = q->n, p->h.ek = q->h.ek, p->cmp = q->cmp, p->mod++;
            q->b = h.b, q->off = h.off, q->cap = h.cap, q->n = h.n, q->h.ek = h.h.ek, q->cmp = h.cmp, q->mod++;
        }
        return;
    case T_MAP: {
        struct map h = *x.m, *p = x.m, *q = y.m;
        struct obj hp = p->h, hq = q->h;
        *p = *q, *q = h, p->h = hp, q->h = hq;
        p->top->up[p->top->h.flag - 1] = (struct ent *)p, q->top->up[q->top->h.flag - 1] = (struct ent *)q;
        return;
    }
    case T_NAT: {
        struct nat h = *x.na;
        struct obj hp = x.na->h, hq = y.na->h;
        *x.na = *y.na, *y.na = h, x.na->h = hp, y.na->h = hq;
        return;
    }
    case T_OBJ:
        if (loud_val(x) || x.in->c != y.in->c) {
            val t = cpp_moved(x);
            cpp_assign(a, rv(b.t == T_REF ? b : ref_obj(b)));
            cpp_assign(b, rv(ref_obj(t)));
            drop_val(t);
            return;
        }
        for (int i = 0; i < x.in->c->nf; i++) {
            val *p = &x.in->f[i], *q = &y.in->f[i];
            if (p->t < T_STR || p->t == T_PTR || p->t == T_REF) {
                val h = *p;
                *p = *q, *q = h;
            } else swap_vals(ref_slot(p), ref_slot(q));
        }
        return;
    }
    bad_type("no matching function for call to 'swap(%s, %s)'", type_str(cpp_type_of(a)), type_str(cpp_type_of(b)));
}

// ---- sorting, as libstdc++ does it --------------------------------------------------------------
#define SWAP(i, j)     \
    do {               \
        val h_ = v[i]; \
        v[i] = v[j];   \
        v[j] = h_;     \
    } while (0)

static void sift_up(val *v, i64 hole, i64 top, val x, const struct ord *o) {
    for (i64 p = (hole - 1) / 2; hole > top && lt(o, v[p], x); p = (hole - 1) / 2) v[hole] = v[p], hole = p;
    v[hole] = x;
}

static void sift_down(val *v, i64 hole, i64 n, val x, const struct ord *o) {
    i64 top = hole, k = hole;
    while (k < (n - 1) / 2) {
        k = 2 * (k + 1);
        if (lt(o, v[k], v[k - 1])) k--;
        v[hole] = v[k], hole = k;
    }
    if (!(n & 1) && k == (n - 2) / 2) k = 2 * (k + 1), v[hole] = v[k - 1], hole = k - 1;
    sift_up(v, hole, top, x, o);
}

static void heap_up(val *v, i64 n, const struct ord *o) {
    for (i64 p = (n - 2) / 2; n >= 2 && p >= 0; p--) sift_down(v, p, n, v[p], o);
}

static void heap_out(val *v, i64 n, const struct ord *o)  // the largest one goes to the end

{
    if (n < 2) return;
    val x = v[n - 1];
    v[n - 1] = v[0];
    sift_down(v, 0, n - 1, x, o);
}

static void heap_sorted(val *v, i64 n, const struct ord *o) {
    for (; n > 1; n--) heap_out(v, n, o);
}

static void heap_select(val *v, i64 mid, i64 n, const struct ord *o) {
    heap_up(v, mid, o);
    for (i64 i = mid; i < n; i++)
        if (lt(o, v[i], v[0])) {
            val x = v[i];
            v[i] = v[0];
            sift_down(v, 0, mid, x, o);
        }
}

static void move_up(val *v, i64 i, const struct ord *o)  // without looking for the start

{
    val x = v[i];
    for (; lt(o, x, v[i - 1]); i--) v[i] = v[i - 1];
    v[i] = x;
}

static void insertion(val *v, i64 n, const struct ord *o) {
    for (i64 i = 1; i < n; i++)
        if (lt(o, v[i], v[0])) {
            val x = v[i];
            memmove(v + 1, v, (size_t)i * sizeof *v);
            v[0] = x;
        } else move_up(v, i, o);
}

static i64 cut(val *v, i64 n, const struct ord *o) {
    i64 a = 1, b = n / 2, c = n - 1, i = 1, j = n;
    if (lt(o, v[a], v[b])) {
        if (lt(o, v[b], v[c])) SWAP(0, b);
        else if (lt(o, v[a], v[c])) SWAP(0, c);
        else SWAP(0, a);
    } else if (lt(o, v[a], v[c])) SWAP(0, a);
    else if (lt(o, v[b], v[c])) SWAP(0, c);
    else SWAP(0, b);
    for (;; i++) {
        while (i < n && lt(o, v[i], v[0])) i++;
        j--;
        while (j > 0 && lt(o, v[0], v[j])) j--;
        if (i >= j) return i;
        SWAP(i, j);
    }
}

static int depth_of(i64 n) { return 2 * (63 - __builtin_clzll((u64)MAX(n, 1))); }

static void intro(val *v, i64 n, int depth, const struct ord *o) {
    while (n > 16) {
        if (!depth--) {
            heap_select(v, n, n, o), heap_sorted(v, n, o);
            return;
        }
        i64 k = cut(v, n, o);
        intro(v + k, n - k, depth, o);
        n = k;
    }
}

static void sort_all(val *v, i64 n, const struct ord *o) {
    if (n < 2) return;
    intro(v, n, depth_of(n), o);
    insertion(v, MIN(n, 16), o);
    for (i64 i = 16; i < n; i++) move_up(v, i, o);
}

static void nth(val *v, i64 k, i64 n, const struct ord *o) {
    int depth = depth_of(n);
    i64 from = 0;
    if (!n || k >= n) return;
    while (n - from > 3) {
        if (!depth--) {
            heap_select(v + from, k + 1 - from, n - from, o);
            SWAP(from, k);
            return;
        }
        i64 c = from + cut(v + from, n - from, o);
        if (c <= k) from = c;
        else n = c;
    }
    insertion(v + from, n - from, o);
}

static void merge_vals(val *v, val *t, i64 n, const struct ord *o)  // stable

{
    if (n < 2) return;
    i64 h = n / 2, i = 0, j = h, k = 0;
    merge_vals(v, t, h, o), merge_vals(v + h, t, n - h, o);
    if (!lt(o, v[h], v[h - 1])) return;
    memcpy(t, v, (size_t)h * sizeof *v);
    while (i < h && j < n) v[k++] = lt(o, v[j], t[i]) ? v[j++] : t[i++];
    while (i < h) v[k++] = t[i++];
}

static struct arr *lift(struct rng *r, i64 room)  // the values of a range, to be moved around

{
    struct arr *t = arr_new(A_LIST, 0, (u32)MAX(r->n + room, 1));
    for (i64 i = 0; i < r->n; i++) RAW(t)[i] = rng_get(r, i);
    return t;
}

static void put_down(struct rng *r, struct arr *t) {
    for (i64 i = 0; i < r->n; i++) rng_put(r, i, RAW(t)[i]);
}

void heap_make(struct arr *a, val cmp) {
    struct rng r = { .o = &a->h, .n = a->n };
    struct ord o = { .cmp = cmp };
    struct arr *t = a->h.ek ? lift(&r, 0) : a;
    if (a->n < 2) return;
    heap_up(RAW(t), a->n, &o);
    if (t != a) put_down(&r, t);
}

void heap_push(struct arr *a, val cmp)  // the last one is new

{
    struct ord o = { .cmp = cmp };
    if (a->h.ek) {
        val x = aget(a, a->n - 1);
        i64 hole = a->n - 1;
        for (i64 p = (hole - 1) / 2; hole > 0 && lt(&o, aget(a, (u32)p), x); p = (hole - 1) / 2)
            aset(a, (u32)hole, aget(a, (u32)p)), hole = p;
        aset(a, (u32)hole, x);
        return;
    }
    sift_up(RAW(a), a->n - 1, 0, RAW(a)[a->n - 1], &o);
}

void heap_pop(struct arr *a, val cmp)  // the first one goes to the end

{
    struct ord o = { .cmp = cmp };
    if (a->n < 2) return;
    if (!a->h.ek) {
        heap_out(RAW(a), a->n, &o);
        return;
    }
    i64 n = a->n - 1, hole = 0, k = 0;
    val x = aget(a, (u32)n);
    aset(a, (u32)n, aget(a, 0));
    while (k < (n - 1) / 2) {
        k = 2 * (k + 1);
        if (lt(&o, aget(a, (u32)k), aget(a, (u32)k - 1))) k--;
        aset(a, (u32)hole, aget(a, (u32)k)), hole = k;
    }
    if (!(n & 1) && k == (n - 2) / 2) k = 2 * (k + 1), aset(a, (u32)hole, aget(a, (u32)k - 1)), hole = k - 1;
    for (i64 p = (hole - 1) / 2; hole > 0 && lt(&o, aget(a, (u32)p), x); p = (hole - 1) / 2)
        aset(a, (u32)hole, aget(a, (u32)p)), hole = p;
    aset(a, (u32)hole, x);
}

static void sort_rng(struct rng *r, struct ord *o, bool stable) {
    if (r->n < 2) return;
    int f = o->cmp.t ? functor_id(o->cmp) : N_less;
    // plain numbers
    if (!o->p1.t && !r->refs && !r->rev && r->o->kind == K_ARR && ((struct arr *)r->o)->h.ek >= T_CHAR &&
        ((struct arr *)r->o)->h.ek <= T_U64 && (f == N_less || f == N_greater)) {
        struct arr *a = (struct arr *)r->o;
        sort_arr(a, r->from, r->from + (u32)r->n, NILV);
        for (u32 i = r->from, j = r->from + (u32)r->n - 1; f == N_greater && i < j; i++, j--) {
            val x = aget(a, i);
            aset(a, i, aget(a, j)), aset(a, j, x);
        }
        return;
    }
    struct arr *t = lift(r, stable ? r->n : 0);
    if (stable) merge_vals(RAW(t), RAW(t) + r->n, r->n, o);
    else sort_all(RAW(t), r->n, o);
    put_down(r, t);
}

// ---- numbers that are summed up -----------------------------------------------------------------
static val sum_step(val acc, val f, int op, val x)  // acc = f(acc, x), which keeps the type of acc

{
    val r = f.t ? fcall2(f, acc, x) : cpp_oper2(op, acc, x), w = follow(r);
    if (acc.t <= T_FLT) {
        if (w.t == acc.t) return w;
        return cpp_init(cpp_type_of(acc), NULL, r);
    }
    if (w.o == acc.o) return acc;
    val keep = r.t == T_REF ? cpp_take(r) : raii ? cpp_own(r) : r;
    if (acc.t == T_OBJ || acc.t == T_STR) {
        if (keep.t != acc.t) keep = cpp_init(cpp_type_of(acc), NULL, keep);
        drop_val(acc);
    }
    return keep;
}

static val value_init(struct rng *r) { return r->n ? cpp_dflt(hashed(cpp_type_of(rng_ref(r, 0))), NULL) : vint(0); }

static i64 gcd(i64 a, i64 b) {
    a = a < 0 ? -a : a, b = b < 0 ? -b : b;
    while (b) {
        i64 t = a % b;
        a = b, b = t;
    }
    return a;
}

u64 rnd_span(val g), rnd_upto(val g, u64 top);

static void shuffle(val *v, i64 n, val g) {
    if (n < 2) return;
    u64 span = rnd_span(g), m = (u64)n;
    if (span / m >= m) {  // two places from one number
        i64 i = 1;
        if (!(m % 2)) {
            u64 k = rnd_upto(g, 1);
            SWAP(1, k);
            i = 2;
        }
        for (; i < n; i += 2) {
            u64 b = (u64)i + 1, x = rnd_upto(g, b * (b + 1) - 1), p = x / (b + 1), q = x % (b + 1);
            SWAP(i, p);
            SWAP(i + 1, q);
        }
        return;
    }
    for (i64 i = 1; i < n; i++) {
        u64 k = rnd_upto(g, (u64)i);
        SWAP(i, k);
    }
}

static bool permute(val *v, i64 n, const struct ord *o, bool back) {
#define LESS(a, b) (back ? lt(o, b, a) : lt(o, a, b))
    i64 i = n - 1;
    while (i > 0 && !LESS(v[i - 1], v[i])) i--;
    if (i > 0) {
        i64 j = n - 1;
        while (!LESS(v[i - 1], v[j])) j--;
        SWAP(i - 1, j);
    }
    for (i64 a = MAX(i, 0), b = n - 1; a < b; a++, b--) SWAP(a, b);
    return i > 0;
}

static i64 bound(struct rng *r, val x, const struct ord *o, bool after) {
    i64 lo = 0, len = r->n;
    while (len > 0) {
        i64 h = len / 2;
        if (after ? !lt(o, x, rng_get(r, lo + h)) : lt(o, rng_get(r, lo + h), x)) lo += h + 1, len -= h + 1;
        else len = h;
    }
    return lo;
}

static val erase_from(val c, val what, bool pred)  // std::erase, std::erase_if

{
    val o = follow(c);
    u64 k = 0;
    if (o.t == T_MAP) {
        struct map *m = o.m;
        for (struct ent *e = m->head, *next; e; e = next) {
            next = e->next;
            if (pred ? truthy(follow(
                           fcall1(what, m->set || m->kind == M_LIST ? ent_ref(e, true) : ref_obj(vobj(T_ENT, e)))))
                     : eq_val(e->k, follow(what))) {
                val it = m->set || m->kind == M_LIST ? (val){ .t = T_PTR, .k = AT_ENT, .x = 1, .e = e }
                                                     : (val){ .t = T_PTR, .k = AT_OBJ, .e = e };
                std_method(c, intern("erase", 5), &it, 1, NULL), k++;
            }
        }
        return vsize(k);
    }
    struct rng r;
    if (o.t == T_STR) {
        u32 j = 0;
        for (u32 i = 0; i < o.s->len; i++)
            if (!(pred ? truthy(follow(fcall1(what, mk(T_CHAR, o.s->s[i])))) : o.s->s[i] == (char)to_i(what)))
                o.s->s[j++] = o.s->s[i];
        k = o.s->len - j, o.s->len = j, o.s->s[j] = 0, o.s->hash = 0, o.s->ascii = 2;
        return vsize(k);
    }
    if (o.t != T_ARR) bad_type("std::erase is not possible for '%s'", type_str(cpp_type_of(c)));
    if (!pred) what = cpp_copy(follow(what));
    rng_all(&r, c);
    i64 j = 0;
    for (i64 i = 0; i < r.n; i++) {
        val x = rng_ref(&r, i);
        if (pred ? truthy(follow(fcall1(what, x))) : eq_val(follow(x), what)) continue;
        if (i != j) cpp_assign(rng_ref(&r, j), rv(x));
        j++;
    }
    k = (u64)(r.n - j);
    verase(o.a, (u32)j, (u32)k);
    return vsize(k);
}

static val pick_two(int id, val *a, int n, struct node *site, bool rg)  // min, max, minmax

{
    struct ord o = { 0 };
    struct rng r;
    val x = follow(a[0]);
    val z = n > 1 ? follow(a[1]) : NILV;
    if (BRACE(z) && !z.a->n) z = NILV;  // max(list, {}, projection)
    if (BRACE(x) || (x.t == T_ARR && x.a->h.flag == A_ILIST) || (rg && n < 4 && is_range(x) && z.t != x.t)) {
        i64 lo = 0, hi = 0;
        rng_all(&r, a[0]);
        o.cmp = fn_arg(a, n, 1), o.p1 = o.p2 = fn_arg(a, n, 2);
        if (!r.n) {
            if (sampling) return lib_sample(NULL);
            misuse("std::%s of an empty list", id == N_min ? "min" : "max");
        }
        for (i64 i = 1; i < r.n; i++) {
            if (id != N_max && lt(&o, rng_get(&r, i), rng_get(&r, lo))) lo = i;
            if (id == N_max && lt(&o, rng_get(&r, hi), rng_get(&r, i))) hi = i;
            if (id == N_minmax && !lt(&o, rng_get(&r, i), rng_get(&r, hi))) hi = i;
        }
        if (id == N_minmax) return pair_new(rng_ref(&r, lo), rng_ref(&r, hi));
        return cpp_copy(rng_get(&r, id == N_min ? lo : hi));
    }
    if (n < 2) bad_type("std::min and std::max need two values");
    struct type *t = call_targ(site, 0);
    if (t)
        a[0] = cpp_init(mk_ref(mk_const(t), false), NULL, a[0]),
        a[1] = cpp_init(mk_ref(mk_const(t), false), NULL, a[1]);
    x = follow(a[0]);
    val y = follow(a[1]);
    if (x.t != y.t && x.t <= T_FLT && y.t <= T_FLT)
        bad_type("no matching function for call to '%s(%s, %s)': both values must have the same type",
            id == N_min       ? "min"
                : id == N_max ? "max"
                              : "minmax",
            type_str(cpp_type_of(x)), type_str(cpp_type_of(y)));
    o.cmp = fn_arg(a, n, 2), o.p1 = o.p2 = fn_arg(a, n, 3);
    bool swapped = id == N_max ? lt(&o, x, y) : lt(&o, y, x);
    if (id == N_minmax) return swapped ? pair(a[1], a[0]) : pair(a[0], a[1]);
    val r2 = a[swapped];
    return r2.t == T_REF ? lv(r2) : r2;
}

static val tuple_parts(val t, int *n)  // the parts of a tuple, by reference

{
    val w = follow(t);
    bool move = is_rv(t);
    struct arr *l = arr_new(A_LIST, 0, w.t == T_ENT ? 2 : w.t == T_ARR ? w.a->n : 0);
    if (w.t != T_ARR && w.t != T_ENT) bad_type("this is no tuple: '%s'", type_str(cpp_type_of(t)));
    for (u32 i = 0; i < l->n; i++) {
        val x = w.t == T_ENT ? ent_ref(w.e, !i) : at_ref(w.a, i);
        RAW(l)[i] = move && x.t == T_REF && x.o == w.o ? rv(x) : x;
    }
    *n = (int)l->n;
    return vA(l);
}

static val seq_result(bool rg, struct rng *r, i64 i) { return rg ? subrange_new(rng_it(r, i), r->last) : rng_it(r, i); }

static bool policy(val v) {
    return v.t == T_NAT && v.na->type == R_NONE &&
        (v.na->i == N_seq || v.na->i == N_par || v.na->i == N_par_unseq || v.na->i == N_unseq);
}

val coll_call(int id, int space, val *a, int n, struct node *site, bool *ok) {
    struct rng r = { 0 }, q = { 0 };
    struct ord o = { 0 };
    bool rg = space == SP_RANGES;
    val x = NILV, y, f, v;
    i64 i, j, c;
    int k;
    *ok = true;
    if (space == SP_VIEWS) return view_call(id, a, n, site);
    if (space > SP_RANGES || space == SP_CHRONO) return *ok = false, NILV;
    if (n > 2 && policy(follow(a[0]))) a++, n--;
    if (n) x = follow(a[0]);
    switch (id) {  // what does not start with a range
    case N_swap:
        if (n != 2) break;
        swap_vals(a[0], a[1]);
        return NILV;
    case N_iter_swap: swap_vals(it_get(a[0]), it_get(a[1])); return NILV;
    case N_exchange:
        v = cpp_take(rv(a[0]));
        cpp_assign(a[0], a[1]);
        return v;
    case N_make_pair: return pair_new(a[0], a[1]);
    case N_make_tuple: return tuple_new(a, n);
    case N_tie:
    case N_forward_as_tuple: {
        struct arr *t = arr_new(A_TUPLE, 0, (u32)n);
        for (int m = 0; m < n; m++) RAW(t)[m] = id == N_tie ? lv(a[m]) : a[m];
        return vA(t);
    }
    case N_get: {
        struct type *t = call_targ(site, 0);
        if (x.t == T_NAT && x.na->type == R_SLICE && t) return t->num ? x.na->b : x.na->a;
        if (!t || (x.t != T_ENT && x.t != T_ARR)) return *ok = false, NILV;
        val l = tuple_parts(a[0], &k);
        if (t->k == TY_NUM) i = to_i(num_val(t));
        else
            for (i = 0; i < k && hashed(cpp_type_of(RAW(l.a)[i])) != hashed(t); i++) {}
        if (i < 0 || i >= k) bad_type("std::get: there is no such element in '%s'", type_str(cpp_type_of(x)));
        return RAW(l.a)[i];
    }
    case N_tuple_cat: {
        struct arr *all = arr_new(A_LIST, 0, 0);
        for (int m = 0; m < n; m++) {
            val l = tuple_parts(a[m], &k);
            for (int p = 0; p < k; p++) apush(all, RAW(l.a)[p]);
        }
        return tuple_new(RAW(all), (int)all->n);
    }
    case N_apply: v = tuple_parts(a[1], &k); return fcall(a[0], k ? RAW(v.a) : NULL, k);
    case N_make_from_tuple:
        v = tuple_parts(a[0], &k);
        return cpp_make(call_targ(site, 0), NULL, k ? RAW(v.a) : NULL, k, false);
    case N_to_array: {
        val w = x;
        if (is_cstr(w) && w.o->kind == K_STR) {
            struct str *s = to_str(w);
            struct arr *t = arr_new(A_ARRAY, T_CHAR, s->len + 1);
            memcpy(adata(t), s->s, s->len + 1);
            t->ty = lib_type(0, "array", (struct type *[]){ prim(T_CHAR), mk_num(vsize(s->len + 1)) }, 2);
            return vA(t);
        }
        return coll_make(
            lib_type(0, "array",
                (struct type *[]){ call_targ(site, 0) ? call_targ(site, 0) : decayed(cpp_type_of(aget(w.a, 0))),
                    mk_num(vsize(w.a->n)) },
                2),
            RAW(w.a), (int)w.a->n, true);
    }
    case N_begin:
    case N_cbegin: return it_begin(a[0]);
    case N_end:
    case N_cend: return it_end(a[0]);
    case N_rbegin:
    case N_crbegin: return iter_wrap(R_RITER, it_end(a[0]));
    case N_rend:
    case N_crend: return iter_wrap(R_RITER, it_begin(a[0]));
    case N_size:
    case N_ssize:
    case N_empty:
        if (x.t == T_ARR) v = vsize(x.a->n);
        else if (is_cstr(x)) v = vsize(strlen(x.s->s) + 1);
        else v = follow(std_method(a[0], intern("size", 4), NULL, 0, site));
        return id == N_size ? v : id == N_ssize ? vlong(v.i) : vbool(!v.i);
    case N_data: return x.t == T_PTR ? x : std_method(a[0], intern("data", 4), NULL, 0, site);
    case N_distance: return vlong(n == 1 ? it_diff(it_begin(a[0]), it_end(a[0])) : it_diff(a[0], a[1]));
    case N_advance:
        y = follow(a[1]);
        cpp_assign(a[0], IS_NUM(y) ? it_inc(x, to_i(y)) : y);
        return NILV;
    case N_next:
    case N_prev:
        if (n > 1 && !IS_NUM(follow(a[1]))) return follow(a[1]);
        i = n > 1 ? to_i(a[1]) : 1;
        if (n > 2) {  // not beyond the bound
            for (v = x; i > 0 && !it_eq(v, a[2]); i--) v = it_inc(v, id == N_next ? 1 : -1);
            return v;
        }
        return it_inc(x, id == N_next ? i : -i);
    case N_back_inserter:
    case N_front_inserter:
    case N_inserter:
        return iter_new_insert(id == N_back_inserter ? 0
                : id == N_front_inserter             ? 1
                                                     : 2,
            a[0], n > 1 ? follow(a[1]) : NILV);
    case N_make_move_iterator: return iter_wrap(R_MVITER, x);
    case N_make_reverse_iterator: return iter_wrap(R_RITER, x);
    case N_min:
    case N_max:
    case N_minmax: return pick_two(id, a, n, site, rg);
    case N_clamp:
        o.cmp = fn_arg(a, n, 3), o.p1 = o.p2 = fn_arg(a, n, 4);
        if (x.t <= T_FLT && (follow(a[1]).t != x.t || follow(a[2]).t != x.t) && !call_targ(site, 0))
            bad_type("no matching function for call to 'clamp(%s, %s, %s)': all values must have the same type",
                type_str(cpp_type_of(x)), type_str(cpp_type_of(a[1])), type_str(cpp_type_of(a[2])));
        v = lt(&o, x, a[1]) ? a[1] : lt(&o, a[2], x) ? a[2] : a[0];
        return v.t == T_REF ? lv(v) : v;
    case N_gcd:
    case N_lcm:
        i = to_i(x), j = to_i(a[1]), c = gcd(i, j);
        v = arith(E_ADD, mk(x.t, 0), mk(follow(a[1]).t, 0));
        return mk(v.t, id == N_gcd ? c : c ? llabs(i / c * j) : 0);
    case N_midpoint:
        if (x.t == T_PTR) return it_inc(x, it_diff(x, a[1]) / 2);
        if (IS_FLT(x)) return (val){ .t = x.t, .d = (x.d + follow(a[1]).d) / 2 };
        i = to_i(x), j = to_i(a[1]);
        return mk(x.t, i + (j - i) / 2);
    case N_erase:
        if (n == 2) return erase_from(a[0], a[1], false);
        break;
    case N_erase_if: return erase_from(a[0], fn_arg(a, n, 1), true);
    case N_to: return view_call(id, a, n, site);
    case N_fill_n:
    case N_generate_n: {
        val to = out_arg(a[0]);
        f = id == N_generate_n ? fn_arg(a, n, 2) : a[2];
        for (i = to_i(a[1]); i > 0; i--)
            put_out(&to,
                id == N_generate_n                 ? fcall(f, NULL, 0)
                    : f.t == T_REF                 ? lv(f)
                    : f.t >= T_STR && f.t != T_PTR ? ref_obj(f)
                                                   : f);
        return to;
    }
    case N_copy_n:
    case N_for_each_n: {
        val to = id == N_copy_n ? out_arg(a[2]) : NILV, it = x;
        f = id == N_for_each_n ? fn_arg(a, n, 2) : NILV;
        for (i = 0, c = to_i(a[1]); i < c; i++) {
            if (to.t) put_out(&to, it_get(it));
            else fcall1(f, it_get(it));
            if (i + 1 < c || !(it.t == T_NAT && it.na->type == R_SITER)) it = it_inc(it, 1);
        }
        return to.t ? to : it;
    }
    case N_copy_backward:
    case N_move_backward: {
        rng_of(&r, a[0], a[1]);
        val to = follow(a[2]);
        for (i = r.n - 1; i >= 0; i--)
            to = it_inc(to, -1), cpp_assign(it_get(to), id == N_move_backward ? rv(rng_ref(&r, i)) : rng_ref(&r, i));
        return to;
    }
    // (first, middle, last …)
    case N_rotate:
    case N_rotate_copy:
    case N_partial_sort:
    case N_nth_element:
    case N_inplace_merge: {
        k = 3;
        if (rg && is_range(x) &&
            !(n > 2 && follow(a[2]).t == T_PTR && follow(a[1]).t == T_PTR && x.t == T_ARR &&
                follow(a[1]).o == follow(a[2]).o && follow(a[1]).o == x.o))
            rng_all(&r, a[0]), k = 2;
        else rng_of(&r, a[0], a[2]);
        i = it_diff(r.first, a[1]);
        if (id == N_rotate_copy) {
            val to = out_arg(a[k]);
            for (j = 0; j < r.n; j++) put_out(&to, rng_ref(&r, (i + j) % r.n));
            return to;
        }
        struct arr *t = lift(&r, r.n);
        o.cmp = fn_arg(a, n, k), o.p1 = o.p2 = fn_arg(a, n, k + 1);
        if (id == N_rotate) {
            for (j = 0; j < r.n; j++) rng_put(&r, j, RAW(t)[(i + j) % r.n]);
            return rg ? subrange_new(rng_it(&r, r.n - i), r.last) : rng_it(&r, r.n - i);
        }
        if (id == N_partial_sort) heap_select(RAW(t), i, r.n, &o), heap_sorted(RAW(t), i, &o);
        else if (id == N_nth_element) nth(RAW(t), i, r.n, &o);
        else merge_vals(RAW(t), RAW(t) + r.n, r.n, &o);
        put_down(&r, t);
        return rg ? r.last : NILV;
    }
    case N_shift_left:
    case N_shift_right: {
        k = take_range(&r, a, n, rg), c = to_i(a[k]);
        if (c <= 0 || c >= r.n) return id == N_shift_left ? c > 0 ? r.first : r.last : c > 0 ? r.last : r.first;
        for (i = 0; i < r.n - c; i++)
            if (id == N_shift_left) cpp_assign(rng_ref(&r, i), rv(rng_ref(&r, i + c)));
            else cpp_assign(rng_ref(&r, r.n - 1 - i), rv(rng_ref(&r, r.n - 1 - i - c)));
        return id == N_shift_left ? rng_it(&r, r.n - c) : rng_it(&r, c);
    }
    case N_move:
        if (n < 2) break;
        goto range;
    case N_sort:
    case N_stable_sort:
    case N_partial_sort_copy:
    case N_is_sorted:
    case N_is_sorted_until:
    case N_find:
    case N_find_if:
    case N_find_if_not:
    case N_find_first_of:
    case N_find_end:
    case N_find_last:
    case N_find_last_if:
    case N_adjacent_find:
    case N_search:
    case N_search_n:
    case N_count:
    case N_count_if:
    case N_all_of:
    case N_any_of:
    case N_none_of:
    case N_for_each:
    case N_copy:
    case N_copy_if:
    case N_transform:
    case N_generate:
    case N_fill:
    case N_replace:
    case N_replace_if:
    case N_replace_copy:
    case N_replace_copy_if:
    case N_remove:
    case N_remove_if:
    case N_remove_copy:
    case N_remove_copy_if:
    case N_unique:
    case N_unique_copy:
    case N_reverse:
    case N_reverse_copy:
    case N_shuffle:
    case N_sample:
    case N_swap_ranges:
    case N_partition:
    case N_stable_partition:
    case N_partition_point:
    case N_is_partitioned:
    case N_partition_copy:
    case N_lower_bound:
    case N_upper_bound:
    case N_binary_search:
    case N_equal_range:
    case N_merge:
    case N_includes:
    case N_set_union:
    case N_set_intersection:
    case N_set_difference:
    case N_set_symmetric_difference:
    case N_min_element:
    case N_max_element:
    case N_minmax_element:
    case N_equal:
    case N_mismatch:
    case N_lexicographical_compare:
    case N_lexicographical_compare_three_way:
    case N_next_permutation:
    case N_prev_permutation:
    case N_is_permutation:
    case N_accumulate:
    case N_reduce:
    case N_transform_reduce:
    case N_inner_product:
    case N_partial_sum:
    case N_inclusive_scan:
    case N_exclusive_scan:
    case N_transform_inclusive_scan:
    case N_transform_exclusive_scan:
    case N_adjacent_difference:
    case N_iota:
    case N_make_heap:
    case N_push_heap:
    case N_pop_heap:
    case N_sort_heap:
    case N_is_heap:
    case N_contains:
    case N_starts_with:
    case N_ends_with:
    case N_fold_left:
    case N_fold_right:
    case N_fold_left_first:
    case N_uninitialized_copy:
    case N_uninitialized_fill: goto range;
    }
    *ok = false;
    return NILV;

range:
    // it may have no end: only as far as needed
    if (rg && x.t == T_IT &&
        (id == N_find || id == N_find_if || id == N_find_if_not || id == N_any_of || id == N_all_of ||
            id == N_none_of || id == N_contains) &&
        iter_len(iter_copy(x.it)) < 0) {
        struct iter *it = iter_copy(x.it);
        struct arr *l = arr_new(A_LIST, 0, 0);
        val proj = fn_arg(a, n, 2), p;
        f = id == N_find || id == N_contains ? follow(a[1]) : fn_arg(a, n, 1), o.p1 = proj;
        bool want = id != N_find_if_not && id != N_all_of, hit = false;
        while (!hit && iter_next(it, &p)) {
            apush(l, p);
            hit = (id == N_find || id == N_contains ? same(&o, p, f) : test(f, proj, p)) == want;
        }
        x.it->all = vA(l);
        if (id == N_any_of || id == N_contains) return vbool(hit);
        if (id == N_all_of || id == N_none_of) return vbool(!hit);
        return (val){ .t = T_PTR, .k = AT_ELEM, .n = hit ? l->n - 1 : l->n, .o = &l->h };
    }
    k = take_range(&r, a, n, rg);
    val *b = a + k;  // the other arguments
    int m = n - k;
    struct arr *t;
    switch (id) {
    case N_sort:
    case N_stable_sort:
        o.cmp = fn_arg(b, m, 0), o.p1 = o.p2 = fn_arg(b, m, 1);
        sort_rng(&r, &o, id == N_stable_sort);
        return rg ? r.last : NILV;
    case N_is_sorted:
    case N_is_sorted_until:
        o.cmp = fn_arg(b, m, 0), o.p1 = o.p2 = fn_arg(b, m, 1);
        for (i = 1; i < r.n && !lt(&o, rng_get(&r, i), rng_get(&r, i - 1)); i++) {}
        i = MIN(i, r.n);
        return id == N_is_sorted ? vbool(i >= r.n) : rng_it(&r, i);
    case N_find:
    case N_count:
    case N_contains:
        o.p1 = fn_arg(b, m, 1), y = follow(b[0]);
        for (i = 0, c = 0; i < r.n; i++)
            if (same(&o, rng_get(&r, i), y)) {
                if (id != N_count) break;
                c++;
            }
        return id == N_count ? vlong(c) : id == N_contains ? vbool(i < r.n) : rng_it(&r, i);
    case N_find_last:
    case N_find_last_if:
        o.p1 = fn_arg(b, m, 1), f = id == N_find_last_if ? fn_arg(b, m, 0) : follow(b[0]);
        for (i = r.n - 1; i >= 0 && !(id == N_find_last ? same(&o, rng_get(&r, i), f) : test(f, o.p1, rng_ref(&r, i)));
            i--) {}
        return subrange_new(i < 0 ? r.last : rng_it(&r, i), r.last);
    case N_find_if:
    case N_find_if_not:
    case N_count_if:
    case N_all_of:
    case N_any_of:
    case N_none_of: {
        val proj = fn_arg(b, m, 1);
        f = fn_arg(b, m, 0);
        bool stop = id != N_find_if_not && id != N_all_of;
        for (i = 0, c = 0; i < r.n; i++)
            if (test(f, proj, rng_ref(&r, i)) == stop) {
                if (id != N_count_if) break;
                c++;
            }
        return id == N_count_if                 ? vlong(c)
            : id == N_any_of                    ? vbool(i < r.n)
            : id == N_all_of || id == N_none_of ? vbool(i >= r.n)
                                                : rng_it(&r, i);
    }
    case N_for_each: {
        val proj = fn_arg(b, m, 1);
        f = follow(b[0]);
        if (b[0].t == T_REF) f = cpp_copy(f);
        for (i = 0; i < r.n; i++)
            fcall1(f.t == T_OBJ ? ref_obj(f) : f, proj.t ? fcall1(proj, rng_ref(&r, i)) : rng_ref(&r, i));
        return rg ? pair(r.last, f) : f;
    }
    case N_copy:
    case N_move:
    case N_uninitialized_copy: {
        val to = out_arg(b[0]);
        for (i = 0; i < r.n; i++) put_out(&to, id == N_move ? rv(rng_ref(&r, i)) : rng_ref(&r, i));
        return rg ? pair(r.last, to) : to;
    }
    case N_copy_if:
    case N_remove_copy:
    case N_remove_copy_if: {
        val to = out_arg(b[0]);
        bool neg = id != N_copy_if;
        f = id == N_remove_copy ? follow(b[1]) : fn_arg(b, m, 1), o.p1 = fn_arg(b, m, 2);
        for (i = 0; i < r.n; i++)
            if ((id == N_remove_copy ? same(&o, rng_get(&r, i), f) : test(f, o.p1, rng_ref(&r, i))) != neg)
                put_out(&to, rng_ref(&r, i));
        return rg ? pair(r.last, to) : to;
    }
    case N_reverse_copy: {
        val to = out_arg(b[0]);
        for (i = r.n - 1; i >= 0; i--) put_out(&to, rng_ref(&r, i));
        return rg ? pair(r.last, to) : to;
    }
    case N_unique_copy: {
        val to = out_arg(b[0]);
        o.cmp = fn_arg(b, m, 1);
        for (i = 0, j = 0; i < r.n; i++)
            if (!i || !same(&o, rng_ref(&r, j), rng_ref(&r, i))) j = i, put_out(&to, rng_ref(&r, i));
        return rg ? pair(r.last, to) : to;
    }
    case N_transform: {
        bool two = rg ? m > 2 && (is_range(b[0]) || (is_it(b[0]) && is_it(b[1]) && is_it(b[2]))) : m > 2;
        if (two) {
            if (rg) j = take_range(&q, b, m, true);
            else take_n(&q, b[0], r.n), j = 1;
            val to = out_arg(b[j]);
            f = fn_arg(b, m, (int)j + 1);
            for (i = 0; i < r.n && i < q.n; i++) put_out(&to, fcall2(f, rng_ref(&r, i), rng_ref(&q, i)));
            return rg ? pair(r.last, to) : to;
        }
        val to = out_arg(b[0]), proj = fn_arg(b, m, 2);
        f = fn_arg(b, m, 1);
        for (i = 0; i < r.n; i++) {
            v = proj.t ? fcall1(proj, rng_ref(&r, i)) : rng_ref(&r, i);
            put_out(&to, fcall1(f, v));
        }
        return rg ? pair(r.last, to) : to;
    }
    case N_generate:
        f = fn_arg(b, m, 0);
        for (i = 0; i < r.n; i++) cpp_assign(rng_ref(&r, i), fcall(f, NULL, 0));
        return rg ? r.last : NILV;
    case N_fill:
    case N_uninitialized_fill:
        for (i = 0; i < r.n; i++)
            cpp_assign(rng_ref(&r, i),
                b[0].t == T_REF                          ? lv(b[0])
                    : b[0].t >= T_STR && b[0].t != T_PTR ? ref_obj(b[0])
                                                         : b[0]);
        return rg ? r.last : NILV;
    case N_replace:
    case N_replace_if:
        f = id == N_replace_if ? fn_arg(b, m, 0) : cpp_copy(follow(b[0])), o.p1 = fn_arg(b, m, 2),
        y = cpp_copy(follow(b[1]));
        for (i = 0; i < r.n; i++)
            if (id == N_replace_if ? test(f, o.p1, rng_ref(&r, i)) : same(&o, rng_get(&r, i), f))
                cpp_assign(rng_ref(&r, i), y.t >= T_STR && y.t != T_PTR ? ref_obj(y) : y);
        return rg ? r.last : NILV;
    case N_replace_copy:
    case N_replace_copy_if: {
        val to = out_arg(b[0]);
        f = id == N_replace_copy_if ? fn_arg(b, m, 1) : follow(b[1]);
        for (i = 0; i < r.n; i++)
            put_out(&to,
                (id == N_replace_copy_if ? test(f, NILV, rng_ref(&r, i)) : same(&o, rng_get(&r, i), f))
                    ? lv(b[2])
                    : rng_ref(&r, i));
        return rg ? pair(r.last, to) : to;
    }
    case N_remove:
    case N_remove_if:
        f = id == N_remove_if ? fn_arg(b, m, 0) : cpp_copy(follow(b[0])), o.p1 = fn_arg(b, m, 1);
        for (i = 0, j = 0; i < r.n; i++) {
            v = rng_ref(&r, i);
            if (id == N_remove_if ? test(f, o.p1, v) : same(&o, follow(v), f)) continue;
            if (i != j) cpp_assign(rng_ref(&r, j), rv(v));
            j++;
        }
        return seq_result(rg, &r, j);
    case N_unique:
        o.cmp = fn_arg(b, m, 0), o.p1 = o.p2 = fn_arg(b, m, 1);
        for (i = 1, j = 0; i < r.n; i++) {
            if (same(&o, rng_ref(&r, j), rng_ref(&r, i))) continue;
            if (++j != i) cpp_assign(rng_ref(&r, j), rv(rng_ref(&r, i)));
        }
        return seq_result(rg, &r, r.n ? j + 1 : 0);
    case N_reverse:
        for (i = 0, j = r.n - 1; i < j; i++, j--) {
            v = rng_get(&r, i), y = rng_get(&r, j);
            rng_put(&r, i, y), rng_put(&r, j, v);
        }
        return rg ? r.last : NILV;
    case N_shuffle:
        t = lift(&r, 0);
        shuffle(RAW(t), r.n, b[0]);
        put_down(&r, t);
        return rg ? r.last : NILV;
    case N_sample: {
        val to = out_arg(b[0]);
        i64 want = to_i(b[1]), left = r.n;
        i = 0, want = MIN(want, left);
        if (left && rnd_span(b[2]) / (u64)left >= (u64)left)
            while (want && left >= 2) {
                u64 p = rnd_upto(b[2], (u64)left * (u64)(left - 1) - 1), p1 = p / (u64)(left - 1),
                    p2 = p % (u64)(left - 1);
                left--;
                if (p1 < (u64)want) put_out(&to, rng_ref(&r, i)), want--;
                i++;
                if (!want) break;
                left--;
                if (p2 < (u64)want) put_out(&to, rng_ref(&r, i)), want--;
                i++;
            }
        for (; want; i++)
            if (rnd_upto(b[2], (u64)--left) < (u64)want) put_out(&to, rng_ref(&r, i)), want--;
        return to;
    }
    case N_swap_ranges:
        if (rg) take_range(&q, b, m, true);
        else take_n(&q, b[0], r.n);
        for (i = 0; i < r.n && i < q.n; i++) swap_vals(rng_ref(&r, i), rng_ref(&q, i));
        return rng_it(&q, i);
    case N_partition: {
        f = fn_arg(b, m, 0);
        val proj = fn_arg(b, m, 1);
        for (i = 0, j = r.n;;) {
            while (i < j && test(f, proj, rng_ref(&r, i))) i++;
            if (i == j) break;
            j--;
            while (i < j && !test(f, proj, rng_ref(&r, j))) j--;
            if (i == j) break;
            v = rng_get(&r, i), y = rng_get(&r, j);
            rng_put(&r, i, y), rng_put(&r, j, v);
            i++;
        }
        return seq_result(rg, &r, i);
    }
    case N_stable_partition: {
        val proj = fn_arg(b, m, 1);
        t = lift(&r, r.n), f = fn_arg(b, m, 0);
        for (i = 0, j = 0, c = 0; i < r.n; i++)
            if (test(f, proj, rng_ref(&r, i))) RAW(t)[r.n + c++] = RAW(t)[i];
            else RAW(t)[j++] = RAW(t)[i];
        for (i = 0; i < c; i++) rng_put(&r, i, RAW(t)[r.n + i]);
        for (i = 0; i < j; i++) rng_put(&r, c + i, RAW(t)[i]);
        return seq_result(rg, &r, c);
    }
    case N_is_partitioned:
    case N_partition_point: {
        val proj = fn_arg(b, m, 1);
        f = fn_arg(b, m, 0);
        for (i = 0; i < r.n && test(f, proj, rng_ref(&r, i)); i++) {}
        if (id == N_partition_point) return rng_it(&r, i);
        for (; i < r.n && !test(f, proj, rng_ref(&r, i)); i++) {}
        return vbool(i == r.n);
    }
    case N_partition_copy: {
        val yes = out_arg(b[0]), no = out_arg(b[1]);
        f = fn_arg(b, m, 2);
        for (i = 0; i < r.n; i++) put_out(test(f, NILV, rng_ref(&r, i)) ? &yes : &no, rng_ref(&r, i));
        return pair(yes, no);
    }
    case N_lower_bound:
    case N_upper_bound:
    case N_binary_search:
    case N_equal_range: {
        y = follow(b[0]), o.cmp = fn_arg(b, m, 1);
        struct ord u = o;
        o.p1 = u.p2 = fn_arg(b, m, 2);
        i = id == N_upper_bound ? 0 : bound(&r, y, &o, false);
        if (id == N_lower_bound) return rng_it(&r, i);
        if (id == N_binary_search) return vbool(i < r.n && !lt(&u, y, rng_get(&r, i)));
        j = bound(&r, y, &u, true);
        if (id == N_upper_bound) return rng_it(&r, j);
        return rg ? subrange_new(rng_it(&r, i), rng_it(&r, j)) : pair(rng_it(&r, i), rng_it(&r, j));
    }
    case N_min_element:
    case N_max_element:
    case N_minmax_element: {
        i64 lo = 0, hi = 0;
        o.cmp = fn_arg(b, m, 0), o.p1 = o.p2 = fn_arg(b, m, 1);
        for (i = 1; i < r.n; i++) {
            if (id != N_max_element && lt(&o, rng_get(&r, i), rng_get(&r, lo))) lo = i;
            if (id == N_max_element ? lt(&o, rng_get(&r, hi), rng_get(&r, i))
                                    : id == N_minmax_element && !lt(&o, rng_get(&r, i), rng_get(&r, hi)))
                hi = i;
        }
        if (id == N_minmax_element) return pair(rng_it(&r, r.n ? lo : 0), rng_it(&r, r.n ? hi : 0));
        return rng_it(&r, id == N_min_element ? lo : hi);
    }
    case N_adjacent_find:
        o.cmp = fn_arg(b, m, 0), o.p1 = o.p2 = fn_arg(b, m, 1);
        for (i = 0; i + 1 < r.n && !same(&o, rng_ref(&r, i), rng_ref(&r, i + 1)); i++) {}
        return i + 1 < r.n ? rng_it(&r, i) : r.last;
    case N_find_first_of:
    case N_search:
    case N_find_end:
    case N_includes:
    case N_merge:
    case N_set_union:
    case N_set_intersection:
    case N_set_difference:
    case N_set_symmetric_difference:
    case N_lexicographical_compare:
    case N_lexicographical_compare_three_way:
    case N_starts_with:
    case N_ends_with:
    case N_partial_sort_copy: {
        k = take_range(&q, b, m, rg), b += k, m -= k;
        val to = NILV;
        if (id == N_merge || id == N_set_union || id == N_set_intersection || id == N_set_difference ||
            id == N_set_symmetric_difference)
            to = out_arg(b[0]), b++, m--;
        o.cmp = fn_arg(b, m, 0), o.p1 = fn_arg(b, m, 1), o.p2 = fn_arg(b, m, 2);
        struct ord u = { o.cmp, o.p2, o.p1 };
        i = j = 0;
        switch (id) {
        case N_find_first_of:
            for (; i < r.n; i++)
                for (j = 0; j < q.n; j++)
                    if (same(&o, rng_ref(&r, i), rng_ref(&q, j))) return rng_it(&r, i);
            return r.last;
        case N_search:
        case N_starts_with:
        case N_ends_with:
        case N_find_end: {
            i64 at = -1;
            if (id == N_ends_with) i = MAX(r.n - q.n, 0);
            for (; i + q.n <= r.n; i++) {
                for (j = 0; j < q.n && same(&o, rng_ref(&r, i + j), rng_ref(&q, j)); j++) {}
                if (j == q.n) {
                    at = i;
                    if (id != N_find_end) break;
                }
                if (id == N_starts_with || id == N_ends_with) break;
            }
            if (id == N_starts_with || id == N_ends_with) return vbool(at >= 0);
            if (id == N_find_end && !q.n) at = -1;
            if (rg) return at < 0 ? subrange_new(r.last, r.last) : subrange_new(rng_it(&r, at), rng_it(&r, at + q.n));
            return at < 0 ? r.last : rng_it(&r, at);
        }
        case N_includes:
            while (j < q.n) {
                if (i == r.n || lt(&u, rng_get(&q, j), rng_get(&r, i))) return vbool(false);
                if (!lt(&o, rng_get(&r, i), rng_get(&q, j))) j++;
                i++;
            }
            return vbool(true);
        case N_lexicographical_compare:
            for (; i < r.n && i < q.n; i++) {
                if (lt(&o, rng_get(&r, i), rng_get(&q, i))) return vbool(true);
                if (lt(&u, rng_get(&q, i), rng_get(&r, i))) return vbool(false);
            }
            return vbool(i == r.n && i < q.n);
        case N_lexicographical_compare_three_way:
            for (; i < r.n && i < q.n; i++) {
                v = follow(o.cmp.t ? fcall2(o.cmp, rng_ref(&r, i), rng_ref(&q, i))
                                   : cpp_oper2(E_CMP3, rng_get(&r, i), rng_get(&q, i)));
                if (v.i) return v;
            }
            return compare(E_CMP3, vlong(r.n), vlong(q.n));
        case N_partial_sort_copy:
            t = lift(&r, 0), c = MIN(r.n, q.n);
            merge_vals(RAW(t), RAW(arr_new(A_LIST, 0, (u32)r.n + 1)), r.n, &o);
            for (i = 0; i < c; i++) cpp_assign(rng_ref(&q, i), RAW(t)[i].t >= T_STR ? ref_obj(RAW(t)[i]) : RAW(t)[i]);
            return rng_it(&q, c);
        case N_merge:
            while (i < r.n || j < q.n) {
                bool second = i == r.n || (j < q.n && lt(&u, rng_get(&q, j), rng_get(&r, i)));
                put_out(&to, second ? rng_ref(&q, j) : rng_ref(&r, i));
                if (second) j++;
                else i++;
            }
            return to;
        }
        while (i < r.n || j < q.n) {  // the set operations
            int w = i == r.n                             ? 1
                : j == q.n                               ? -1
                : lt(&o, rng_get(&r, i), rng_get(&q, j)) ? -1
                : lt(&u, rng_get(&q, j), rng_get(&r, i)) ? 1
                                                         : 0;
            if (w < 0       ? id != N_set_intersection
                    : w > 0 ? id == N_set_union || id == N_set_symmetric_difference
                            : id == N_set_union || id == N_set_intersection)
                put_out(&to, w > 0 ? rng_ref(&q, j) : rng_ref(&r, i));
            if (w <= 0) i++;
            if (w >= 0) j++;
        }
        return to;
    }
    case N_search_n:
        c = to_i(b[0]), y = follow(b[1]), o.cmp = fn_arg(b, m, 2);
        for (i = 0; i + c <= r.n; i++) {
            for (j = 0; j < c && same(&o, rng_ref(&r, i + j), y); j++) {}
            if (j == c) return rg ? subrange_new(rng_it(&r, i), rng_it(&r, i + c)) : rng_it(&r, i);
        }
        return rg ? subrange_new(r.last, r.last) : r.last;
    case N_equal:
    case N_mismatch:
    case N_is_permutation:
        if (rg || (m > 1 && is_it(b[1]))) k = take_range(&q, b, m, rg);
        else {
            val s = follow(b[0]);
            c = s.t == T_PTR && s.k == AT_ELEM && id == N_mismatch && s.o->kind == K_ARR ? MIN(r.n, (i64)s.a->n - s.n)
                                                                                         : r.n;
            take_n(&q, b[0], c), k = 1;
        }
        b += k, m -= k;
        o.cmp = fn_arg(b, m, 0), o.p1 = fn_arg(b, m, 1), o.p2 = fn_arg(b, m, 2);
        if (id == N_is_permutation) {
            if (r.n != q.n) return vbool(false);
            t = arr_new(A_LIST, T_BOOL, (u32)MAX(q.n, 1));
            for (i = 0; i < r.n; i++) {
                for (j = 0; j < q.n && (aget(t, (u32)j).i || !same(&o, rng_ref(&r, i), rng_ref(&q, j))); j++) {}
                if (j == q.n) return vbool(false);
                aset(t, (u32)j, vbool(true));
            }
            return vbool(true);
        }
        for (i = 0; i < r.n && i < q.n && same(&o, rng_ref(&r, i), rng_ref(&q, i)); i++) {}
        return id == N_equal ? vbool(i == r.n && i == q.n) : pair(rng_it(&r, i), rng_it(&q, i));
    case N_next_permutation:
    case N_prev_permutation: {
        o.cmp = fn_arg(b, m, 0), o.p1 = o.p2 = fn_arg(b, m, 1);
        if (r.n < 2) return vbool(false);
        t = lift(&r, 0);
        bool more = permute(RAW(t), r.n, &o, id == N_prev_permutation);
        put_down(&r, t);
        return rg ? pair(vbool(more), r.last) : vbool(more);
    }
    case N_accumulate:
    case N_reduce:
    case N_fold_left:
        v = m ? cpp_take(b[0]) : value_init(&r), f = fn_arg(b, m, 1);
        for (i = 0; i < r.n; i++) v = sum_step(v, f, E_ADD, rng_ref(&r, i));
        return v;
    case N_fold_right:
        v = cpp_take(b[0]), f = fn_arg(b, m, 1);
        for (i = r.n - 1; i >= 0; i--) {
            y = fcall2(f, rng_ref(&r, i), v);
            v = y.t == T_REF ? cpp_take(y) : y;
        }
        return v;
    case N_fold_left_first:
        if (!r.n) return opt_new(NILV);
        v = cpp_copy(rng_get(&r, 0)), f = fn_arg(b, m, 0);
        for (i = 1; i < r.n; i++) v = sum_step(v, f, E_ADD, rng_ref(&r, i));
        return opt_new(v);
    case N_inner_product:
    case N_transform_reduce:
        if (id == N_transform_reduce && (m < 2 || !is_it(b[0]) || m == 3)) {  // (first, last, init, reduce, transform)
            v = cpp_take(b[0]), f = fn_arg(b, m, 1), y = fn_arg(b, m, 2);
            for (i = 0; i < r.n; i++) v = sum_step(v, f, E_ADD, fcall1(y, rng_ref(&r, i)));
            return v;
        }
        take_n(&q, b[0], r.n);
        v = cpp_take(b[1]), f = fn_arg(b, m, 2), y = fn_arg(b, m, 3);
        for (i = 0; i < r.n; i++)
            v = sum_step(v, f, E_ADD,
                y.t ? fcall2(y, rng_ref(&r, i), rng_ref(&q, i)) : cpp_oper2(E_MUL, rng_get(&r, i), rng_get(&q, i)));
        return v;
    case N_partial_sum:
    case N_inclusive_scan:
    case N_exclusive_scan:
    case N_transform_inclusive_scan:
    case N_transform_exclusive_scan: {
        val to = out_arg(b[0]), conv = NILV;
        bool ex = id == N_exclusive_scan || id == N_transform_exclusive_scan;
        if (ex) v = cpp_take(b[1]), f = fn_arg(b, m, 2), conv = fn_arg(b, m, 3);
        else if (id == N_transform_inclusive_scan)
            f = fn_arg(b, m, 1), conv = fn_arg(b, m, 2), v = m > 3 ? cpp_take(b[3]) : NILV;
        else f = fn_arg(b, m, 1), v = m > 2 ? cpp_take(b[2]) : NILV;
        for (i = 0; i < r.n; i++) {
            y = conv.t ? fcall1(conv, rng_ref(&r, i)) : rng_ref(&r, i);
            if (ex) put_out(&to, v.t >= T_STR ? ref_obj(v) : v), v = sum_step(v, f, E_ADD, y);
            else v = v.t ? sum_step(v, f, E_ADD, y) : cpp_take(y), put_out(&to, v.t >= T_STR ? cpp_copy(v) : v);
        }
        return to;
    }
    case N_adjacent_difference: {
        val to = out_arg(b[0]), old = NILV;
        f = fn_arg(b, m, 1);
        for (i = 0; i < r.n; i++) {
            v = cpp_copy(rng_get(&r, i));
            put_out(&to, !i ? v : f.t ? fcall2(f, v, old) : cpp_oper2(E_SUB, v, old));
            old = v;
        }
        return to;
    }
    case N_iota:
        v = cpp_take(b[0]);
        for (i = 0; i < r.n; i++) {
            cpp_assign(rng_ref(&r, i), v);
            v = IS_NUM(v) ? cast_num(arith(E_ADD, v, vint(1)), v.t) : it_inc(v, 1);
        }
        return NILV;
    case N_make_heap:
    case N_push_heap:
    case N_pop_heap:
    case N_sort_heap:
    case N_is_heap:
        o.cmp = fn_arg(b, m, 0), o.p1 = o.p2 = fn_arg(b, m, 1);
        t = lift(&r, 0);
        if (id == N_is_heap) {
            for (i = 1; i < r.n; i++)
                if (lt(&o, RAW(t)[(i - 1) / 2], RAW(t)[i])) return vbool(false);
            return vbool(true);
        }
        if (id == N_make_heap) heap_up(RAW(t), r.n, &o);
        else if (id == N_push_heap && r.n) sift_up(RAW(t), r.n - 1, 0, RAW(t)[r.n - 1], &o);
        else if (id == N_pop_heap) heap_out(RAW(t), r.n, &o);
        else if (id == N_sort_heap) heap_sorted(RAW(t), r.n, &o);
        put_down(&r, t);
        return rg ? r.last : NILV;
    }
    *ok = false;
    return NILV;
}
