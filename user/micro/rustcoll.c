// SPDX-License-Identifier: GPL-3.0-or-later
// Micro Rust, sixth part: ranges, Vec and slices, strings, maps and sets, Option and Result, iterators.
#include "rust.h"
#include <sys/stat.h>
#include <wctype.h>

#define F0(x) follow(x)
val num_common(val v, struct sym *m, val *a, int n, struct node *site);
val call_assoc(struct func *fn, struct type *self, val *a, int n);
bool char_is(int id, u32 c);
void fmt_escape(struct str *o, const char *s, int n, char q);
val unshare(val v, val o);
val rust_iter(val v);

static struct type *want(struct node *site) {
    struct type *t = site ? here(site->ty) : NULL;
    return t && t->k != TY_AUTO && !t->dep ? t : NULL;
}

static val common(val v, struct sym *m, val *a, int n, struct node *site) {
    val r = num_common(v, m, a, n, site);
    if (r.t != T_TAGS) return r;
    no_method(site, m, v);
}

static u64 num(val v) {
    v = inner(v);
    if (!IS_INT(v)) syntax_error(cur_line(), 1, "mismatched types: expected `usize`, found `%s`", type_str(type_of(v)));
    return v.u;
}

static void args_are(struct node *site, struct sym *m, int n, int need) {
    if (n < need)
        syntax_error(site ? site->line : cur_line(), 1, "this method takes %d argument%s but %d %s supplied: `%s`",
            need, need == 1 ? "" : "s", n, n == 1 ? "was" : "were", m->s);
}

// ---- ranges: numbers stand in i and n, everything else in x and peek (mode 1) -------------------
static val to_big(struct fun *me, val *a, int n) { return (void)n, big_new(a[0].i, me->m); }

val range_new(val a, val b, int kind) {
    val x = kind & 1 ? follow(a) : NILV, y = kind & 2 ? follow(b) : NILV;
    int big = is_big(x) ? (int)x.na->j : is_big(y) ? (int)y.na->j : 0;
    if (big && kind & 1 && kind & 2)
        x = is_big(x) ? mk(T_I64, (i64)big_of(x)) : x, y = is_big(y) ? mk(T_I64, (i64)big_of(y)) : y;
    struct iter *r = iter_new(I_RANGE, NILV, NILV);
    r->used = (u8)kind;
    if ((x.t == T_NIL || IS_INT(x)) && (y.t == T_NIL || IS_INT(y))) {
        r->x = mk(x.t == T_NIL ? y.t == T_NIL ? T_INT : y.t : x.t == T_INT && y.t != T_NIL ? y.t : x.t, 0);
        r->i = kind & 1 ? x.i : 0;
        r->n = !(kind & 2) ? INT64_MAX : kind & 4 && y.i != INT64_MAX ? y.i + 1 : y.i;
        if (big) return vI(iter_new(I_MAPF, vI(r), vobj(T_FUN, fun_nat(to_big, big, NILV))));
        return vI(r);
    }
    r->mode = 1, r->x = x, r->peek = y;
    return vI(r);
}

val range_end(struct iter *r, bool last)  // .start, .end

{
    if (r->mode) return last ? r->peek : r->x;
    return mk(r->x.t, last ? r->n - (r->used & 4 ? 1 : 0) : r->i);
}

static bool in_range(struct iter *r, val v) {
    v = inner(v);
    int c = r->used & 1 ? cmp_val(v, range_end(r, false)) : 0;  // 2: they cannot be compared (NaN)
    if (c < 0 || c == 2) return false;
    if (!(r->used & 2)) return true;
    c = cmp_val(v, range_end(r, true));
    return c != 2 && (r->used & 4 ? c <= 0 : c < 0);
}

bool range_of(val v, u64 len, u64 *from, u64 *to) {
    v = inner(v);
    if (v.t != T_IT || v.it->kind != I_RANGE)
        syntax_error(cur_line(), 1, "the type `[_]` cannot be indexed by `%s`", type_str(type_of(v)));
    struct iter *r = v.it;
    *from = r->used & 1 ? (u64)r->i : 0;
    *to = r->used & 2 ? (u64)r->n : len;
    return *from <= *to && *to <= len;
}

static _Noreturn void bad_range(val r, u64 from, u64 to, u64 len) {
    int used = inner(r).it->used;
    u64 last = to - (used & 4 && to > len ? 1 : 0);  // as it is written: ..=last
    if (!(used & 2) || (used & 1 && from > len))
        rpanic("range start index %llu out of range for slice of length %llu", (unsigned long long)from,
            (unsigned long long)len);
    if (to <= len && from > to)
        rpanic("slice index starts at %llu but ends at %llu", (unsigned long long)from, (unsigned long long)last);
    rpanic("range end index %llu out of range for slice of length %llu", (unsigned long long)last,
        (unsigned long long)len);
}

// between two characters?
static bool edge(struct str *s, u64 i) { return i == 0 || i == s->len || (i < s->len && (s->s[i] & 0xC0) != 0x80); }

static _Noreturn void bad_cut(struct str *s, val r, u64 from, u64 to) {
    int used = r.t ? inner(r).it->used : 3;
    u64 len = s->len;
    if (used & 2 && used & 1 && from <= len && to <= len && from > to)
        rpanic("byte range starts at %llu but ends at %llu", (unsigned long long)from, (unsigned long long)to);
    bool start = used & 1 && (from > len || !edge(s, from));
    u64 i = start ? from : to;
    const char *which = start ? "start" : "end";
    if (i > len)
        rpanic("%s byte index %llu is out of bounds for string of length %llu", which,
            (unsigned long long)(i - (!start && used & 4 ? 1 : 0)), (unsigned long long)len);
    u64 b = i;
    while (!edge(s, b)) b--;
    const char *p = s->s + b;
    u32 c = utf8_get(&p, s->s + len);
    val q = mk(T_CHAR, c);
    rpanic("%s byte index %llu is not a char boundary; it is inside %s (bytes %llu..%llu of string)", which,
        (unsigned long long)i, fmt_str(q, '?')->s, (unsigned long long)b, (unsigned long long)(p - s->s));
}

static val slice(struct arr *a, u64 from, u64 to) {
    struct arr *s = aslice(a, (u32)from, (u32)(to - from));
    s->h.flag = A_PACK;
    return lent(vA(s));
}

val index_range(val a, val r, bool take)  // take: like get(), NOVAL when it is not there

{
    u64 from, to, len = a.t == T_STR ? a.s->len : a.a->n;
    bool fine = range_of(r, len, &from, &to);
    if (a.t == T_STR) {
        if (!fine || !edge(a.s, from) || !edge(a.s, to)) {
            if (take) return NOVAL;
            bad_cut(a.s, r, from, to);
        }
        return !from && to == len ? a : vstrn(a.s->s + from, (int)(to - from));
    }
    if (!fine) {
        if (take) return NOVAL;
        bad_range(r, from, to, len);
    }
    return slice(a.a, from, to);
}

// ---- lists --------------------------------------------------------------------------------------
static struct type *elem_of(struct arr *a) {
    struct type *t = a->ty && a->ty->narg ? a->ty->arg[0] : NULL;
    return t && t->k != TY_AUTO ? t : NULL;
}

static struct type *list_ty(struct arr *a, int flag)  // the type of a list with the elements of a

{
    struct type *e = elem_of(a);
    return e ? tyname(flag == A_DEQUE ? N_VecDeque : flag == A_HEAP ? N_BinaryHeap : N_Vec, 1, e, NULL) : NULL;
}

static struct arr *like(struct arr *a, int flag) {
    struct arr *r = arr_new(flag, a->h.ek, 0);
    r->ty = flag == a->h.flag ? a->ty : list_ty(a, flag);
    return r;
}

static void add(struct arr *a, val v) {
    if (!(v.t && v.t == a->h.ek)) {
        v = elem_conv(a, v);
        if (!a->n && !a->h.ek && !a->ty && v.t >= T_BOOL && v.t <= T_FLT) arepack(a, v.t);
    }
    apush(a, v);
}

static struct arr *part(struct arr *a, u64 from, u64 to, int flag)  // a copy of a part; the elements move

{
    struct arr *r = arr_new(flag, a->h.ek, (u32)(to - from));
    size_t w = a->h.ek ? tag_size[a->h.ek] : sizeof(val);
    if (to > from) memcpy(adata(r), (char *)adata(a) + from * w, (to - from) * w);
    r->ty = flag == a->h.flag ? a->ty : list_ty(a, flag);
    return r;
}

static void extend(struct arr *x, val src) {
    val s = follow(src), v;
    if (s.t == T_ARR && s.a->h.ek && s.a->h.ek == x->h.ek) {
        u32 k = s.a->n;
        size_t w = tag_size[x->h.ek];
        if (!k) return;
        struct buf *from = s.a->b;
        u32 off = s.a->off;
        areserve(x, x->n + k);
        memmove(x->b->data + (x->off + x->n) * w, from->data + off * w, k * w);
        x->n += k, x->mod++;
        return;
    }
    struct iter *it = (s.t == T_IT ? s : iter_of(src, 0)).it;
    i64 k = iter_len(it);
    if (k > 0 && k < 1 << 26 && x->b) areserve(x, x->n + (u32)k);
    while (iter_next(it, &v)) add(x, own(it->kind == I_ARR && it->mode == IT_REF ? follow(v) : v));
}

static void drop_part(struct arr *x, u64 from, u64 to) {
    if (raii && !x->h.ek)
        for (u64 i = from; i < to; i++) destroy(aget(x, (u32)i));
}

// BinaryHeap works like the one of the real library, so that iter() gives the same order
static void sift_up(struct arr *a, u32 start, u32 pos) {
    val x = aget(a, pos);
    while (pos > start) {
        u32 p = (pos - 1) / 2;
        val y = aget(a, p);
        if (cmp_val(x, y) <= 0) break;
        aset(a, pos, y), pos = p;
    }
    aset(a, pos, x);
}

static void sift_down(struct arr *a, u32 pos, u32 end) {
    val x = aget(a, pos);
    u32 c = 2 * pos + 1;
    while (end >= 2 && c <= end - 2) {
        c += cmp_val(aget(a, c), aget(a, c + 1)) <= 0;
        if (cmp_val(x, aget(a, c)) >= 0) {
            aset(a, pos, x);
            return;
        }
        aset(a, pos, aget(a, c)), pos = c, c = 2 * pos + 1;
    }
    if (c + 1 == end && cmp_val(x, aget(a, c)) < 0) aset(a, pos, aget(a, c)), pos = c;
    aset(a, pos, x);
}

static void heapify(struct arr *a) {
    for (u32 i = a->n / 2; i-- > 0;) sift_down(a, i, a->n);
}

static val heap_pop(struct arr *a) {
    val last = aget(a, a->n - 1);
    adel(a, a->n - 1, 1);
    if (!a->n) return last;
    val top = aget(a, 0);
    u32 end = a->n, pos = 0, c = 1;
    while (end >= 2 && c <= end - 2) {
        c += cmp_val(aget(a, c), aget(a, c + 1)) <= 0;
        aset(a, pos, aget(a, c)), pos = c, c = 2 * pos + 1;
    }
    if (c + 1 == end) aset(a, pos, aget(a, c)), pos = c;
    aset(a, pos, last);
    sift_up(a, 0, pos);
    return top;
}

static void heap_tail(struct arr *a, u32 start)  // the elements from start on are new

{
    u32 n = a->n, tail = n - start;
    if (!tail) return;
    u32 lg = start ? 31 - (u32)__builtin_clz(start) : 0;
    if (start < tail || (n <= 2048 ? 2 * (u64)n < (u64)tail * lg : 2 * (u64)n < (u64)tail * 11)) heapify(a);
    else
        for (u32 i = start; i < n; i++) sift_up(a, 0, i);
}

static void sort_keys(struct arr *x, val f)  // by f(element), every key is worked out once

{
    u32 k = x->n;
    if (k < 2) return;
    struct arr *t = arr_new(A_LIST, 0, k * 2), *u = arr_new(A_LIST, 0, k * 2);
    val *p = adata(t), *q = adata(u);
    for (u32 i = 0; i < k; i++) p[2 * i + 1] = aget(x, i), p[2 * i] = call1(f, lent(p[2 * i + 1]));
    for (u64 w = 1; w < k; w *= 2) {
        for (u64 lo = 0; lo < k; lo += 2 * w) {
            u64 mid = MIN(lo + w, k), hi = MIN(lo + 2 * w, k), i = lo, j = mid, o = lo;
            while (i < mid && j < hi) {
                u64 s = cmp_val(p[2 * j], p[2 * i]) == -1 ? j++ : i++;
                q[2 * o] = p[2 * s], q[2 * o + 1] = p[2 * s + 1], o++;
            }
            for (; i < mid; i++, o++) q[2 * o] = p[2 * i], q[2 * o + 1] = p[2 * i + 1];
            for (; j < hi; j++, o++) q[2 * o] = p[2 * j], q[2 * o + 1] = p[2 * j + 1];
        }
        val *s = p;
        p = q, q = s;
    }
    for (u32 i = 0; i < k; i++) aset(x, i, p[2 * i + 1]);
}

static val join(struct arr *x, val sep, bool has)  // concat(), join(…)

{
    struct type *e = elem_of(x);
    e = e ? strip(e) : NULL;
    sep = has ? inner(sep) : NILV;
    if (x->n ? inner(aget(x, 0)).t == T_STR
             : sep.t == T_STR || (e && e->k == TY_NAME && !e->c && e->name->id == N_String)) {
        struct str *o = str_room(64);
        for (u32 i = 0; i < x->n; i++) {
            struct str *s = inner(aget(x, i)).s;
            if (i && has) sep.t == T_CHAR ? str_ch(o, (u32)sep.i) : str_add(o, sep.s->s, (int)sep.s->len);
            str_add(o, s->s, (int)s->len);
        }
        return vS(o);
    }
    struct arr *r = arr_new(A_LIST, 0, 0);
    val v = vA(r);
    if (e && (e->k == TY_ARR || (e->k == TY_NAME && e->narg)) && strip(e->arg[0]))
        r->ty = tyname(N_Vec, 1, e->arg[0], NULL);
    for (u32 i = 0; i < x->n; i++) {
        struct arr *p = inner(aget(x, i)).a;
        if (i && has) {
            if (sep.t == T_ARR)
                for (u32 j = 0; j < sep.a->n; j++) add(r, rclone(aget(sep.a, j)));
            else add(r, rclone(sep));
        }
        for (u32 j = 0; j < p->n; j++) add(r, rclone(aget(p, j)));
    }
    return v;
}

// the way of the real one: it decides which of equal elements is found
static val find_sorted(struct arr *x, val f, val key, bool by_key, bool part) {
    u64 size = x->n, base = 0;
    int c = 0;
#define ASK(i)                                                               \
    (part ? truthy(call1(f, lent(aget(x, (u32)(i))))) ? -1 : 1               \
            : f.t == T_NIL ? cmp_val(aget(x, (u32)(i)), key)                 \
            : by_key       ? cmp_val(call1(f, lent(aget(x, (u32)(i)))), key) \
                           : order_of(call1(f, lent(aget(x, (u32)(i))))))
    if (!size) return part ? vsize(0) : err(vsize(0));
    while (size > 1) {
        u64 half = size / 2, mid = base + half;
        if (ASK(mid) <= 0) base = mid;
        size -= half;
    }
    c = ASK(base);
    if (part) return vsize(base + (c < 0));
    return c == 0 ? ok(vsize(base)) : err(vsize(base + (c < 0)));
}

val iter_lent(val v) {
    struct iter *it = iter_new(v.t == T_MAP ? I_MAP : I_ARR, v, NILV);
    it->mode = v.t != T_MAP ? IT_VAL : v.m->set ? IT_KEY : IT_PAIR;
    it->h.flag = raii;
    return vI(it);
}

static bool by_mut(val at, struct node *site)  // (&mut v).into_iter(), or v is itself a "&mut"

{
    return (at.t == T_REF && load(at).t == T_REF) ||
        (site && site->op == E_METHOD && site->a && site->a->op == E_ADDR && site->a->q);
}

static val list_iter(struct arr *l) { return vI(iter_new(I_ARR, vA(l), NILV)); }
static val pieces(struct arr *x, val f, int id, u64 k)  // rchunks, chunk_by, split of a slice

{
    struct arr *r = arr_new(A_LIST, 0, 0);
    val keep = vA(r);
    if (id == N_rchunks)
        for (u64 to = x->n; to > 0; to -= MIN(to, k)) apush(r, slice(x, to - MIN(to, k), to));
    else {
        u64 from = 0;
        for (u32 i = 0; i < x->n; i++)
            if (id == N_split) {
                if (truthy(call1(f, lent(aget(x, i))))) apush(r, slice(x, from, i)), from = i + 1;
            } else if (i && !truthy(call2(f, lent(aget(x, i - 1)), lent(aget(x, i)))))
                apush(r, slice(x, from, i)), from = i;
        if (id == N_split || from < x->n) apush(r, slice(x, from, x->n));
    }
    return vI(iter_new(I_ARR, keep, NILV));
}

val vec_method(val at, struct sym *m, val *a, int n, struct node *site) {
    val v = follow(at), e, r;
    struct arr *x = v.a, *y;
    int f = x->h.flag, id = m->id;
    u64 i, j, k;
    if (f == A_TUPLE) return common(v, m, a, n, site);
    // peek_mut() may have changed the first one
    if (f == A_HEAP && x->h.id == 9 && x->n) x->h.id = 0, sift_down(x, 0, x->n);
    switch (id) {
    case N_len: return vsize(x->n);
    case N_is_empty: return vbool(!x->n);
    case N_capacity: return vsize(MAX(x->cap, x->n));
    case N_push:
        args_are(site, m, n, 1);
        add(x, a[0]);
        if (f == A_HEAP) sift_up(x, 0, x->n - 1);
        return NILV;
    case N_push_back:
        args_are(site, m, n, 1);
        add(x, a[0]);
        return NILV;
    case N_push_front:
        args_are(site, m, n, 1);
        if (!x->n) add(x, a[0]);
        else afront(x, elem_conv(x, a[0]));
        return NILV;
    case N_pop:
    case N_pop_back:
        if (!x->n) return none();
        if (f == A_HEAP) return some(heap_pop(x));
        e = aget(x, x->n - 1);
        adel(x, x->n - 1, 1);
        return some(e);
    case N_pop_front:
        if (!x->n) return none();
        e = aget(x, 0);
        adel(x, 0, 1);
        return some(e);
    case N_pop_if:
        if (!x->n || !truthy(call1(a[0], ref_elem(x, x->n - 1)))) return none();
        e = aget(x, x->n - 1);
        adel(x, x->n - 1, 1);
        return some(e);
    case N_peek: return opt(x->n, x->n ? lent(aget(x, 0)) : NILV);
    case N_peek_mut: x->h.id = 9; return opt(x->n, ref_elem(x, 0));
    case N_first:
    case N_front: return opt(x->n, x->n ? lent(aget(x, 0)) : NILV);
    case N_last:
    case N_back: return opt(x->n, x->n ? lent(aget(x, x->n - 1)) : NILV);
    case N_first_mut:
    case N_front_mut: return opt(x->n, ref_elem(x, 0));
    case N_last_mut:
    case N_back_mut: return opt(x->n, ref_elem(x, x->n - 1));
    case N_get:
        args_are(site, m, n, 1);
        e = inner(a[0]);
        if (e.t == T_IT) return r = index_range(v, e, true), opt(r.t != T_TAGS, r);
        return e.u < x->n ? some(lent(aget(x, (u32)e.u))) : none();
    case N_get_mut:
        args_are(site, m, n, 1);
        e = inner(a[0]);
        if (e.t == T_IT) return r = index_range(v, e, true), opt(r.t != T_TAGS, r);
        return opt(e.u < x->n, ref_elem(x, (u32)e.u));
    case N_get_unchecked: return lent(aget(x, (u32)num(a[0])));
    case N_get_unchecked_mut: return ref_elem(x, (u32)num(a[0]));
    case N_iter: return iter_lent(v);
    case N_iter_mut: r = vI(iter_new(I_ARR, v, NILV)), r.it->mode = IT_REF; return r;
    case N_into_iter:
        if (by_mut(at, site)) {
            r = vI(iter_new(I_ARR, v, NILV)), r.it->mode = IT_REF;
            return r;
        }
        return iter_of(v, 0);
    case N_insert:
        args_are(site, m, n, 2);
        i = num(a[0]);
        if (i > x->n)
            f == A_DEQUE ? rpanic("index out of bounds")
                         : rpanic("insertion index (is %llu) should be <= len (is %u)", (unsigned long long)i, x->n);
        if (i == x->n) add(x, a[1]);
        else ainsert(x, (u32)i, elem_conv(x, a[1]));
        return NILV;
    case N_remove:
        args_are(site, m, n, 1);
        i = num(a[0]);
        if (i >= x->n) {
            if (f == A_DEQUE) return none();
            rpanic("removal index (is %llu) should be < len (is %u)", (unsigned long long)i, x->n);
        }
        e = aget(x, (u32)i);
        adel(x, (u32)i, 1);
        return f == A_DEQUE ? some(e) : e;
    case N_swap_remove:
    case N_swap_remove_back:
        i = num(a[0]);
        if (i >= x->n) {
            if (f == A_DEQUE) return none();
            rpanic("swap_remove index (is %llu) should be < len (is %u)", (unsigned long long)i, x->n);
        }
        e = aget(x, (u32)i);
        aset(x, (u32)i, aget(x, x->n - 1));
        adel(x, x->n - 1, 1);
        return f == A_DEQUE ? some(e) : e;
    case N_clear:
        drop_part(x, 0, x->n);
        if (x->n) x->mod++, x->n = 0, x->off = 0;
        return NILV;
    case N_truncate:
        i = num(a[0]);
        if (i < x->n) drop_part(x, i, x->n), i ? adel(x, (u32)i, x->n - (u32)i) : (void)(x->n = 0, x->off = 0);
        return NILV;
    case N_resize:
    case N_resize_with:
        args_are(site, m, n, 2);
        i = num(a[0]);
        if (i < x->n) drop_part(x, i, x->n), i ? adel(x, (u32)i, x->n - (u32)i) : (void)(x->n = 0, x->off = 0);
        else if (i > x->n) {
            areserve(x, (u32)i);
            while (x->n < i) add(x, id == N_resize_with ? call0(a[1]) : a[1].t < T_STR ? a[1] : rclone(a[1]));
        }
        return NILV;
    case N_reserve:
    case N_reserve_exact:
    case N_try_reserve:
        i = x->n + num(a[0]);
        if (i > x->cap) {
            y = arr_new(f, x->h.ek, (u32)(id == N_reserve ? MAX(i, x->cap * 2) : i));
            if (x->n) memcpy(adata(y), adata(x), (size_t)x->n * (x->h.ek ? tag_size[x->h.ek] : sizeof(val)));
            x->b = y->b, x->cap = y->cap, x->off = 0;
        }
        return id == N_try_reserve ? ok_unit() : NILV;
    case N_shrink_to_fit:
    case N_shrink_to:
        i = MAX(x->n, n ? num(a[0]) : 0);
        if (i < x->cap) {
            y = arr_new(f, x->h.ek, (u32)i);
            if (x->n) memcpy(adata(y), adata(x), (size_t)x->n * (x->h.ek ? tag_size[x->h.ek] : sizeof(val)));
            x->b = y->b, x->cap = (u32)i, x->off = 0;
        }
        return NILV;
    case N_extend:
    case N_extend_from_slice:
        args_are(site, m, n, 1);
        k = x->n;
        if (id == N_extend) extend(x, a[0]);
        else {
            e = inner(a[0]);
            if (e.t == T_ARR && e.a->h.ek && e.a->h.ek == x->h.ek) extend(x, e);
            else
                for (u32 q = 0, c = e.a->n; q < c; q++) add(x, rclone(aget(e.a, q)));
        }
        if (f == A_HEAP) heap_tail(x, (u32)k);
        return NILV;
    case N_extend_from_within:
        if (!range_of(a[0], x->n, &i, &j)) bad_range(a[0], i, j, x->n);
        for (; i < j; i++) add(x, rclone(aget(x, (u32)i)));
        return NILV;
    case N_append:
        args_are(site, m, n, 1);
        e = inner(a[0]), y = e.a, k = x->n;
        if (f == A_HEAP && x->n < y->n) {
            struct arr t = *x;
            struct obj h = x->h, g = y->h;
            *x = *y, *y = t, x->h = h, y->h = g, k = x->n;
            x->h.ek = g.ek, y->h.ek = h.ek;
        }
        if (y->h.ek && y->h.ek == x->h.ek) extend(x, vA(y));
        else
            for (u32 q = 0; q < y->n; q++) add(x, aget(y, q));
        y->n = 0, y->off = 0;
        if (f == A_HEAP) heap_tail(x, (u32)k);
        return NILV;
    case N_drain:
        if (!n) i = 0, j = x->n;
        else if (!range_of(a[0], x->n, &i, &j)) bad_range(a[0], i, j, x->n);
        y = part(x, i, j, A_LIST);
        adel(x, (u32)i, (u32)(j - i));
        return list_iter(y);
    case N_splice:
        if (!range_of(a[0], x->n, &i, &j)) bad_range(a[0], i, j, x->n);
        y = part(x, i, j, A_LIST);
        {
            struct arr *rest = part(x, j, x->n, A_LIST);
            adel(x, (u32)i, x->n - (u32)i);
            extend(x, a[1]);
            for (u32 q = 0; q < rest->n; q++) add(x, aget(rest, q));
        }
        return list_iter(y);
    case N_split_off:
        i = num(a[0]);
        if (i > x->n) rpanic("`at` split index (is %llu) should be <= len (is %u)", (unsigned long long)i, x->n);
        y = part(x, i, x->n, f);
        if (i) adel(x, (u32)i, x->n - (u32)i);
        else x->n = 0, x->off = 0;
        return vA(y);
    case N_retain:
    case N_retain_mut:
        args_are(site, m, n, 1);
        for (i = j = 0, k = x->n; i < k; i++) {
            e = aget(x, (u32)i);
            if (truthy(call1(a[0], id == N_retain_mut ? ref_elem(x, (u32)i) : lent(e)))) {
                if (id == N_retain_mut) e = aget(x, (u32)i);
                if (i != j) aset(x, (u32)j, e);
                j++;
            } else if (raii) destroy(e);
        }
        x->n = (u32)j, x->mod++;
        if (!j) x->off = 0;
        if (f == A_HEAP && j < k) heapify(x);
        return NILV;
    case N_dedup:
    case N_dedup_by_key:
    case N_dedup_by:
        if (x->n < 2) return NILV;
        for (i = j = 1, k = x->n; i < k; i++) {
            bool same = id == N_dedup  ? eq_val(aget(x, (u32)i), aget(x, (u32)j - 1))
                : id == N_dedup_by_key ? eq_val(call1(a[0], ref_elem(x, (u32)i)), call1(a[0], ref_elem(x, (u32)j - 1)))
                                       : truthy(call2(a[0], ref_elem(x, (u32)i), ref_elem(x, (u32)j - 1)));
            if (same) {
                if (raii) destroy(aget(x, (u32)i));
                continue;
            }
            if (i != j) aset(x, (u32)j, aget(x, (u32)i));
            j++;
        }
        x->n = (u32)j, x->mod++;
        return NILV;
    case N_contains:
        args_are(site, m, n, 1);
        e = inner(a[0]);
        if (IS_INT(e) && x->h.ek && x->h.ek < T_F32) {
            for (i = 0; i < x->n; i++)
                if (aget(x, (u32)i).i == e.i) return vbool(true);
            return vbool(false);
        }
        for (i = 0; i < x->n; i++)
            if (eq_val(aget(x, (u32)i), e)) return vbool(true);
        return vbool(false);
    case N_starts_with:
    case N_ends_with:
    case N_strip_prefix:
    case N_strip_suffix:
        y = inner(a[0]).a;
        k = id == N_starts_with || id == N_strip_prefix ? 0 : x->n - y->n;
        if (y->n > x->n) return id == N_starts_with || id == N_ends_with ? vbool(false) : none();
        for (i = 0; i < y->n; i++)
            if (!eq_val(aget(x, (u32)(i + k)), aget(y, (u32)i)))
                return id == N_starts_with || id == N_ends_with ? vbool(false) : none();
        return id == N_strip_prefix ? some(slice(x, y->n, x->n))
            : id == N_strip_suffix  ? some(slice(x, 0, k))
                                    : vbool(true);
    case N_binary_search: return find_sorted(x, NILV, inner(a[0]), false, false);
    case N_binary_search_by: return find_sorted(x, a[0], NILV, false, false);
    case N_binary_search_by_key: return find_sorted(x, a[1], inner(a[0]), true, false);
    case N_partition_point: return find_sorted(x, a[0], NILV, false, true);
    case N_sort:
    case N_sort_unstable: sort_arr(x, 0, x->n, NILV); return NILV;
    case N_sort_by:
    case N_sort_unstable_by:
        args_are(site, m, n, 1);
        sort_arr(x, 0, x->n, a[0]);
        return NILV;
    case N_sort_by_key:
    case N_sort_unstable_by_key:
    case N_sort_by_cached_key:
        args_are(site, m, n, 1);
        sort_keys(x, a[0]);
        return NILV;
    case N_select_nth_unstable:
    case N_select_nth_unstable_by:
    case N_select_nth_unstable_by_key:
        i = num(a[0]);
        if (i >= x->n)
            rpanic("partition_at_index index %llu greater than length of slice %u", (unsigned long long)i, x->n);
        if (id == N_select_nth_unstable_by_key) sort_keys(x, a[1]);
        else sort_arr(x, 0, x->n, n > 1 ? a[1] : NILV);
        y = arr_new(A_TUPLE, 0, 3);
        ((val *)adata(y))[0] = slice(x, 0, i), ((val *)adata(y))[1] = ref_elem(x, (u32)i),
              ((val *)adata(y))[2] = slice(x, i + 1, x->n);
        return vA(y);
    case N_is_sorted:
    case N_is_sorted_by_key:
    case N_is_sorted_by: return iter_method(iter_lent(v), m, a, n, site);
    case N_reverse:
        for (i = 0, j = x->n; i + 1 < j; i++)
            j--, e = aget(x, (u32)i), aset(x, (u32)i, aget(x, (u32)j)), aset(x, (u32)j, e);
        return NILV;
    case N_swap:
        args_are(site, m, n, 2);
        i = num(a[0]), j = num(a[1]);
        if (i >= x->n || j >= x->n)
            f == A_DEQUE ? rpanic(i >= x->n ? "assertion failed: i < self.len()" : "assertion failed: j < self.len()")
                         : bad_element(x, vsize(i >= x->n ? i : j));
        e = aget(x, (u32)i), aset(x, (u32)i, aget(x, (u32)j)), aset(x, (u32)j, e);
        return NILV;
    case N_fill:
        for (i = 0; i < x->n; i++) aset(x, (u32)i, a[0].t < T_STR ? a[0] : rclone(a[0]));
        return NILV;
    case N_fill_with:
        for (i = 0; i < x->n; i++) aset(x, (u32)i, call0(a[0]));
        return NILV;
    case N_copy_from_slice:
    case N_clone_from_slice:
    case N_swap_with_slice:
        y = inner(a[0]).a;
        if (y->n != x->n)
            rpanic(id != N_swap_with_slice
                    ? "copy_from_slice: source slice length (%u) does not match destination slice length (%u)"
                    : "destination and source slices have different lengths",
                y->n, x->n);
        for (i = 0; i < x->n; i++) {
            e = aget(x, (u32)i);
            aset(x, (u32)i, id == N_swap_with_slice ? aget(y, (u32)i) : rclone(aget(y, (u32)i)));
            if (id == N_swap_with_slice) aset(y, (u32)i, e);
        }
        return NILV;
    case N_copy_within:
        if (!range_of(a[0], x->n, &i, &j)) bad_range(a[0], i, j, x->n);
        k = num(a[1]);
        if (k > x->n - (j - i)) rpanic("dest is out of bounds");
        y = part(x, i, j, A_LIST);
        for (i = 0; i < y->n; i++) aset(x, (u32)(k + i), aget(y, (u32)i));
        return NILV;
    case N_rotate_left:
    case N_rotate_right:
        i = num(a[0]);
        if (i > x->n)
            rpanic(id == N_rotate_left ? "assertion failed: mid <= self.len()" : "assertion failed: k <= self.len()");
        if (id == N_rotate_right) i = x->n - i;
        if (!x->n || i == x->n) return NILV;
        y = part(x, 0, i, A_LIST);
        for (j = i; j < x->n; j++) aset(x, (u32)(j - i), aget(x, (u32)j));
        for (j = 0; j < i; j++) aset(x, (u32)(x->n - i + j), aget(y, (u32)j));
        return NILV;
    case N_windows:
    case N_chunks:
    case N_chunks_mut:
    case N_chunks_exact:
    case N_chunks_exact_mut:
    case N_rchunks:
    case N_rchunks_mut:
        k = num(a[0]);
        if (!k) id == N_windows ? rpanic("%s", "window size must be non-zero") : rpanic("chunk size must be non-zero");
        if (id == N_rchunks || id == N_rchunks_mut) return pieces(x, NILV, N_rchunks, k);
        r = vI(iter_new(id == N_windows                ? I_WINDOW
                : id == N_chunks || id == N_chunks_mut ? I_CHUNK
                                                       : I_CHUNKX,
            v, NILV));
        r.it->n = x->n, r.it->step = (i64)k;
        return r;
    case N_chunk_by:
    case N_chunk_by_mut: return pieces(x, a[0], N_chunk_by, 0);
    case N_split:
    case N_split_mut: return pieces(x, a[0], N_split, 0);
    case N_split_at:
    case N_split_at_mut:
        i = num(a[0]);
        if (i > x->n) rpanic("mid > len");
        return pair(slice(x, 0, i), slice(x, i, x->n));
    case N_split_first: return x->n ? some(pair(lent(aget(x, 0)), slice(x, 1, x->n))) : none();
    case N_split_last: return x->n ? some(pair(lent(aget(x, x->n - 1)), slice(x, 0, x->n - 1))) : none();
    case N_split_first_mut: return x->n ? some(pair(ref_elem(x, 0), slice(x, 1, x->n))) : none();
    case N_split_last_mut: return x->n ? some(pair(ref_elem(x, x->n - 1), slice(x, 0, x->n - 1))) : none();
    case N_concat: return join(x, NILV, false);
    case N_join: args_are(site, m, n, 1); return join(x, a[0], true);
    case N_repeat:
        y = like(x, A_LIST);
        for (i = num(a[0]); i > 0; i--)
            for (j = 0; j < x->n; j++) add(y, rclone(aget(x, (u32)j)));
        return vA(y);
    case N_map:  // of an array
        y = arr_new(A_ARRAY, 0, 0), r = vA(y);
        for (i = 0; i < x->n; i++) add(y, call1(a[0], aget(x, (u32)i)));
        return r;
    case N_to_vec:
    case N_into_vec:
    case N_into_sorted_vec:
    case N_to_owned:
    case N_clone:
    case N_into_owned:
        if (id == N_into_sorted_vec) {
            for (u32 end = x->n; end > 1;) {
                end--;
                e = aget(x, 0), aset(x, 0, aget(x, end)), aset(x, end, e);
                sift_down(x, 0, end);
            }
        }
        if (id == N_into_vec || id == N_into_sorted_vec) {
            x->ty = list_ty(x, A_LIST), x->h.flag = A_LIST;
            return v;
        }
        r = rclone(v);
        if (id == N_to_vec || (id == N_to_owned && f == A_PACK)) r.a->h.flag = A_LIST, r.a->ty = list_ty(x, A_LIST);
        return r;
    case N_as_slice:
    case N_as_mut_slice:
    case N_as_ref:
    case N_as_mut:
    case N_make_contiguous:
    case N_borrow:
    case N_borrow_mut:
    case N_deref:
    case N_leak:
    case N_each_ref:
    case N_each_mut: return f == A_ARRAY ? slice(x, 0, x->n) : lent(v);
    case N_as_slices: return pair(slice(x, 0, x->n), slice(x, x->n, x->n));
    case N_into_boxed_slice: return v;
    case N_range:
    case N_range_mut:
        if (!range_of(a[0], x->n, &i, &j)) bad_range(a[0], i, j, x->n);
        e = slice(x, i, j);
        r = vI(iter_new(I_ARR, e, NILV)), r.it->mode = id == N_range ? IT_VAL : IT_REF, r.it->h.flag = raii;
        return r;
    case N_is_ascii:
    case N_to_ascii_uppercase:
    case N_to_ascii_lowercase:
    case N_make_ascii_uppercase:
    case N_make_ascii_lowercase:
        if (id == N_is_ascii) {
            for (i = 0; i < x->n; i++)
                if (aget(x, (u32)i).i > 127) return vbool(false);
            return vbool(true);
        }
        y = id == N_make_ascii_uppercase || id == N_make_ascii_lowercase ? x : part(x, 0, x->n, A_LIST);
        for (i = 0; i < x->n; i++) {
            int c = (int)aget(x, (u32)i).i;
            aset(y, (u32)i,
                mk(T_U8,
                    c > 127                                                          ? c
                        : id == N_to_ascii_uppercase || id == N_make_ascii_uppercase ? toupper(c)
                                                                                     : tolower(c)));
        }
        return y == x ? NILV : vA(y);
    case N_write_text:
    case N_write_all:
    case N_write:
    case N_flush:  // Vec<u8> takes text
        if (id == N_flush) return ok_unit();
        e = inner(a[0]);
        if (e.t == T_STR)
            for (i = 0; i < e.s->len; i++) add(x, mk(T_U8, (u8)e.s->s[i]));
        else extend(x, e);
        return id == N_write ? ok(vsize(e.t == T_STR ? e.s->len : e.a->n)) : ok_unit();
    // &[u8] can be read like a file
    case N_read_line:
    case N_read_to_string:
    case N_lines:
    case N_read:
    case N_read_to_end: {
        val t = v;
        return nat_method(std_call(N_Cursor, N_new, NULL, &t, 1, NULL), m, a, n, site);
    }
    case N_as_ptr:
    case N_as_mut_ptr: return vsize((u64)adata(x));
    case N_position:
    case N_any:
    case N_all:
    case N_find:
    case N_sum:
    case N_filter:
    case N_enumerate:
    case N_fold:
    case N_zip:
    case N_for_each:
    case N_collect:
    case N_rev:
    case N_min_by_key:
    case N_max_by_key:
        syntax_error(site ? site->line : cur_line(), 1,
            "`%s` is not an iterator: call `.iter()` or `.into_iter()` first", type_str(type_of(v)));
    }
    return common(v, m, a, n, site);
}

// ---- strings ------------------------------------------------------------------------------------
// what is looked for: a text (s), or a test of characters
struct pat {
    val v;
    const char *s;
    u32 n;
    char b[8];
};

static void pat_init(struct pat *p, val v) {
    *p = (struct pat){ .v = v = inner(v) };
    if (v.t == T_STR) p->s = v.s->s, p->n = v.s->len;
    else if (v.t == T_CHAR) p->n = (u32)utf8_put(p->b, (u32)v.i), p->s = p->b;
    else if (v.t != T_FUN && v.t != T_ARR)
        syntax_error(
            cur_line(), 1, "expected a `Pattern` (a `char`, a `&str` or a closure), found `%s`", type_str(type_of(v)));
}

static bool pat_test(struct pat *p, u32 c) {
    if (p->v.t == T_FUN) return truthy(call1(p->v, mk(T_CHAR, c)));
    for (u32 i = 0; i < p->v.a->n; i++)
        if (aget(p->v.a, i).i == c) return true;
    return false;
}

static i64 step(const char *s, i64 i, i64 len)  // behind the character at i

{
    for (i++; i < len && (s[i] & 0xC0) == 0x80;) i++;
    return i;
}

// the first match from there on; k: its length
static i64 pat_find(struct pat *p, const char *s, i64 from, i64 len, i64 *k) {
    if (from > len) return -1;
    if (p->s) {
        *k = p->n;
        if (!p->n) return from;
        const char *q = from + p->n > len ? NULL
            : p->n == 1                   ? memchr(s + from, p->s[0], (size_t)(len - from))
                                          : memmem(s + from, (size_t)(len - from), p->s, p->n);
        return q ? q - s : -1;
    }
    for (const char *q = s + from, *e = s + len; q < e;) {
        const char *b = q;
        u32 c = utf8_get(&q, e);
        if (pat_test(p, c)) return *k = q - b, b - s;
    }
    return -1;
}

static i64 pat_back(struct pat *p, const char *s, i64 to, i64 *k)  // the last match that ends there or before

{
    if (to < 0) return -1;
    if (p->s) {
        *k = p->n;
        if (!p->n) return to;
        for (i64 i = to - p->n; i >= 0; i--)
            if (s[i] == p->s[0] && !memcmp(s + i, p->s, p->n)) return i;
        return -1;
    }
    for (i64 i = to; i > 0;) {
        i64 j = i - 1;
        while (j > 0 && (s[j] & 0xC0) == 0x80) j--;
        const char *q = s + j;
        if (pat_test(p, utf8_get(&q, s + i))) return *k = i - j, j;
        i = j;
    }
    return -1;
}

// does s[from..to] begin (end) with it?
static bool pat_here(struct pat *p, const char *s, i64 from, i64 to, bool back, i64 *k) {
    if (p->s) return *k = p->n, p->n <= to - from && !memcmp(back ? s + to - p->n : s + from, p->s, p->n);
    if (from >= to) return false;
    i64 b = from;
    if (back)
        for (b = to - 1; b > from && (s[b] & 0xC0) == 0x80;) b--;
    const char *q = s + b;
    u32 c = utf8_get(&q, s + to);
    *k = q - s - b;
    return pat_test(p, c);
}

static val cut(struct str *s, i64 from, i64 to) {
    return from == 0 && to == s->len ? vS(s) : vstrn(s->s + from, (int)(to - from));
}

enum { SP_KEEP = 1, SP_NOEND = 2 };  // the separators stay; an empty rest is left out

static val split(struct str *s, struct pat *p, i64 max, int how) {
    struct arr *r = arr_new(A_LIST, 0, 0);
    val keep = vA(r);
    i64 at = 0, from = 0, len = s->len, k = 0;
    if (!max) return vI(iter_new(I_ARR, keep, NILV));
    while (max < 0 || r->n + 1 < max) {
        i64 i = pat_find(p, s->s, from, len, &k);
        if (i < 0) break;
        apush(r, vstrn(s->s + at, (int)(i + (how & SP_KEEP ? k : 0) - at)));
        at = i + k;
        from = k ? at : i < len ? step(s->s, i, len) : len + 1;
    }
    if (!(how && at == len)) apush(r, vstrn(s->s + at, (int)(len - at)));
    return vI(iter_new(I_ARR, keep, NILV));
}

static val rsplit(struct str *s, struct pat *p, i64 max) {
    struct arr *r = arr_new(A_LIST, 0, 0);
    val keep = vA(r);
    i64 at = s->len, k = 0;
    if (!max) return vI(iter_new(I_ARR, keep, NILV));
    while (max < 0 || r->n + 1 < max) {
        i64 i = pat_back(p, s->s, at, &k);
        if (i < 0 || !k) break;
        apush(r, vstrn(s->s + i + k, (int)(at - i - k)));
        at = i;
    }
    apush(r, vstrn(s->s, (int)at));
    return vI(iter_new(I_ARR, keep, NILV));
}

static void splice(struct str *s, i64 at, i64 del, const char *t, i64 n)  // changes a part of a String

{
    i64 rest = s->len - at - del;
    if (n > del) {
        char pad[64] = { 0 };
        u32 old = s->len;
        for (i64 k = n - del; k > 0; k -= 64) str_add(s, pad, (int)MIN(k, 64));
        s->len = old;
    }
    memmove(s->s + at + n, s->s + at + del, (size_t)rest);
    if (n) memcpy(s->s + at, t, (size_t)n);
    s->len = (u32)(at + n + rest), s->s[s->len] = 0, s->hash = 0, s->ascii = 2;
}

static val trim(struct str *s, int id) {
    const char *b = s->s, *e = b + s->len;
    if (id != N_trim_end && id != N_trim_right)
        while (b < e) {
            const char *q = b;
            if (!char_is(N_is_whitespace, utf8_get(&q, e))) break;
            b = q;
        }
    if (id != N_trim_start && id != N_trim_left)
        while (e > b) {
            const char *q = e - 1;
            while (q > b && (*q & 0xC0) == 0x80) q--;
            const char *p = q;
            if (!char_is(N_is_whitespace, utf8_get(&p, e))) break;
            e = q;
        }
    return cut(s, b - s->s, e - s->s);
}

static val change_case(struct str *s, bool up) {
    struct str *o = str_room((int)s->len + 4);
    if (str_ascii(s)) {
        for (u32 i = 0; i < s->len; i++) o->s[i] = (char)(up ? toupper((u8)s->s[i]) : tolower((u8)s->s[i]));
        o->len = s->len, o->s[o->len] = 0;
        return vS(o);
    }
    bool word = false;
    for (const char *p = s->s, *e = p + s->len; p < e;) {
        u32 c = utf8_get(&p, e);
        const char *q = p;
        if (up && c == 0xDF) str_add(o, "SS", 2);
        else if (!up && c == 0x3A3 && word && (p == e || !char_is(N_is_alphabetic, utf8_get(&q, e))))
            str_ch(o, 0x3C2);  // a sigma at the end of a word
        else str_ch(o, (u32)(up ? towupper((wint_t)c) : towlower((wint_t)c)));
        word = char_is(N_is_alphabetic, c);
    }
    return vS(o);
}

val own_str(val at) { return follow(inner_ref(at)); }

static val path_part(struct str *s, int id) {
    const char *p = s->s, *e = p + s->len;
    while (e > p + 1 && e[-1] == '/') e--;
    const char *b = e;
    while (b > p && b[-1] != '/') b--;
    if (id == N_parent) {
        if (e == p || (e == p + 1 && *p == '/')) return none();
        const char *q = b;
        while (q > p + 1 && q[-1] == '/') q--;
        return some(vstrn(p, (int)(q - p)));
    }
    if (b == e || (e - b == 2 && !memcmp(b, "..", 2)) || (e - b == 1 && (*b == '.' || *b == '/'))) return none();
    if (id == N_file_name) return some(vstrn(b, (int)(e - b)));
    const char *d = e;
    while (d > b && d[-1] != '.') d--;
    if (d <= b + 1) return id == N_extension ? none() : some(vstrn(b, (int)(e - b)));
    return some(id == N_extension ? vstrn(d, (int)(e - d)) : vstrn(b, (int)(d - 1 - b)));
}

static val path_join(struct str *a, struct str *b) {
    if (b->len && b->s[0] == '/') return rclone(vS(b));
    struct str *o = str_new(a->s, (int)a->len);
    if (o->len && o->s[o->len - 1] != '/') str_add(o, "/", 1);
    str_add(o, b->s, (int)b->len);
    return vS(o);
}

val str_method(val at, struct sym *m, val *a, int n, struct node *site) {
    val v = follow(at), x, r;
    struct str *s = v.s, *t;
    struct pat p;
    int id = m->id;
    i64 i, k = 0, len = s->len;
    struct stat st;
    switch (id) {
    case N_len: return vsize(s->len);
    case N_is_empty: return vbool(!s->len);
    case N_clone:
    case N_to_string:
    case N_to_owned:
    case N_into_owned:
    case N_to_path_buf:
    case N_into_string:
    case N_to_mut:
        if (id == N_to_mut && at.t == T_REF) return store(inner_ref(at), rclone(v)), inner_ref(at);
        return rclone(v);
    case N_as_str:
    case N_as_ref:
    case N_as_mut:
    case N_as_mut_str:
    case N_borrow:
    case N_borrow_mut:
    case N_deref:
    case N_into_boxed_str:
    case N_as_path:
    case N_as_os_str:
    case N_into_os_string:
    case N_leak:
    case N_display:
    case N_to_string_lossy:
    case N_by_ref: return lent(v);
    case N_to_str:
    case N_into_utf8: return id == N_to_str ? some(v) : ok(v);
    case N_push:
        args_are(site, m, n, 1);
        x = inner(a[0]);
        if (x.t == T_CHAR) str_ch(s, (u32)x.i);
        else if (x.t == T_STR) t = path_join(s, x.s).s, splice(s, 0, len, t->s, t->len);  // PathBuf::push
        return NILV;
    case N_push_str:
    case N_write_text:
    case N_write_str:
    case N_write_char:
    case N_write_fmt:
        args_are(site, m, n, 1);
        x = inner(a[0]);
        if (x.t == T_CHAR) str_ch(s, (u32)x.i);
        else t = x.t == T_STR ? x.s : text_of(x), str_add(s, t->s, (int)t->len);
        s->hash = 0;
        return id == N_push_str ? NILV : ok_unit();
    case N_pop: {
        if (!len) return none();
        i = len - 1;
        while (i > 0 && (s->s[i] & 0xC0) == 0x80) i--;
        const char *q = s->s + i;
        x = mk(T_CHAR, utf8_get(&q, s->s + len));
        s->len = (u32)i, s->s[i] = 0, s->hash = 0;
        return some(x);
    }
    case N_clear: s->len = 0, s->s[0] = 0, s->hash = 0; return NILV;
    case N_truncate:
        i = (i64)num(a[0]);
        if (i > len) return NILV;
        if (!edge(s, (u64)i)) rpanic("assertion failed: self.is_char_boundary(new_len)");
        s->len = (u32)i, s->s[i] = 0, s->hash = 0;
        return NILV;
    case N_insert:
    case N_insert_str:
        args_are(site, m, n, 2);
        i = (i64)num(a[0]), x = inner(a[1]);
        if (!edge(s, (u64)i)) rpanic("assertion failed: self.is_char_boundary(idx)");
        if (x.t == T_CHAR) {
            char b[8];
            k = utf8_put(b, (u32)x.i);
            splice(s, i, 0, b, k);
        } else t = x.s == s ? str_new(s->s, (int)s->len) : x.s, splice(s, i, 0, t->s, t->len);
        return NILV;
    case N_remove: {
        i = (i64)num(a[0]);
        if (i == len) rpanic("cannot remove a char from the end of a string");
        if (i > len || !edge(s, (u64)i)) bad_cut(s, NILV, (u64)i, (u64)i);
        const char *q = s->s + i;
        x = mk(T_CHAR, utf8_get(&q, s->s + len));
        splice(s, i, q - s->s - i, "", 0);
        return x;
    }
    case N_retain: {
        args_are(site, m, n, 1);
        struct str *o = str_room((int)len);
        for (const char *q = s->s, *e = q + len; q < e;) {
            u32 c = utf8_get(&q, e);
            if (truthy(call1(a[0], mk(T_CHAR, c)))) str_ch(o, c);
        }
        splice(s, 0, len, o->s, o->len);
        return NILV;
    }
    case N_drain:
    case N_replace_range: {
        u64 from, to;
        bool fine = range_of(a[0], s->len, &from, &to);
        if (fine && !edge(s, from))
            rpanic(id == N_drain ? "assertion failed: self.is_char_boundary(start)"
                                 : "start of range should be a character boundary");
        if (fine && !edge(s, to))
            rpanic(id == N_drain ? "assertion failed: self.is_char_boundary(end)"
                                 : "end of range should be a character boundary");
        if (!fine) bad_range(a[0], from, to, s->len);
        r = vstrn(s->s + from, (int)(to - from));
        if (id == N_drain) return splice(s, (i64)from, (i64)(to - from), "", 0), vI(iter_new(I_CHARS, r, NILV));
        t = inner(a[1]).s;
        splice(s, (i64)from, (i64)(to - from), t->s, t->len);
        return NILV;
    }
    case N_split_off:
        i = (i64)num(a[0]);
        if (!edge(s, (u64)i)) rpanic("assertion failed: self.is_char_boundary(at)");
        r = vstrn(s->s + i, (int)(len - i));
        s->len = (u32)i, s->s[i] = 0, s->hash = 0;
        return r;
    case N_extend: {
        struct iter *it = iter_of(a[0], 0).it;
        while (iter_next(it, &x)) x = inner(x), x.t == T_CHAR ? str_ch(s, (u32)x.i) : str_add(s, x.s->s, (int)x.s->len);
        s->hash = 0;
        return NILV;
    }
    case N_capacity: return vsize(s->cap - 1);
    case N_reserve:
    case N_reserve_exact:
        i = len + (i64)num(a[0]);
        if (i > (i64)s->cap - 1) {
            t = str_room((int)(id == N_reserve ? MAX(i, 2 * ((i64)s->cap - 1)) : i));
            memcpy(t->s, s->s, (size_t)len + 1);
            struct buf *b = gc_new(K_BUF, sizeof *b + t->cap);
            memcpy(b->data, s->s, (size_t)len + 1);
            s->b = b, s->s = (char *)b->data, s->cap = t->cap;
        }
        return NILV;
    case N_shrink_to_fit: s->cap = s->len + 1; return NILV;
    case N_shrink_to:
        s->cap = (u32)MAX((u64)len, num(a[0])) + 1 > s->cap ? s->cap : (u32)MAX((u64)len, num(a[0])) + 1;
        return NILV;

    case N_chars: return vI(iter_new(I_CHARS, v, NILV));
    case N_char_indices: return vI(iter_new(I_CHARIDX, v, NILV));
    case N_bytes: return vI(iter_new(I_BYTES, v, NILV));
    case N_byte_at: {
        u64 q = num(a[0]);
        if (q >= s->len)
            rpanic("index out of bounds: the len is %u but the index is %llu", s->len, (unsigned long long)q);
        return mk(T_U8, (u8)s->s[q]);
    }
    case N_as_bytes:
    case N_into_bytes:
    case N_to_vec:
    case N_as_encoded_bytes: {
        struct arr *b = arr_new(A_LIST, T_U8, s->len);
        if (len) memcpy(adata(b), s->s, (size_t)len);
        return vA(b);
    }
    case N_encode_utf16: {
        struct arr *b = arr_new(A_LIST, T_U16, 0);
        for (const char *q = s->s, *e = q + len; q < e;) {
            u32 c = utf8_get(&q, e);
            if (c > 0xFFFF) apush(b, mk(T_U16, 0xD800 + ((c - 0x10000) >> 10))), c = 0xDC00 + ((c - 0x10000) & 0x3FF);
            apush(b, mk(T_U16, c));
        }
        return list_iter(b);
    }
    case N_lines: {
        struct arr *l = arr_new(A_LIST, 0, 0);
        val keep = vA(l);
        for (const char *q = s->s, *e = q + len; q < e;) {
            const char *nl = memchr(q, '\n', (size_t)(e - q)), *z = nl ? nl : e;
            apush(l, vstrn(q, (int)(z - q - (nl && z > q && z[-1] == '\r'))));
            q = nl ? nl + 1 : e;
        }
        return vI(iter_new(I_ARR, keep, NILV));
    }
    case N_split_whitespace:
    case N_split_ascii_whitespace: {
        struct arr *l = arr_new(A_LIST, 0, 0);
        val keep = vA(l);
        const char *b = NULL;
        for (const char *q = s->s, *e = q + len; q < e;) {
            const char *w = q;
            if (char_is(N_is_whitespace, utf8_get(&q, e))) {
                if (b) apush(l, vstrn(b, (int)(w - b)));
                b = NULL;
            } else if (!b) b = w;
        }
        if (b) apush(l, vstrn(b, (int)(s->s + len - b)));
        return vI(iter_new(I_ARR, keep, NILV));
    }
    case N_split:
        args_are(site, m, n, 1);
        pat_init(&p, a[0]);
        return split(s, &p, -1, 0);
    case N_split_inclusive: pat_init(&p, a[0]); return split(s, &p, -1, SP_KEEP | SP_NOEND);
    case N_split_terminator: pat_init(&p, a[0]); return split(s, &p, -1, SP_NOEND);
    case N_rsplit: pat_init(&p, a[0]); return rsplit(s, &p, -1);
    case N_splitn:
        args_are(site, m, n, 2);
        pat_init(&p, a[1]);
        return split(s, &p, (i64)num(a[0]), 0);
    case N_rsplitn:
        args_are(site, m, n, 2);
        pat_init(&p, a[1]);
        return rsplit(s, &p, (i64)num(a[0]));
    case N_split_once:
        pat_init(&p, a[0]);
        i = pat_find(&p, s->s, 0, len, &k);
        return i < 0 ? none() : some(pair(vstrn(s->s, (int)i), vstrn(s->s + i + k, (int)(len - i - k))));
    case N_rsplit_once:
        pat_init(&p, a[0]);
        i = pat_back(&p, s->s, len, &k);
        return i < 0 ? none() : some(pair(vstrn(s->s, (int)i), vstrn(s->s + i + k, (int)(len - i - k))));
    case N_split_at:
    case N_split_at_checked:
        i = (i64)num(a[0]);
        if (!edge(s, (u64)i)) {
            if (id == N_split_at_checked) return none();
            bad_cut(s, NILV, 0, (u64)i);
        }
        r = pair(vstrn(s->s, (int)i), vstrn(s->s + i, (int)(len - i)));
        return id == N_split_at ? r : some(r);
    case N_trim:
    case N_trim_start:
    case N_trim_end:
    case N_trim_left:
    case N_trim_right: return trim(s, id);
    case N_trim_ascii:
    case N_trim_ascii_start:
    case N_trim_ascii_end:
        return trim(s, id == N_trim_ascii ? N_trim : id == N_trim_ascii_start ? N_trim_start : N_trim_end);
    case N_trim_matches:
    case N_trim_start_matches:
    case N_trim_end_matches: {
        i64 b = 0, e = len;
        pat_init(&p, a[0]);
        if (p.s && !p.n) return v;
        if (id != N_trim_end_matches)
            while (pat_here(&p, s->s, b, e, false, &k)) b += k;
        if (id != N_trim_start_matches)
            while (pat_here(&p, s->s, b, e, true, &k)) e -= k;
        return cut(s, b, e);
    }
    case N_strip_prefix:
        args_are(site, m, n, 1);
        pat_init(&p, a[0]);
        return pat_here(&p, s->s, 0, len, false, &k) ? some(vstrn(s->s + k, (int)(len - k))) : none();
    case N_strip_suffix:
        args_are(site, m, n, 1);
        pat_init(&p, a[0]);
        return pat_here(&p, s->s, 0, len, true, &k) ? some(vstrn(s->s, (int)(len - k))) : none();
    case N_starts_with:
        args_are(site, m, n, 1);
        pat_init(&p, a[0]);
        return vbool(pat_here(&p, s->s, 0, len, false, &k));
    case N_ends_with:
        args_are(site, m, n, 1);
        pat_init(&p, a[0]);
        return vbool(pat_here(&p, s->s, 0, len, true, &k));
    case N_contains:
        args_are(site, m, n, 1);
        pat_init(&p, a[0]);
        return vbool(pat_find(&p, s->s, 0, len, &k) >= 0);
    case N_find:
        args_are(site, m, n, 1);
        pat_init(&p, a[0]);
        i = pat_find(&p, s->s, 0, len, &k);
        return opt(i >= 0, vsize((u64)i));
    case N_rfind:
        args_are(site, m, n, 1);
        pat_init(&p, a[0]);
        i = pat_back(&p, s->s, len, &k);
        return opt(i >= 0, vsize((u64)i));
    case N_matches:
    case N_match_indices:
    case N_rmatches:
    case N_rmatch_indices: {
        struct arr *l = arr_new(A_LIST, 0, 0);
        val keep = vA(l);
        pat_init(&p, a[0]);
        for (i64 from = 0; (i = pat_find(&p, s->s, from, len, &k)) >= 0; from = k ? i + k
                : i < len                                                         ? step(s->s, i, len)
                                                                                  : len + 1) {
            x = vstrn(s->s + i, (int)k);
            apush(l, id == N_matches || id == N_rmatches ? x : pair(vsize((u64)i), x));
        }
        r = vI(iter_new(I_ARR, keep, NILV));
        return id == N_rmatches || id == N_rmatch_indices ? vI(iter_new(I_REV, r, NILV)) : r;
    }
    case N_replace:
    case N_replacen: {
        args_are(site, m, n, 2);
        struct str *o = str_room((int)len + 8), *to = inner(a[1]).s;
        i64 done = 0, from = 0, max = n > 2 ? (i64)num(a[2]) : -1;
        pat_init(&p, a[0]);
        for (; max && (i = pat_find(&p, s->s, from, len, &k)) >= 0; max--) {
            str_add(o, s->s + done, (int)(i - done)), str_add(o, to->s, (int)to->len);
            done = i + k, from = k ? done : i < len ? step(s->s, i, len) : len + 1;
        }
        str_add(o, s->s + done, (int)(len - done));
        return vS(o);
    }
    case N_repeat: {
        u64 c = num(a[0]);
        if (len && c > INT32_MAX / (u64)len) rpanic("capacity overflow");
        t = str_room((int)(c * (u64)len));
        while (c-- > 0) str_add(t, s->s, (int)len);
        return vS(t);
    }
    case N_to_uppercase:
    case N_to_lowercase: return change_case(s, id == N_to_uppercase);
    case N_to_ascii_uppercase:
    case N_to_ascii_lowercase:
    case N_make_ascii_uppercase:
    case N_make_ascii_lowercase:
        t = id == N_make_ascii_uppercase || id == N_make_ascii_lowercase ? s : str_new(s->s, (int)len);
        for (i = 0; i < len; i++)
            if (!(t->s[i] & 0x80))
                t->s[i] = (char)(id == N_to_ascii_uppercase || id == N_make_ascii_uppercase ? toupper(t->s[i])
                                                                                            : tolower(t->s[i]));
        t->hash = 0;
        return t == s ? NILV : vS(t);
    case N_eq_ignore_ascii_case: {
        t = inner(a[0]).s;
        if (t->len != s->len) return vbool(false);
        for (i = 0; i < len; i++)
            if ((s->s[i] & 0x80 ? s->s[i] : tolower(s->s[i])) != (t->s[i] & 0x80 ? t->s[i] : tolower(t->s[i])))
                return vbool(false);
        return vbool(true);
    }
    case N_is_ascii: return vbool(str_ascii(s));
    case N_is_char_boundary: return vbool(num(a[0]) <= s->len && edge(s, num(a[0])));
    case N_parse: return parse_as(s, site ? site->ty : NULL);
    case N_get:
        args_are(site, m, n, 1);
        r = index_range(v, a[0], true);
        return opt(r.t != T_TAGS, r);
    case N_escape_debug:
    case N_escape_default:
    case N_escape_unicode:
        t = str_room((int)len + 8);
        for (const char *q = s->s, *e = q + len; q < e;) {
            const char *b = q;
            u32 c = utf8_get(&q, e);
            if (id == N_escape_unicode || (id == N_escape_default && c >= 127)) str_fmt(t, "\\u{%x}", c);
            else if (id == N_escape_default && c == '\'') str_add(t, "\\'", 2);
            else fmt_escape(t, b, (int)(q - b), '"');
        }
        return vS(t);
    case N_as_ptr: return vsize((u64)s->s);
    // paths
    case N_join: args_are(site, m, n, 1); return path_join(s, inner(a[0]).s);
    case N_file_name:
    case N_extension:
    case N_file_stem:
    case N_parent: return path_part(s, id);
    case N_with_extension:
    case N_with_file_name:
    case N_set_extension:
    case N_set_file_name: {
        x = path_part(s, id == N_with_extension || id == N_set_extension ? N_file_stem : N_file_name),
        r = path_part(s, N_parent);
        t = inner(a[0]).s;
        struct str *o = str_room((int)len + 8);
        if (id == N_with_extension || id == N_set_extension) {
            str_add(o, x.in->f[0].s->s, (int)x.in->f[0].s->len);
            if (t->len) str_add(o, ".", 1), str_add(o, t->s, (int)t->len);
        } else str_add(o, t->s, (int)t->len);
        if (r.in->c == C_some && r.in->f[0].s->len) o = path_join(r.in->f[0].s, o).s;
        if (id == N_with_extension || id == N_with_file_name) return vS(o);
        splice(s, 0, len, o->s, o->len);
        return id == N_set_extension ? vbool(true) : NILV;
    }
    case N_components:
    case N_iter: {
        struct arr *l = arr_new(A_LIST, 0, 0);
        if (len && s->s[0] == '/') apush(l, vstr("/"));
        for (i = 0; i < len; i = k + 1) {
            for (k = i; k < len && s->s[k] != '/';) k++;
            if (k > i && !(k == i + 1 && s->s[i] == '.' && i)) apush(l, vstrn(s->s + i, (int)(k - i)));
        }
        return list_iter(l);
    }
    case N_exists:
    case N_try_exists: r = vbool(!stat(s->s, &st)); return id == N_exists ? r : ok(r);
    case N_is_file: return vbool(!stat(s->s, &st) && S_ISREG(st.st_mode));
    case N_is_dir: return vbool(!stat(s->s, &st) && S_ISDIR(st.st_mode));
    case N_is_absolute:
    case N_has_root: return vbool(len && s->s[0] == '/');
    case N_is_relative: return vbool(!len || s->s[0] != '/');
    case N_read_dir:
    case N_metadata:
    case N_canonicalize: return std_call(N_fs, id, site, &v, 1, NULL);
    case N_read_line:
    case N_read_to_string:
    case N_read:
    case N_read_to_end: return nat_method(std_call(N_Cursor, N_new, NULL, &v, 1, NULL), m, a, n, site);
    case N_flush: return ok_unit();
    }
    return common(v, m, a, n, site);
}

// ---- maps and sets ------------------------------------------------------------------------------
static val key_conv(struct map *m, val k) {
    struct type *t = m->ty && m->ty->narg ? m->ty->arg[0] : NULL;
    return t && !t->dep && (k.t == T_INT || k.t == T_FLT || (k.t > T_STR && k.t < T_REF)) ? conv(k, t, NULL) : k;
}

static val val_conv(struct map *m, val v) {
    struct type *t = m->ty && m->ty->narg > 1 ? m->ty->arg[1] : NULL;
    return t && !t->dep && (v.t == T_INT || v.t == T_FLT || (v.t > T_STR && v.t < T_REF)) ? conv(v, t, NULL) : v;
}

static bool map_set(struct map *m, val k, val v, val *old)  // true: the key was there

{
    bool isnew;
    struct ent *e = map_put(m, key_conv(m, k), v = m->set ? NILV : val_conv(m, v), &isnew);
    if (isnew) return false;
    if (old) *old = e->v;
    else if (raii) destroy(e->v);
    e->v = v;
    return true;
}

static void map_extend(struct map *m, val src) {
    struct iter *it = iter_of(src, 0).it;
    val x;
    while (iter_next(it, &x)) {
        x = x.t == T_REF ? follow(x) : x;
        if (m->set) map_set(m, own(x), NILV, NULL);
        else {
            if (x.t != T_ARR || x.a->n != 2)
                syntax_error(cur_line(), 1, "a map is made of pairs `(key, value)`, found `%s`", type_str(type_of(x)));
            val k = aget(x.a, 0), v = aget(x.a, 1);
            map_set(m, own(k), own(v.t == T_REF ? follow(v) : v), NULL);
        }
    }
}

static val walk(val v, int mode) {
    val r = vI(iter_new(I_MAP, v, NILV));
    r.it->mode = (u8)mode, r.it->h.flag = raii;
    return r;
}

static val entry_new(val v, val k) {
    struct nat *e = nat_new(R_ENTRY);
    e->a = v, e->b = key_conv(v.m, k);
    return vobj(T_NAT, e);
}

static val bound_of(val b, int *kind)  // Included(x), Excluded(x), Unbounded

{
    b = follow(b);
    const char *s = b.t == T_OBJ ? b.in->c->name->s : "";
    *kind = !strcmp(s, "Included") ? 1 : !strcmp(s, "Excluded") ? 2 : 0;
    return *kind ? b.in->f[0] : NILV;
}

static val tree_range(val v, val r, int mode) {
    struct map *m = v.m;
    val lo = NILV, hi = NILV;
    int l = 0, h = 0;
    r = follow(r);
    if (r.t == T_IT && r.it->kind == I_RANGE) {
        struct iter *it = r.it;
        if (it->used & 1) l = 1, lo = range_end(it, false);
        if (it->used & 2) h = it->used & 4 ? 1 : 2, hi = range_end(it, true);
    } else if (r.t == T_ARR && r.a->n == 2) lo = bound_of(aget(r.a, 0), &l), hi = bound_of(aget(r.a, 1), &h);
    lo = inner(lo), hi = inner(hi);
    if (l && h) {
        int c = cmp_val(lo, hi);
        if (c > 0)
            rpanic(m->set ? "range start is greater than range end in BTreeSet"
                          : "range start is greater than range end in BTreeMap");
        if (!c && l == 2 && h == 2)
            rpanic(m->set ? "range start and end are equal and excluded in BTreeSet"
                          : "range start and end are equal and excluded in BTreeMap");
    }
    struct ent *e = l ? map_bound(m, lo, l == 2) : map_first(m), *z;
    if (h) z = map_bound(m, hi, h == 1), z = z ? z->prev : map_last(m);
    else z = map_last(m);
    val w = walk(v, mode);
    if (!m->n || !e || !z || cmp_val(e->k, z->k) > 0) w.it->n = 0;
    else w.it->e = e, w.it->x = vobj(T_ENT, z), w.it->n = INT64_MAX / 2, w.it->step = 1;
    return w;
}

static val algebra(struct map *a, struct map *b, int id)  // the elements stay in their sets

{
    struct map *r = map_new(a->kind, true);
    val v = vobj(T_MAP, r);
    r->ty = a->ty;
    if (id == N_intersection && a->kind != M_TREE && b->n < a->n) {
        struct map *t = a;
        a = b, b = t;
    }
    for (struct ent *e = map_first(a); e; e = map_next(a, e))
        if (id == N_union || (map_find(b, e->k) != NULL) == (id == N_intersection)) map_put(r, lent(e->k), NILV, NULL);
    if (id == N_union || id == N_symmetric_difference)
        for (struct ent *e = map_first(b); e; e = map_next(b, e))
            if (!map_find(a, e->k)) map_put(r, lent(e->k), NILV, NULL);
    return walk(v, IT_KEY);
}

static struct map *map_arg(val v) {
    v = inner(v);
    if (v.t != T_MAP) syntax_error(cur_line(), 1, "mismatched types: expected a set, found `%s`", type_str(type_of(v)));
    return v.m;
}

static val map_out(struct map *m, struct ent *e)  // takes an entry out: the pair, or the element

{
    val k = e->k, v = e->v;
    map_del(m, e);
    return m->set ? k : pair(k, v);
}

val map_method(val at, struct sym *m, val *a, int n, struct node *site) {
    val v = follow(at), old, r;
    struct map *x = v.m, *y;
    struct ent *e;
    int id = m->id;
    switch (id) {
    case N_len: return vsize(x->n);
    case N_is_empty: return vbool(!x->n);
    case N_insert:
        args_are(site, m, n, x->set ? 1 : 2);
        if (x->set) return vbool(!map_set(x, a[0], NILV, NULL));
        return map_set(x, a[0], a[1], &old) ? some(old) : none();
    case N_get:
        args_are(site, m, n, 1);
        e = map_find(x, inner(a[0]));
        return e ? some(lent(x->set ? e->k : e->v)) : none();
    case N_get_mut:
        args_are(site, m, n, 1);
        e = map_find(x, inner(a[0]));
        return opt(e, ref_ent(e));
    case N_contains:
    case N_contains_key: args_are(site, m, n, 1); return vbool(map_find(x, inner(a[0])) != NULL);
    case N_get_key_value: e = map_find(x, inner(a[0])); return e ? some(pair(lent(e->k), lent(e->v))) : none();
    case N_remove:
    case N_remove_entry:
    case N_take:
        args_are(site, m, n, 1);
        e = map_find(x, inner(a[0]));
        if (!e) return x->set && id == N_remove ? vbool(false) : none();
        old = map_out(x, e);
        return x->set ? id == N_take ? some(old) : (raii ? destroy(old) : (void)0, vbool(true))
                      : some(id == N_remove ? aget(old.a, 1) : old);
    case N_replace:
        e = map_find(x, inner(a[0]));
        if (!e) return map_set(x, a[0], NILV, NULL), none();
        old = e->k, e->k = a[0];
        return some(old);
    case N_entry: args_are(site, m, n, 1); return entry_new(v, a[0]);
    case N_get_or_insert_with:
        e = map_find(x, inner(a[0]));
        return lent(e ? e->k : map_put(x, call1(a[1], a[0]), NILV, NULL)->k);
    case N_clear:
        if (raii) destroy(v);
        map_clear(x);
        return NILV;
    case N_keys: return walk(v, IT_KEY);
    case N_values: return walk(v, IT_VALUE);
    case N_values_mut: return walk(v, IT_VALREF);
    case N_into_keys:
        r = walk(v, IT_KEY);
        r.it->h.flag = v.x == LENT;
        return r;
    case N_into_values:
        r = walk(v, IT_VALUE);
        r.it->h.flag = v.x == LENT;
        return r;
    case N_iter: return iter_lent(v);
    case N_iter_mut: return walk(v, IT_PAIRREF);
    case N_into_iter: return by_mut(at, site) ? walk(v, IT_PAIRREF) : iter_of(v, 0);
    case N_drain:
    case N_extract_if: {
        y = map_new(x->kind, x->set);
        if (id == N_extract_if) {
            val f = a[n - 1];
            y->ty = x->ty;
            for (struct ent *nx, *q = map_first(x); q; q = nx) {
                nx = map_next(x, q);
                if (truthy(x->set ? call1(f, lent(q->k)) : call2(f, lent(q->k), ref_ent(q)))) {
                    val k = q->k, w = q->v;
                    map_del(x, q), map_put(y, k, w, NULL);
                }
            }
            return iter_of(vobj(T_MAP, y), 0);
        }
        struct map t = *y;
        struct obj h = y->h, g = x->h;
        *y = *x, *x = t, y->h = h, x->h = g, x->ty = y->ty;
        return iter_of(vobj(T_MAP, y), 0);
    }
    case N_retain:
        args_are(site, m, n, 1);
        for (struct ent *nx, *q = map_first(x); q; q = nx) {
            nx = map_next(x, q);
            if (truthy(x->set ? call1(a[0], lent(q->k)) : call2(a[0], lent(q->k), ref_ent(q)))) continue;
            val k = q->k, w = q->v;
            map_del(x, q);
            if (raii) destroy(k), destroy(w);
        }
        return NILV;
    case N_extend:
        args_are(site, m, n, 1);
        map_extend(x, a[0]);
        return NILV;
    case N_append: {
        y = map_arg(a[0]);
        for (struct ent *q = map_first(y); q; q = map_next(y, q)) map_set(x, q->k, q->v, NULL);
        map_clear(y);
        return NILV;
    }
    case N_capacity: return vsize(x->n ? (u64)x->nb * 7 / 8 : 0);
    case N_reserve:
    case N_shrink_to_fit:
    case N_shrink_to: return NILV;
    case N_hasher: return std_call(N_RandomState, N_new, NULL, NULL, 0, NULL);
    // only the sorted ones
    case N_first:
    case N_last:
    case N_first_key_value:
    case N_last_key_value:
        e = id == N_first || id == N_first_key_value ? map_first(x) : map_last(x);
        return e ? some(x->set ? lent(e->k) : pair(lent(e->k), lent(e->v))) : none();
    case N_pop_first:
    case N_pop_last: e = id == N_pop_first ? map_first(x) : map_last(x); return e ? some(map_out(x, e)) : none();
    case N_first_entry:
    case N_last_entry:
        e = id == N_first_entry ? map_first(x) : map_last(x);
        return e ? some(entry_new(v, e->k)) : none();
    case N_range: args_are(site, m, n, 1); return tree_range(v, a[0], x->set ? IT_KEY : IT_PAIR);
    case N_range_mut: args_are(site, m, n, 1); return tree_range(v, a[0], IT_PAIRREF);
    case N_split_off:
        y = map_new(x->kind, x->set), r = vobj(T_MAP, y);
        y->ty = x->ty;
        for (struct ent *nx, *q = map_bound(x, inner(a[0]), false); q; q = nx) {
            nx = map_next(x, q);
            val k = q->k, w = q->v;
            map_del(x, q), map_put(y, k, w, NULL);
        }
        return r;
    // sets with each other
    case N_union:
    case N_intersection:
    case N_difference:
    case N_symmetric_difference: args_are(site, m, n, 1); return algebra(x, map_arg(a[0]), id);
    case N_is_subset:
    case N_is_superset:
    case N_is_disjoint: {
        args_are(site, m, n, 1);
        struct map *p = id == N_is_superset ? map_arg(a[0]) : x, *q = id == N_is_superset ? x : map_arg(a[0]);
        if (id != N_is_disjoint && p->n > q->n) return vbool(false);
        for (e = map_first(p); e; e = map_next(p, e))
            if ((map_find(q, e->k) != NULL) == (id == N_is_disjoint)) return vbool(false);
        return vbool(true);
    }
    }
    return common(v, m, a, n, site);
}

// ---- Option and Result --------------------------------------------------------------------------
static val dflt_of(struct node *site) {
    struct type *t = want(site);
    return t ? rust_dflt(t, NULL) : NILV;
}

val opt_method(val at, struct sym *m, val *a, int n, struct node *site) {
    while (at.t == T_REF && load(at).t == T_REF) at = load(at);
    val v = follow(at), x = NILV, y;
    struct cls *c = v.in->c;
    bool res = c->super == C_res, good = c == C_some || c == C_ok;
    int id = m->id;
    if (c->nf) {
        x = v.in->f[0];
        if (at.t == T_REF && x.t >= T_OBJ && x.t <= T_ARR) x = own(x);
        if (v.x == LENT) x = lend(x);
    }
    switch (id) {
    case N_is_some:
    case N_is_ok: return vbool(good);
    case N_is_none:
    case N_is_err: return vbool(!good);
    case N_is_some_and:
    case N_is_ok_and: return vbool(good && truthy(call1(a[0], x)));
    case N_is_none_or: return vbool(!good || truthy(call1(a[0], x)));
    case N_is_err_and: return vbool(!good && truthy(call1(a[0], x)));
    case N_unwrap:
    case N_unwrap_unchecked:
        if (good) return x;
        if (!res) rpanic("called `Option::unwrap()` on a `None` value");
        rpanic("called `Result::unwrap()` on an `Err` value: %s", fmt_str(x, '?')->s);
    case N_expect:
        if (good) return x;
        args_are(site, m, n, 1);
        if (!res) rpanic("%s", inner(a[0]).s->s);
        rpanic("%s: %s", inner(a[0]).s->s, fmt_str(x, '?')->s);
    case N_unwrap_err:
        if (!good) return x;
        rpanic("called `Result::unwrap_err()` on an `Ok` value: %s", fmt_str(x, '?')->s);
    case N_expect_err:
        if (!good) return x;
        rpanic("%s: %s", inner(a[0]).s->s, fmt_str(x, '?')->s);
    case N_unwrap_or: args_are(site, m, n, 1); return good ? x : a[0];
    case N_unwrap_or_else: args_are(site, m, n, 1); return good ? x : res ? call1(a[0], x) : call0(a[0]);
    case N_unwrap_or_default: return good ? x : dflt_of(site);
    case N_map: args_are(site, m, n, 1); return good ? wrap1(c, call1(a[0], x)) : v;
    case N_map_err: args_are(site, m, n, 1); return good ? v : err(call1(a[0], x));
    case N_map_or: args_are(site, m, n, 2); return good ? call1(a[1], x) : a[0];
    case N_map_or_else: args_are(site, m, n, 2); return good ? call1(a[1], x) : res ? call1(a[0], x) : call0(a[0]);
    case N_map_or_default: return good ? call1(a[0], x) : dflt_of(site);
    case N_and: return good ? a[0] : v;
    case N_and_then: args_are(site, m, n, 1); return good ? call1(a[0], x) : v;
    case N_or: return good ? v : a[0];
    case N_or_else: args_are(site, m, n, 1); return good ? v : res ? call1(a[0], x) : call0(a[0]);
    case N_xor: y = follow(a[0]); return good == (y.in->c == C_some) ? none() : good ? v : y;
    case N_filter: return good && truthy(call1(a[0], lent(x))) ? v : none();
    case N_ok: return good ? some(x) : none();
    case N_err: return good ? none() : some(x);
    case N_ok_or: args_are(site, m, n, 1); return good ? ok(x) : err(a[0]);
    case N_ok_or_else: args_are(site, m, n, 1); return good ? ok(x) : err(call0(a[0]));
    case N_as_ref:
    case N_as_slice: return lent(v);
    case N_as_deref:
        if (!good) return lent(v);
        y = inner(v.in->f[0]);
        if (y.t == T_OBJ && user_fn(y.in->c, U_DEREF)) y = deref(y);
        return wrap1(c, lent(y));
    case N_as_mut:
    case N_as_deref_mut:
    case N_as_pin_mut:
        if (!c->nf) return v;
        if (at.t == T_REF) v = unshare(at, v);
        y = ref_slot(&v.in->f[0]);
        return wrap1(c, id == N_as_mut ? y : inner_ref(y));
    case N_take:
        if (at.t != T_REF) return v;
        store(at, none());
        return v;
    case N_take_if:
        if (!good || at.t != T_REF) return none();
        v = unshare(at, v);
        if (!truthy(call1(a[0], ref_slot(&v.in->f[0])))) return none();
        store(at, none());
        return v;
    case N_replace:
        args_are(site, m, n, 1);
        if (at.t == T_REF) store(at, some(a[0]));
        return v;
    case N_insert:
    case N_get_or_insert:
    case N_get_or_insert_with:
    case N_get_or_insert_default:
        if (at.t != T_REF) at = ref_slot(&(val *){ mem(sizeof(val)) }[0]), store(at, v);
        if (id == N_insert || !good) {
            if (raii && good) destroy(v);
            y = id == N_get_or_insert_with ? call0(a[0]) : id == N_get_or_insert_default ? dflt_of(site) : a[0];
            store(at, some(y)), v = follow(at);
        } else v = unshare(at, v);
        return ref_slot(&v.in->f[0]);
    case N_zip: y = follow(a[0]); return good && y.in->c == C_some ? some(pair(x, y.in->f[0])) : none();
    case N_unzip: return good ? pair(some(aget(x.a, 0)), some(aget(x.a, 1))) : pair(none(), none());
    case N_flatten: return good ? x : v;
    case N_transpose:
        if (res) return good ? (y = follow(x), y.in->c == C_some ? some(ok(y.in->f[0])) : none()) : some(v);
        return good ? (y = follow(x), y.in->c == C_ok ? ok(some(y.in->f[0])) : y) : ok(v);
    case N_copied:
    case N_cloned: return good ? wrap1(c, id == N_copied ? own(follow(v.in->f[0])) : rclone(v.in->f[0])) : v;
    case N_iter:
    case N_into_iter:
    case N_iter_mut: {
        val r = vI(iter_new(I_ONCE, NILV, NILV));
        if (!good) r.it->done = 1;
        else if (id == N_iter_mut || (id == N_into_iter && by_mut(at, site)))
            v = at.t == T_REF ? unshare(at, v) : v, r.it->x = ref_slot(&v.in->f[0]);
        else r.it->x = id == N_iter ? lent(v.in->f[0]) : x;
        return r;
    }
    case N_inspect:
        if (good) call1(a[0], lent(x));
        return v;
    case N_inspect_err:
        if (!good) call1(a[0], lent(x));
        return v;
    }
    return common(v, m, a, n, site);
}

// ---- iterators ----------------------------------------------------------------------------------
static val clone_fn(struct fun *me, val *a, int n) { return (void)n, me->m ? rclone(a[0]) : own(follow(a[0])); }
static val adapter(int kind, val src, val fn) { return vI(iter_new(kind, src, fn)); }
static bool good(val v, val *x, val *whole)  // Some(x), Ok(x), Continue(x)

{
    v = follow(v), *whole = v;
    if (v.t != T_OBJ)
        syntax_error(cur_line(), 1, "expected an `Option` or a `Result`, found `%s`", type_str(type_of(v)));
    if (v.in->c == C_some || v.in->c == C_ok || (v.in->c->lib && !strcmp(v.in->c->name->s, "Continue")))
        return *x = v.in->c->nf ? v.in->f[0] : NILV, true;
    return false;
}

// the contents of Some(…) and Ok(…), up to the first other one
static bool gather(struct iter *it, struct arr *l, val *bad) {
    val x, w;
    while (iter_next(it, &x)) {
        if (!good(x, &x, &w)) return *bad = w, false;
        apush(l, x);
    }
    return true;
}

static val heap_of(struct arr *r, struct type *t) {
    r->h.flag = A_HEAP, r->ty = t;
    heapify(r);
    return vA(r);
}

val collect_as(val src, struct type *t) {
    t = t ? strip(here(t)) : NULL;
    if (t && (t->k == TY_AUTO || t->dep)) t = NULL;
    val s = follow(src), x, r;
    struct iter *it = (s.t == T_IT ? s : iter_of(src, 0)).it;
    if (t && t->k == TY_VOID) {
        while (iter_next(it, &x)) {}
        return NILV;
    }
    if (t && t->c) {
        if (t->c == C_opt || t->c == C_res) {
            struct arr *l = arr_new(A_LIST, 0, 0);
            val keep = vA(l);
            if (!gather(it, l, &r)) return r;
            r = collect_as(keep, t->narg && t->arg[0] ? t->arg[0] : NULL);
            return t->c == C_opt ? some(r) : ok(r);
        }
        x = vI(it);
        struct func *fn = pick_method(t->c, intern("from_iter", 9), &x, 1, NULL, NULL);
        if (!fn) syntax_error(cur_line(), 1, "a value of type `%s` cannot be built from an iterator", type_str(t));
        return call_assoc(fn, t, &x, 1);
    }
    int id = t && t->k == TY_NAME && t->name ? t->name->id : N_Vec;
    switch (id) {
    case N_String:
    case N_Cow:
    case N_PathBuf: {
        struct str *o = str_room(32);
        r = vS(o);
        while (iter_next(it, &x)) {
            x = inner(x);
            if (x.t == T_CHAR) str_ch(o, (u32)x.i);
            else if (x.t == T_STR) str_add(o, x.s->s, (int)x.s->len);
            else
                syntax_error(cur_line(), 1,
                    "a value of type `String` cannot be built from an iterator over elements of type `%s`",
                    type_str(type_of(x)));
        }
        return r;
    }
    case N_HashMap:
    case N_HashSet:
    case N_BTreeMap:
    case N_BTreeSet: {
        struct map *m =
            map_new(id == N_BTreeMap || id == N_BTreeSet ? M_TREE : M_LINKED, id == N_HashSet || id == N_BTreeSet);
        r = vobj(T_MAP, m);
        if (t->narg && t->arg[0] && t->arg[0]->k != TY_AUTO) m->ty = t;
        map_extend(m, vI(it));
        return r;
    }
    case N_Rc: r = collect_as(vI(it), t->narg ? t->arg[0] : NULL); return std_call(N_Rc, N_new, NULL, &r, 1, NULL);
    }
    struct type *e = t && t->narg ? strip(t->arg[0]) : NULL;
    if (e && (e->k == TY_AUTO || e->dep)) e = NULL;
    i64 k = iter_len(it);
    struct arr *l = arr_new(id == N_VecDeque ? A_DEQUE : A_LIST, e && e->k == TY_PRIM ? e->tag : 0, 0);
    r = vA(l);
    if (e && t->k == TY_NAME) l->ty = id == N_BinaryHeap ? tyname(N_Vec, 1, e, NULL) : t;
    if (iter_next(it, &x)) {
        x = elem_conv(l, x);
        if (!l->h.ek && !e && x.t >= T_BOOL && x.t <= T_FLT) l->h.ek = x.t;
        if (k > 0 && k < 1 << 26) {
            struct arr *y = arr_new(A_LIST, l->h.ek, (u32)k);
            l->b = y->b, l->cap = (u32)k;
        }
        apush(l, x);
        while (iter_next(it, &x)) add(l, x);
    }
    if (id == N_BinaryHeap) return heap_of(l, e ? t : NULL);
    if (!t) l->h.id = 7;  // it becomes what the first typed place wants
    return r;
}

static val total(struct iter *it, struct type *t, bool mul) {
    val x, r, me = vI(it);
    if (t && (t->c == C_opt || t->c == C_res)) {
        struct arr *l = arr_new(A_LIST, 0, 0);
        val keep = vA(l);
        if (!gather(it, l, &r)) return r;
        r = total(iter_of(keep, 0).it, t->narg ? strip(t->arg[0]) : NULL, mul);
        return t->c == C_opt ? some(r) : ok(r);
    }
    struct sym *tr = mul ? intern("Product", 7) : intern("Sum", 3), *nm = mul ? intern("product", 7) : intern("sum", 3);
    struct func *fn = t && t->c ? trait_method(t->c, tr, nm) : NULL;
    if (fn) return call_assoc(fn, t, &me, 1);
    if (!iter_next(it, &x))
        return t ? t->k == TY_PRIM && t->tag >= T_F32 ? (val){ .t = t->tag, .d = mul ? 1 : -0.0 }
                                                      : conv(mk(T_INT, mul), t, NULL)
                 : mk(T_INT, mul);
    r = inner(x);
    if (r.t == T_OBJ) {
        fn = trait_method(r.in->c, tr, nm);
        if (!fn) {
            while (iter_next(it, &x)) r = arith(mul ? E_MUL : E_ADD, r, x);
            return r;
        }
        val o = vI(iter_new(I_ONCE, NILV, NILV)), ch;
        o.it->x = x, ch = vI(iter_new(I_CHAIN, o, NILV)), ch.it->x = me;
        return call_assoc(fn, type_of(r), &ch, 1);
    }
    if (t && r.t != T_NIL) r = conv(r, t, NULL);
    while (iter_next(it, &x)) {
        if (x.t == r.t && x.t == T_F64) r.d = mul ? r.d * x.d : r.d + x.d;
        else if (x.t == r.t && x.t == T_I32 && !mul && r.i + x.i == (i32)(r.i + x.i)) r.i += x.i;
        else r = arith(mul ? E_MUL : E_ADD, r, inner(x));
    }
    return r;
}

static val best(struct iter *it, int id, val f)  // min, max and their relatives

{
    bool max = id == N_max || id == N_max_by || id == N_max_by_key, key = id == N_max_by_key || id == N_min_by_key,
         by = id == N_max_by || id == N_min_by;
    val x, y, kx = NILV, ky = NILV;
    if (!iter_next(it, &x)) return none();
    if (key) kx = call1(f, lent(x));
    while (iter_next(it, &y)) {
        if (key) ky = call1(f, lent(y));
        int c = by ? order_of(call2(f, lent(x), lent(y))) : key ? cmp_val(kx, ky) : cmp_val(x, y);
        if (max ? c <= 0 : c > 0) x = y, kx = ky;
    }
    return some(x);
}

// partition, unzip: into the containers that are wanted
static val two_lists(struct arr *p, struct arr *q, struct type *t) {
    val x = vA(p), y = vA(q);
    t = t && t->k == TY_TUPLE && t->narg == 2 ? t : NULL;
    struct type *a = t ? strip(t->arg[0]) : NULL, *b = t ? strip(t->arg[1]) : NULL;
    if (!a || a->k == TY_AUTO) p->h.id = 7;
    else x = a->k == TY_NAME && a->name->id == N_Vec ? conv(x, a, NULL) : collect_as(x, a);
    if (!b || b->k == TY_AUTO) q->h.id = 7;
    else y = b->k == TY_NAME && b->name->id == N_Vec ? conv(y, b, NULL) : collect_as(y, b);
    return pair(x, y);
}

static struct iter *peeking(struct iter *it) {
    if (!it->peeked) {
        val x;
        bool there = iter_next(it, &x);
        it->peeked = 1, it->peek = there ? x : NOVAL;
    }
    return it;
}

static bool pure(struct iter *it) {
    return it->kind == I_ARR || it->kind == I_RANGE || it->kind == I_CHARS || it->kind == I_BYTES ||
        it->kind == I_MAP || it->kind == I_WINDOW || it->kind == I_CHUNK;
}

val iter_method(val self, struct sym *m, val *a, int n, struct node *site) {
    struct iter *it = self.it;
    val x, y, r;
    int id = m->id, c;
    i64 k;
    switch (id) {
    case N_next: return iter_next(it, &x) ? some(x) : none();
    case N_iter:
    case N_into_iter:
    case N_by_ref:
    case N_fuse:
    case N_iter_mut: return self;
    // iterators made of iterators
    case N_map: args_are(site, m, n, 1); return adapter(I_MAPF, self, a[0]);
    case N_filter: args_are(site, m, n, 1); return adapter(I_FILTER, self, a[0]);
    case N_filter_map: args_are(site, m, n, 1); return adapter(I_FILTERMAP, self, a[0]);
    case N_map_while: return adapter(I_MAPW, self, a[0]);
    case N_take_while: args_are(site, m, n, 1); return adapter(I_TAKEW, self, a[0]);
    case N_skip_while: args_are(site, m, n, 1); return adapter(I_SKIPW, self, a[0]);
    case N_inspect: return adapter(I_INSPECT, self, a[0]);
    case N_flat_map: args_are(site, m, n, 1); return adapter(I_FLAT, self, a[0]);
    case N_flatten: return adapter(I_FLAT, self, NILV);
    case N_enumerate: return adapter(I_ENUM, self, NILV);
    case N_peekable: return adapter(I_PEEK, self, NILV);
    case N_zip:
        args_are(site, m, n, 1);
        r = adapter(I_ZIP, self, NILV);
        r.it->x = iter_of(a[0], 0);
        return r;
    case N_chain:
        args_are(site, m, n, 1);
        r = adapter(I_CHAIN, self, NILV);
        r.it->x = iter_of(a[0], 0);
        return r;
    case N_take:
        r = adapter(I_TAKE, self, NILV);
        r.it->n = (i64)num(a[0]);
        return r;
    case N_skip:
        r = adapter(I_SKIP, self, NILV);
        r.it->n = (i64)num(a[0]);
        return r;
    case N_step_by:
        r = adapter(I_STEP, self, NILV);
        r.it->step = (i64)num(a[0]);
        if (!r.it->step) rpanic("assertion failed: step != 0");
        return r;
    case N_scan:
        args_are(site, m, n, 2);
        r = adapter(I_SCAN, self, a[1]);
        r.it->x = a[0];
        return r;
    case N_cycle:
        r = adapter(I_CYCLE, self, NILV);
        r.it->x = vI(iter_copy(it));
        return r;
    case N_rev: return adapter(I_REV, self, NILV);
    case N_cloned:
    case N_copied:
        if ((it->kind == I_ARR && it->mode == IT_VAL && it->src.a->h.ek) || it->kind == I_CHARS ||
            it->kind == I_BYTES || it->kind == I_RANGE)
            return self;
        return adapter(I_MAPF, self, vobj(T_FUN, fun_nat(clone_fn, id == N_cloned, NILV)));
    case N_clone: return vI(iter_copy(it));
    // what comes next
    case N_next_back: return iter_back(it, &x) ? some(x) : none();
    case N_peek:
        peeking(it);
        return it->peek.t == T_TAGS ? none() : some(it->peek.t == T_REF ? it->peek : lent(it->peek));
    case N_peek_mut: peeking(it); return it->peek.t == T_TAGS ? none() : some(ref_slot(&it->peek));
    case N_next_if:
    case N_next_if_eq:
        peeking(it);
        if (it->peek.t == T_TAGS || !(id == N_next_if ? truthy(call1(a[0], lent(it->peek))) : eq_val(it->peek, a[0])))
            return none();
        iter_next(it, &x);
        return some(x);
    case N_nth:
        k = (i64)num(a[0]);
        if (!it->peeked && (it->kind == I_ARR || (it->kind == I_RANGE && !it->mode)))
            it->i = k > it->n - it->i ? it->n : it->i + k;
        else
            for (; k > 0; k--)
                if (!iter_next(it, &x)) return none();
        return iter_next(it, &x) ? some(x) : none();
    case N_nth_back:
        for (k = (i64)num(a[0]); k > 0; k--)
            if (!iter_back(it, &x)) return none();
        return iter_back(it, &x) ? some(x) : none();
    case N_advance_by:
        for (k = (i64)num(a[0]); k > 0; k--)
            if (!iter_next(it, &x)) return err(vsize((u64)k));
        return ok_unit();
    case N_last:
        if (!iter_next(it, &x)) return none();
        while (iter_next(it, &y)) x = y;
        return some(x);
    case N_len:
        if (it->kind != I_RANGE || !it->mode) return vsize((u64)MAX(iter_len(it), 0));
        break;
    case N_size_hint:
        k = iter_len(it);
        return k < 0 ? pair(vsize(0), none()) : pair(vsize((u64)k), some(vsize((u64)k)));
    case N_count:
        if (pure(it) && !it->mode && (k = iter_len(it)) >= 0) return it->done = 1, vsize((u64)k);
        for (k = 0; iter_next(it, &x); k++)
            if (raii) destroy(x);
        return vsize((u64)k);
    // everything at once
    case N_collect: return collect_as(self, want(site));
    case N_collect_vec: return collect_as(self, NULL);
    case N_sum:
    case N_product: return total(it, want(site), id == N_product);
    case N_for_each:
        args_are(site, m, n, 1);
        while (iter_next(it, &x)) call1(a[0], x);
        return NILV;
    case N_fold:
    case N_rfold:
        args_are(site, m, n, 2);
        r = a[0];
        while (id == N_fold ? iter_next(it, &x) : iter_back(it, &x)) r = call2(a[1], r, x);
        return r;
    case N_reduce:
        if (!iter_next(it, &r)) return none();
        while (iter_next(it, &x)) r = call2(a[0], r, x);
        return some(r);
    case N_try_fold:
    case N_try_for_each: {
        val acc = id == N_try_fold ? a[0] : NILV, whole = NILV;
        while (iter_next(it, &x)) {
            r = id == N_try_fold ? call2(a[1], acc, x) : call1(a[0], x);
            if (!good(r, &acc, &whole)) return whole;
        }
        struct type *t = want(site);
        return whole.t ? wrap1(whole.in->c, acc) : t && t->c == C_opt ? some(acc) : ok(acc);
    }
    case N_all:
        args_are(site, m, n, 1);
        while (iter_next(it, &x))
            if (!truthy(call1(a[0], x))) return vbool(false);
        return vbool(true);
    case N_any:
        args_are(site, m, n, 1);
        while (iter_next(it, &x))
            if (truthy(call1(a[0], x))) return vbool(true);
        return vbool(false);
    case N_find:
    case N_rfind:
        args_are(site, m, n, 1);
        while (id == N_find ? iter_next(it, &x) : iter_back(it, &x))
            if (truthy(call1(a[0], lent(x)))) return some(x);
        return none();
    case N_find_map:
        while (iter_next(it, &x)) {
            r = call1(a[0], x);
            if (is_some(r, &y)) return r;
        }
        return none();
    case N_position:
        args_are(site, m, n, 1);
        for (k = 0; iter_next(it, &x); k++)
            if (truthy(call1(a[0], x))) return some(vsize((u64)k));
        return none();
    case N_rposition:
        for (k = iter_len(it); iter_back(it, &x);)
            if (k--, truthy(call1(a[0], x))) return some(vsize((u64)k));
        return none();
    case N_max:
    case N_min:
    case N_max_by:
    case N_min_by:
    case N_max_by_key:
    case N_min_by_key: return best(it, id, n ? a[0] : NILV);
    case N_partition:
    case N_unzip: {
        struct arr *p = arr_new(A_LIST, 0, 0), *q = arr_new(A_LIST, 0, 0);
        while (iter_next(it, &x))
            if (id == N_partition) add(truthy(call1(a[0], lent(x))) ? p : q, x);
            else y = follow(x), add(p, aget(y.a, 0)), add(q, aget(y.a, 1));
        return two_lists(p, q, want(site));
    }
    case N_cmp:
    case N_partial_cmp:
    case N_eq:
    case N_ne:
    case N_lt:
    case N_le:
    case N_gt:
    case N_ge:
        if (it->kind == I_RANGE && (id == N_eq || id == N_ne) && F0(a[0]).t == T_IT) break;
        y = iter_of(a[0], 0);
        for (c = 0; !c;) {
            val p, q;
            bool f = iter_next(it, &p), g = iter_next(y.it, &q);
            if (!f || !g) {
                c = (int)f - (int)g;
                break;
            }
            c = id == N_eq || id == N_ne ? !eq_val(p, q) : cmp_val(p, q);
        }
        switch (id) {
        case N_cmp: return order(c);
        case N_partial_cmp: return c == 2 ? none() : some(order(c));
        case N_eq: return vbool(!c);
        case N_ne: return vbool(c);
        case N_lt: return vbool(c < 0);
        case N_le: return vbool(c <= 0);
        case N_gt: return vbool(c == 1);
        default: return vbool(c == 0 || c == 1);
        }
    case N_is_sorted:
    case N_is_sorted_by:
    case N_is_sorted_by_key:
        if (!iter_next(it, &x)) return vbool(true);
        if (id == N_is_sorted_by_key) x = call1(a[0], x);
        while (iter_next(it, &y)) {
            if (id == N_is_sorted_by_key) y = call1(a[0], y);
            if (id == N_is_sorted_by ? !truthy(call2(a[0], lent(x), lent(y))) : cmp_val(x, y) > 0) return vbool(false);
            x = y;
        }
        return vbool(true);
    // what only some of them have
    case N_contains:
        if (it->kind == I_RANGE) return vbool(in_range(it, a[0]));
        break;
    case N_start:
        if (it->kind == I_RANGE) return range_end(it, false);
        break;
    case N_end:
        if (it->kind == I_RANGE) return range_end(it, true);
        break;
    case N_into_inner:
        if (it->kind == I_RANGE) return pair(range_end(it, false), range_end(it, true));
        break;
    case N_is_empty:
        if (it->kind != I_RANGE) return vbool(iter_len(it) == 0);
        c = cmp_val(range_end(it, false), range_end(it, true));
        return vbool(it->mode ? !(it->used & 4 ? c <= 0 : c < 0) : it->i >= it->n);
    case N_as_str:
        if (it->kind == I_CHARS || it->kind == I_CHARIDX) return vstrn(it->src.s->s + it->i, (int)(it->n - it->i));
        break;
    case N_offset:
        if (it->kind == I_CHARIDX) return vsize((u64)it->i);
        break;
    case N_as_slice:
        if (it->kind == I_ARR) return slice(it->src.a, (u64)it->i, (u64)it->n);
        break;
    case N_remainder:
    case N_into_remainder:
        if (it->kind == I_CHUNKX) return slice(it->src.a, it->src.a->n - it->src.a->n % (u64)it->step, it->src.a->n);
        break;
    case N_to_string:
    case N_fmt:
    case N_into:
    case N_try_into:
    case N_borrow:
    case N_as_ref:
    case N_as_mut:
    case N_hash:
        if (it->kind == I_CHARS && id == N_to_string) {  // c.to_uppercase().to_string()
            struct str *o = str_room(8);
            while (iter_next(it, &x)) str_ch(o, (u32)x.i);
            return vS(o);
        }
        break;
    }
    return common(self, m, a, n, site);
}
