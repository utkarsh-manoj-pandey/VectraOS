// SPDX-License-Identifier: GPL-3.0-or-later
// Iterators: the streams of Java and the iterators of Rust are made of the same parts. Each one gets its values from
// the one before it.
#include "micro.h"
#include "names.h"

bool rust_opt(val o, val *x);                 // Some(x)?
bool cpp_view_next(struct iter *it, val *v);  // the views that only C++ has (cppcoll.c)
void cpp_view_copy(struct iter *it);
i64 cpp_view_len(struct iter *it);
val cpp_view_of(val v);
val user_iter(val v);  // an object that can be walked through: its iterator
bool user_next(val v, val *x, bool back);

val pair(val a, val b) {
    struct arr *r = arr_new(A_TUPLE, 0, 2);
    val *v = (val *)r->b->data;
    v[0] = a, v[1] = b;
    return vA(r);
}

struct iter *iter_new(int kind, val src, val fn) {
    struct iter *it = gc_new(K_IT, sizeof *it);
    it->kind = (u8)kind, it->src = src, it->fn = fn;
    if (kind == I_ARR) it->n = src.a->n;
    else if (kind == I_MAP)
        it->e = map_first(src.m), it->n = src.m->n, it->x = vobj(T_ENT, map_last(src.m)), it->mod = src.m->mod;
    else if (kind == I_CHARS || kind == I_BYTES || kind == I_CHARIDX) it->n = src.s->len;
    return it;
}

// Rust with Drop: x = 1 marks a borrowed value; h.flag of an iterator: its elements are borrowed, their owner lives on
#define LENT_SRC(s) (raii && lang == RUST && (s).x == 1)

static inline val lent_val(val v) {
    if (v.t >= T_STR && v.t != T_REF) v.x = 1;
    return v;
}

// the function gets it by reference
static val look(struct iter *it, val v) { return call1(it->fn, raii && lang == RUST ? lent_val(v) : v); }

val iter_of(val v, int mode) {
    val s = follow(v);
    struct iter *it;
    switch (s.t) {
    case T_IT: return s;
    case T_ARR:
        it = iter_new(I_ARR, s, NILV);
        it->mode = mode || (v.t == T_REF && lang == RUST) ? IT_REF : IT_VAL;
        it->h.flag = LENT_SRC(s);
        return vI(it);
    case T_MAP:
        it = iter_new(I_MAP, s, NILV);
        it->mode = s.m->set ? IT_KEY : lang == RUST ? v.t == T_REF ? IT_PAIRREF : IT_PAIR : IT_ENT;
        it->h.flag = LENT_SRC(s) || (v.t == T_REF && raii && lang == RUST);
        return vI(it);
    case T_STR: return vI(iter_new(lang == CPP ? I_BYTES : I_CHARS, s, NILV));
    }
    return user_iter(v);
}

static val ent_val(struct iter *it, struct ent *e) {
    val k = e->k, v = e->v;
    if (lang == CPP)
        return it->src.m->set || it->src.m->kind > M_TREE
            ? k.t == T_REF ? k : (val){ .t = T_REF, .k = AT_ENT, .x = 1, .e = e }
            : (val){ .t = T_REF, .k = AT_OBJ, .e = e };
    if (it->h.flag) k = lent_val(k), v = lent_val(v);
    switch (it->mode) {
    case IT_KEY: return k;
    case IT_VALUE: return v;
    case IT_VALREF: return ref_ent(e);
    case IT_PAIR: return pair(k, v);
    case IT_PAIRREF: return pair(k, ref_ent(e));
    default: return vobj(T_ENT, e);
    }
}

static inline val elem_val(struct iter *it, u32 i) {
    if (it->mode != IT_REF) return aget(it->src.a, i);
    if (lang == CPP && !it->src.a->h.ek && ((val *)adata(it->src.a))[i].t == T_REF) return ((val *)adata(it->src.a))[i];
    return ref_elem(it->src.a, i);
}

static val slice_val(struct iter *it, i64 from, i64 n) {
    extern val cpp_slice(struct arr * a, u32 from, u32 n);
    if (lang == CPP) return cpp_slice(it->src.a, (u32)from, (u32)n);
    val v = vA(aslice(it->src.a, (u32)from, (u32)n));
    if (lang == RUST) v.a->h.flag = A_PACK, v.x = raii;
    return v;
}

bool iter_next(struct iter *it, val *v) {
    val a, b;
    if (it->peeked) {  // looked at before
        it->peeked = 0;
        if (it->peek.t == T_TAGS) return false;
        *v = it->peek;
        return true;
    }
    if (it->done) return false;
    switch (it->kind) {
    case I_ARR:
        if (it->i >= it->n || it->i >= it->src.a->n) break;
        *v = elem_val(it, (u32)it->i);
        if (it->h.flag) *v = lent_val(*v);
        it->i++;
        return true;
    case I_JLIST:
        if (it->mod != it->src.a->mod) throw_new("java.util.ConcurrentModificationException", NULL);
        if (it->i >= it->src.a->n) break;
        *v = aget(it->src.a, (u32)it->i), it->n = it->i++;
        return true;
    case I_MAP:
        if (!it->e || it->n <= 0) break;
        if (it->mod != it->src.m->mod && lang == JAVA) throw_new("java.util.ConcurrentModificationException", NULL);
        *v = ent_val(it, it->e);
        it->peek = vobj(T_ENT, it->e);
        if (it->step && it->e == it->x.e) it->n = 0;  // range(): the last one
        it->e = map_next(it->src.m, it->e), it->n--, it->i++;
        return true;
    case I_CHARS:
    case I_CHARIDX: {
        if (it->i >= it->n) break;
        const char *s = it->src.s->s + it->i, *p = s;
        a = mk(T_CHAR, utf8_get(&p, it->src.s->s + it->n));
        *v = it->kind == I_CHARS ? a : pair(vsize(it->i), a);
        it->i += p - s;
        return true;
    }
    case I_BYTES:
        if (it->i >= it->n) break;
        *v = lang == CPP ? mk(T_CHAR, it->src.s->s[it->i++]) : mk(T_U8, (u8)it->src.s->s[it->i++]);
        return true;
    case I_RANGE:
        if (it->i >= it->n) break;
        *v = mk(it->x.t, it->i), it->i++;
        return true;
    case I_ONCE: *v = it->x, it->done = 1; return true;
    case I_REPEAT: *v = copy_val(it->x); return true;
    case I_USER:
        if (!user_next(it->src, v, false)) break;
        return true;
    case I_MAPF:
        if (!iter_next(it->src.it, &a)) break;
        if (lang == JAVA) {  // n: the type that must come out, -1: an object
            if (it->fn.t != T_NIL) a = call1(it->fn, a);
            if (it->n > 0) *v = cast_num(a, (int)it->n);
            else *v = a, v->k = a.t <= T_FLT && a.t != T_NIL;
        } else *v = call1(it->fn, a);
        return true;
    case I_INSPECT:
        if (!iter_next(it->src.it, v)) break;
        look(it, *v);
        return true;
    case I_FILTER:
        while (iter_next(it->src.it, v)) {
            if (truthy(look(it, *v))) return true;
            if (raii && lang == RUST) destroy(*v);
        }
        break;
    case I_FILTERMAP:
        while (iter_next(it->src.it, &a))
            if (rust_opt(call1(it->fn, a), v)) return true;
        break;
    case I_MAPW:
        if (iter_next(it->src.it, &a) && rust_opt(call1(it->fn, a), v)) return true;
        break;
    case I_ENUM:
        if (!iter_next(it->src.it, &a)) break;
        *v = pair(lang == CPP ? vlong(it->i) : vsize(it->i), a), it->i++;
        return true;
    case I_ZIP:
        if (!iter_next(it->src.it, &a)) break;
        SP++[0] = a;
        bool ok = iter_next(it->x.it, &b);
        SP--;
        if (!ok) break;
        *v = pair(a, b);
        return true;
    case I_TAKE:
        if (it->n <= 0) break;
        it->n--;
        if (!iter_next(it->src.it, v)) break;
        return true;
    case I_SKIP:
        for (; it->n > 0; it->n--)
            if (!iter_next(it->src.it, v)) return it->done = 1, false;
        if (!iter_next(it->src.it, v)) break;
        return true;
    case I_STEP:
        if (it->i)
            for (i64 k = 1; k < it->step; k++)
                if (!iter_next(it->src.it, v)) return it->done = 1, false;
        it->i = 1;
        if (!iter_next(it->src.it, v)) break;
        return true;
    case I_CHAIN:
        if (it->i == 0) {
            if (iter_next(it->src.it, v)) return true;
            it->i = 1;
        }
        if (!iter_next(it->x.it, v)) break;
        return true;
    case I_TAKEW:
        if (!iter_next(it->src.it, v) || !truthy(look(it, *v))) break;
        return true;
    case I_SKIPW:
        while (iter_next(it->src.it, v)) {
            if (it->i || !truthy(look(it, *v))) return it->i = 1, true;
        }
        break;
    case I_FLAT:  // x: the inner iterator of the moment; step: the one at the other end
        for (;;) {
            if (it->x.t == T_IT) {
                if (iter_next(it->x.it, v)) return true;
                it->x = NILV;
            }
            if (!iter_next(it->src.it, &a)) {
                if (it->peek.t == T_IT) {
                    it->x = it->peek, it->peek = NILV;
                    continue;
                }
                break;
            }
            if (it->fn.t != T_NIL) a = call1(it->fn, a);
            if (a.t == T_NIL && lang == JAVA) continue;
            it->x = lang == CPP ? cpp_view_of(a) : iter_of(a, 0);
        }
        break;
    case I_PEEK:
        if (!iter_next(it->src.it, v)) break;
        return true;
    case I_SCAN: {
        if (!iter_next(it->src.it, &a)) break;
        val r = call2(it->fn, ref_slot(&it->x), a);
        if (!rust_opt(r, v)) break;
        return true;
    }
    case I_CYCLE:
        if (iter_next(it->x.it, v)) return true;
        it->x = vI(iter_copy(it->src.it));
        if (!iter_next(it->x.it, v)) break;
        return true;
    case I_WINDOW:
        if (it->i + it->step > it->n) break;
        *v = slice_val(it, it->i++, it->step);
        return true;
    case I_CHUNK:
    case I_CHUNKX: {
        i64 k = MIN(it->step, it->n - it->i);
        if (k <= 0 || (it->kind == I_CHUNKX && k < it->step)) break;
        *v = slice_val(it, it->i, k);
        it->i += k;
        return true;
    }
    case I_FROMFN:
        if (lang == JAVA || it->mode) {  // repeat_with() never ends
            *v = call_val(it->fn, NULL, 0);
            return true;
        }
        if (!rust_opt(call_val(it->fn, NULL, 0), v)) break;
        return true;
    case I_SUCC:  // the first value, then f of the one before
        if (it->i == 0) {
            it->i = 1, *v = it->x;
            return true;
        }
        if (lang == JAVA) {  // src: "has a next one"
            a = call1(it->fn, it->x);
            it->x = *v = a;
            return true;
        }
        if (!rust_opt(call1(it->fn, it->x), v)) break;
        it->x = *v;
        return true;
    case I_LINES: {
        struct str *s = str_room(80);
        if (!read_line(s)) break;
        if (s->len && s->s[s->len - 1] == '\r') s->s[--s->len] = 0;
        *v = vS(s);
        if (it->mode) {
            extern val rust_ok(val x);
            *v = rust_ok(*v);
        }
        return true;
    }
    case I_REV:
        if (!iter_back(it->src.it, v)) break;
        return true;
    case I_RECV: {
        extern bool rust_recv(struct nat * ch, val * x);
        if (!rust_recv(it->src.na, v)) break;
        return true;
    }
    case I_CPP:
        if (!cpp_view_next(it, v)) break;
        return true;
    }
    it->done = 1;
    return false;
}

i64 iter_len(struct iter *it) {
    if (it->done) return 0;
    i64 k = it->peeked ? it->peek.t == T_TAGS ? 0 : 1 : 0, a, b;
    if (it->peeked && !k) return 0;
    switch (it->kind) {
    case I_ARR:
    case I_RANGE: return k + MAX(it->n - it->i, 0);
    case I_JLIST: return it->src.a->n - it->i;
    case I_MAP:
        if (it->step) {  // a part of a sorted map: they have to be counted
            i64 c = 0;
            for (struct ent *e = it->n > 0 ? it->e : NULL; e; e = e == it->x.e ? NULL : map_next(it->src.m, e)) c++;
            return k + c;
        }
        return k + it->n;
    case I_BYTES: return k + it->n - it->i;
    case I_CHARS:
    case I_CHARIDX: {
        i64 n = 0;
        for (i64 i = it->i; i < it->n; i++) n += (it->src.s->s[i] & 0xC0) != 0x80;
        return k + n;
    }
    case I_ONCE: return 1;
    case I_MAPF:
    case I_ENUM:
    case I_INSPECT:
    case I_REV:
    case I_PEEK: a = iter_len(it->src.it); return a < 0 ? a : a + k;
    case I_ZIP: a = iter_len(it->src.it), b = iter_len(it->x.it); return a < 0 ? b : b < 0 ? a : MIN(a, b);
    case I_TAKE: a = iter_len(it->src.it); return a < 0 ? it->n : MIN(a, it->n);
    case I_SKIP: a = iter_len(it->src.it); return a < 0 ? a : MAX(a - it->n, 0);
    case I_CHAIN: a = it->i ? 0 : iter_len(it->src.it), b = iter_len(it->x.it); return a < 0 || b < 0 ? -1 : a + b;
    case I_STEP: a = iter_len(it->src.it); return a < 0 ? a : it->i ? a / it->step : (a + it->step - 1) / it->step;
    case I_WINDOW: return MAX(it->n - it->i - it->step + 1, 0);
    case I_CHUNK: return (it->n - it->i + it->step - 1) / it->step;
    case I_CHUNKX: return (it->n - it->i) / it->step;
    case I_CPP: return cpp_view_len(it);
    }
    return -1;
}

bool iter_back(struct iter *it, val *v) {
    val a, b;
    if (it->done) return false;
    switch (it->kind) {
    case I_ARR:
        it->n = MIN(it->n, it->src.a->n);
        if (it->i >= it->n) return false;
        it->n--;
        *v = elem_val(it, (u32)it->n);
        if (it->h.flag) *v = lent_val(*v);
        return true;
    case I_MAP: {
        struct ent *e = it->x.e;
        if (!e || it->n <= 0) return false;
        *v = ent_val(it, e);
        if (it->step && e == it->e) it->n = 0;
        it->x = vobj(T_ENT, e->prev), it->n--;
        return true;
    }
    case I_CHARS:
    case I_CHARIDX: {
        if (it->i >= it->n) return false;
        i64 j = it->n - 1;
        while (j > it->i && (it->src.s->s[j] & 0xC0) == 0x80) j--;
        const char *p = it->src.s->s + j;
        a = mk(T_CHAR, utf8_get(&p, it->src.s->s + it->n));
        it->n = j;
        *v = it->kind == I_CHARS ? a : pair(vsize(j), a);
        return true;
    }
    case I_BYTES:
        if (it->i >= it->n) return false;
        *v = mk(T_U8, (u8)it->src.s->s[--it->n]);
        return true;
    case I_RANGE:
        if (it->i >= it->n) return false;
        *v = mk(it->x.t, --it->n);
        return true;
    case I_ONCE:
    case I_REPEAT: return iter_next(it, v);
    case I_USER: return user_next(it->src, v, true);
    case I_MAPF:
        if (!iter_back(it->src.it, &a)) return false;
        *v = call1(it->fn, a);
        return true;
    case I_INSPECT:
        if (!iter_back(it->src.it, v)) return false;
        look(it, *v);
        return true;
    case I_FILTER:
        while (iter_back(it->src.it, v))
            if (truthy(look(it, *v))) return true;
        return false;
    case I_FILTERMAP:
        while (iter_back(it->src.it, &a))
            if (rust_opt(call1(it->fn, a), v)) return true;
        return false;
    case I_ENUM: {
        i64 n = iter_len(it->src.it);
        if (!iter_back(it->src.it, &a)) return false;
        *v = pair(vsize(it->i + n - 1), a);
        return true;
    }
    case I_ZIP: {
        i64 x = iter_len(it->src.it), y = iter_len(it->x.it);
        for (; x > y; x--) iter_back(it->src.it, &a);
        for (; y > x; y--) iter_back(it->x.it, &b);
        if (!iter_back(it->src.it, &a) || !iter_back(it->x.it, &b)) return false;
        *v = pair(a, b);
        return true;
    }
    case I_CHAIN:
        if (iter_back(it->x.it, v)) return true;
        return it->i ? false : iter_back(it->src.it, v);
    case I_TAKE: {
        i64 n = iter_len(it->src.it);
        for (; n > it->n; n--) iter_back(it->src.it, v);
        if (it->n <= 0) return false;
        it->n--;
        return iter_back(it->src.it, v);
    }
    case I_SKIP: return iter_len(it->src.it) > it->n && iter_back(it->src.it, v);
    case I_STEP: {
        i64 n = iter_len(it->src.it), rem = n % it->step;
        if (n <= 0) return false;
        for (i64 k = it->i ? rem : rem ? rem - 1 : it->step - 1; k > 0; k--)
            if (!iter_back(it->src.it, &a)) return false;
        return iter_back(it->src.it, v);
    }
    case I_FLAT:
        for (;;) {
            if (it->peek.t == T_IT) {
                if (iter_back(it->peek.it, v)) return true;
                it->peek = NILV;
            }
            if (!iter_back(it->src.it, &a)) return it->x.t == T_IT && iter_back(it->x.it, v);
            if (it->fn.t != T_NIL) a = call1(it->fn, a);
            it->peek = lang == CPP ? cpp_view_of(a) : iter_of(a, 0);
        }
    case I_REV: return iter_next(it->src.it, v);
    case I_WINDOW:
        if (it->i + it->step > it->n) return false;
        it->n--;
        *v = slice_val(it, it->n + 1 - it->step, it->step);
        return true;
    case I_CHUNK:
    case I_CHUNKX: {
        i64 k = it->n - it->i;
        if (it->kind == I_CHUNKX) it->n -= k % it->step, k -= k % it->step;
        if (k <= 0) return false;
        k = k % it->step ? k % it->step : it->step;
        it->n -= k;
        *v = slice_val(it, it->n, k);
        return true;
    }
    case I_PEEK:
        if (iter_back(it->src.it, v)) return true;
        return iter_next(it, v);
    default: {  // take everything out first
        struct arr *l = iter_list(vI(iter_copy(it)));
        it->kind = I_ARR, it->src = vA(l), it->i = 0, it->n = l->n, it->mode = IT_VAL, it->fn = NILV;
        return iter_back(it, v);
    }
    }
}

struct iter *iter_copy(struct iter *it) {
    struct iter *r = gc_new(K_IT, sizeof *r);
    struct obj h = r->h;
    *r = *it, r->h = h, r->h.flag = it->h.flag;
    if (r->src.t == T_IT) r->src = vI(iter_copy(r->src.it));
    else if (r->kind == I_USER) r->src = copy_val(r->src);
    if (r->x.t == T_IT) r->x = vI(iter_copy(r->x.it));
    else if (r->kind == I_SCAN) r->x = copy_val(r->x);
    if (r->peek.t == T_IT) r->peek = vI(iter_copy(r->peek.it));
    r->all = NILV;
    if (lang == CPP) {
        if (r->kind == I_CPP) cpp_view_copy(r);
        if (r->kind == I_ARR && !r->i && !r->done) r->n = r->src.a->n;  // the container may have grown since
        if (r->kind == I_MAP && !r->done && r->x.t == T_ENT && r->step == 0 && r->i == 0)
            r->e = map_first(r->src.m), r->n = r->src.m->n, r->x = vobj(T_ENT, map_last(r->src.m));
    }
    return r;
}

struct arr *iter_list(val src) {
    struct arr *r = arr_new(A_LIST, 0, 0);
    val it = iter_of(src, 0), x;
    while (iter_next(it.it, &x)) apush(r, x);
    return r;
}
