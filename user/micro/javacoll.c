// SPDX-License-Identifier: GPL-3.0-or-later
// The library of Micro Java, second part: lists, queues, maps, sets, streams, Arrays and Collections.
#include "javalib.h"

static const u8 stream_tag[] = { 0, 0, T_I32, T_I64, T_F64 };

// ---- streams ------------------------------------------------------------------------------------
val j_stream(struct iter *it, int kind) {
    it->h.flag = (u8)kind;
    return vI(it);
}

static val list_stream(val list, int kind) { return j_stream(iter_new(I_ARR, list, NILV), kind); }

static val optional(int kind, bool has, val v) {
    static const char *const n[] = { "Optional", "Optional", "OptionalInt", "OptionalLong", "OptionalDouble" };
    if (!has) return j_static(n[kind], "empty", NULL, 0);
    if (kind == S_OBJ && v.t == T_NIL) throw_new("NullPointerException", NULL);
    return j_static(n[kind], "of", &v, 1);
}

static val whole(struct fun *me, val *a, int n)  // sorted(), distinct(): need everything that comes

{
    (void)n;
    struct arr *l = iter_list(a[0]);
    if (me->m == 1) {
        sort_arr(l, 0, l->n, me->self);
        return vA(l);
    }
    struct map *m = map_new(M_LINKED, true);
    for (u32 i = 0; i < l->n; i++) map_put(m, aget(l, i), NILV, NULL);
    return vobj(T_MAP, m);
}

static val lazy(struct iter *it, int kind, int what, val arg) {
    struct iter *once = iter_new(I_ONCE, NILV, NILV);
    once->x = vI(it);
    return j_stream(iter_new(I_FLAT, vI(once), vobj(T_FUN, fun_nat(whole, what, arg))), kind);
}

static val mapped(val src, val fn, int kind) {
    struct iter *it = iter_new(I_MAPF, src, fn);
    it->n = kind == S_OBJ ? -1 : stream_tag[kind];
    return j_stream(it, kind);
}

static val collect(val it, val c) {
    // class Collector in prelude.java
    val s = c.in->f[0], add = c.in->f[1], fin = c.in->f[2], x, o = call_val(s, NULL, 0);
    while (iter_next(it.it, &x)) call2(add, o, box(x));
    return fin.t == T_NIL ? o : box(call1(fin, o));
}

static val range(i64 from, i64 to, int kind) {
    struct iter *it = iter_new(I_RANGE, NILV, NILV);
    it->i = from, it->n = to, it->x = mk(stream_tag[kind], 0);
    return j_stream(it, kind);
}

static val list_adder(struct fun *me, val *a, int n) {
    (void)n;
    apush(me->self.a, box(a[0]));
    return NILV;
}

static void sum_up(double *s, double *c, double x)  // with a correction, the way DoubleStream adds

{
    double t = x - *c, v = *s + t;
    *c = (v - *s) - t, *s = v;
}

static val iterator_method(struct iter *it, struct sym *m, val *a, int n) {
    val f = n ? a[0] : NILV, x;
    switch (m->id) {
    case N_hasNext:
        if (it->kind == I_JLIST) return vbool(it->i != it->src.a->n);
        if (it->kind == I_MAP) return vbool(it->e && it->n > 0);
        if (!it->peeked) {
            if (!iter_next(it, &x)) x = NOVAL;
            it->peek = x, it->peeked = 1;
        }
        return vbool(it->peek.t != T_TAGS);
    case N_next:
    case N_nextInt:
    case N_nextLong:
    case N_nextDouble:
        if (!iter_next(it, &x)) throw_new("java.util.NoSuchElementException", NULL);
        return x;
    case N_remove:
        if (it->kind == I_JLIST) {
            if (it->n < 0) throw_new("IllegalStateException", NULL);
            if (it->mod != it->src.a->mod) throw_new("java.util.ConcurrentModificationException", NULL);
            adel(it->src.a, (u32)it->n, 1);
            it->i = it->n, it->n = -1, it->mod = it->src.a->mod;
        } else if (it->kind == I_MAP) {
            if (it->peek.t != T_ENT) throw_new("IllegalStateException", NULL);
            map_del(it->src.m, it->peek.e);
            it->peek = NILV, it->mod = it->src.m->mod;
        } else throw_new("UnsupportedOperationException", "remove");
        return NILV;
    case N_forEachRemaining:
        while (iter_next(it, &x)) call1(f, x);
        return NILV;
    }
    if (it->kind != I_JLIST) return NOVAL;
    switch (m->id) {  // ListIterator
    case N_hasPrevious: return vbool(it->i > 0);
    case N_previous:
        if (it->i <= 0) throw_new("java.util.NoSuchElementException", NULL);
        it->n = --it->i;
        return aget(it->src.a, (u32)it->i);
    case N_nextIndex: return vint(it->i);
    case N_previousIndex: return vint(it->i - 1);
    case N_set:
        if (it->n < 0) throw_new("IllegalStateException", NULL);
        aset(it->src.a, (u32)it->n, box(f));
        return NILV;
    case N_add: ainsert(it->src.a, (u32)it->i++, box(f)), it->n = -1, it->mod = it->src.a->mod; return NILV;
    }
    return NOVAL;
}

val j_stream_method(val self, struct sym *m, val *a, int n) {
    int k = self.o->flag;
    val f = n ? a[0] : NILV, x, r;
    struct iter *it = self.it;
    if (k == S_ITER) return iterator_method(it, m, a, n);
    if (m->id != N_getClass && m->id != N_hashCode && m->id != N_toString && m->id != N_equals && m->id != N_close &&
        m->id != N_parallel && m->id != N_sequential && m->id != N_unordered && m->id != N_onClose &&
        m->id != N_isParallel) {
        if (it->used) throw_new("IllegalStateException", "stream has already been operated upon or closed");
        it->used = 1;
    }
    switch (m->id) {
    case N_filter: return j_stream(iter_new(I_FILTER, self, f), k);
    case N_map: return mapped(self, f, k);
    case N_mapToInt: return mapped(self, f, S_INT);
    case N_mapToLong: return mapped(self, f, S_LONG);
    case N_mapToDouble: return mapped(self, f, S_DBL);
    case N_mapToObj: return mapped(self, f, S_OBJ);
    case N_boxed: return mapped(self, NILV, S_OBJ);
    case N_asDoubleStream: return mapped(self, NILV, S_DBL);
    case N_asLongStream: return mapped(self, NILV, S_LONG);
    case N_flatMap: return j_stream(iter_new(I_FLAT, self, f), k);
    case N_flatMapToInt: return j_stream(iter_new(I_FLAT, self, f), S_INT);
    case N_distinct: return lazy(it, k, 2, NILV);
    case N_sorted: return lazy(it, k, 1, f);
    case N_limit:
        if (to_i(f) < 0) throw_new("IllegalArgumentException", "%lld", (long long)to_i(f));
        it = iter_new(I_TAKE, self, NILV), it->n = to_i(f);
        return j_stream(it, k);
    case N_skip:
        if (to_i(f) < 0) throw_new("IllegalArgumentException", "%lld", (long long)to_i(f));
        it = iter_new(I_SKIP, self, NILV), it->n = to_i(f);
        return j_stream(it, k);
    case N_peek: return j_stream(iter_new(I_INSPECT, self, f), k);
    case N_takeWhile: return j_stream(iter_new(I_TAKEW, self, f), k);
    case N_dropWhile: return j_stream(iter_new(I_SKIPW, self, f), k);
    case N_parallel:
    case N_sequential:
    case N_unordered:
    case N_onClose: return self;
    case N_close: return NILV;
    case N_isParallel: return vbool(false);
    case N_iterator: return j_stream(it, S_ITER);
    case N_forEach:
    case N_forEachOrdered:
        while (iter_next(it, &x)) call1(f, x);
        return NILV;
    case N_collect:
        if (n == 1) return collect(self, f);
        r = call_val(f, NULL, 0);
        while (iter_next(it, &x)) call2(a[1], r, x);
        return r;
    case N_toList:
        r = vA(iter_list(self));
        r.a->h.flag = A_CONST;
        return r;
    case N_toArray: {
        struct arr *l = iter_list(self);
        if (k == S_OBJ) {
            struct type *e = j_type("Object");
            if (n) {
                val t = vint(l->n);
                r = call_val(f, &t, 1);
                e = r.a->ty->arg[0];
            }
            r = java_array(e, (int)l->n);
        } else r = java_array(prim(stream_tag[k]), (int)l->n);
        for (u32 i = 0; i < l->n; i++) aset(r.a, i, aget(l, i));
        return r;
    }
    case N_reduce: {
        bool has = n > 1;
        val op = n > 1 ? a[1] : f;
        r = f;
        while (iter_next(it, &x)) r = has ? call2(op, r, x) : x, has = true;
        if (k != S_OBJ && has) r = cast_num(r, stream_tag[k]);
        return n > 1 ? r : optional(k, has, r);
    }
    case N_count: {
        i64 c = 0;
        while (iter_next(it, &x)) c++;
        return vlong(c);
    }
    case N_sum: {
        double s = 0, c = 0;
        if (k == S_DBL) {
            while (iter_next(it, &x)) sum_up(&s, &c, to_d(x));
            return vdbl(s - c);
        }
        for (r = mk(stream_tag[k], 0); iter_next(it, &x);) r = arith(E_ADD, r, x);
        return r;
    }
    case N_average: {
        double s = 0, c = 0;
        i64 q = 0, i = 0;
        for (; iter_next(it, &x); q++)
            if (k == S_DBL) sum_up(&s, &c, to_d(x));
            else i += x.i;
        return optional(S_DBL, q > 0, vdbl(k == S_DBL ? (s - c) / (double)q : (double)i / (double)q));
    }
    case N_max:
    case N_min: {
        bool has = false;
        for (r = NILV; iter_next(it, &x); has = true) {
            int c = !has ? 0 : n ? (int)to_i(call2(f, x, r)) : cmp_val(x, r);
            if (!has || (m->id == N_max ? c > 0 : c < 0)) r = x;
        }
        return optional(k, has, r);
    }
    case N_anyMatch:
    case N_noneMatch:
        while (iter_next(it, &x))
            if (truthy(call1(f, x))) return vbool(m->id == N_anyMatch);
        return vbool(m->id == N_noneMatch);
    case N_allMatch:
        while (iter_next(it, &x))
            if (!truthy(call1(f, x))) return vbool(false);
        return vbool(true);
    case N_findFirst:
    case N_findAny: {
        bool has = iter_next(it, &x);
        return optional(k, has, x);
    }
    case N_summaryStatistics: {
        r = java_new(j_class(k == S_INT    ? "IntSummaryStatistics"
                             : k == S_LONG ? "LongSummaryStatistics"
                                           : "DoubleSummaryStatistics"),
            NULL, 0, NULL);
        while (iter_next(it, &x)) call_name(r, "accept", &x, 1);
        return r;
    }
    case N_mapMulti: {
        val l = list_new();
        while (iter_next(it, &x)) call2(f, x, vobj(T_FUN, fun_nat(list_adder, 0, l)));
        return list_stream(l, S_OBJ);
    }
    }
    return NOVAL;
}

static val stream_static(int kind, struct sym *m, val *a, int n) {
    struct iter *it;
    switch (m->id) {
    case N_of:
    case N_ofNullable: {
        val l = list_new();
        if (n == 1 && a[0].t == T_ARR && a[0].a->h.flag == A_ARRAY) l = a[0];
        else if (m->id == N_of || a[0].t != T_NIL)
            for (int i = 0; i < n; i++) apush(l.a, kind == S_OBJ ? box(a[i]) : cast_num(a[i], stream_tag[kind]));
        return list_stream(l, kind);
    }
    case N_empty: return list_stream(list_new(), kind);
    case N_range: return range(to_i(a[0]), to_i(a[1]), kind);
    case N_rangeClosed: return range(to_i(a[0]), to_i(a[1]) + 1, kind);
    case N_iterate:
        it = iter_new(I_SUCC, NILV, a[n - 1]);
        it->x = kind == S_OBJ ? box(a[0]) : cast_num(a[0], stream_tag[kind]);
        if (n == 3) return j_stream(iter_new(I_TAKEW, j_stream(it, kind), a[1]), kind);
        return j_stream(it, kind);
    case N_generate: return j_stream(iter_new(I_FROMFN, NILV, a[0]), kind);
    case N_concat: it = iter_new(I_CHAIN, a[0], NILV), it->x = a[1]; return j_stream(it, kind);
    }
    return NOVAL;
}

// ---- lists and queues ---------------------------------------------------------------------------
static _Noreturn void bad_index(i64 i, i64 n) {
    throw_new("IndexOutOfBoundsException", "Index %lld out of bounds for length %lld", (long long)i, (long long)n);
}

static _Noreturn void bad_get(struct arr *l, i64 i)  // every list has its own words

{
    bool two = l->h.flag == A_CONST && l->n < 3, linked = l->h.flag == A_LIST && l->ty;
    if (l->h.flag == A_FIXED || (l->h.flag == A_CONST && !two))
        throw_new("ArrayIndexOutOfBoundsException", "Index %lld out of bounds for length %u", (long long)i, l->n);
    if (l->h.flag == A_STACK)
        throw_new("ArrayIndexOutOfBoundsException",
            i < 0 ? "Index %lld out of bounds for length %u" : "Array index out of range: %lld", (long long)i, l->n);
    if (two || linked)
        throw_new(
            "IndexOutOfBoundsException", linked ? "Index: %lld, Size: %u" : "Index: %lld Size: %u", (long long)i, l->n);
    bad_index(i, l->n);
}

static int heap_cmp(struct arr *h, val a, val b) {
    return h->cmp.t == T_NIL ? cmp_val(a, b) : (int)to_i(call2(h->cmp, a, b));
}

// step by step like java.util.PriorityQueue, for the same order inside
static void sift_up(struct arr *h, u32 k, val x) {
    while (k > 0) {
        u32 p = (k - 1) / 2;
        val e = aget(h, p);
        if (heap_cmp(h, x, e) >= 0) break;
        aset(h, k, e), k = p;
    }
    aset(h, k, x);
}

static void sift_down(struct arr *h, u32 k, val x) {
    u32 half = h->n / 2;
    while (k < half) {
        u32 c = 2 * k + 1;
        val e = aget(h, c);
        if (c + 1 < h->n && heap_cmp(h, e, aget(h, c + 1)) > 0) e = aget(h, ++c);
        if (heap_cmp(h, x, e) <= 0) break;
        aset(h, k, e), k = c;
    }
    aset(h, k, x);
}

static void heapify(struct arr *h) {
    for (i64 i = (i64)h->n / 2 - 1; i >= 0; i--) sift_down(h, (u32)i, aget(h, (u32)i));
}

static void heap_push(struct arr *h, val x) {
    if (x.t == T_NIL) throw_new("NullPointerException", NULL);
    if (!h->n) heap_cmp(h, x, x);  // reports elements that cannot be compared
    apush(h, x);
    sift_up(h, h->n - 1, x);
}

static val drop_last(struct arr *l) {
    val r = aget(l, l->n - 1);
    l->n--, l->mod++;
    return r;
}

static val heap_pop(struct arr *h) {
    val r = aget(h, 0), x = drop_last(h);
    if (h->n) sift_down(h, 0, x);
    return r;
}

static i64 index_of(struct arr *l, val x) {
    for (u32 i = 0; i < l->n; i++)
        if (eq_val(x, aget(l, i))) return i;
    return -1;
}

static val ent_part(struct ent *e, i64 mode) {
    return mode == IT_KEY ? e->k : mode == IT_VALUE ? e->v : vobj(T_ENT, e);
}

struct arr *j_view_list(struct nat *v) {
    struct arr *r = arr_new(A_LIST, 0, 0);
    for (struct ent *e = map_first(v->a.m); e; e = map_next(v->a.m, e)) apush(r, ent_part(e, v->i));
    return r;
}

val j_as_list(val v) {
    if (v.t == T_OBJ && j_native_base(v.in).t) v = j_native_base(v.in);
    if (v.t == T_ARR) return v;
    if (v.t == T_NAT && v.na->type == J_VIEW) return vA(j_view_list(v.na));
    if (v.t == T_NIL) throw_new("NullPointerException", NULL);
    return vA(iter_list(v));
}

static bool contains(val c, val x) {
    if (c.t == T_OBJ && j_native_base(c.in).t) c = j_native_base(c.in);
    if (c.t == T_MAP) return map_find(c.m, x) != NULL;
    if (c.t == T_NAT && c.na->type == J_VIEW && c.na->i == IT_KEY) return map_find(c.na->a.m, x) != NULL;
    return index_of(j_as_list(c).a, x) >= 0;
}

static val list_iter(struct arr *l, i64 from) {
    struct iter *it = iter_new(I_JLIST, vA(l), NILV);
    it->i = from, it->n = -1, it->mod = l->mod;
    return vI(it);
}

static val backwards(struct arr *l) {
    val c = list_new();
    for (i64 i = (i64)l->n - 1; i >= 0; i--) apush(c.a, aget(l, (u32)i));
    return c;
}

static void may_set(struct arr *l) {
    if (l->h.flag == A_CONST) throw_new("UnsupportedOperationException", NULL);
}

static void may_grow(struct arr *l) {
    if (l->h.flag == A_CONST || l->h.flag == A_FIXED) throw_new("UnsupportedOperationException", NULL);
}

static val to_array(val coll, val *a, int n) {
    struct arr *l = j_as_list(coll).a;
    struct type *e = j_type("Object");
    if (n && a[0].t == T_ARR) e = a[0].a->ty->arg[0];
    else if (n) {
        val z = vint(0);
        e = call_val(a[0], &z, 1).a->ty->arg[0];
    }
    val r = java_array(e, (int)l->n);
    for (u32 i = 0; i < l->n; i++) {
        if (r.a->mod) java_array_check(r.a, aget(l, i));
        aset(r.a, i, aget(l, i));
    }
    return r;
}

static val list_remove(struct arr *l, val x, bool noindex) {
    if (IS_INT(x) && !x.k && x.t != T_CHAR && !noindex) {  // remove(int index)
        if (x.i < 0 || x.i >= l->n) bad_index(x.i, l->n);
        val r = aget(l, (u32)x.i);
        adel(l, (u32)x.i, 1);
        return r;
    }
    i64 i = index_of(l, x);
    if (i < 0) return vbool(false);
    if (l->h.flag == A_HEAP) {
        val y = drop_last(l);
        if ((u32)i != l->n) {
            sift_down(l, (u32)i, y);
            val z = aget(l, (u32)i);
            if (z.t == y.t && z.i == y.i) sift_up(l, (u32)i, y);
        }
    } else adel(l, (u32)i, 1);
    return vbool(true);
}

static bool keep_only(struct arr *l, int id, val x)  // removeAll, retainAll, removeIf

{
    struct arr *k = arr_new(A_LIST, 0, 0);
    for (u32 i = 0; i < l->n; i++) {
        val e = aget(l, i);
        if (!(id == N_removeIf ? truthy(call1(x, e)) : contains(x, e) == (id == N_removeAll))) apush(k, e);
    }
    if (k->n == l->n) return false;
    l->b = k->b, l->off = 0, l->cap = k->cap, l->n = k->n, l->h.ek = 0, l->mod++;
    if (l->h.flag == A_HEAP) heapify(l);
    return true;
}

val j_list_method(val self, struct sym *m, val *a, int n) {
    struct arr *l = self.a;
    int flag = l->h.flag;
    val x = n ? a[0] : NILV, r;
    bool noindex = flag == A_DEQUE || flag == A_HEAP;
    if (flag == A_ARRAY) return m->id == N_clone ? r = vA(acopy(l)), r.a->ty = l->ty, r : NOVAL;
    switch (m->id) {
    case N_size: return vint(l->n);
    case N_isEmpty:
    case N_empty: return vbool(!l->n);
    case N_get:
    case N_elementAt:
        if (noindex) return NOVAL;
        if (to_i(x) < 0 || to_i(x) >= l->n) bad_get(l, to_i(x));
        return aget(l, (u32)to_i(x));
    case N_set:
        may_set(l);
        if (to_i(x) < 0 || to_i(x) >= l->n) bad_get(l, to_i(x));
        r = aget(l, (u32)to_i(x));
        aset(l, (u32)to_i(x), box(a[1]));
        return r;
    case N_add:
    case N_addElement:
    case N_offer:
    case N_put:
        may_grow(l);
        if (n == 2 && m->id == N_add) {
            if (to_i(x) < 0 || to_i(x) > l->n)
                throw_new("IndexOutOfBoundsException", "Index: %lld, Size: %u", (long long)to_i(x), l->n);
            ainsert(l, (u32)to_i(x), box(a[1]));
            return NILV;
        }
        if (flag == A_HEAP) heap_push(l, box(x));
        else {
            if (flag == A_DEQUE && x.t == T_NIL) throw_new("NullPointerException", NULL);
            apush(l, box(x));
        }
        return vbool(true);
    case N_push:
        if (flag == A_DEQUE && x.t == T_NIL) throw_new("NullPointerException", NULL);
        if (flag == A_STACK) apush(l, box(x));
        else afront(l, box(x));
        return x;
    case N_addFirst:
    case N_offerFirst:
        may_grow(l);
        if (flag == A_DEQUE && x.t == T_NIL) throw_new("NullPointerException", NULL);
        afront(l, box(x));
        return vbool(true);
    case N_addLast:
    case N_offerLast:
        may_grow(l);
        if (flag == A_DEQUE && x.t == T_NIL) throw_new("NullPointerException", NULL);
        apush(l, box(x));
        return vbool(true);
    case N_pop:
    case N_peek:
        if (flag == A_STACK) {
            if (!l->n) throw_new("java.util.EmptyStackException", NULL);
            return m->id == N_pop ? drop_last(l) : aget(l, l->n - 1);
        }
        if (m->id == N_peek) return l->n ? aget(l, 0) : NILV;
        goto first;
    case N_remove:
        may_grow(l);
        if (n) return list_remove(l, x, noindex);
    first:
    case N_removeFirst:
    case N_take:
        if (!l->n) throw_new("java.util.NoSuchElementException", NULL);
        may_grow(l);
        goto poll;
    case N_poll:
    case N_pollFirst:
        if (!l->n) return NILV;
    poll:
        if (flag == A_HEAP) return heap_pop(l);
        r = aget(l, 0);
        adel(l, 0, 1);
        return r;
    case N_element:
    case N_getFirst:
    case N_firstElement:
    case N_first:
        if (!l->n) throw_new("java.util.NoSuchElementException", NULL);
        return aget(l, 0);
    case N_peekFirst: return l->n ? aget(l, 0) : NILV;
    case N_peekLast: return l->n ? aget(l, l->n - 1) : NILV;
    case N_pollLast: return l->n ? drop_last(l) : NILV;
    case N_removeLast:
        if (!l->n) throw_new("java.util.NoSuchElementException", NULL);
        may_grow(l);
        return drop_last(l);
    case N_getLast:
    case N_lastElement:
        if (!l->n) throw_new("java.util.NoSuchElementException", NULL);
        return aget(l, l->n - 1);
    case N_search:
        for (i64 i = (i64)l->n - 1; i >= 0; i--)
            if (eq_val(x, aget(l, (u32)i))) return vint(l->n - i);
        return vint(-1);
    case N_clear:
        may_grow(l);
        // subList(a, b).clear()
        if (l->cmp.t == T_ARR && l->cmp.a->b == l->b && l->n) adel(l->cmp.a, l->off - l->cmp.a->off, l->n);
        l->n = l->off = 0, l->b = NULL, l->cap = 0, l->mod++;
        return NILV;
    case N_contains: return vbool(index_of(l, x) >= 0);
    case N_indexOf: return vint(index_of(l, x));
    case N_lastIndexOf:
        for (i64 i = (i64)l->n - 1; i >= 0; i--)
            if (eq_val(x, aget(l, (u32)i))) return vint(i);
        return vint(-1);
    case N_addAll: {
        may_grow(l);
        u32 at = n > 1 ? (u32)to_i(a[0]) : l->n;
        if (at > l->n) throw_new("IndexOutOfBoundsException", "Index: %u, Size: %u", at, l->n);
        struct arr *o = acopy(j_as_list(a[n - 1]).a);
        for (u32 i = 0; i < o->n; i++)
            if (flag == A_HEAP) heap_push(l, box(aget(o, i)));
            else if (at + i < l->n) ainsert(l, at + i, box(aget(o, i)));
            else apush(l, box(aget(o, i)));
        return vbool(o->n > 0);
    }
    case N_removeAll:
    case N_retainAll:
    case N_removeIf: may_grow(l); return vbool(keep_only(l, m->id, x));
    case N_containsAll: {
        struct arr *o = j_as_list(x).a;
        for (u32 i = 0; i < o->n; i++)
            if (index_of(l, aget(o, i)) < 0) return vbool(false);
        return vbool(true);
    }
    case N_replaceAll:
        may_set(l);
        for (u32 i = 0; i < l->n; i++) aset(l, i, box(call1(x, aget(l, i))));
        return NILV;
    case N_forEach: {
        u32 mod = l->mod;
        for (u32 i = 0; i < l->n && l->mod == mod; i++) call1(x, aget(l, i));
        if (l->mod != mod) throw_new("java.util.ConcurrentModificationException", NULL);
        return NILV;
    }
    case N_sort: may_set(l), sort_arr(l, 0, l->n, x), l->mod++; return NILV;
    case N_iterator: return list_iter(l, 0);
    case N_listIterator:
        if (n && (to_i(x) < 0 || to_i(x) > l->n))
            throw_new("IndexOutOfBoundsException", "Index: %lld, Size: %u", (long long)to_i(x), l->n);
        return list_iter(l, n ? to_i(x) : 0);
    case N_descendingIterator: return list_iter(backwards(l).a, 0);
    case N_reversed: return backwards(l);
    case N_stream:
    case N_parallelStream: return list_stream(self, S_OBJ);
    case N_subList: {
        i64 f = to_i(a[0]), t = to_i(a[1]);
        if (f < 0) throw_new("IndexOutOfBoundsException", "fromIndex = %lld", (long long)f);
        if (t > l->n) throw_new("IndexOutOfBoundsException", "toIndex = %lld", (long long)t);
        if (f > t) throw_new("IllegalArgumentException", "fromIndex(%lld) > toIndex(%lld)", (long long)f, (long long)t);
        struct arr *s = aslice(l, (u32)f, (u32)(t - f));
        s->ty = NULL, s->cmp = vA(l);
        return vA(s);
    }
    case N_toArray: return to_array(self, a, n);
    case N_clone: r = vA(acopy(l)), r.a->ty = l->ty; return r;
    case N_ensureCapacity:
    case N_trimToSize: return NILV;
    case N_remainingCapacity: return vint(INT32_MAX);
    case N_comparator: return l->cmp;
    }
    return NOVAL;
}

// ---- maps and sets ------------------------------------------------------------------------------
static val view(val m, int what) {
    struct nat *v = nat_new(J_VIEW);
    v->a = m, v->i = what;
    return vobj(T_NAT, v);
}

static val entry(val k, val v) {
    struct ent *e = gc_new(K_ENT, sizeof *e);
    e->k = k, e->v = v;
    return vobj(T_ENT, e);
}

static val ent_or_nil(struct ent *e, bool key) { return !e ? NILV : key ? e->k : vobj(T_ENT, e); }

static void may_change(struct map *m) {
    if (m->fixed) throw_new("UnsupportedOperationException", NULL);
}

static struct ent *near_key(struct map *m, int id, val k) {
    struct ent *e;
    switch (id) {
    case N_ceiling: return map_bound(m, k, false);
    case N_higher: return map_bound(m, k, true);
    case N_floor: e = map_bound(m, k, true); return e ? e->prev : map_last(m);
    // lower
    default: e = map_bound(m, k, false); return e ? e->prev : map_last(m);
    }
}

static val part(struct map *m, val *from, bool finc, val *to, bool tinc)  // headMap, tailMap, subSet …

{
    struct map *r = map_new(M_TREE, m->set);
    r->cmp = m->cmp;
    struct ent *e = from ? map_bound(m, *from, !finc) : map_first(m), *end = to ? map_bound(m, *to, tinc) : NULL;
    for (; e && e != end; e = e->next) map_put(r, e->k, e->v, NULL);
    return vobj(T_MAP, r);
}

static val rev_call(struct fun *me, val *a, int n) {
    (void)n;
    return me->self.t == T_NIL ? vint(cmp_val(a[1], a[0])) : call2(me->self, a[1], a[0]);
}

static val reversed(val cmp) { return vobj(T_FUN, fun_nat(rev_call, 0, cmp)); }
static val turned(struct map *p, bool set)  // the same from behind

{
    val r = map_val(M_TREE, set);
    r.m->cmp = reversed(p->cmp);
    for (struct ent *e = map_first(p); e; e = map_next(p, e)) map_put(r.m, e->k, set ? NILV : e->v, NULL);
    return r;
}

static u32 room_for(u32 n)  // number of buckets for n entries

{
    u32 need = (u32)ceil(n / 0.75), w = 1;
    while (w < need) w *= 2;
    return w;
}

static bool put_all(struct map *m, val src) {
    bool ch = false, fresh;
    if (src.t == T_OBJ && j_native_base(src.in).t) src = j_native_base(src.in);
    if (src.t == T_NIL) throw_new("NullPointerException", NULL);
    if (src.t == T_MAP && !m->set) {
        if (m->order == ORD_HASHTABLE) m->want = MAX(2 * src.m->n, 11);
        else if (m->kind != M_TREE && !m->nb)
            m->want = MAX(m->want, m->order ? MAX(room_for(src.m->n + src.m->n / 8 + 1), 16) : room_for(src.m->n));
        else if (m->kind != M_TREE)
            while (src.m->n > m->nb * 3 / 4) map_room(m, m->nb * 2);
        for (struct ent *e = map_first(src.m); e; e = map_next(src.m, e)) map_put(m, e->k, e->v, NULL)->v = e->v;
        return true;
    }
    struct arr *l = j_as_list(src).a;
    for (u32 i = 0; i < l->n; i++) map_put(m, box(aget(l, i)), NILV, &fresh), ch |= fresh;
    return ch;
}

val j_map_iter(val m, int mode) {
    struct iter *it = iter_new(I_MAP, m, NILV);
    it->mode = (u8)mode;
    return vI(it);
}

static bool drop_some(struct map *p, int id, val x, i64 mode)  // remove, removeIf, removeAll, retainAll

{
    bool ch = false;
    may_change(p);
    for (struct ent *e = map_first(p), *next; e; e = next) {
        next = map_next(p, e);
        val y = ent_part(e, mode);
        if (!(id == N_remove           ? eq_val(x, y)
                    : id == N_removeIf ? truthy(call1(x, y))
                                       : contains(x, y) == (id == N_removeAll)))
            continue;
        map_del(p, e), ch = true;
        if (id == N_remove) break;
    }
    return ch;
}

static void each(struct map *p, val f, i64 mode) {
    u32 mod = p->mod;
    for (struct ent *e = map_first(p); e; e = map_next(p, e)) {
        if (mode == IT_PAIR) call2(f, e->k, e->v);
        else call1(f, ent_part(e, mode));
        if (p->mod != mod) throw_new("java.util.ConcurrentModificationException", NULL);
    }
}

static val set_method(val self, struct sym *m, val *a, int n) {
    struct map *p = self.m;
    struct ent *e;
    val k = n ? box(a[0]) : NILV;
    bool fresh;
    switch (m->id) {
    case N_add: may_change(p), map_put(p, k, NILV, &fresh); return vbool(fresh);
    case N_contains: return vbool(map_find(p, k) != NULL);
    case N_remove:
        may_change(p);
        if (!(e = map_find(p, k))) return vbool(false);
        map_del(p, e);
        return vbool(true);
    case N_addAll: may_change(p); return vbool(put_all(p, a[0]));
    case N_containsAll: {
        struct arr *o = j_as_list(a[0]).a;
        for (u32 i = 0; i < o->n; i++)
            if (!map_find(p, aget(o, i))) return vbool(false);
        return vbool(true);
    }
    case N_removeAll:
    case N_retainAll:
    case N_removeIf: return vbool(drop_some(p, m->id, a[0], IT_KEY));
    case N_iterator: return j_map_iter(self, IT_KEY);
    case N_stream:
    case N_parallelStream: return j_stream(j_map_iter(self, IT_KEY).it, S_OBJ);
    case N_forEach: each(p, a[0], IT_KEY); return NILV;
    case N_toArray: return to_array(self, a, n);
    }
    if (p->kind == M_HASH) return NOVAL;
    switch (m->id) {
    case N_first:
    case N_getFirst:
    case N_last:
    case N_getLast:
        if (!p->n) throw_new("java.util.NoSuchElementException", NULL);
        return m->id == N_first || m->id == N_getFirst ? map_first(p)->k : map_last(p)->k;
    case N_pollFirst:
    case N_pollLast:
    case N_removeFirst:
    case N_removeLast:
        if (!p->n && (m->id == N_removeFirst || m->id == N_removeLast))
            throw_new("java.util.NoSuchElementException", NULL);
        if (!(e = m->id == N_pollFirst || m->id == N_removeFirst ? map_first(p) : map_last(p))) return NILV;
        map_del(p, e);
        return e->k;
    case N_descendingIterator: {
        val c = list_new();
        for (e = map_last(p); e; e = e->prev) apush(c.a, e->k);
        return list_iter(c.a, 0);
    }
    case N_reversed:
        if (p->kind == M_LINKED) {
            val r = map_val(M_LINKED, true);
            for (e = map_last(p); e; e = e->prev) map_put(r.m, e->k, NILV, NULL);
            return r;
        }
    }
    if (p->kind != M_TREE) return NOVAL;
    switch (m->id) {
    case N_floor:
    case N_ceiling:
    case N_higher:
    case N_lower: return ent_or_nil(near_key(p, m->id, k), true);
    case N_headSet: return part(p, NULL, false, &k, n > 1 && truthy(a[1]));
    case N_tailSet: return part(p, &k, n < 2 || truthy(a[1]), NULL, false);
    case N_subSet: return n == 4 ? part(p, &k, truthy(a[1]), &a[2], truthy(a[3])) : part(p, &k, true, &a[1], false);
    case N_descendingSet:
    case N_reversed: return turned(p, true);
    }
    return NOVAL;
}

static val touched(struct map *m, struct ent *e)  // LinkedHashMap(…, true): what was used goes to the end

{
    if (m->dflt.t == T_BOOL && m->tail != e) {
        val k = e->k, v = e->v;
        map_del(m, e);
        e = map_put(m, k, v, NULL);
    }
    return e->v;
}

static val changed(struct map *p, val k, val v)  // merge, compute: null takes the entry away

{
    struct ent *e = map_find(p, k);
    if (v.t != T_NIL) {
        map_ahead = p->kind == M_HASH && p->order == ORD_HASHMAP;
        e = map_put(p, k, v, NULL), e->v = v;
        map_ahead = false;
    } else if (e) map_del(p, e);
    return v;
}

static void null_key(void) {
    throw_new(
        "NullPointerException", "Cannot invoke \"java.lang.Comparable.compareTo(Object)\" because \"k1\" is null");
}

val j_map_method(val self, struct sym *m, val *a, int n, struct inst *owner) {
    struct map *p = self.m;
    struct ent *e;
    val k = n ? box(a[0]) : NILV, r;
    bool fresh;
    if (p->kind == M_TREE && n && k.t == T_NIL && p->cmp.t == T_NIL &&
        (m->id == N_put || m->id == N_add || m->id == N_get || m->id == N_containsKey))
        null_key();
    switch (m->id) {
    case N_size: return vint(p->n);
    case N_isEmpty: return vbool(!p->n);
    case N_clear: may_change(p), map_clear(p); return NILV;
    case N_equals: return vbool(eq_val(self, a[0]));
    case N_clone: return vobj(T_MAP, map_copy(p));
    case N_comparator: return p->cmp;
    }
    if (p->set) return set_method(self, m, a, n);
    switch (m->id) {
    case N_put:
        may_change(p);
        e = map_put(p, k, box(a[1]), &fresh);
        r = fresh ? NILV : e->v;
        e->v = box(a[1]);
        if (!fresh) touched(p, e);
        else if (owner) {
            struct func *f = j_user_method(owner->c, N_removeEldestEntry, 1);
            if (f && truthy(call_func(f, vobj(T_OBJ, owner), (val[]){ vobj(T_ENT, map_first(p)) }, 1, NULL, NULL)))
                map_del(p, map_first(p));
        }
        return r;
    case N_get: return (e = map_find(p, k)) ? touched(p, e) : NILV;
    case N_getOrDefault: return (e = map_find(p, k)) ? touched(p, e) : box(a[1]);
    case N_containsKey: return vbool(map_find(p, k) != NULL);
    case N_containsValue:
        for (e = map_first(p); e; e = map_next(p, e))
            if (eq_val(a[0], e->v)) return vbool(true);
        return vbool(false);
    case N_remove:
        may_change(p);
        if (!(e = map_find(p, k))) return n > 1 ? vbool(false) : NILV;
        if (n > 1 && !eq_val(e->v, a[1])) return vbool(false);
        map_del(p, e);
        return n > 1 ? vbool(true) : e->v;
    case N_putIfAbsent:
        may_change(p);
        e = map_put(p, k, box(a[1]), &fresh);
        if (fresh) return NILV;
        r = e->v;
        if (r.t == T_NIL) e->v = box(a[1]);
        return r;
    case N_putAll: may_change(p), put_all(p, a[0]); return NILV;
    case N_computeIfAbsent:
        map_early(p);
        if ((e = map_find(p, k)) && e->v.t != T_NIL) return e->v;
        may_change(p);
        u32 mod = p->mod;
        r = box(call1(a[1], k));
        if (p->mod != mod && p->kind != M_TREE) throw_new("java.util.ConcurrentModificationException", NULL);
        return r.t == T_NIL ? r : changed(p, k, r);
    case N_computeIfPresent:
    case N_compute:
        may_change(p);
        if (m->id == N_compute) map_early(p);
        e = map_find(p, k);
        if (m->id == N_computeIfPresent && (!e || e->v.t == T_NIL)) return NILV;
        return changed(p, k, box(call2(a[1], k, e ? e->v : NILV)));
    case N_merge:
        may_change(p);
        map_early(p);
        e = map_find(p, k);
        return changed(p, k, e && e->v.t != T_NIL ? box(call2(a[2], e->v, box(a[1]))) : box(a[1]));
    case N_replace:
        may_change(p);
        if (!(e = map_find(p, k))) return n > 2 ? vbool(false) : NILV;
        if (n > 2 && !eq_val(e->v, a[1])) return vbool(false);
        r = e->v, e->v = box(a[n - 1]);
        return n > 2 ? vbool(true) : r;
    case N_replaceAll:
        may_change(p);
        for (e = map_first(p); e; e = map_next(p, e)) e->v = box(call2(a[0], e->k, e->v));
        return NILV;
    case N_forEach: each(p, a[0], IT_PAIR); return NILV;
    case N_keySet:
    case N_navigableKeySet:
    case N_sequencedKeySet: return view(self, IT_KEY);
    case N_values: return view(self, IT_VALUE);
    case N_entrySet: return view(self, IT_ENT);
    case N_getProperty: return (e = map_find(p, k)) ? e->v : n > 1 ? a[1] : NILV;
    case N_setProperty: map_put(p, k, a[1], NULL)->v = a[1]; return NILV;
    }
    if (p->kind == M_HASH) return NOVAL;
    switch (m->id) {
    case N_firstKey:
    case N_lastKey:
        if (!p->n) throw_new("java.util.NoSuchElementException", NULL);
        return m->id == N_firstKey ? map_first(p)->k : map_last(p)->k;
    case N_firstEntry: return ent_or_nil(map_first(p), false);
    case N_lastEntry: return ent_or_nil(map_last(p), false);
    case N_pollFirstEntry:
    case N_pollLastEntry:
        if (!(e = m->id == N_pollFirstEntry ? map_first(p) : map_last(p))) return NILV;
        map_del(p, e);
        return vobj(T_ENT, e);
    }
    if (p->kind != M_TREE) return NOVAL;
    static const struct {
        int key, ent, id;
    } next[] = { { N_floorKey, N_floorEntry, N_floor }, { N_ceilingKey, N_ceilingEntry, N_ceiling },
        { N_higherKey, N_higherEntry, N_higher }, { N_lowerKey, N_lowerEntry, N_lower } };
    for (int i = 0; i < LEN(next); i++)
        if (m->id == next[i].key || m->id == next[i].ent)
            return ent_or_nil(near_key(p, next[i].id, k), m->id == next[i].key);
    switch (m->id) {
    case N_headMap: return part(p, NULL, false, &k, n > 1 && truthy(a[1]));
    case N_tailMap: return part(p, &k, n < 2 || truthy(a[1]), NULL, false);
    case N_subMap: return n == 4 ? part(p, &k, truthy(a[1]), &a[2], truthy(a[3])) : part(p, &k, true, &a[1], false);
    case N_descendingMap:
    case N_reversed: return turned(p, false);
    case N_descendingKeySet: return turned(p, true);
    }
    return NOVAL;
}

val j_view_method(struct nat *v, struct sym *m, val *a, int n)  // keySet(), values(), entrySet()

{
    struct map *p = v->a.m;
    switch (m->id) {
    case N_size: return vint(p->n);
    case N_isEmpty: return vbool(!p->n);
    case N_iterator: return j_map_iter(v->a, (int)v->i);
    case N_stream:
    case N_parallelStream: return j_stream(j_map_iter(v->a, (int)v->i).it, S_OBJ);
    case N_contains: return vbool(contains(vobj(T_NAT, v), a[0]));
    case N_clear: may_change(p), map_clear(p); return NILV;
    case N_remove:
    case N_removeIf:
    case N_removeAll:
    case N_retainAll: return vbool(drop_some(p, m->id, a[0], v->i));
    case N_forEach: each(p, a[0], v->i); return NILV;
    case N_add:
    case N_addAll: throw_new("UnsupportedOperationException", NULL);
    case N_first:
    case N_last:
        if (!p->n) throw_new("java.util.NoSuchElementException", NULL);
        return m->id == N_first ? map_first(p)->k : map_last(p)->k;
    case N_equals:
    case N_hashCode: return NOVAL;
    }
    if (v->i == IT_KEY && p->kind == M_TREE &&
        (m->id == N_floor || m->id == N_ceiling || m->id == N_higher || m->id == N_lower))
        return ent_or_nil(near_key(p, m->id, a[0]), true);
    return j_list_method(vA(j_view_list(v)), m, a, n);
}

// ---- Arrays, Collections, List.of … -------------------------------------------------------------
static void deep_text(struct str *o, val v) {
    if (v.t != T_ARR || v.a->h.flag != A_ARRAY) {
        to_text(o, v);
        return;
    }
    str_ch(o, '[');
    for (u32 i = 0; i < v.a->n; i++) {
        if (i) str_add(o, ", ", 2);
        deep_text(o, aget(v.a, i));
    }
    str_ch(o, ']');
}

static val list_from(val *a, int n, int flag)  // from arguments, or from one array of objects

{
    struct arr *l = arr_new(flag, 0, 0);
    if (n == 1 && a[0].t == T_ARR && a[0].a->h.flag == A_ARRAY && !a[0].a->h.ek) {
        if (flag == A_FIXED && a[0].a->n) {  // Arrays.asList(array) writes into the array
            l = aslice(a[0].a, 0, a[0].a->n), l->h.flag = A_FIXED, l->ty = NULL;
            return vA(l);
        }
        for (u32 i = 0; i < a[0].a->n; i++) apush(l, aget(a[0].a, i));
    } else
        for (int i = 0; i < n; i++) apush(l, box(a[i]));
    l->mod = 0;
    return vA(l);
}

static bool deep_eq(val a, val b) {
    if (a.t != T_ARR || b.t != T_ARR || a.a->h.flag != A_ARRAY) return eq_val(a, b);
    if (a.a->n != b.a->n) return false;
    for (u32 i = 0; i < a.a->n; i++)
        if (!deep_eq(aget(a.a, i), aget(b.a, i))) return false;
    return true;
}

static u32 deep_hash(struct arr *l) {
    u32 h = 1;
    for (u32 i = 0; i < l->n; i++) {
        val x = aget(l, i);
        h = h * 31 + (x.t == T_ARR && x.a->h.flag == A_ARRAY ? deep_hash(x.a) : (u32)hash_val(x));
    }
    return h;
}

static val search(struct arr *l, i64 lo, i64 hi, val key, val cmp) {
    for (hi--; lo <= hi;) {
        i64 mid = (lo + hi) / 2;
        int c = cmp.t ? (int)to_i(call2(cmp, aget(l, (u32)mid), key)) : cmp_val(aget(l, (u32)mid), key);
        if (c < 0) lo = mid + 1;
        else if (c > 0) hi = mid - 1;
        else return vint(mid);
    }
    return vint(-(lo + 1));
}

static val arrays_static(struct sym *m, val *a, int n) {
    struct arr *l = n && a[0].t == T_ARR ? a[0].a : NULL;
    i64 f = 0, t = l ? l->n : 0;
    if (n && a[0].t == T_NIL) {
        if (m->id == N_toString || m->id == N_deepToString) return vstr("null");
        if (m->id == N_hashCode) return vint(0);
        if (m->id != N_equals && m->id != N_asList) throw_new("NullPointerException", NULL);
    }
    bool part = n > 2 &&
        (m->id == N_sort || m->id == N_stream || m->id == N_copyOfRange || m->id == N_binarySearch ||
            (m->id == N_fill && n == 4)) &&
        IS_INT(a[1]) && IS_INT(a[2]);
    if (part) {
        f = to_i(a[1]), t = to_i(a[2]);
        if (f > t)
            throw_new("IllegalArgumentException",
                m->id == N_copyOfRange ? "%lld > %lld" : "fromIndex(%lld) > toIndex(%lld)", (long long)f, (long long)t);
        if (f < 0 || (t > l->n && m->id != N_copyOfRange))
            throw_new("ArrayIndexOutOfBoundsException", "Array index out of range: %lld", (long long)(f < 0 ? f : t));
    }
    switch (m->id) {
    case N_toString:
    case N_deepToString: {
        struct str *o = str_room(40);
        str_ch(o, '[');
        for (u32 i = 0; i < l->n; i++) {
            if (i) str_add(o, ", ", 2);
            if (m->id == N_toString) to_text(o, aget(l, i));
            else deep_text(o, aget(l, i));
        }
        str_ch(o, ']');
        return vS(o);
    }
    case N_sort:
    case N_parallelSort: sort_arr(l, (u32)f, (u32)t, part ? n > 3 ? a[3] : NILV : n > 1 ? a[1] : NILV); return NILV;
    case N_fill: {
        val v = a[n - 1];
        if (!l->h.ek && v.t <= T_FLT) v = conv(v, l->ty->arg[0], NULL);
        for (i64 i = f; i < t; i++) aset(l, (u32)i, v);
        return NILV;
    }
    case N_setAll:
        for (u32 i = 0; i < l->n; i++) aset(l, i, box(call1(a[1], vint(i))));
        return NILV;
    case N_copyOf:
    case N_copyOfRange: {
        if (m->id == N_copyOf) t = to_i(a[1]);
        if (t < f && m->id == N_copyOf) throw_new("NegativeArraySizeException", "%lld", (long long)t);
        if (t < f) throw_new("IllegalArgumentException", "%lld > %lld", (long long)f, (long long)t);
        if (f < 0 || f > l->n)
            throw_new("ArrayIndexOutOfBoundsException",
                f < 0 ? "arraycopy: source index %lld out of bounds for length %lld"
                      : "arraycopy: length %lld is negative",
                (long long)(f < 0 ? f : l->n - f), (long long)l->n);
        val r = java_array(l->ty->arg[0], (int)(t - f));
        for (i64 i = f; i < t && i < l->n; i++) aset(r.a, (u32)(i - f), aget(l, (u32)i));
        return r;
    }
    case N_asList: return list_from(a, n, A_FIXED);
    case N_stream: {
        val s = list_stream(a[0],
            l->h.ek == T_I32       ? S_INT
                : l->h.ek == T_I64 ? S_LONG
                : l->h.ek == T_F64 ? S_DBL
                                   : S_OBJ);
        s.it->i = f, s.it->n = t;
        return s;
    }
    case N_equals:
        if (a[0].t != T_ARR || a[1].t != T_ARR) return vbool(a[0].t == a[1].t);
        if (l->n != a[1].a->n) return vbool(false);
        for (u32 i = 0; i < l->n; i++)
            if (!eq_val(aget(l, i), aget(a[1].a, i))) return vbool(false);
        return vbool(true);
    case N_deepEquals: return vbool(deep_eq(a[0], a[1]));
    case N_deepHashCode: return vint((i32)deep_hash(l));
    case N_hashCode: {
        u32 h = 1;
        for (u32 i = 0; i < l->n; i++) h = h * 31 + (u32)hash_val(aget(l, i));
        return vint((i32)h);
    }
    case N_binarySearch: return search(l, f, t, part ? a[3] : a[1], !part && n == 3 ? a[2] : NILV);
    case N_compare:
    case N_mismatch: {
        struct arr *o = a[1].a;
        u32 i = 0;
        while (i < l->n && i < o->n && eq_val(aget(l, i), aget(o, i))) i++;
        if (m->id == N_mismatch) return vint(i == l->n && i == o->n ? -1 : (i64)i);
        return i < l->n && i < o->n ? vint(cmp_val(aget(l, i), aget(o, i))) : vint((i64)l->n - o->n);
    }
    }
    return NOVAL;
}

static void swap(struct arr *l, i64 i, i64 j) {
    if (i < 0 || i >= l->n) bad_index(i, l->n);
    if (j < 0 || j >= l->n) bad_index(j, l->n);
    val t = aget(l, (u32)i);
    aset(l, (u32)i, aget(l, (u32)j)), aset(l, (u32)j, t);
}

static val fixed_map(val m) {
    m.m->fixed = 1;
    return m;
}

static val collections_static(struct sym *m, val *a, int n) {
    val c = n ? a[0] : NILV, r;
    if (c.t == T_OBJ && j_native_base(c.in).t) c = j_native_base(c.in);
    struct arr *l = c.t == T_ARR ? c.a : NULL;
    switch (m->id) {
    case N_sort: may_set(l), sort_arr(l, 0, l->n, n > 1 ? a[1] : NILV), l->mod++; return NILV;
    case N_reverse:
        may_set(l);
        for (u32 i = 0; i < l->n / 2; i++) swap(l, i, l->n - 1 - i);
        return NILV;
    case N_shuffle:
        may_set(l);
        for (u32 i = l->n; i > 1; i--) {
            val b = vint(i);
            swap(l, i - 1, n > 1 ? to_i(call_name(a[1], "nextInt", &b, 1)) : (i64)(j_random() % i));
        }
        return NILV;
    case N_swap: may_set(l), swap(l, to_i(a[1]), to_i(a[2])); return NILV;
    case N_max:
    case N_min: {
        struct arr *k = j_as_list(c).a;
        if (!k->n) throw_new("java.util.NoSuchElementException", NULL);
        r = aget(k, 0);
        for (u32 i = 1; i < k->n; i++) {
            val x = aget(k, i);
            int d = n > 1 && a[1].t != T_NIL ? (int)to_i(call2(a[1], x, r)) : cmp_val(x, r);
            if (m->id == N_max ? d > 0 : d < 0) r = x;
        }
        return r;
    }
    case N_unmodifiableList:
    case N_unmodifiableCollection:
        l = j_as_list(c).a;
        r = vA(aslice(l, 0, l->n)), r.a->h.flag = A_CONST, r.a->ty = NULL;
        return r;
    case N_unmodifiableMap:
    case N_unmodifiableSet:
    case N_unmodifiableSortedMap:
    case N_unmodifiableSortedSet: return c.t == T_MAP ? fixed_map(vobj(T_MAP, map_copy(c.m))) : c;
    case N_synchronizedList:
    case N_synchronizedMap:
    case N_synchronizedSet:
    case N_synchronizedCollection: return c;
    case N_emptyList: return vA(arr_new(A_CONST, 0, 0));
    case N_emptyMap:
    case N_emptySet: return fixed_map(map_val(M_LINKED, m->id == N_emptySet));
    case N_singletonList: return list_from((val[]){ box(c), NILV }, 1, A_CONST);
    case N_singleton:
    case N_singletonMap:
        r = map_val(M_LINKED, m->id == N_singleton);
        map_put(r.m, box(c), m->id == N_singleton ? NILV : box(a[1]), NULL);
        return fixed_map(r);
    case N_nCopies:
        r = vA(arr_new(A_CONST, 0, 0));
        for (i64 i = 0; i < to_i(c); i++) apush(r.a, box(a[1]));
        return r;
    case N_frequency: {
        struct arr *k = j_as_list(c).a;
        int f = 0;
        for (u32 i = 0; i < k->n; i++) f += eq_val(a[1], aget(k, i));
        return vint(f);
    }
    case N_addAll: {
        bool ch = false;
        struct arr *k = list_from(a + 1, n - 1, A_LIST).a;
        for (u32 i = 0; i < k->n; i++) r = aget(k, i), ch |= truthy(call_name(a[0], "add", &r, 1));
        return vbool(ch);
    }
    case N_reverseOrder: return reversed(c);
    case N_disjoint: {
        struct arr *k = j_as_list(c).a;
        for (u32 i = 0; i < k->n; i++)
            if (contains(a[1], aget(k, i))) return vbool(false);
        return vbool(true);
    }
    case N_rotate: {
        i64 k = l->n ? (to_i(a[1]) % (i64)l->n + l->n) % l->n : 0;
        struct arr *o = acopy(l);
        for (u32 i = 0; i < l->n; i++) aset(l, (u32)((i + k) % l->n), aget(o, i));
        return NILV;
    }
    case N_fill:
        for (u32 i = 0; i < l->n; i++) aset(l, i, box(a[1]));
        return NILV;
    case N_binarySearch: return search(l, 0, l->n, a[1], n > 2 ? a[2] : NILV);
    }
    return NOVAL;
}

static val by_entry(struct fun *me, val *a, int n)  // Map.Entry.comparingByKey, …Value

{
    (void)n;
    val x = me->m ? a[0].e->v : a[0].e->k, y = me->m ? a[1].e->v : a[1].e->k;
    return me->self.t == T_NIL ? vint(cmp_val(x, y)) : call2(me->self, x, y);
}

static val set_static(int cls, struct sym *m, val *a, int n) {
    val r = map_val(cls == N_Set ? M_LINKED : M_TREE, true);
    bool fresh;
    struct cls *e = n && a[0].t == T_TYPE ? a[0].ty->c : n && a[0].t == T_OBJ ? a[0].in->c : NULL;
    if (n && a[0].t == T_MAP && a[0].m->n && map_first(a[0].m)->k.t == T_OBJ) e = map_first(a[0].m)->k.in->c;
    while (e && e->unnamed && e->super) e = e->super;
    switch (m->id) {
    case N_copyOf: put_all(r.m, a[0]); break;
    case N_of: {
        struct arr *l = list_from(a, n, A_LIST).a;
        for (u32 i = 0; i < l->n; i++) {
            if (aget(l, i).t == T_NIL) throw_new("NullPointerException", NULL);
            map_put(r.m, aget(l, i), NILV, &fresh);
            if (!fresh && cls == N_Set)
                throw_new("IllegalArgumentException", "duplicate element: %s", text_of(aget(l, i))->s);
        }
        break;
    }
    case N_allOf:
    case N_noneOf:
        java_class_init(e);
        for (int i = 0; i < e->nconsts && m->id == N_allOf; i++) map_put(r.m, e->consts[i], NILV, NULL);
        break;
    case N_range:
        for (i64 i = a[0].in->f[1].i; i <= a[1].in->f[1].i; i++) map_put(r.m, e->consts[i], NILV, NULL);
        break;
    case N_complementOf:
        for (int i = 0; e && i < e->nconsts; i++)
            if (!map_find(a[0].m, e->consts[i])) map_put(r.m, e->consts[i], NILV, NULL);
        break;
    default: return NOVAL;
    }
    return cls == N_Set ? fixed_map(r) : r;
}

static val map_static(struct sym *m, val *a, int n) {
    val r = map_val(M_LINKED, false);
    bool fresh;
    switch (m->id) {
    case N_of:
        for (int i = 0; i + 1 < n; i += 2) {
            if (a[i].t == T_NIL || a[i + 1].t == T_NIL) throw_new("NullPointerException", NULL);
            map_put(r.m, box(a[i]), box(a[i + 1]), &fresh);
            if (!fresh) throw_new("IllegalArgumentException", "duplicate key: %s", text_of(a[i])->s);
        }
        return fixed_map(r);
    case N_ofEntries: {
        struct arr *l = list_from(a, n, A_LIST).a;
        for (u32 i = 0; i < l->n; i++) map_put(r.m, aget(l, i).e->k, aget(l, i).e->v, NULL);
        return fixed_map(r);
    }
    case N_entry: return entry(box(a[0]), box(a[1]));
    case N_copyOf: return fixed_map(vobj(T_MAP, map_copy(a[0].m)));
    }
    return NOVAL;
}

val j_coll_static(int cls, struct sym *m, val *a, int n) {
    switch (cls) {
    case N_Arrays: return arrays_static(m, a, n);
    case N_Collections: return collections_static(m, a, n);
    case N_List:
        if (m->id == N_of) {
            val r = list_from(a, n, A_CONST);
            for (u32 i = 0; i < r.a->n; i++)
                if (aget(r.a, i).t == T_NIL) throw_new("NullPointerException", NULL);
            return r;
        }
        if (m->id == N_copyOf) {
            struct arr *l = acopy(j_as_list(a[0]).a);
            l->h.flag = A_CONST, l->ty = NULL;
            return vA(l);
        }
        return NOVAL;
    case N_Set:
    case N_EnumSet: return set_static(cls, m, a, n);
    case N_Map: return map_static(m, a, n);
    case N_Entry:
        return m->id == N_comparingByKey || m->id == N_comparingByValue
            ? vobj(T_FUN, fun_nat(by_entry, m->id == N_comparingByValue, n ? a[0] : NILV))
            : NOVAL;
    case N_ConcurrentHashMap: {
        if (m->id != N_newKeySet) return NOVAL;
        val r = map_val(M_HASH, true);
        r.m->order = ORD_CONCURRENT;
        return r;
    }
    case N_HashMap:
    case N_LinkedHashMap:
    case N_HashSet:
    case N_LinkedHashSet:
        if (m->id == N_newHashMap || m->id == N_newLinkedHashMap || m->id == N_newHashSet ||
            m->id == N_newLinkedHashSet) {
            val r = map_val(
                cls == N_HashMap || cls == N_HashSet ? M_HASH : M_LINKED, cls == N_HashSet || cls == N_LinkedHashSet);
            r.m->want = room_for((u32)to_i(a[0]));
            return r;
        }
        return NOVAL;
    case N_Stream: return stream_static(S_OBJ, m, a, n);
    case N_IntStream: return stream_static(S_INT, m, a, n);
    case N_LongStream: return stream_static(S_LONG, m, a, n);
    case N_DoubleStream: return stream_static(S_DBL, m, a, n);
    }
    return NOVAL;
}

val j_coll_new(int cls, val *a, int n) {
    val r, x = n ? a[0] : NILV;
    // a Comparator
    bool cmp = x.t == T_FUN || (x.t == T_OBJ && !j_native_base(x.in).t && !j_user_method(x.in->c, N_iterator, 0));
    switch (cls) {
    case N_ArrayList:
    case N_LinkedList:
    case N_CopyOnWriteArrayList:
    case N_Vector:
    case N_Stack:
    case N_ArrayDeque:
    case N_ConcurrentLinkedQueue:
    case N_ConcurrentLinkedDeque: {
        struct arr *l = arr_new(cls == N_Stack || cls == N_Vector ? A_STACK
                : cls == N_ArrayDeque                             ? A_DEQUE
                                                                  : A_LIST,
            0, 0);
        if (cls != N_ArrayList && cls != N_CopyOnWriteArrayList && l->h.flag == A_LIST) l->ty = j_type("LinkedList");
        if (n && !IS_NUM(x)) {
            struct arr *o = j_as_list(x).a;
            for (u32 i = 0; i < o->n; i++) apush(l, aget(o, i));
            l->mod = 0;
        } else if (n && to_i(x) < 0)
            throw_new("IllegalArgumentException", "Illegal Capacity: %lld", (long long)to_i(x));
        return vA(l);
    }
    case N_PriorityQueue: {
        struct arr *h = arr_new(A_HEAP, 0, 0);
        if (n > 1) h->cmp = a[1];
        else if (cmp) h->cmp = x;
        else if (n && !IS_NUM(x)) {
            struct arr *o = j_as_list(x).a;
            if (o->h.flag == A_HEAP) h->cmp = o->cmp;
            for (u32 i = 0; i < o->n; i++) apush(h, aget(o, i));
            heapify(h);
        }
        return vA(h);
    }
    case N_HashMap:
    case N_LinkedHashMap:
    case N_Hashtable:
    case N_ConcurrentHashMap:
    case N_IdentityHashMap:
    case N_WeakHashMap:
    case N_Properties:
    case N_HashSet:
    case N_LinkedHashSet: {
        bool set = cls == N_HashSet || cls == N_LinkedHashSet;
        r = map_val(cls == N_LinkedHashMap || cls == N_LinkedHashSet ? M_LINKED : M_HASH, set);
        r.m->order = cls == N_ConcurrentHashMap || cls == N_Properties ? ORD_CONCURRENT
            : cls == N_Hashtable                                       ? ORD_HASHTABLE
                                                                       : ORD_HASHMAP;
        if (cls == N_Properties) r.m->want = 8, n = 0;
        if (n && IS_INT(x) && r.m->order)
            r.m->want = cls == N_Hashtable ? (u32)MAX(to_i(x), 1) : room_for((u32)to_i(x) + 1);
        else if (n && IS_INT(x)) {
            u32 w = 1;
            if (to_i(x) < 0)
                throw_new("IllegalArgumentException", "Illegal initial capacity: %lld", (long long)to_i(x));
            while (w < to_i(x) && w < 1u << 30) w *= 2;
            r.m->want = w;
            if (n == 3) r.m->dflt = truthy(a[2]) ? vbool(true) : NILV;
        } else if (n && x.t == T_NIL) throw_new("NullPointerException", NULL);
        else if (n) {
            if (set) r.m->want = room_for(MAX(j_as_list(x).a->n, 12));
            put_all(r.m, x);
        }
        return r;
    }
    case N_TreeMap:
    case N_TreeSet:
    case N_ConcurrentSkipListMap:
    case N_EnumMap:
        r = map_val(M_TREE, cls == N_TreeSet);
        if (cmp) r.m->cmp = x;
        else if (n && x.t != T_TYPE && x.t != T_NIL) {
            if (x.t == T_MAP && x.m->kind == M_TREE) r.m->cmp = x.m->cmp;
            put_all(r.m, x);
        }
        return r;
    case N_SimpleEntry:
    case N_SimpleImmutableEntry: return entry(box(a[0]), box(a[1]));
    }
    return NOVAL;
}
