// SPDX-License-Identifier: GPL-3.0-or-later
// Micro Rust, fifth part: the library without its collections. Numbers, conversions, parse(), the functions of std, and
// the objects that are shared or guarded: Rc, Cell, RefCell, Mutex, threads, channels, files. What is easier to say in
// Rust stands in prelude.rs.
#include "rust.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <wctype.h>

#define K(p, n) ((i64)(p) * 0x100000000ll + (n))
#define F0(x)   follow(x)
typedef __int128 i128;
typedef unsigned __int128 u128;
extern u8 tag_size[];
val lent(val v) { return raii ? lend(v) : v; }

static struct str *str_arg(val v) {
    v = inner(v);
    if (v.t == T_STR) return v.s;
    if (v.t == T_OBJ && user_fn(v.in->c, U_DEREF)) return str_arg(deref(v));
    if (v.t == T_ARR) {  // bytes
        struct str *o = str_room((int)v.a->n);
        for (u32 i = 0; i < v.a->n; i++) o->s[i] = (char)aget(v.a, i).i;
        o->len = v.a->n, o->s[o->len] = 0, o->ascii = 2;
        return o;
    }
    return text_of(v);
}

static val bytes_of(const char *s, u32 n) {
    struct arr *a = arr_new(A_LIST, T_U8, n);
    if (n) memcpy(adata(a), s, n);
    return vA(a);
}

// ---- i128 and u128 ------------------------------------------------------------------------------
val big_new(i128 x, int tag) {
    struct nat *n = nat_new(R_BIG);
    n->j = tag, n->i = (i64)x, n->a = mk(T_I64, (i64)(x >> 64));
    return vobj(T_NAT, n);
}

bool is_big(val v) { return v.t == T_NAT && v.na->type == R_BIG; }
i128 big_of(val v) { return (i128)((u128)(u64)v.na->a.i << 64 | (u64)v.na->i); }
static i128 wide(val v) { return is_big(v) ? big_of(v) : v.t == T_U64 ? (i128)v.u : (i128)v.i; }
static int num_tag(val v) { return is_big(v) ? (int)v.na->j : v.t == T_INT ? T_I32 : v.t; }
static bool uns_tag(int t) { return t == N_u128 || (t >= T_U8 && t <= T_U64); }
static bool big_tag(int t) { return t == N_i128 || t == N_u128; }
static int bits_of(int t) { return big_tag(t) ? 128 : t == T_CHAR ? 32 : tag_size[t] * 8; }
static i128 low(int t) { return uns_tag(t) ? 0 : (i128)((u128)1 << 127) >> (128 - bits_of(t)); }
static u128 high(int t) { return uns_tag(t) ? ~(u128)0 >> (128 - bits_of(t)) : ~(u128)0 >> (129 - bits_of(t)); }

// wrapped
static val num_of(i128 x, int t) {
    return big_tag(t) ? big_new(x, t) : t == T_I64 || t == T_U64 ? mk(t, (i64)x) : cast_num(vlong((i64)x), t);
}

static bool num_op(int op, i128 x, i128 y, int t, i128 *r)  // false: the result does not fit

{
    bool o;
    if (t == N_u128) {
        u128 u = 0;
        switch (op) {
        case E_ADD: o = __builtin_add_overflow((u128)x, (u128)y, &u); break;
        case E_SUB: o = __builtin_sub_overflow((u128)x, (u128)y, &u); break;
        case E_MUL: o = __builtin_mul_overflow((u128)x, (u128)y, &u); break;
        case E_DIV: u = (u128)x / (u128)y, o = false; break;
        default: u = (u128)x % (u128)y, o = false;
        }
        *r = (i128)u;
        return !o;
    }
    switch (op) {
    case E_ADD: o = __builtin_add_overflow(x, y, r); break;
    case E_SUB: o = __builtin_sub_overflow(x, y, r); break;
    case E_MUL: o = __builtin_mul_overflow(x, y, r); break;
    case E_DIV: o = y == -1 && x == low(N_i128), *r = o ? x : x / y; break;
    default: *r = y == -1 ? 0 : x % y, o = y == -1 && x == low(t);
    }
    return !o && (big_tag(t) || (*r >= low(t) && *r <= (i128)high(t)));
}

static bool num_pow(i128 x, u64 e, int t, i128 *r) {
    bool fine = true;
    i128 b = x, q = 1;
    while (e) {
        if (e & 1) fine &= num_op(E_MUL, q, b, t, &q), q = wide(num_of(q, t));
        if (e >>= 1) fine &= num_op(E_MUL, b, b, t, &b), b = wide(num_of(b, t));
    }
    *r = q;
    return fine;
}

static val int_error(const char *kind) { return err(lib_make("ParseIntError", 1, lib_enum("IntErrorKind", kind))); }

static val parse_int(const char *s, int n, int base, int t) {
    bool neg = false;
    if (base < 2 || base > 36) rpanic("from_ascii_bytes_radix: radix must lie in the range `[2, 36]` - found %d", base);
    if (!n) return int_error("Empty");
    if (*s == '+' || (*s == '-' && !uns_tag(t))) {
        neg = *s++ == '-';
        if (!--n) return int_error("InvalidDigit");
    }
    i128 x = 0;
    bool over = false;
    for (int i = 0; i < n; i++) {
        int c = s[i], d = isdigit((u8)c) ? c - '0' : isalpha((u8)c) && !(c & 0x80) ? tolower(c) - 'a' + 10 : 99;
        if (d >= base) return int_error("InvalidDigit");
        if (!over &&
            (!num_op(E_MUL, x, base, t == N_u128 ? N_u128 : N_i128, &x) ||
                !num_op(neg ? E_SUB : E_ADD, x, d, t == N_u128 ? N_u128 : N_i128, &x) ||
                (!big_tag(t) && (x < low(t) || x > (i128)high(t)))))
            over = true;
    }
    return over ? int_error(neg ? "NegOverflow" : "PosOverflow") : ok(num_of(x, t));
}

// a literal: 5u128, or one that needs more than 64 bits
val rust_big(const char *s, int base, int tag, int line, int col) {
    u128 x = 0;
    bool o = false;
    for (; *s; s++)
        o |= __builtin_mul_overflow(x, (u128)base, &x) ||
            __builtin_add_overflow(x, (u128)(isdigit((u8)*s) ? *s - '0' : (*s | 32) - 'a' + 10), &x);
    if (o) syntax_error(line, col, "integer literal is too large");
    if (tag != T_INT && !big_tag(tag)) syntax_error(line, col, "literal out of range for `%s`", type_str(prim(tag)));
    return big_new((i128)x, tag == N_u128 || (i128)x < 0 ? N_u128 : N_i128);
}

static bool float_text(const char *s, int n, double *d, bool f32) {
    char b[400], *e;
    int i = 0, dig = 0;
    if (n >= (int)sizeof b) return false;
    memcpy(b, s, (size_t)n), b[n] = 0;
    if (b[i] == '+' || b[i] == '-') i++;
    if (!strcasecmp(b + i, "inf") || !strcasecmp(b + i, "infinity") || !strcasecmp(b + i, "nan"))
        return *d = strtod(b, NULL), true;
    while (isdigit((u8)b[i])) i++, dig++;
    if (b[i] == '.')
        for (i++; isdigit((u8)b[i]); i++) dig++;
    if (!dig) return false;
    if (b[i] == 'e' || b[i] == 'E') {
        i++;
        if (b[i] == '+' || b[i] == '-') i++;
        if (!isdigit((u8)b[i])) return false;
        while (isdigit((u8)b[i])) i++;
    }
    if (i != n) return false;
    *d = f32 ? (double)strtof(b, &e) : strtod(b, &e);
    return true;
}

val parse_as(struct str *s, struct type *t) {
    double d;
    t = strip(here(t));
    if (!t || t->k == TY_AUTO || t->dep) {  // nobody has said what it is to be
        val r = parse_int(s->s, (int)s->len, 10, T_I64);
        if (r.in->c == C_ok) return ok(mk(T_INT, r.in->f[0].i));
        if (float_text(s->s, (int)s->len, &d, false)) return ok((val){ .t = T_FLT, .d = d });
        return r;
    }
    if (t->k == TY_PRIM) {
        if (t->tag >= T_F32)
            return float_text(s->s, (int)s->len, &d, t->tag == T_F32)
                ? ok((val){ .t = t->tag, .d = d })
                : err(lib_make("ParseFloatError", 1, lib_enum("FloatErrorKind", s->len ? "Invalid" : "Empty")));
        if (t->tag == T_BOOL)
            return !strcmp(s->s, "true") ? ok(vbool(true))
                : !strcmp(s->s, "false") ? ok(vbool(false))
                                         : err(lib_make("ParseBoolError", 0));
        if (t->tag == T_CHAR) {
            const char *p = s->s, *e = p + s->len;
            u32 c = s->len ? utf8_get(&p, e) : 0;
            return s->len && p == e ? ok(mk(T_CHAR, c))
                                    : err(lib_make("ParseCharError", 1,
                                          lib_enum("CharErrorKind", s->len ? "TooManyChars" : "EmptyString")));
        }
        return parse_int(s->s, (int)s->len, 10, t->tag);
    }
    struct cls *c = type_class(t);
    struct func *fn = c ? find_method(c, intern("from_str", 8)) : NULL;
    if (fn) {
        val v = vS(s);
        return call_func(fn, NILV, &v, 1, NULL, NULL);
    }
    int id = t->k == TY_NAME && t->name ? t->name->id : 0;
    if (id == N_String) return ok(rclone(vS(s)));
    if (id == N_i128 || id == N_u128) return parse_int(s->s, (int)s->len, 10, id);
    syntax_error(cur_line(), 1, "the trait bound `%s: FromStr` is not satisfied", type_str(t));
}

// ---- From, Into, TryFrom ------------------------------------------------------------------------
static struct func *from_fn(struct type *t, const char *name, val v) {
    struct cls *c = type_class(t);
    if (!c || (c->kind == C_BUILTIN && !c->m)) return NULL;
    struct func *fn = pick_method(c, intern(name, (int)strlen(name)), &v, 1, NULL, NULL);
    return fn && fn->noself && !fn->abstr && (!fn->lang || rust_fit(v, RF(fn)->pty[0], NULL) >= 0) ? fn : NULL;
}

val call_assoc(struct func *fn, struct type *self, val *a, int n)  // T::f(…), and T is known

{
    struct rcall rc = { .self = self };
    struct node d = { .op = E_NOP, .p = &rc }, s = { .op = E_NOP, .d = &d, .line = cur_line() };
    return call_func(fn, NILV, a, n, NULL, &s);
}

val rust_from(val v, struct type *t) {
    t = strip(here(t));
    val x = follow(v);
    if (!t || t->k == TY_AUTO || t->dep) return v;
    struct func *fn = from_fn(t, "from", v);
    if (fn) return call_assoc(fn, t, &v, 1);
    if (x.t == T_OBJ) {  // impl Into<T> for X
        struct func *in = trait_method(x.in->c, intern("Into", 4), intern("into", 4));
        if (in) return call_func(in, v, SP, 0, NULL, NULL);
    }
    switch (t->k) {
    case TY_PRIM:
        x = inner(x);
        return IS_NUM(x) || x.t == T_BOOL ? cast_num(x, t->tag) : is_big(x) ? num_of(big_of(x), t->tag) : v;
    case TY_ARR:
        if (x.t == T_ARR) x = rclone(x), x.a->h.flag = A_ARRAY;
        return conv(x, t, NULL);
    case TY_NAME: break;
    default: return conv(v, t, NULL);
    }
    if (t->c == C_opt) return x.t == T_OBJ && x.in->c->super == C_opt ? v : some(t->narg ? rust_from(v, t->arg[0]) : v);
    if (t->c) {
        if (t->c->kind == C_IFACE || t->c == C_res || (x.t == T_OBJ && is_sub(x.in->c, t->c))) return v;
        char b[200];
        snprintf(b, sizeof b, "%s", type_str(t));
        syntax_error(cur_line(), 1, "the trait bound `%s: From<%s>` is not satisfied", b, type_str(type_of(v)));
    }
    int id = t->name ? t->name->id : 0;
    x = id == N_Rc ? x : inner(x);
    switch (id) {
    case N_String:
        return x.t == T_STR ? rclone(x)
            : x.t == T_CHAR ? vstrn(text_of(x)->s, (int)text_of(x)->len)
            : x.t == T_ARR  ? vS(str_arg(x))
                            : v;
    case N_i128:
    case N_u128: return is_big(x) ? big_new(big_of(x), id) : big_new(wide(x), id);
    case N_Vec:
        if (x.t == T_STR) return bytes_of(x.s->s, x.s->len);
        if (x.t == T_ARR && x.a->h.flag == A_HEAP) x = rclone(x);
        if (x.t == T_ARR) {
            struct arr *a = rclone(x).a;
            a->h.flag = A_LIST, a->ty = NULL;
            return conv(vA(a), t, NULL);
        }
        return conv(collect_as(iter_of(x, 0), t), t, NULL);
    case N_VecDeque:
    case N_BinaryHeap:
    case N_HashMap:
    case N_HashSet:
    case N_BTreeMap:
    case N_BTreeSet: return x.t == T_MAP ? v : collect_as(iter_of(x, 0), t);
    case N_Rc:
        if (x.t == T_NAT && x.na->type == R_RC) return v;
        if (x.t == T_ARR) x = rclone(x);
        return std_call(N_Rc, N_new, NULL, &x, 1, NULL);
    case N_Cell:
    case N_RefCell:
    case N_Mutex:
    case N_RwLock: return std_call(id, N_new, NULL, &v, 1, NULL);
    }
    return conv(v, t, NULL);
}

static val try_from(val v, struct type *t) {
    t = strip(here(t));
    val x = inner(v);
    if (!t || t->k == TY_AUTO) return ok(v);
    struct func *fn = from_fn(t, "try_from", v);
    if (fn) return call_assoc(fn, t, &v, 1);
    int id = t->k == TY_PRIM ? t->tag : t->k == TY_NAME && t->name ? t->name->id : 0;
    if (t->k == TY_PRIM && t->tag == T_CHAR)
        return x.t == T_U8 || (wide(x) < 0x110000 && (wide(x) < 0xD800 || wide(x) >= 0xE000))
            ? ok(cast_num(x, T_CHAR))
            : err(lib_make("CharTryFromError", 1, NILV));
    if ((t->k == TY_PRIM && t->tag >= T_I8 && t->tag <= T_U64) || big_tag(id)) {
        if (!IS_INT(x) && !is_big(x)) return ok(v);
        i128 i = wide(x);
        bool fits =
            is_big(x) && x.na->j == N_u128 && i < 0 ? id == N_u128 : i >= low(id) && (i < 0 || (u128)i <= high(id));
        return fits ? ok(num_of(i, id))
                    : err(lib_make(x.t == T_CHAR ? "TryFromCharError" : "TryFromIntError", 1, NILV));
    }
    if (t->k == TY_ARR && x.t == T_ARR) {
        if (t->num > 0 && t->num != (i64)x.a->n + 1 && !t->size)
            return err(x.a->h.flag == A_LIST && v.x != LENT ? v : lib_make("TryFromSliceError", 1, NILV));
        return ok(rust_from(v, t));
    }
    return ok(rust_from(v, t));
}

// ---- hashing: what DefaultHasher of the real library works out (SipHash 1-3 with a key of zeros)
struct sip {
    u64 v0, v1, v2, v3, tail, len;
};

#define ROL(x, n) ((x) << (n) | (x) >> (64 - (n)))

static void sip_round(struct sip *s) {
    s->v0 += s->v1, s->v1 = ROL(s->v1, 13) ^ s->v0, s->v0 = ROL(s->v0, 32);
    s->v2 += s->v3, s->v3 = ROL(s->v3, 16) ^ s->v2;
    s->v0 += s->v3, s->v3 = ROL(s->v3, 21) ^ s->v0;
    s->v2 += s->v1, s->v1 = ROL(s->v1, 17) ^ s->v2, s->v2 = ROL(s->v2, 32);
}

static struct sip *sip_of(struct nat *h) {
    if (!h->p) {
        struct buf *b = gc_new(K_BUF, sizeof *b + sizeof(struct sip));
        struct sip *s = (struct sip *)b->data;
        *s = (struct sip){ 0x736f6d6570736575ull, 0x646f72616e646f6dull, 0x6c7967656e657261ull, 0x7465646279746573ull,
            0, 0 };
        h->p = s;
    }
    return h->p;
}

static void sip_write(struct nat *h, const void *p, u64 n) {
    struct sip *s = sip_of(h);
    const u8 *b = p;
    for (u64 i = 0; i < n; i++) {
        s->tail |= (u64)b[i] << (s->len & 7) * 8;
        if (!(++s->len & 7)) s->v3 ^= s->tail, sip_round(s), s->v0 ^= s->tail, s->tail = 0;
    }
}

u64 hash_finish(struct nat *h) {
    struct sip s = *sip_of(h);
    u64 b = s.len << 56 | s.tail;
    s.v3 ^= b, sip_round(&s), s.v0 ^= b, s.v2 ^= 0xff;
    sip_round(&s), sip_round(&s), sip_round(&s);
    return s.v0 ^ s.v1 ^ s.v2 ^ s.v3;
}

static void feed(val hasher, const void *p, u64 n) {
    val h = inner(hasher);
    if (h.t == T_NAT && h.na->type == R_HASHER) sip_write(h.na, p, n);
    else {  // a Hasher of the program
        val b = bytes_of(p, (u32)n);
        call_method(hasher, intern("write", 5), &b, 1, NULL);
    }
}

void hash_into(val v, val hasher) {
    v = inner(v);
    switch (v.t) {
    case T_NIL: return;
    case T_STR: feed(hasher, v.s->s, v.s->len), feed(hasher, "\xff", 1); return;
    case T_OBJ: {
        struct cls *c = v.in->c;
        struct func *fn = user_fn(c, U_HASH);
        if (fn) {
            call_func(fn, lend(v), &hasher, 1, NULL, NULL);
            return;
        }
        if (c->kind == C_VARIANT) {
            i64 d = c->id - c->super->id - 1;
            if (c->super == C_ordering) d = RC(c)->disc;
            feed(hasher, &d, c->super == C_ordering ? 1 : 8);
        }
        for (int i = 0; i < c->nf; i++) hash_into(v.in->f[i], hasher);
        return;
    }
    case T_ARR: {
        u64 n = v.a->n;
        int ek = v.a->h.ek == T_INT ? T_I32 : v.a->h.ek;
        if (v.a->h.flag != A_TUPLE) feed(hasher, &n, 8);
        // numbers go in as one piece
        if (ek && ek < T_F32 && ek != T_CHAR && ek != T_BOOL && v.a->n && tag_size[v.a->h.ek] == tag_size[ek])
            feed(hasher, adata(v.a), n * tag_size[ek]);
        else
            for (u32 i = 0; i < v.a->n; i++) hash_into(aget(v.a, i), hasher);
        return;
    }
    case T_MAP: {
        u64 n = v.m->n;
        feed(hasher, &n, 8);
        for (struct ent *e = map_first(v.m); e; e = map_next(v.m, e)) {
            hash_into(e->k, hasher);
            if (!v.m->set) hash_into(e->v, hasher);
        }
        return;
    }
    case T_NAT:
        if (is_big(v)) {
            i128 x = big_of(v);
            feed(hasher, &x, 16);
        }
        return;
    }
    int t = v.t == T_INT ? T_I32 : v.t;
    feed(hasher, &v.i, t == T_BOOL ? 1 : t == T_CHAR ? 4 : tag_size[t]);
}

// ---- numbers ------------------------------------------------------------------------------------
static struct type *site_type(struct node *site) { return site ? here(site->ty) : NULL; }

// what every value has: comparing, clone, to_string …
val num_common(val v, struct sym *m, val *a, int n, struct node *site) {
    int c;
    switch (m->id) {
    case N_clone:
    case N_to_owned: return rclone(v);
    case N_as_ref:
    case N_borrow:
    case N_as_mut:
    case N_borrow_mut:
    case N_by_ref:
    case N_deref:
    case N_get:
        if (!n) return v;
        break;
    case N_eq: return vbool(eq_val(v, a[0]));
    case N_ne: return vbool(!eq_val(v, a[0]));
    case N_cmp: c = cmp_val(v, a[0]); return order(c);
    case N_total_cmp: {
        double x = to_d(v), y = to_d(F0(a[0]));
        return order(x < y ? -1
                : x > y    ? 1
                : x == y   ? (int)signbit(y) - (int)signbit(x)
                           : (x != x) * (signbit(x) ? -1 : 1) - (y != y) * (signbit(y) ? -1 : 1));
    }
    case N_partial_cmp: c = cmp_val(v, a[0]); return c == 2 ? none() : some(order(c));
    case N_lt: c = cmp_val(v, a[0]); return vbool(c != 2 && c < 0);
    case N_le: c = cmp_val(v, a[0]); return vbool(c != 2 && c <= 0);
    case N_gt: c = cmp_val(v, a[0]); return vbool(c != 2 && c > 0);
    case N_ge: c = cmp_val(v, a[0]); return vbool(c != 2 && c >= 0);
    case N_max:
        if (n == 1) return cmp_val(a[0], v) >= 0 ? a[0] : v;
        break;
    case N_min:
        if (n == 1) return cmp_val(a[0], v) < 0 ? a[0] : v;
        break;
    case N_clamp:
        if (n == 2) return cmp_val(v, a[0]) < 0 ? a[0] : cmp_val(v, a[1]) > 0 ? a[1] : v;
        break;
    case N_to_string: {
        struct str *o = str_room(24);
        fmt_val(o, v, NULL);
        return vS(o);
    }
    case N_hash: hash_into(v, a[0]); return NILV;
    case N_into: {
        struct type *t = site_type(site);
        return t                           ? rust_from(v, t)
            : v.t == T_STR || v.t == T_ARR ? rclone(v)
            : IS_INT(v) && v.t != T_CHAR   ? mk(T_INT, v.i)
                                           : v;
    }
    case N_try_into: {
        struct type *t = site_type(site);
        return try_from(v, t);
    }
    case N_fmt: return fmt_call(v, -1, a[0]);
    case N_type_id: return vsize((u64)hashed(type_of(v)) >> 4);
    case N_borrowed: return v;
    // a thread_local!
    case N_with:
        if (n == 1) return call1(a[0], lent(v));
        break;
    case N_source:
    case N_cause: return none();
    case N_description: return num_common(v, intern("to_string", 9), a, 0, site);
    case N_is:
    case N_downcast_ref:
    case N_downcast_mut:
    case N_downcast: {
        struct rcall *rc = site && site->d ? site->d->p : NULL;
        bool is = rc && rc->nga && val_is(v, here(rc->ga[0]));
        return m->id == N_is ? vbool(is) : m->id == N_downcast ? is ? ok(v) : err(v) : opt(is, v);
    }
    }
    return NOVAL;
}

static val same(val x, int t) { return x.t == t || !IS_NUM(x) ? x : cast_num(x, t); }
static val flt(double d, int t) { return (val){ .t = (u8)t, .d = t == T_F32 ? (double)(float)d : d }; }

static val float_method(val v, struct sym *m, val *a, int n, struct node *site) {
    double d = v.d, y = n ? to_d(F0(a[0])) : 0;
    int t = v.t;
    bool f = t == T_F32;
    float g = (float)d, z = (float)y;
    switch (m->id) {
        // clang-format off
#define FN(x) case N_##x: return f ? flt(x##f(g), t) : flt(x(d), t);
    FN(sqrt) FN(cbrt) FN(exp) FN(exp2) FN(sin) FN(cos) FN(tan) FN(asin) FN(acos) FN(atan) FN(sinh) FN(cosh) FN(tanh)
    FN(asinh) FN(acosh) FN(atanh) FN(floor) FN(ceil) FN(round) FN(trunc) FN(log10) FN(log2)
        // clang-format on
        case N_ln:
        return f ? flt(logf(g), t) : flt(log(d), t);
    case N_exp_m1: return f ? flt(expm1f(g), t) : flt(expm1(d), t);
    case N_ln_1p: return f ? flt(log1pf(g), t) : flt(log1p(d), t);
    case N_abs: return flt(fabs(d), t);
    case N_powi: return f ? flt((float)pow(g, y), t) : flt(pow(d, y), t);
    case N_powf: return f ? flt(powf(g, z), t) : flt(pow(d, y), t);
    case N_atan2: return f ? flt(atan2f(g, z), t) : flt(atan2(d, y), t);
    case N_hypot: return f ? flt(hypotf(g, z), t) : flt(hypot(d, y), t);
    case N_log: return f ? flt(logf(g) / logf(z), t) : flt(log(d) / log(y), t);
    case N_fract: return flt(d - trunc(d), t);
    case N_signum: return d != d ? v : flt(signbit(d) ? -1 : 1, t);
    case N_copysign: return flt(copysign(d, y), t);
    case N_recip: return flt(1 / d, t);
    case N_mul_add: return f ? flt(fmaf(g, z, (float)to_d(F0(a[1]))), t) : flt(fma(d, y, to_d(F0(a[1]))), t);
    case N_to_radians: return f ? flt(g * (float)(M_PI / 180), t) : flt(d * (M_PI / 180), t);
    case N_to_degrees: return f ? flt(g * 57.2957795130823208767981548141051703f, t) : flt(d * (180 / M_PI), t);
    case N_sin_cos: return f ? pair(flt(sinf(g), t), flt(cosf(g), t)) : pair(flt(sin(d), t), flt(cos(d), t));
    case N_round_ties_even: return flt(nearbyint(d), t);
    case N_is_nan: return vbool(d != d);
    case N_is_infinite: return vbool(isinf(d));
    case N_is_finite: return vbool(isfinite(d));
    case N_is_normal: return vbool(f ? isnormal(g) : isnormal(d));
    case N_is_sign_positive: return vbool(!signbit(d));
    case N_is_sign_negative: return vbool(signbit(d));
    case N_max: return d != d || y > d ? flt(y, t) : v;
    case N_min: return d != d || y < d ? flt(y, t) : v;
    case N_midpoint: return flt((d + y) / 2, t);
    case N_clamp: {
        double hi = to_d(F0(a[1]));
        if (!(y <= hi))
            rpanic("min > max, or either was NaN. min = %s, max = %s", fmt_str(flt(y, t), '?')->s,
                fmt_str(flt(hi, t), '?')->s);
        return d < y ? flt(y, t) : d > hi ? flt(hi, t) : v;
    }
    case N_rem_euclid: {
        double r = f ? (double)fmodf(g, z) : fmod(d, y);
        return flt(r < 0 ? r + fabs(y) : r, t);
    }
    case N_div_euclid: {
        double q = trunc(d / y);
        return flt(fmod(d, y) < 0 ? y > 0 ? q - 1 : q + 1 : q, t);
    }
    case N_to_bits: {
        union {
            float f;
            u32 u;
        } b = { g };
        return f ? mk(T_U32, b.u) : mk(T_U64, v.i);
    }
    case N_to_int_unchecked: return cast_num(v, T_INT);
    case N_add:
    case N_sub:
    case N_mul:
    case N_div:
    case N_rem:
        return arith(m->id == N_add ? E_ADD
                : m->id == N_sub    ? E_SUB
                : m->id == N_mul    ? E_MUL
                : m->id == N_div    ? E_DIV
                                    : E_MOD,
            v, a[0]);
    case N_neg: return flt(-d, t);
    }
    val r = num_common(v, m, a, n, site);
    if (r.t != T_TAGS) return r;
    no_method(site, m, v);
}

static val upper(u32 c, bool up)  // to_uppercase: may give more than one character

{
    struct str *o = str_room(8);
    if (up && c == 0xDF) str_add(o, "SS", 2);
    else str_ch(o, (u32)(up ? towupper((wint_t)c) : towlower((wint_t)c)));
    return vI(iter_new(I_CHARS, vS(o), NILV));
}

bool char_is(int id, u32 c) {
    bool low7 = c < 128;
    int i = (int)c;
    switch (id) {
    case N_is_alphabetic: return low7 ? isalpha(i) : iswalpha((wint_t)c) && !iswdigit((wint_t)c);
    case N_is_numeric:
        return low7 ? isdigit(i)
                    : (c >= 0x660 && c < 0x66A) || c == 0xB2 || c == 0xB3 || c == 0xB9 || (c >= 0xBC && c <= 0xBE) ||
                (c >= 0x2070 && c < 0x208A && c != 0x207A && c != 0x207B && c != 0x207C && c != 0x207D &&
                    c != 0x207E) ||
                (c >= 0x2150 && c < 0x218A) || (c >= 0x2460 && c < 0x249C) || (c >= 0x966 && c < 0x970) ||
                (c >= 0xFF10 && c < 0xFF1A);
    case N_is_alphanumeric: return char_is(N_is_alphabetic, c) || char_is(N_is_numeric, c);
    case N_is_whitespace:
        return low7 ? c == ' ' || (c >= 9 && c <= 13)
                    : c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 ||
                c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
    case N_is_uppercase: return low7 ? isupper(i) : iswupper((wint_t)c);
    case N_is_lowercase: return low7 ? islower(i) : iswlower((wint_t)c);
    case N_is_control: return c < 32 || (c >= 127 && c < 160);
    case N_is_ascii: return low7;
    case N_is_ascii_digit: return low7 && isdigit(i);
    case N_is_ascii_alphabetic: return low7 && isalpha(i);
    case N_is_ascii_alphanumeric: return low7 && isalnum(i);
    case N_is_ascii_uppercase: return low7 && isupper(i);
    case N_is_ascii_lowercase: return low7 && islower(i);
    case N_is_ascii_punctuation: return low7 && ispunct(i);
    case N_is_ascii_whitespace: return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 12;
    case N_is_ascii_hexdigit: return low7 && isxdigit(i);
    case N_is_ascii_graphic: return c > 32 && c < 127;
    case N_is_ascii_control: return c < 32 || c == 127;
    }
    return false;
}

static bool is_char_test(int id) {
    switch (id) {
    case N_is_alphabetic:
    case N_is_numeric:
    case N_is_alphanumeric:
    case N_is_whitespace:
    case N_is_uppercase:
    case N_is_lowercase:
    case N_is_control:
    case N_is_ascii:
    case N_is_ascii_digit:
    case N_is_ascii_alphabetic:
    case N_is_ascii_alphanumeric:
    case N_is_ascii_uppercase:
    case N_is_ascii_lowercase:
    case N_is_ascii_punctuation:
    case N_is_ascii_whitespace:
    case N_is_ascii_hexdigit:
    case N_is_ascii_graphic:
    case N_is_ascii_control: return true;
    }
    return false;
}

static val char_method(val v, struct sym *m, val *a, int n, struct node *site) {
    u32 c = (u32)v.i;
    if (is_char_test(m->id)) return vbool(char_is(m->id, c));
    switch (m->id) {
    case N_is_digit:
    case N_to_digit: {
        i64 base = to_i(F0(a[0]));
        if (base < 2 || base > 36) rpanic("to_digit: invalid radix -- radix must be in the range 2 to 36 inclusive");
        int d = c < 128 && isdigit((int)c) ? (int)c - '0'
            : c < 128 && isalpha((int)c)   ? tolower((int)c) - 'a' + 10
                                           : 99;
        return m->id == N_is_digit ? vbool(d < base) : opt(d < base, mk(T_U32, d));
    }
    case N_to_uppercase:
    case N_to_lowercase: return upper(c, m->id == N_to_uppercase);
    case N_to_ascii_uppercase: return mk(T_CHAR, c < 128 ? toupper((int)c) : (i64)c);
    case N_to_ascii_lowercase: return mk(T_CHAR, c < 128 ? tolower((int)c) : (i64)c);
    case N_make_ascii_uppercase:
    case N_make_ascii_lowercase: break;
    case N_eq_ignore_ascii_case:
        return vbool(c < 128 ? tolower((int)c) == tolower((int)MIN(F0(a[0]).i, 255)) : c == (u32)F0(a[0]).i);
    case N_len_utf8: {
        char b[8];
        return vsize((u64)utf8_put(b, c));
    }
    case N_len_utf16: return vsize(c > 0xFFFF ? 2 : 1);
    case N_encode_utf8: {
        char b[8];
        return vstrn(b, utf8_put(b, c));
    }
    case N_escape_default:
    case N_escape_debug:
    case N_escape_unicode: {
        extern void fmt_escape(struct str * o, const char *s, int n, char q);
        char b[8];
        struct str *o = str_room(12);
        if (m->id == N_escape_unicode || (m->id == N_escape_default && c >= 127)) str_fmt(o, "\\u{%x}", c);
        else fmt_escape(o, b, utf8_put(b, c), '\'');
        return vI(iter_new(I_CHARS, vS(o), NILV));
    }
    }
    val r = num_common(v, m, a, n, site);
    if (r.t != T_TAGS) return r;
    no_method(site, m, v);
}

static val checked(bool fine, i128 r, int t) { return fine ? some(num_of(r, t)) : none(); }

static val clip(bool fine, i128 r, int t, bool neg) {
    return fine ? num_of(r, t) : num_of(neg ? low(t) : (i128)high(t), t);
}

static val byte_list(u128 x, int n, bool big) {
    struct arr *a = arr_new(A_ARRAY, T_U8, (u32)n);
    for (int i = 0; i < n; i++) ((u8 *)adata(a))[big ? n - 1 - i : i] = (u8)(x >> i * 8);
    return vA(a);
}

val num_method(val v, struct sym *m, val *a, int n, struct node *site) {
    if (v.t == T_CHAR) return char_method(v, m, a, n, site);
    if (IS_FLT(v)) return float_method(v, m, a, n, site);
    if (v.t == T_BOOL) {
        switch (m->id) {
        case N_then: return v.i ? some(call0(a[0])) : none();
        case N_then_some: return opt(v.i, a[0]);
        case N_not: return vbool(!v.i);
        case N_bitand: return vbool(v.i & F0(a[0]).i);
        case N_bitor: return vbool(v.i | F0(a[0]).i);
        case N_bitxor: return vbool(v.i ^ F0(a[0]).i);
        }
        val r = num_common(v, m, a, n, site);
        if (r.t != T_TAGS) return r;
        no_method(site, m, v);
    }
    int t = num_tag(v), w = bits_of(t);
    val b = n ? inner(a[0]) : NILV;
    if (v.t == T_INT && IS_INT(b) && b.t != T_INT && m->id != N_pow) t = b.t, w = bits_of(t);
    if (is_big(b) && !big_tag(t)) t = (int)b.na->j, w = 128;
    bool uns = uns_tag(t), fine;
    i128 x = wide(v), y = n && (IS_INT(b) || is_big(b)) ? wide(b) : 0, r;
    u128 u = w == 128 ? (u128)x : (u128)x & (((u128)1 << w) - 1);
    int op = 0;
    if (t == T_U8 && is_char_test(m->id)) return vbool(char_is(m->id, (u32)x));
    switch (m->id) {
    case N_abs:
        if (x == low(t) && !uns) rpanic("attempt to negate with overflow");
        return num_of(x < 0 && !uns ? -x : x, v.t == T_INT ? T_INT : t);
    case N_unsigned_abs: return num_of(x < 0 ? (i128)(0 - (u128)x) : x, t == N_i128 ? N_u128 : t - T_I8 + T_U8);
    case N_signum: return num_of((x > 0) - (x < 0), v.t == T_INT ? T_INT : t);
    case N_is_positive: return vbool(x > 0);
    case N_is_negative: return vbool(x < 0 && !uns);
    case N_pow:
        if (!num_pow(x, (u64)y, t, &r)) {
            if (v.t == T_INT && num_pow(x, (u64)y, T_I64, &r)) return mk(T_INT, (i64)r);
            rpanic("attempt to exponentiate with overflow");
        }
        return v.t == T_INT ? mk(T_INT, (i64)r) : num_of(r, t);
    case N_checked_pow: fine = num_pow(x, (u64)y, t, &r); return checked(fine, r, t);
    case N_wrapping_pow: num_pow(x, (u64)y, t, &r); return num_of(r, t);
    case N_overflowing_pow: fine = num_pow(x, (u64)y, t, &r); return pair(num_of(r, t), vbool(!fine));
    case N_saturating_pow: fine = num_pow(x, (u64)y, t, &r); return clip(fine, r, t, x < 0 && (y & 1) && !uns);
    case N_add:
    case N_checked_add:
    case N_wrapping_add:
    case N_saturating_add:
    case N_overflowing_add: op = E_ADD; break;
    case N_sub:
    case N_checked_sub:
    case N_wrapping_sub:
    case N_saturating_sub:
    case N_overflowing_sub: op = E_SUB; break;
    case N_mul:
    case N_checked_mul:
    case N_wrapping_mul:
    case N_saturating_mul:
    case N_overflowing_mul: op = E_MUL; break;
    case N_div:
    case N_checked_div:
    case N_wrapping_div:
    case N_overflowing_div:
    case N_saturating_div: op = E_DIV; break;
    case N_rem:
    case N_checked_rem:
    case N_wrapping_rem:
    case N_overflowing_rem: op = E_MOD; break;
    case N_bitand: return arith(E_BAND, v, b);
    case N_bitor: return arith(E_BOR, v, b);
    case N_bitxor: return arith(E_BXOR, v, b);
    case N_shl: return arith(E_SHL, v, b);
    case N_shr: return arith(E_SHR, v, b);
    case N_neg: return unary(E_NEG, v);
    case N_not: return unary(E_NOT, v);
    case N_checked_neg: return checked(uns ? x == 0 : x != low(t), -x, t);
    case N_wrapping_neg: return num_of((i128)(0 - (u128)x), t);
    case N_checked_abs: return checked(uns || x != low(t), x < 0 && !uns ? -x : x, t);
    case N_wrapping_abs: return num_of(x < 0 && !uns ? (i128)(0 - (u128)x) : x, t);
    case N_checked_shl: return y < w && y >= 0 ? some(num_of((i128)(u << (int)y), t)) : none();
    case N_checked_shr: return y < w && y >= 0 ? some(num_of(uns ? (i128)(u >> (int)y) : x >> (int)y, t)) : none();
    case N_wrapping_shl: return num_of((i128)(u << ((int)y & (w - 1))), t);
    case N_wrapping_shr: y &= w - 1; return num_of(uns ? (i128)(u >> (int)y) : x >> (int)y, t);
    case N_checked_add_signed:
    case N_checked_sub_unsigned:
        fine = num_op(m->id == N_checked_add_signed ? E_ADD : E_SUB, x, y, num_tag(v), &r);
        return checked(fine, r, num_tag(v));
    case N_wrapping_add_signed: num_op(E_ADD, x, y, num_tag(v), &r); return num_of(r, num_tag(v));
    case N_saturating_add_signed: fine = num_op(E_ADD, x, y, num_tag(v), &r); return clip(fine, r, num_tag(v), y < 0);
    case N_rem_euclid:
    case N_div_euclid: {
        if (!y)
            rpanic(m->id == N_div_euclid ? "attempt to divide by zero"
                                         : "attempt to calculate the remainder with a divisor of zero");
        int rt = v.t == T_INT && b.t == T_INT ? T_INT : t;
        if (uns) return num_of(m->id == N_rem_euclid ? (i128)((u128)x % (u128)y) : (i128)((u128)x / (u128)y), t);
        i128 q = x / y, k = x % y;
        if (k < 0) k += y < 0 ? -y : y, q -= y > 0 ? 1 : -1;
        return num_of(m->id == N_rem_euclid ? k : q, rt);
    }
    case N_div_ceil:
        if (!y) rpanic("attempt to divide by zero");
        return num_of(
            uns ? (i128)((u128)x / (u128)y + ((u128)x % (u128)y != 0)) : x / y + (x % y != 0 && (x < 0) == (y < 0)), t);
    case N_next_multiple_of:
        if (!y) rpanic("attempt to calculate the remainder with a divisor of zero");
        return num_of(x % y ? x + (y - x % y) : x, t);
    case N_is_multiple_of: return vbool(y ? x % y == 0 : x == 0);
    case N_abs_diff:
        return num_of(uns ? (u128)x > (u128)y ? x - y : y - x
                : x > y   ? x - y
                          : y - x,
            big_tag(t)       ? N_u128
                : t <= T_I64 ? t - T_I8 + T_U8
                             : t);
    case N_midpoint: return num_of((x + y) / 2, t);
    case N_count_ones: {
        int k = __builtin_popcountll((u64)u) + __builtin_popcountll((u64)(u >> 64));
        return mk(T_U32, k);
    }
    case N_count_zeros: return mk(T_U32, w - __builtin_popcountll((u64)u) - __builtin_popcountll((u64)(u >> 64)));
    case N_leading_ones: u = w == 128 ? ~u : ~u & (((u128)1 << w) - 1); __attribute__((fallthrough));
    case N_leading_zeros: {
        int k = 0;
        while (k < w && !(u >> (w - 1 - k) & 1)) k++;
        return mk(T_U32, k);
    }
    case N_trailing_ones: u = ~u; __attribute__((fallthrough));
    case N_trailing_zeros: {
        int k = 0;
        while (k < w && !(u >> k & 1)) k++;
        return mk(T_U32, k);
    }
    case N_rotate_left:
    case N_rotate_right: {
        int k = (int)(y % w);
        if (m->id == N_rotate_right) k = (w - k) % w;
        return num_of(k ? (i128)(u << k | u >> (w - k)) : (i128)u, t);
    }
    case N_swap_bytes:
    case N_to_be:
    case N_from_be: {
        u128 q = 0;
        for (int i = 0; i < w; i += 8) q = q << 8 | (u >> i & 255);
        return num_of((i128)q, t);
    }
    case N_reverse_bits: {
        u128 q = 0;
        for (int i = 0; i < w; i++) q = q << 1 | (u >> i & 1);
        return num_of((i128)q, t);
    }
    case N_to_be_bytes: return byte_list(u, w / 8, true);
    case N_to_le_bytes:
    case N_to_ne_bytes: return byte_list(u, w / 8, false);
    case N_is_power_of_two: return vbool(u && !(u & (u - 1)));
    case N_next_power_of_two:
    case N_checked_next_power_of_two: {
        u128 q = 1;
        while (q < u) q <<= 1;
        if (m->id == N_next_power_of_two && q > high(t)) rpanic("attempt to add with overflow");
        return m->id == N_next_power_of_two ? num_of((i128)q, t) : checked(q <= high(t), (i128)q, t);
    }
    case N_isqrt: {
        if (x < 0 && !uns) rpanic("argument of integer square root cannot be negative");
        u128 q = (u128)sqrtl((long double)u);
        while (q * q > u) q--;
        while ((q + 1) * (q + 1) <= u) q++;
        return num_of((i128)q, v.t == T_INT ? T_INT : t);
    }
    case N_ilog2:
    case N_ilog10:
    case N_ilog:
    case N_checked_ilog2:
    case N_checked_ilog10:
    case N_checked_ilog: {
        bool ch = m->id == N_checked_ilog2 || m->id == N_checked_ilog10 || m->id == N_checked_ilog;
        u128 base = m->id == N_ilog2 || m->id == N_checked_ilog2 ? 2
            : m->id == N_ilog || m->id == N_checked_ilog         ? (u128)y
                                                                 : 10,
             q = u;
        if (x <= 0 && !(uns && u)) {
            if (ch) return none();
            rpanic("argument of integer logarithm must be positive");
        }
        int k = 0;
        while (q >= base) q /= base, k++;
        return ch ? some(mk(T_U32, k)) : mk(T_U32, k);
    }
    case N_to_ascii_uppercase: return mk(t, x < 128 ? toupper((int)x) : (i64)x);
    case N_to_ascii_lowercase: return mk(t, x < 128 ? tolower((int)x) : (i64)x);
    case N_eq_ignore_ascii_case: return vbool(tolower((int)x) == tolower((int)y));
    case N_cast_signed: return num_of(x, big_tag(t) ? N_i128 : t >= T_U8 ? t - T_U8 + T_I8 : t);
    case N_cast_unsigned: return num_of(x, big_tag(t) ? N_u128 : t <= T_I64 ? t - T_I8 + T_U8 : t);
    case N_sqrt:
    case N_powi:
    case N_powf:
    case N_sin:
    case N_cos:
    case N_floor:
    case N_ceil:
    case N_round:
    case N_ln:
        if (v.t == T_INT)
            syntax_error(cur_line(), 1, "can't call method `%s` on ambiguous numeric type `{integer}`", m->s);
        break;
    }
    if (op) {
        const char *s = m->s;
        bool div = op == E_DIV || op == E_MOD;
        if (div && !y && s[0] == 'c') return none();
        if (div && !y)
            rpanic(op == E_DIV ? "attempt to divide by zero"
                               : "attempt to calculate the remainder with a divisor of zero");
        if (s[3] == 0) return arith(op, v, b);
        fine = num_op(op, x, y, t, &r);
        if (s[0] == 'c') return checked(fine, r, t);
        if (s[0] == 'w') return num_of(r, t);
        if (s[0] == 'o') return pair(num_of(r, t), vbool(!fine));
        return clip(fine, r, t,
            op == E_ADD       ? y < 0 && !uns
                : op == E_SUB ? uns || y > 0
                : op == E_MUL ? !uns && (x < 0) != (y < 0)
                              : false);
    }
    if ((m->id == N_max || m->id == N_min) && n == 1 && v.t == T_INT && b.t != T_INT && IS_INT(b)) v = cast_num(v, b.t);
    if (m->id == N_clamp && n == 2 && cmp_val(a[0], a[1]) > 0)
        rpanic("min > max. min = %s, max = %s", fmt_str(a[0], '?')->s, fmt_str(a[1], '?')->s);
    r = 0;
    val q = num_common(v, m, a, n, site);
    if (q.t != T_TAGS)
        return (m->id == N_max || m->id == N_min || m->id == N_clamp) && q.t == T_INT && v.t != T_INT ? same(q, v.t)
                                                                                                      : q;
    no_method(site, m, v);
}

// ---- threads ------------------------------------------------------------------------------------
const char *rust_thread_name(void) {
    val t = thr_arg();
    if (t.t != T_NAT) return "main";
    return t.na->c.t == T_STR ? t.na->c.s->s : NULL;
}

static NOINLINE bool guarded(val fn, val *a, int n, val *r)  // false: it panicked, r is what the panic said

{
    struct handler h = { .up = H, .f = F, .sp = SP, .nclean = nclean };
    val *volatile out = r;
    if (setjmp(h.jb)) {
        F = h.f, SP = h.sp, *out = h.exc, rust_panicking = false;
        return false;
    }
    H = &h;
    val x = call_val(fn, a, n);
    *out = x;
    H = h.up;
    return true;
}

static void thread_main(val t)  // R_HANDLE: a the result, b the closure, c the name, i: 1 done, 2 panicked

{
    struct nat *h = t.na;
    val r = NILV, s = h->ty ? (val){ .t = T_NAT, .p = (void *)h->ty } : NILV;
    if (guarded(h->b, &s, h->ty && h->b.t == T_FUN && h->b.f->fn && h->b.f->fn->np ? 1 : 0, &r)) h->a = r, h->i = 1;
    else h->a = r, h->i = 2;
    if (raii) destroy(h->b);
    h->b = NILV;
    thr_wake(h, 1 << 20);
}

static val spawn(val fn, val name, struct nat *scope) {
    static int ids = 1;
    struct nat *h = nat_new(R_HANDLE);
    // ty: the scope it belongs to (looked at by the collector through a of the scope)
    h->b = fn, h->c = name, h->j = ids++, h->ty = (struct type *)scope;
    if (scope) apush(scope->a.a, vobj(T_NAT, h));
    thr_new(thread_main, vobj(T_NAT, h), true);
    return vobj(T_NAT, h);
}

static val join(struct nat *h) {
    while (!h->i) thr_block(h, -1);
    h->j |= 1ll << 40;  // somebody has asked
    return h->i == 1 ? ok(h->a) : err(h->a);
}

static val scoped(val fn) {
    struct nat *s = nat_new(R_SCOPE);
    s->a = vA(arr_new(A_LIST, 0, 0));
    val me = vobj(T_NAT, s), r;
    bool fine = guarded(fn, &me, fn.f->fn && !fn.f->fn->np ? 0 : 1, &r), bad = false;
    for (u32 i = 0; i < s->a.a->n; i++) {
        struct nat *h = aget(s->a.a, i).na;
        bool asked = h->j >> 40;
        join(h);
        bad |= h->i == 2 && !asked;
    }
    if (!fine) rust_panicking = true, throw_val(r);
    if (bad) rpanic("a scoped thread panicked");
    return r;
}

static i64 ns_of(val d) { return to_i(lib_get(d, "secs")) * 1000000000 + to_i(lib_get(d, "nanos")); }  // a Duration

// channels: a of the receiver is the queue, x the bound; a of a sender is the receiver
static bool ch_pop(struct nat *r, val *x) {
    if (!r->a.a->n) return false;
    *x = aget(r->a.a, 0);
    adel(r->a.a, 0, 1);
    thr_wake(&r->a, 1);  // a sender that waits for room
    return true;
}

bool rust_recv(struct nat *r, val *x) {
    while (!ch_pop(r, x))
        // nobody is left who could send
        if (!r->a.a->n && ((raii && r->j <= 0) || !thr_block(r, -2)) && !r->a.a->n) return false;
    return true;
}

static val ch_send(struct nat *s, val v) {
    struct nat *r = s->a.na;
    if (r->i) return err(lib_make("SendError", 1, v));
    if (r->x >= 0)
        while (r->a.a->n >= MAX((u32)r->x, 1) && !r->i) thr_block(&r->a, -1);
    apush(r->a.a, v);
    thr_wake(r, 1);
    return ok_unit();
}

void rust_drop_nat(struct nat *n)  // the rest of drop_all in rustrun.c

{
    if (n->type == R_SENDER && !n->i) {
        n->i = 1;
        if (--n->a.na->j <= 0) thr_wake(n->a.na, 1 << 20);
    } else if (n->type == R_RECEIVER) n->i = 1, thr_wake(&n->a, 1 << 20);
}

// ---- locks and cells ----------------------------------------------------------------------------
static val guard(struct nat *n, bool shared) {
    return (val){ .t = T_REF, .k = AT_SLOT, .x = raii ? GUARD : 0, .n = shared, .p = &n->a };
}

static val poison(struct nat *n, val g) { return n->x != 0 ? err(lib_make("PoisonError", 1, g)) : ok(g); }

static val locked(struct nat *n, bool shared) {
    while (n->i < 0 || (!shared && n->i)) thr_block(n, -1);
    return poison(n, guard(n, shared));
}

static val try_lock(struct nat *n, bool shared) {
    if (n->i < 0 || (!shared && n->i)) return err(lib_enum("TryLockError", "WouldBlock"));
    return poison(n, guard(n, shared));
}

static struct nat *guard_owner(val g) { return (struct nat *)((char *)g.p - offsetof(struct nat, a)); }

static val cell_put(struct nat *n, val v) {
    val old = n->a;
    put(&n->a, v);
    return old;
}

static val dflt_like(val v)  // Default::default() for the type of v

{
    val x = follow(v);
    switch (x.t) {
    case T_STR: return vS(str_room(0));
    case T_ARR: {
        if (x.a->h.flag == A_TUPLE || x.a->h.flag == A_ARRAY) break;
        struct arr *a = arr_new(x.a->h.flag, 0, 0);
        a->ty = x.a->ty, a->h.ek = x.a->h.ek;
        return vA(a);
    }
    case T_MAP: {
        struct map *m = map_new(x.m->kind, x.m->set);
        m->ty = x.m->ty;
        return vobj(T_MAP, m);
    }
    case T_NIL: return x;
    case T_NAT:
        if (is_big(x)) return big_new(0, (int)x.na->j);
        break;
    case T_OBJ:
        if (x.in->c->super == C_opt) return none();
        break;
    default:
        if (x.t <= T_FLT) return IS_FLT(x) ? flt(0, x.t) : mk(x.t, 0);
    }
    return rust_dflt(type_of(x), NULL);
}

static val take_at(val at)  // mem::take

{
    val old = at.t == T_REF ? load(at) : at, d = dflt_like(old);
    if (at.t == T_REF) store(at, d);
    else old = own(old), assign(at, d);
    return old;
}

static void swap_at(val x, val y) {
    if (x.t == T_REF && y.t == T_REF) {
        val p = load(x), q = load(y);
        store(x, q), store(y, p);
        return;
    }
    val p = follow(x), q = follow(y);
    if (p.t == T_OBJ && q.t == T_OBJ && p.in->c == q.in->c)
        for (int i = 0; i < p.in->c->nf; i++) {
            val t = p.in->f[i];
            p.in->f[i] = q.in->f[i], q.in->f[i] = t;
        }
    else if (p.t == T_ARR && q.t == T_ARR) {
        struct arr t = *p.a;
        *p.a = *q.a, *q.a = t;
    }
}

val atomic_method(struct nat *n, struct sym *m, val *a, int k) {
    val old = n->a, v = k ? F0(a[0]) : NILV;
    int t = old.t;
    if (k && IS_NUM(v) && t != T_BOOL) v = cast_num(v, t);
    switch (m->id) {
    case N_load: return old;
    case N_store: n->a = v; return NILV;
    case N_swap: n->a = v; return old;
    case N_fetch_add: n->a = num_of(wide(old) + wide(v), t); return old;
    case N_fetch_sub: n->a = num_of(wide(old) - wide(v), t); return old;
    case N_fetch_and: n->a = mk(t, old.i & v.i); return old;
    case N_fetch_or: n->a = mk(t, old.i | v.i); return old;
    case N_fetch_xor: n->a = mk(t, old.i ^ v.i); return old;
    case N_fetch_nand: n->a = t == T_BOOL ? vbool(!(old.i & v.i)) : num_of(~(wide(old) & wide(v)), t); return old;
    case N_fetch_max: n->a = cmp_val(old, v) >= 0 ? old : v; return old;
    case N_fetch_min: n->a = cmp_val(old, v) <= 0 ? old : v; return old;
    case N_compare_exchange:
    case N_compare_exchange_weak:
        if (old.i != v.i) return err(old);
        n->a = t == T_BOOL ? F0(a[1]) : cast_num(F0(a[1]), t);
        return ok(old);
    case N_fetch_update: {
        val x;
        if (!is_some(call1(a[2], old), &x)) return err(old);
        n->a = t == T_BOOL ? x : cast_num(x, t);
        return ok(old);
    }
    case N_into_inner: return old;
    case N_get_mut: return ref_slot(&n->a);
    }
    return NOVAL;
}

// ---- files and the terminal ---------------------------------------------------------------------
static val io_err(int e) {
    static const struct {
        int e;
        const char *kind;
    } kinds[] = { { ENOENT, "NotFound" }, { EACCES, "PermissionDenied" }, { EPERM, "PermissionDenied" },
        { EEXIST, "AlreadyExists" }, { EINVAL, "InvalidInput" }, { EISDIR, "IsADirectory" },
        { ENOTDIR, "NotADirectory" }, { ENOTEMPTY, "DirectoryNotEmpty" }, { ENOSPC, "StorageFull" },
        { EROFS, "ReadOnlyFilesystem" }, { EPIPE, "BrokenPipe" }, { EBADF, "Uncategorized" } };
    const char *k = "Uncategorized";
    for (int i = 0; i < LEN(kinds); i++)
        if (kinds[i].e == e) k = kinds[i].kind;
    return err(lib_make("io::Error", 3, mk(T_I32, e), lib_enum("ErrorKind", k), vstr(strerror(e))));
}

static val new_file(FILE *f) {
    if (!f) return io_err(errno);
    struct nat *n = nat_new(R_FILE);
    n->i = (i64)(uintptr_t)f;
    return ok(vobj(T_NAT, n));
}

static bool slurp(FILE *f, struct str *o) {
    char b[8192];
    for (size_t k; (k = fread(b, 1, sizeof b, f)) > 0;) str_add(o, b, (int)k);
    o->ascii = 2;
    return !ferror(f);
}

static bool good_utf8(const char *s, u32 n) {
    const char *p = s, *e = s + n;
    while (p < e) {
        const char *q = p;
        u32 c = utf8_get(&p, e);
        char b[8];
        if (utf8_put(b, c) != p - q || memcmp(b, q, (size_t)(p - q))) return false;
    }
    return true;
}

// also stdin, stdout, stderr and text in memory
static val file_method(val self, struct sym *m, val *a, int n, struct node *site) {
    struct nat *f = self.na;
    FILE *fp = f->type == R_FILE ? (FILE *)(uintptr_t)f->i : NULL;
    bool in = f->type == R_STDIN;
    if (f->type == R_FILE && !fp) syntax_error(cur_line(), 1, "this file is closed");
    switch (m->id) {
    case N_lock:
    case N_by_ref:
    case N_get_mut:
    case N_get_ref:
    case N_as_mut: return self;
    case N_into_inner: return f->type == R_READER ? f->a : f->type == R_FILE ? ok(self) : self;
    case N_flush:
    case N_sync_all:
    case N_sync_data:
        if (f->type == R_STDOUT) out_flush();
        else if (fp) fflush(fp);
        return ok_unit();
    case N_write_text:
    case N_write_all:
    case N_write:
    case N_write_str:
    case N_write_fmt: {
        struct str *s = str_arg(a[0]);
        if (f->type == R_STDOUT) out(s->s, (int)s->len);
        else if (f->type == R_STDERR) out_flush(), err_out(s->s, (int)s->len);
        else if (fp) {
            if (fwrite(s->s, 1, s->len, fp) != s->len) return io_err(errno ? errno : EBADF);
        } else if (f->type == R_READER && f->a.t == T_ARR)
            for (u32 i = 0; i < s->len; i++) apush(f->a.a, mk(T_U8, (u8)s->s[i]));
        return m->id == N_write ? ok(vsize(s->len)) : ok_unit();
    }
    case N_read_line: {
        val at = a[0];
        struct str *o = inner(at).s, *l = str_room(80);
        if (in) {
            if (read_line(l)) str_add(l, "\n", 1);
        } else if (fp) {
            for (int c; (c = getc(fp)) != EOF;) {
                char ch = (char)c;
                str_add(l, &ch, 1);
                if (c == '\n') break;
            }
        } else {
            struct str *s = str_arg(f->a);
            const char *p = s->s + f->i, *nl = memchr(p, '\n', s->len - (size_t)f->i);
            int k = (int)(nl ? nl + 1 - p : (i64)s->len - f->i);
            str_add(l, p, k), f->i += k;
        }
        str_add(o, l->s, (int)l->len), o->hash = 0;
        return ok(vsize(l->len));
    }
    case N_lines: {
        if (in) {
            struct iter *it = iter_new(I_LINES, NILV, NILV);
            it->mode = 1;
            return vI(it);
        }
        struct str *o = str_room(4000);
        if (fp) {
            if (!slurp(fp, o))
                return vI(iter_new(I_ARR, vA(({
                    struct arr *l = arr_new(A_LIST, 0, 0);
                    apush(l, io_err(errno));
                    l;
                })),
                    NILV));
        } else o = str_new(str_arg(f->a)->s + f->i, (int)(str_arg(f->a)->len - (u32)f->i));
        struct arr *l = arr_new(A_LIST, 0, 0);
        val keep = vA(l);
        for (const char *p = o->s, *e = p + o->len; p < e;) {
            const char *nl = memchr(p, '\n', (size_t)(e - p)), *q = nl ? nl : e;
            apush(l, ok(vstrn(p, (int)(q - p - (q > p && nl && q[-1] == '\r')))));
            p = nl ? nl + 1 : e;
        }
        return vI(iter_new(I_ARR, keep, NILV));
    }
    case N_read_to_string:
    case N_read_to_end: {
        val to = inner(a[0]);
        struct str *o = str_room(4000);
        if (in)
            for (int c; (c = read_char()) >= 0;) {
                char ch = (char)c;
                str_add(o, &ch, 1);
            }
        else if (fp) {
            if (!slurp(fp, o)) return io_err(errno);
        } else o = str_new(str_arg(f->a)->s + f->i, (int)(str_arg(f->a)->len - (u32)f->i)), f->i += o->len;
        if (m->id == N_read_to_string) {
            if (!good_utf8(o->s, o->len))
                return err(lib_make("io::Error", 3, mk(T_I32, -1), lib_enum("ErrorKind", "InvalidData"),
                    vstr("stream did not contain valid UTF-8")));
            str_add(to.s, o->s, (int)o->len), to.s->hash = 0;
        } else
            for (u32 i = 0; i < o->len; i++) apush(to.a, mk(T_U8, (u8)o->s[i]));
        return ok(vsize(o->len));
    }
    case N_read:
    case N_read_exact: {
        struct arr *b = inner(a[0]).a;
        u32 k = 0;
        for (int c; k < b->n; k++) {
            if (in) c = read_char();
            else if (fp) c = getc(fp);
            else {
                struct str *s = str_arg(f->a);
                c = f->i < s->len ? (u8)s->s[f->i++] : -1;
            }
            if (c < 0) break;
            aset(b, k, mk(T_U8, c));
        }
        return m->id == N_read ? ok(vsize(k)) : ok_unit();
    }
    case N_bytes: {
        struct arr *l = arr_new(A_LIST, 0, 0);
        val keep = vA(l);
        for (int c; (c = in ? read_char() : fp ? getc(fp) : -1) >= 0;) apush(l, ok(mk(T_U8, c)));
        return vI(iter_new(I_ARR, keep, NILV));
    }
    case N_seek:
    case N_rewind: {
        if (m->id == N_rewind) return fp ? rewind(fp) : (void)(f->i = 0), ok_unit();
        struct inst *w = follow(a[0]).in;
        i64 k = to_i(w->f[0]);
        int from = !strcmp(w->c->name->s, "Start") ? SEEK_SET : !strcmp(w->c->name->s, "End") ? SEEK_END : SEEK_CUR;
        if (fp) {
            if (fseek(fp, k, from)) return io_err(errno);
            return ok(vsize((u64)ftell(fp)));
        }
        f->i = from == SEEK_SET ? k : from == SEEK_CUR ? f->i + k : str_arg(f->a)->len + k;
        return ok(vsize((u64)f->i));
    }
    case N_position: return vsize((u64)f->i);
    case N_is_terminal: return vbool(isatty(in ? 0 : f->type == R_STDOUT ? 1 : 2));
    case N_metadata: {
        struct stat st;
        return fp && !fstat(fileno(fp), &st) ? ok(lib_make("Metadata", 3, vsize((u64)st.st_size),
                                                   vbool(S_ISDIR(st.st_mode)), vbool(S_ISREG(st.st_mode))))
                                             : io_err(errno);
    }
    case N_set_len: return fp && !ftruncate(fileno(fp), to_i(F0(a[0]))) ? ok_unit() : io_err(errno);
    case N_clone:
    case N_try_clone: return m->id == N_clone ? self : ok(self);
    }
    val r = num_common(self, m, a, n, site);
    if (r.t != T_TAGS) return r;
    no_method(site, m, self);
}

static val file_op(int id, val *a, int k)  // std::fs

{
    const char *p = k ? str_arg(a[0])->s : "";
    struct stat st;
    int r = 0;
    switch (id) {
    case N_read_to_string:
    case N_read: {
        FILE *f = fopen(p, "r");
        if (!f) return io_err(errno);
        struct str *o = str_room(4000);
        errno = 0;
        bool fine = slurp(f, o);
        int e = errno;
        fclose(f);
        if (!fine) return io_err(e);
        if (id == N_read) return ok(bytes_of(o->s, o->len));
        return good_utf8(o->s, o->len)
            ? ok(vS(o))
            : err(lib_make("io::Error", 3, mk(T_I32, -1), lib_enum("ErrorKind", "InvalidData"),
                  vstr("stream did not contain valid UTF-8")));
    }
    case N_write: {
        FILE *f = fopen(p, "w");
        if (!f) return io_err(errno);
        struct str *s = str_arg(a[1]);
        bool fine = fwrite(s->s, 1, s->len, f) == s->len;
        fine &= !fclose(f);
        return fine ? ok_unit() : io_err(errno);
    }
    case N_create_dir: r = mkdir(p, 0777); break;
    case N_create_dir_all: {
        char *b = strdup(p);
        for (char *s = b + 1; b && *s; s++)
            if (*s == '/') *s = 0, mkdir(b, 0777), *s = '/';
        r = b ? mkdir(b, 0777) : -1;
        free(b);
        if (r && errno == EEXIST && !stat(p, &st) && S_ISDIR(st.st_mode)) r = 0;
        break;
    }
    case N_remove_file: r = unlink(p); break;
    case N_remove_dir: r = rmdir(p); break;
    case N_rename: r = rename(p, str_arg(a[1])->s); break;
    case N_exists: return vbool(!stat(p, &st));
    case N_copy: {
        val x = file_op(N_read, a, 1);
        if (x.in->c == C_err) return x;
        val b[2] = { a[1], x.in->f[0] }, w = file_op(N_write, b, 2);
        return w.in->c == C_err ? w : ok(vsize(x.in->f[0].a->n));
    }
    case N_metadata:
        return stat(p, &st) ? io_err(errno)
                            : ok(lib_make("Metadata", 3, vsize((u64)st.st_size), vbool(S_ISDIR(st.st_mode)),
                                  vbool(S_ISREG(st.st_mode))));
    case N_canonicalize: {
        char *q = realpath(p, NULL);
        if (!q) return io_err(errno);
        val v = ok(vstr(q));
        free(q);
        return v;
    }
    case N_read_dir: {
        DIR *d = opendir(p);
        if (!d) return io_err(errno);
        struct arr *l = arr_new(A_LIST, 0, 0);
        val keep = vA(l);
        for (struct dirent *e; (e = readdir(d));)
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
                apush(l, ok(lib_make("DirEntry", 2, vstr(p), vstr(e->d_name))));
        closedir(d);
        return ok(vI(iter_new(I_ARR, keep, NILV)));
    }
    }
    return r ? io_err(errno) : ok_unit();
}

// ---- the functions of std -----------------------------------------------------------------------
static u64 type_size(struct type *t, u64 *al) {
    u64 a = 1, n = 0, m = 0, x;
    bool ref = t && t->k == TY_REF;
    if (t && (t->boxed || ref) && !(t = strip(t))) return *al = 8, 8;
    if (!t) return *al = 8, 8;
    if (ref || t->boxed)
        return *al = 8,
               (t->k == TY_NAME && t->name && t->name->id == N_String && !t->boxed) ||
                       (t->k == TY_ARR && t->num <= 0) || (t->c && t->c->kind == C_IFACE)
                   ? 16
                   : 8;
    switch (t->k) {
    case TY_PRIM: n = t->tag == T_CHAR ? 4 : t->tag == T_INT ? 4 : tag_size[t->tag]; return *al = n, n;
    case TY_VOID: return *al = 1, 0;
    case TY_ARR: n = type_size(t->arg[0], al); return n * (u64)MAX(t->num - 1, 0);
    case TY_TUPLE:
        for (int i = 0; i < t->narg; i++) x = type_size(t->arg[i], &m), n += x, a = MAX(a, m);
        return *al = a, (n + a - 1) / a * a;
    case TY_NAME:
        if (t->c == C_opt && t->narg) {
            struct type *e = t->arg[0];
            n = type_size(e, al);
            bool niche = e->k == TY_REF || e->boxed || (e->k == TY_PRIM && (e->tag == T_BOOL || e->tag == T_CHAR)) ||
                (e->k == TY_NAME && !e->c) || (e->c && e->c->kind == C_ENUM);
            return niche ? n : n + *al;
        }
        if (t->c && t->c->kind == C_ENUM) {
            for (int i = 1; i <= t->c->nconsts; i++) {
                struct cls *v = classes[t->c->id + i];
                u64 s = 0;
                for (int k = 0; k < v->nf; k++) x = type_size(v->f[k].ty, &m), s += x, a = MAX(a, m);
                n = MAX(n, s);
            }
            return *al = a, n ? (n + a + a - 1) / a * a : t->c->nconsts > 1;
        }
        if (t->c) {
            for (int k = 0; k < t->c->nf; k++) x = type_size(t->c->f[k].ty, &m), n += x, a = MAX(a, m);
            return *al = a, (n + a - 1) / a * a;
        }
        *al = 8;
        switch (t->name->id) {
        case N_i128:
        case N_u128: return *al = 16, 16;
        case N_Rc:
        case N_Weak: return 8;
        case N_HashMap:
        case N_HashSet: return 48;
        case N_VecDeque: return 32;
        }
        return 24;
    }
    return *al = 8, 8;
}

static void type_path(struct str *o, struct type *t)  // std::any::type_name

{
    if (!t) {
        str_add(o, "_", 1);
        return;
    }
    if (t->k == TY_REF || t->k == TY_TUPLE || t->k == TY_ARR) {
        str_add(o,
            t->k == TY_REF         ? t->mut ? "&mut " : "&"
                : t->k == TY_TUPLE ? "("
                                   : "[",
            t->k == TY_REF ? t->mut ? 5 : 1 : 1);
        for (int i = 0; i < t->narg; i++)
            str_add(o, ", ", i ? 2 : 0),
                t->k == TY_REF &&strip(t)->k == TY_NAME &&strip(t)->name &&strip(t)->name->id == N_String
                ? str_add(o, "str", 3)
                : type_path(o, t->arg[i]);
        if (t->k == TY_ARR && t->num > 0) str_fmt(o, "; %lld", (long long)t->num - 1);
        if (t->k == TY_TUPLE && t->narg == 1) str_add(o, ",", 1);
        if (t->k != TY_REF) str_add(o, t->k == TY_TUPLE ? ")" : "]", 1);
        return;
    }
    if (t->k == TY_NAME) {
        static const struct {
            int id;
            const char *path;
        } std[] = { { N_String, "alloc::string::" }, { N_Vec, "alloc::vec::" },
            { N_VecDeque, "alloc::collections::vec_deque::" }, { N_HashMap, "std::collections::hash::map::" },
            { N_HashSet, "std::collections::hash::set::" }, { N_BTreeMap, "alloc::collections::btree::map::" },
            { N_BTreeSet, "alloc::collections::btree::set::" }, { N_Rc, "alloc::rc::" }, { N_RefCell, "core::cell::" },
            { N_Cell, "core::cell::" }, { N_Option, "core::option::" }, { N_Result, "core::result::" } };
        const char *p = t->c && !t->c->lib ? NULL : "";
        for (int i = 0; i < LEN(std); i++)
            if (t->name && t->name->id == std[i].id && (!t->c || t->c->lib)) p = std[i].path;
        if (p) str_add(o, p, (int)strlen(p));
        else { str_fmt(o, "%s::", module_path(NULL)); }
        str_fmt(o, "%s", t->name->s);
        if (t->narg) {
            str_add(o, "<", 1);
            for (int i = 0; i < t->narg; i++) str_add(o, ", ", i ? 2 : 0), type_path(o, t->arg[i]);
            str_add(o, ">", 1);
        }
        return;
    }
    str_fmt(o, "%s", type_str(t));
}

static val new_nat(int type, val x) {
    struct nat *n = nat_new(type);
    n->a = x;
    if (type == R_RC) n->i = 1;
    return vobj(T_NAT, n);
}

static val new_map(int kind, bool set) {
    struct map *m = map_new(kind, set);
    return vobj(T_MAP, m);
}

static struct nat *rc_of(val v) {
    v = follow(v);
    if (v.t != T_NAT || (v.na->type != R_RC && v.na->type != R_WEAK))
        syntax_error(cur_line(), 1, "mismatched types: expected `Rc<_>`, found `%s`", type_str(type_of(v)));
    return v.na;
}

static val hook_fn(struct fun *me, val *a, int n) {
    (void)me, (void)a, (void)n;
    return NILV;
}

static val std_do(int parent, int name, struct node *n, val *a, int k, struct rcall *rc, bool probe) {
    struct type *self = rc && !probe ? here(rc->self) : NULL, *want = n && !probe ? here(n->ty) : NULL,
                *hint = rc && !probe ? here(rc->hint) : NULL;
    val v, w, r;
    // clang-format off
#define D(p, x) case K(N_##p, N_##x): if (probe) return NILV;
#define ALSO(p, x) case K(N_##p, N_##x):
    switch (K(parent, name)) {
    // containers
    ALSO(Vec, new) D(Vec, default) v = vA(arr_new(A_LIST, 0, 0)); goto typed;
    ALSO(VecDeque, new) D(VecDeque, default) v = vA(arr_new(A_DEQUE, 0, 0)); goto typed;
    ALSO(BinaryHeap, new) D(BinaryHeap, default) v = vA(arr_new(A_HEAP, 0, 0)); goto typed;
    ALSO(Vec, with_capacity) ALSO(VecDeque, with_capacity) D(BinaryHeap, with_capacity)
        w = F0(a[0]);
        if (w.u >> 40) rpanic("capacity overflow");
        v = vA(arr_new(parent == N_Vec ? A_LIST : parent == N_VecDeque ? A_DEQUE : A_HEAP, 0, 0));
        v.a->cap = (u32)MIN(w.u, UINT32_MAX);  // the room is taken when the first element comes (areserve)
        goto typed;
    ALSO(HashMap, new) ALSO(HashMap, default) ALSO(HashMap, with_hasher) D(HashMap, with_capacity)
        v = new_map(M_LINKED, false); goto typed;
    ALSO(HashSet, new) ALSO(HashSet, default) D(HashSet, with_capacity) v = new_map(M_LINKED, true); goto typed;
    ALSO(BTreeMap, new) D(BTreeMap, default) v = new_map(M_TREE, false); goto typed;
    ALSO(BTreeSet, new) D(BTreeSet, default) v = new_map(M_TREE, true); goto typed;
    ALSO(Vec, from) ALSO(VecDeque, from) ALSO(BinaryHeap, from) ALSO(HashMap, from) ALSO(HashSet, from)
    ALSO(BTreeMap, from) D(BTreeSet, from)
        return rust_from(a[0], self && self->narg ? self : want && want->narg ? want : tyname(parent, 0, NULL, NULL));
    ALSO(Vec, from_iter) ALSO(VecDeque, from_iter) ALSO(BinaryHeap, from_iter) ALSO(HashMap, from_iter)
    ALSO(HashSet, from_iter) ALSO(BTreeMap, from_iter) ALSO(BTreeSet, from_iter) D(String, from_iter)
        return collect_as(iter_of(a[0], 0), self && self->narg ? self : want ? want : tyname(parent, 0, NULL, NULL));
    // String and str; paths are strings, too
    D(String, new) return k ? a[0] : vS(str_room(0));
    D(String, default) return vS(str_room(0));
    D(String, with_capacity) return vS(str_room((int)F0(a[0]).i));
    ALSO(String, from) D(String, from_str) v = rust_from(a[0], ty_str); return name == N_from ? v : ok(v);
    ALSO(String, from_utf8) ALSO(str, from_utf8) ALSO(String, from_utf8_unchecked) D(str, from_utf8_unchecked) {
        struct str *s = str_arg(a[0]);
        if (name == N_from_utf8_unchecked) return rclone(vS(s));
        if (good_utf8(s->s, s->len)) return ok(rclone(vS(s)));
        u32 i = 0;
        while (good_utf8(s->s, i + 1)) i++;
        while (i && !good_utf8(s->s, i)) i--;
        v = lib_make("Utf8Error", 2, vsize(i), some(mk(T_U8, 1)));
        return err(parent == N_str ? v : lib_make("FromUtf8Error", 2, inner(a[0]), v));
    }
    D(String, from_utf8_lossy) {
        struct str *s = str_arg(a[0]), *o = str_room((int)s->len);
        for (const char *p = s->s, *e = p + s->len; p < e;) {
            const char *q = p;
            u32 c = utf8_get(&p, e);
            if (good_utf8(q, (u32)(p - q))) str_ch(o, c);
            else p = q + 1, str_ch(o, 0xFFFD);
        }
        return vS(o);
    }
    // sharing and changing
    ALSO(Rc, new) D(Rc, default)
        v = k ? a[0] : rust_dflt(self && self->narg ? self->arg[0] : NULL, NULL);
        r = new_nat(R_RC, v);
        goto typed_r;
    D(Rc, from) return rust_from(a[0], want ? want : tyname(N_Rc, 0, NULL, NULL));
    D(Rc, clone) return rclone(a[0]);
    D(Rc, ptr_eq) return vbool(rc_of(a[0]) == rc_of(a[1]));
    D(Rc, as_ptr) return vsize((u64)rc_of(a[0]));
    D(Rc, strong_count) return vsize((u64)rc_of(a[0])->i);
    D(Rc, weak_count) return vsize((u64)rc_of(a[0])->j);
    D(Rc, downgrade) v = new_nat(R_WEAK, vobj(T_NAT, rc_of(a[0]))); v.na->a.na->j++; return v;
    ALSO(Rc, try_unwrap) ALSO(Rc, into_inner) D(Rc, unwrap_or_clone) {
        struct nat *o = rc_of(a[0]);
        if (raii && o->i > 1) {
            if (name == N_try_unwrap) return err(a[0]);
            o->i--;
            return name == N_into_inner ? none() : rclone(o->a);
        }
        o->i = 0, v = o->a;
        return name == N_try_unwrap ? ok(v) : name == N_into_inner ? some(v) : v;
    }
    D(Rc, get_mut) return opt(rc_of(a[0])->i == 1 && !rc_of(a[0])->j, ref_slot(&rc_of(a[0])->a));
    D(Rc, make_mut) {
        struct nat *o = rc_of(a[0]);
        if (o->i > 1 || o->j) {
            v = new_nat(R_RC, rclone(o->a)), v.na->ty = o->ty;
            o->i--;
            store(a[0], v), o = v.na;
        }
        return ref_slot(&o->a);
    }
    D(Rc, new_cyclic) {
        r = new_nat(R_RC, NILV), r.na->i = 0, r.na->j = 1;
        v = new_nat(R_WEAK, r);
        v = call1(a[0], v);
        r.na->a = v, r.na->i = 1;
        return r;
    }
    D(Weak, new) return new_nat(R_WEAK, NILV);
    D(Weak, ptr_eq) return vbool(rc_of(a[0])->a.o == rc_of(a[1])->a.o);
    ALSO(Cell, new) D(Cell, from) r = new_nat(R_CELL, a[0]); goto typed_r;
    ALSO(RefCell, new) D(RefCell, from) r = new_nat(R_REFCELL, a[0]); goto typed_r;
    ALSO(Mutex, new) D(Mutex, from) r = new_nat(R_MUTEX, a[0]); goto typed_r;
    ALSO(RwLock, new) D(RwLock, from) r = new_nat(R_RWLOCK, a[0]); goto typed_r;
    ALSO(Cell, default) ALSO(RefCell, default) ALSO(Mutex, default) D(RwLock, default)
        v = rust_dflt(self && self->narg ? self->arg[0] : want && want->narg ? want->arg[0] : NULL, NULL);
        r = new_nat(parent == N_Cell ? R_CELL : parent == N_RefCell ? R_REFCELL : parent == N_Mutex ? R_MUTEX
            : R_RWLOCK, v);
        goto typed_r;
    ALSO(OnceCell, new) D(OnceLock, new) return new_nat(R_ONCE, NILV);
    ALSO(LazyLock, new) ALSO(LazyCell, new) D(Lazy, new) r = new_nat(R_LAZY, NILV); r.na->b = a[0]; return r;
    D(Condvar, new) return new_nat(R_CONDVAR, NILV);
    D(Barrier, new) r = new_nat(R_BARRIER, NILV); r.na->i = to_i(F0(a[0])); return r;
    ALSO(Atomic, new) ALSO(AtomicI32, new) D(Atomic, default)
        v = k ? F0(a[0]) : NILV;
        if (self && self->narg && self->arg[0]->k == TY_PRIM)
            v = k && v.t == T_BOOL ? v : cast_num(k ? v : vint(0), self->arg[0]->tag);
        return new_nat(R_ATOMIC, v);
    ALSO(Ref, map) D(RefMut, map) return call1(a[1], a[0]);
    ALSO(Ref, clone) return a[0];
    // mem, cmp, ptr, hint, any
    D(mem, swap) swap_at(a[0], a[1]); return NILV;
    ALSO(ptr, write) D(mem, replace)
        v = a[0].t == T_REF ? load(a[0]) : own(a[0]);
        if (a[0].t == T_REF) {
            if (IS_NUM(v) && IS_NUM(a[1]))
                put(a[0].k == AT_SLOT ? a[0].p : &v, a[1]), a[0].k == AT_SLOT ? (void)0 : store(a[0], a[1]);
            else store(a[0], a[1]);
        } else assign(a[0], a[1]);
        return v;
    D(mem, take) return take_at(a[0]);
    ALSO(mem, drop) D(std, drop) destroy(a[0]); return NILV;
    D(mem, forget) return NILV;
    ALSO(mem, size_of) D(mem, align_of) {
        u64 al, s = type_size(rc && rc->nga ? here(rc->ga[0]) : NULL, &al);
        return vsize(name == N_size_of ? s : al);
    }
    D(mem, size_of_val) {
        u64 al;
        v = follow(a[0]);
        return vsize(v.t == T_STR ? v.s->len
            : v.t == T_ARR && v.a->h.flag != A_TUPLE && v.a->n ? v.a->n * type_size(type_of(aget(v.a, 0)), &al)
            : type_size(type_of(v), &al));
    }
    D(mem, discriminant)
        v = follow(a[0]);
        w = vlong(v.t == T_OBJ && v.in->c->kind == C_VARIANT ? v.in->c->id - v.in->c->super->id - 1 : 0);
        return lib_make("Discriminant", 1, w);
    D(mem, needs_drop) return vbool(false);
    D(cmp, min)
        v = a[0], w = a[1];
        r = cmp_val(w, v) < 0 ? w : v;
        return r.t == T_INT && IS_NUM(v) ? cast_num(r, v.t == T_INT ? F0(w).t : v.t) : r;
    D(cmp, max)
        v = a[0], w = a[1];
        r = cmp_val(w, v) >= 0 ? w : v;
        return r.t == T_INT && IS_NUM(v) ? cast_num(r, v.t == T_INT ? F0(w).t : v.t) : r;
    ALSO(ptr, addr_eq) D(ptr, eq)
        v = a[0], w = a[1];
        while (v.t == T_REF && w.t != T_REF) v = load(v);
        while (w.t == T_REF && v.t != T_REF) w = load(w);
        return vbool(v.t == T_REF ? v.p == w.p && v.n == w.n : v.t >= T_STR && v.o == w.o);
    ALSO(ptr, null) D(ptr, null_mut) return vsize(0);
    D(hint, black_box) return a[0];
    ALSO(hint, spin_loop) D(thread, yield_now) thr_yield(); return NILV;
    D(any, type_name) {
        struct str *o = str_room(40);
        type_path(o, rc && rc->nga ? here(rc->ga[0]) : NULL);
        return vS(o);
    }
    D(any, type_name_of_val) { struct str *o = str_room(40); type_path(o, type_of(a[0])); return vS(o); }
    D(TypeId, of) return vsize((u64)hashed(strip(here(rc->ga[0]))) >> 4);
    // iterators
    D(iter, once) r = vI(iter_new(I_ONCE, NILV, NILV)); r.it->x = a[0]; return r;
    D(iter, repeat) r = vI(iter_new(I_REPEAT, NILV, NILV)); r.it->x = a[0]; return r;
    D(iter, repeat_n)
        r = vI(iter_new(I_REPEAT, NILV, NILV)); r.it->x = a[0];
        r = vI(iter_new(I_TAKE, r, NILV)); r.it->n = to_i(F0(a[1]));
        return r;
    D(iter, empty) r = vI(iter_new(I_ONCE, NILV, NILV)); r.it->done = 1; return r;
    ALSO(iter, from_fn) D(iter, repeat_with)
        r = vI(iter_new(I_FROMFN, NILV, a[0]));
        r.it->mode = name == N_repeat_with;
        return r;
    D(iter, successors)
        r = vI(iter_new(I_SUCC, NILV, a[1]));
        if (!is_some(a[0], &r.it->x)) r.it->done = 1;
        return r;
    D(iter, zip) r = vI(iter_new(I_ZIP, iter_of(a[0], 0), NILV)); r.it->x = iter_of(a[1], 0); return r;
    D(array, from_fn) {
        struct type *t = rc && rc->nga > 1 && here(rc->ga[1])->k == TY_NUM ? NULL : hint ? hint : want;
        i64 c = t && t->k == TY_ARR ? t->num - 1 : rc && rc->nga > 1 ? here(rc->ga[1])->num : -1;
        if (c < 0) syntax_error(cur_line(), 1, "type annotations needed: the length of this array is not known here");
        struct arr *o = arr_new(A_ARRAY, 0, 0);
        r = vA(o);
        for (i64 i = 0; i < c; i++) {
            v = call1(a[0], vsize((u64)i));
            if (!i && v.t >= T_BOOL && v.t <= T_FLT) o->h.ek = v.t;
            apush(o, v);
        }
        return r;
    }
    ALSO(slice, from_ref) return vA(({ struct arr *o = arr_new(A_LIST, 0, 0); apush(o, a[0]); o; }));
    // characters
    ALSO(char, from_u32) D(char, from_digit)
        v = F0(a[0]);
        if (name == N_from_digit && F0(a[1]).i > 36) rpanic("from_digit: radix is too high (maximum 36)");
        if (name == N_from_digit) return opt(v.i < F0(a[1]).i, mk(T_CHAR, v.i < 10 ? '0' + v.i : 'a' + v.i - 10));
        return opt(v.u < 0x110000 && (v.u < 0xD800 || v.u >= 0xE000), mk(T_CHAR, v.i));
    // threads and channels
    D(thread, spawn) return spawn(a[0], NILV, NULL);
    D(thread, spawn_named) if (!is_some(a[0], &v)) v = NILV; return ok(spawn(a[1], v, NULL));
    D(thread, scope) return scoped(a[0]);
    D(thread, sleep) { i64 ns = ns_of(a[0]); out_flush(); thr_block(&ns, ns); return NILV; }
    D(thread, sleep_ms) { i64 ns = to_i(F0(a[0])) * 1000000; thr_block(&ns, ns); return NILV; }
    D(thread, current)
        v = thr_arg(); r = new_nat(R_THREAD, NILV);
        r.na->i = v.t == T_NAT ? v.na->j & 0xFFFFFFFF : 0;
        r.na->b = v.t == T_NAT ? v.na->c : vstr("main"); r.na->c = v;
        return r;
    D(thread, park) v = thr_arg(); thr_block(v.t == T_NAT ? (void *)&v.na->b : (void *)&thr_arg, -2); return NILV;
    D(thread, park_timeout)
        v = thr_arg();
        thr_block(v.t == T_NAT ? (void *)&v.na->b : (void *)&thr_arg, ns_of(a[0]));
        return NILV;
    D(thread, panicking) return vbool(rust_panicking);
    D(thread, available_parallelism) return ok(vsize((u64)sysconf(_SC_NPROCESSORS_ONLN)));
    ALSO(mpsc, channel) D(mpsc, sync_channel) {
        r = new_nat(R_RECEIVER, vA(arr_new(A_DEQUE, 0, 0)));
        r.na->x = name == N_sync_channel ? (double)to_i(F0(a[0])) : -1, r.na->j = 1;
        v = new_nat(R_SENDER, r);
        return pair(v, r);
    }
    // the program and its surroundings
    D(process, exit) leave((int)to_i(F0(a[0])));
    D(process, abort) out_flush(); err_out("Aborted (core dumped)\n", 22); leave(134);
    D(process, id) return mk(T_U32, getpid());
    ALSO(env, args) D(env, args_os) {
        struct arr *l = arr_new(A_LIST, 0, 0);
        r = vA(l);
        apush(l, vstr(file_name));
        for (int i = 0; i < prog_argc; i++) apush(l, vstr(prog_argv[i]));
        return vI(iter_new(I_ARR, r, NILV));
    }
    ALSO(env, var) D(env, var_os) {
        const char *s = getenv(str_arg(a[0])->s);
        if (name == N_var_os) return opt(s != NULL, s ? vstr(s) : NILV);
        return s ? ok(vstr(s)) : err(lib_enum("VarError", "NotPresent"));
    }
    D(env, vars) {
        extern char **environ;
        struct arr *l = arr_new(A_LIST, 0, 0);
        r = vA(l);
        for (char **e = environ; *e; e++) {
            char *q = strchr(*e, '=');
            if (q) apush(l, pair(vstrn(*e, (int)(q - *e)), vstr(q + 1)));
        }
        return vI(iter_new(I_ARR, r, NILV));
    }
    ALSO(env, set_var) D(env, remove_var)
        name == N_set_var ? setenv(str_arg(a[0])->s, str_arg(a[1])->s, 1) : unsetenv(str_arg(a[0])->s);
        return NILV;
    D(env, current_dir) { char b[4096]; return getcwd(b, sizeof b) ? ok(vstr(b)) : io_err(errno); }
    D(env, set_current_dir) return chdir(str_arg(a[0])->s) ? io_err(errno) : ok_unit();
    D(env, temp_dir) return vstr(getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    // panics
    ALSO(panic, catch_unwind) D(thread, try_run) return guarded(a[0], NULL, 0, &r) ? ok(r) : err(r);
    D(panic, set_hook) rust_set_hook(a[0]); return NILV;
    D(panic, take_hook) rust_set_hook(NILV); return vobj(T_FUN, fun_nat(hook_fn, 0, NILV));
    D(panic, AssertUnwindSafe) return a[0];
    ALSO(panic, resume_unwind) D(panic, panic_any)
        r = a[0];
        if (r.t != T_NAT || r.na->type != R_PANIC) r = new_nat(R_PANIC, a[0]), r.na->j = 1;
        rust_panicking = true;
        throw_val(r);
    // input, output, files
    D(io, stdin) return new_nat(R_STDIN, NILV);
    D(io, stdout) return new_nat(R_STDOUT, NILV);
    ALSO(io, sink) D(io, stderr) return new_nat(name == N_sink ? R_READER : R_STDERR, NILV);
    D(io, read_to_string)
        v = vS(str_room(100));
        r = nat_method(a[0], intern("read_to_string", 14), &v, 1, NULL);
        return r.in->c == C_err ? r : ok(v);
    ALSO(BufReader, new) ALSO(BufWriter, new) ALSO(LineWriter, new) return a[0];
    ALSO(BufReader, with_capacity) D(BufWriter, with_capacity) return a[1];
    D(Cursor, new) v = inner(a[0]); return new_nat(R_READER, v.t == T_ARR && a[0].x != LENT ? v : vS(str_arg(v)));
    D(File, open) return new_file(fopen(str_arg(a[0])->s, "r"));
    D(File, create) return new_file(fopen(str_arg(a[0])->s, "w+"));
    D(File, create_new) return new_file(fopen(str_arg(a[0])->s, "w+x"));
    // OpenOptions of prelude.rs: path, read, write, append, truncate, create, create_new
    D(File, open_as) {
        bool wr = a[2].i, app = a[3].i;
        int fl = (app ? O_APPEND | (a[1].i ? O_RDWR : O_WRONLY) : wr ? a[1].i ? O_RDWR : O_WRONLY : O_RDONLY)
            | (a[4].i ? O_TRUNC : 0) | (a[5].i ? O_CREAT : 0) | (a[6].i ? O_CREAT | O_EXCL : 0) | O_CLOEXEC;
        int fd = open(str_arg(a[0])->s, fl, 0666);
        if (fd < 0) return io_err(errno);
        return new_file(fdopen(fd, app ? a[1].i ? "a+" : "a" : wr ? a[1].i ? "r+" : "w" : "r"));
    }
    ALSO(fs, read_to_string) ALSO(fs, read) ALSO(fs, write) ALSO(fs, create_dir) ALSO(fs, create_dir_all)
    ALSO(fs, remove_file) ALSO(fs, remove_dir) ALSO(fs, rename) ALSO(fs, exists) ALSO(fs, copy) ALSO(fs, metadata)
    ALSO(fs, canonicalize) D(fs, read_dir)
        return file_op(name, a, k);
    D(time, clock) {  // 0: since some moment, 1: the date
        struct timespec t;
        clock_gettime(to_i(F0(a[0])) ? CLOCK_REALTIME : CLOCK_MONOTONIC, &t);
        return vsize((u64)t.tv_sec * 1000000000 + (u64)t.tv_nsec);
    }
    ALSO(DefaultHasher, new) D(DefaultHasher, default) return new_nat(R_HASHER, NILV);
    D(RandomState, new) return new_nat(R_CONDVAR, NILV);
    D(fmt, format) return a[0];
    // Default::default(), From::from()
    D(Default, default) return rust_dflt(want ? want : hint ? hint : self, NULL);
    D(From, from) return rust_from(a[0], want ? want : hint ? hint : self);
    D(Box, new) return a[0];
    D(Box, default) return rust_dflt(self && self->narg ? self->arg[0] : want ? want : hint, NULL);
    D(PhantomData, new) return NILV;
    }
    // clang-format on
    if (parent < 0 && parent > -T_STR) {  // i32::from_str_radix …
        int t = -parent;
        switch (name) {
        case N_from_str_radix:
            if (probe) return NILV;
            v = inner(a[0]);
            return parse_int(v.s->s, (int)v.s->len, (int)to_i(F0(a[1])), t);
        case N_from_str:
            if (probe) return NILV;
            return parse_as(inner(a[0]).s, prim(t));
        case N_from:
            if (probe) return NILV;
            return rust_from(a[0], prim(t));
        case N_try_from:
            if (probe) return NILV;
            return try_from(a[0], prim(t));
        case N_default:
            if (probe) return NILV;
            return defval(prim(t), NULL);
        case N_from_be_bytes:
        case N_from_le_bytes:
        case N_from_ne_bytes: {
            if (probe) return NILV;
            u64 x = 0;
            struct arr *b = inner(a[0]).a;
            for (u32 i = 0; i < b->n; i++) x = x << 8 | (u8)aget(b, name == N_from_be_bytes ? i : b->n - 1 - i).i;
            return num_of((i128)x, t);
        }
        case N_from_bits:
            if (probe) return NILV;
            v = F0(a[0]);
            if (t == T_F32)
                return flt(({
                    union {
                        u32 u;
                        float f;
                    } q = { (u32)v.u };
                    q.f;
                }),
                    t);
            return (val){ .t = T_F64, .i = v.i };
        }
        if (t == T_CHAR && (name == N_from_u32 || name == N_from_digit))
            return std_do(N_char, name, n, a, k, rc, probe);
    } else if (big_tag(parent)) {
        switch (name) {
        case N_from_str_radix:
            if (probe) return NILV;
            return parse_int(inner(a[0]).s->s, (int)inner(a[0]).s->len, (int)to_i(F0(a[1])), parent);
        case N_from:
            if (probe) return NILV;
            return big_new(wide(inner(a[0])), parent);
        case N_try_from:
            if (probe) return NILV;
            return try_from(a[0], tyname(parent, 0, NULL, NULL));
        case N_default:
            if (probe) return NILV;
            return big_new(0, parent);
        }
    }
    if (probe) return NOVAL;
    // what works for every type: T::default(), T::from(x), T::try_from(x), T::from_str(x), T::from_iter(x),
    // T::clone(&x)
    struct type *t = want && (!self || !self->narg) ? want : self;
    if (k == 0 && name == N_default) return rust_dflt(t, NULL);
    if (k == 1 && name == N_from) return rust_from(a[0], t);
    if (k == 1 && name == N_try_from) return try_from(a[0], t);
    if (k == 1 && name == N_from_str) return parse_as(inner(a[0]).s, t);
    if (k == 1 && name == N_from_iter) return collect_as(iter_of(a[0], 0), t);
    if (k) return rust_method(a[0], n ? n->s : NULL, a + 1, k - 1, n);
    syntax_error(
        cur_line(), 1, "no function or associated item named `%s` found in the current scope", n ? n->s->s : "?");
typed:
    if (self && self->narg && self->arg[0] && self->arg[0]->k != TY_AUTO) return conv(v, self, NULL);
    if (want && want->narg) return conv(v, want, NULL);
    return v;

typed_r:
    if (self && self->narg && self->arg[0] && self->arg[0]->k != TY_AUTO) return conv(r, self, NULL);
    if (want && want->narg && want->name && parent == want->name->id) return conv(r, want, NULL);
    return r;
}

val std_call(int parent, int name, struct node *n, val *a, int k, struct rcall *rc) {
    return std_do(parent, name, n, a, k, rc, false);
}

bool std_known(int parent, int name) {
    if (!name || name == N_new) switch (parent) {
        case N_Vec:
        case N_VecDeque:
        case N_BinaryHeap:
        case N_HashMap:
        case N_HashSet:
        case N_BTreeMap:
        case N_BTreeSet:
        case N_LinkedList:
        case N_Rc:
        case N_Arc:
        case N_Weak:
        case N_Cell:
        case N_RefCell:
        case N_Mutex:
        case N_RwLock:
        case N_OnceCell:
        case N_OnceLock:
        case N_LazyLock:
        case N_LazyCell:
        case N_Condvar:
        case N_Barrier:
        case N_AtomicBool:
        case N_AtomicI32:
        case N_AtomicI64:
        case N_AtomicIsize:
        case N_AtomicU8:
        case N_AtomicU16:
        case N_AtomicU32:
        case N_AtomicU64:
        case N_AtomicUsize:
        case N_File:
        case N_BufReader:
        case N_BufWriter:
        case N_Path:
        case N_PathBuf:
        case N_Cow:
        case N_DefaultHasher:
        case N_Cursor:
        case N_Ref:
        case N_RefMut:
        case N_MutexGuard:
        case N_RwLockReadGuard:
        case N_RwLockWriteGuard:
        case N_Sender:
        case N_SyncSender:
        case N_Receiver:
        case N_JoinHandle:
        case N_Stdin:
        case N_Stdout:
        case N_PhantomData:
        case N_Pin:
        case N_TypeId:
            if (!name) return true;
            if (parent != N_Ref && parent != N_RefMut && parent != N_JoinHandle) return true;
        }
    if (!name) return false;
    return std_do(parent, name, NULL, NULL, 0, NULL, true).t != T_TAGS;
}

val std_const(int parent, int name) {
    static const struct {
        int id, tag;
    } mods[] = { { N_i8, T_I8 }, { N_i16, T_I16 }, { N_i32, T_I32 }, { N_i64, T_I64 }, { N_isize, T_I64 },
        { N_u8, T_U8 }, { N_u16, T_U16 }, { N_u32, T_U32 }, { N_u64, T_U64 }, { N_usize, T_U64 }, { N_f32, T_F32 },
        { N_f64, T_F64 }, { N_char, T_CHAR } };
    int t = parent < 0 ? -parent : big_tag(parent) ? parent : 0;
    for (int i = 0; i < LEN(mods); i++)
        if (mods[i].id == parent) t = mods[i].tag;
    if (parent == N_consts) {
        static const struct {
            int id;
            double d;
        } c[] = { { N_PI, M_PI }, { N_E, M_E }, { N_TAU, 2 * M_PI }, { N_SQRT_2, M_SQRT2 }, { N_LN_2, M_LN2 },
            { N_LN_10, M_LN10 }, { N_LOG2_E, M_LOG2E }, { N_LOG10_E, M_LOG10E }, { N_LOG2_10, 3.32192809488736234787 },
            { N_LOG10_2, 0.301029995663981195214 }, { N_FRAC_PI_2, M_PI_2 }, { N_FRAC_PI_3, M_PI / 3 },
            { N_FRAC_PI_4, M_PI_4 }, { N_FRAC_PI_6, M_PI / 6 }, { N_FRAC_PI_8, M_PI / 8 }, { N_FRAC_1_PI, M_1_PI },
            { N_FRAC_2_PI, M_2_PI }, { N_FRAC_1_SQRT_2, M_SQRT1_2 }, { N_FRAC_2_SQRT_PI, M_2_SQRTPI },
            { N_GOLDEN_RATIO, 1.618033988749894848204586834365638118 } };
        for (int i = 0; i < LEN(c); i++)
            if (c[i].id == name) return (val){ .t = T_FLT, .d = c[i].d };
        if (name == N_OS) return vstr("linux");
        if (name == N_ARCH) return vstr("x86_64");
        if (name == N_FAMILY) return vstr("unix");
        return NOVAL;
    }
    if (parent == N_path && name == N_MAIN_SEPARATOR) return mk(T_CHAR, '/');
    if (parent == N_mem || !t) return NOVAL;
    if (t == T_F32 || t == T_F64) {
        bool f = t == T_F32;
        switch (name) {
        case N_MAX: return flt(f ? (double)3.40282346638528859811704183484516925e+38f : 1.7976931348623157e308, t);
        case N_MIN: return flt(f ? -(double)3.40282346638528859811704183484516925e+38f : -1.7976931348623157e308, t);
        case N_MIN_POSITIVE:
            return flt(f ? (double)1.17549435082228750796873653722224568e-38f : 2.2250738585072014e-308, t);
        case N_EPSILON: return flt(f ? (double)1.19209289550781250000000000000000000e-7f : 2.220446049250313e-16, t);
        case N_INFINITY: return flt(INFINITY, t);
        case N_NEG_INFINITY: return flt(-INFINITY, t);
        case N_NAN: return flt(NAN, t);
        case N_DIGITS: return mk(T_U32, f ? 6 : 15);
        case N_MANTISSA_DIGITS: return mk(T_U32, f ? 24 : 53);
        case N_RADIX: return mk(T_U32, 2);
        case N_MAX_EXP: return mk(T_I32, f ? 128 : 1024);
        case N_MIN_EXP: return mk(T_I32, f ? -125 : -1021);
        }
        return NOVAL;
    }
    if (t == T_CHAR)
        return name == N_MAX                  ? mk(T_CHAR, 0x10FFFF)
            : name == N_MIN                   ? mk(T_CHAR, 0)
            : name == N_REPLACEMENT_CHARACTER ? mk(T_CHAR, 0xFFFD)
                                              : NOVAL;
    if (t == T_BOOL) return NOVAL;
    switch (name) {
    case N_MAX: return num_of((i128)high(t), t);
    case N_MIN: return num_of(low(t), t);
    case N_BITS: return mk(T_U32, bits_of(t));
    }
    return NOVAL;
}

// ---- methods of all these objects ---------------------------------------------------------------
static val entry_method(val self, struct sym *m, val *a, int n, struct node *site)  // a: the map, b: the key

{
    struct nat *e = self.na;
    struct map *mp = e->a.m;
    struct ent *at = map_find(mp, e->b);
    struct type *vt = mp->ty && mp->ty->narg > 1 ? mp->ty->arg[1] : NULL;
    val v;
    switch (m->id) {
    case N_or_insert:
    case N_or_insert_with:
    case N_or_insert_with_key:
    case N_or_default:
    case N_insert:
    case N_insert_entry:
        if (at && m->id != N_insert && m->id != N_insert_entry) {
            if (raii && n) destroy(a[0]);
            return ref_ent(at);
        }
        switch (m->id) {
        case N_or_insert_with: v = call0(a[0]); break;
        case N_or_insert_with_key: v = call1(a[0], e->b); break;
        case N_or_default:
            v = vt && !vt->dep ? rust_dflt(vt, NULL) : site_type(site) ? rust_dflt(site_type(site), NULL) : NILV;
            break;
        default: v = a[0];
        }
        if (vt) v = conv(v, vt, NULL);
        if (at) {
            val old = at->v;
            at->v = v;
            return m->id == N_insert ? old : self;
        }
        if (mp->ty && mp->ty->narg) e->b = conv(e->b, mp->ty->arg[0], NULL);
        at = map_put(mp, e->b, v, NULL);
        return m->id == N_insert_entry ? self : ref_ent(at);
    case N_and_modify:
        if (at) call1(a[0], ref_ent(at));
        return self;
    case N_key: return e->b;
    case N_get: return at ? at->v : NILV;
    case N_get_mut:
    case N_into_mut: return ref_ent(at);
    case N_remove:
    case N_remove_entry:
        v = at->v;
        map_del(mp, at);
        return m->id == N_remove ? v : pair(at->k, v);
    }
    (void)n;
    no_method(site, m, self);
}

val nat_method(val at, struct sym *m, val *a, int n, struct node *site) {
    val self = follow(at), v, r;
    if (self.t != T_NAT) return rust_method(at, m, a, n, site);
    struct nat *o = self.na;
    int id = m->id;
    if (id == N_with && n == 1) return call1(a[0], at.t == T_REF ? at : self);  // thread_local!
    switch (o->type) {
    case R_RC:
        if (id == N_clone) return rclone(self);
        if (id == N_fmt) return fmt_call(self, -1, a[0]);
        if (id == N_as_ref || id == N_deref) return lent(o->a);
        if (id == N_type_id || id == N_into || id == N_to_owned) break;
        if (id == N_cmp || id == N_partial_cmp || id == N_eq || id == N_ne || id == N_hash || id == N_to_string ||
            id == N_lt || id == N_gt)
            break;
        v = inner_ref(at);
        return call_method(v.t == T_REF ? v : lent(v), m, a, n, site);
    case R_LAZY: return call_method(inner_ref(at.t == T_REF ? at : (inner(self), ref_slot(&o->a))), m, a, n, site);
    case R_WEAK:
        if (id == N_upgrade) {
            if (o->a.t != T_NAT || (o->a.na->i <= 0 && (raii || !o->a.na->i))) return none();
            o->a.na->i++;
            return some(o->a);
        }
        if (id == N_strong_count) return vsize(o->a.t == T_NAT ? (u64)o->a.na->i : 0);
        if (id == N_weak_count) return vsize(o->a.t == T_NAT ? (u64)o->a.na->j : 0);
        if (id == N_ptr_eq) return vbool(o->a.o == rc_of(a[0])->a.o);
        break;
    case R_CELL:
        switch (id) {
        case N_get: return own(o->a);
        case N_set: put(&o->a, a[0]); return NILV;
        case N_replace: return cell_put(o, a[0]);
        case N_take:
            v = o->a;
            o->a = dflt_like(v);
            return v;
        case N_into_inner: return o->a;
        case N_get_mut:
        case N_as_ptr: return ref_slot(&o->a);
        case N_update:
            v = call1(a[0], own(o->a));
            put(&o->a, v);
            return NILV;
        case N_swap:
            r = follow(a[0]);
            v = o->a;
            o->a = r.na->a, r.na->a = v;
            return NILV;
        }
        break;
    case R_REFCELL:
        switch (id) {
        case N_borrow:
        case N_try_borrow:
            if (o->i < 0) {
                if (id == N_try_borrow) return err(lib_make("BorrowError", 0));
                rpanic("%s", "RefCell already mutably borrowed");
            }
            v = raii ? guard(o, true) : o->a.t < T_STR ? o->a : ref_slot(&o->a);
            return id == N_borrow ? v : ok(v);
        case N_borrow_mut:
        case N_try_borrow_mut:
            if (o->i) {
                if (id == N_try_borrow_mut) return err(lib_make("BorrowMutError", 0));
                rpanic("%s", "RefCell already borrowed");
            }
            v = guard(o, false);
            return id == N_borrow_mut ? v : ok(v);
        case N_replace: return cell_put(o, a[0]);
        case N_replace_with:
            v = o->a, r = call1(a[0], ref_slot(&o->a));
            put(&o->a, r);
            return v;
        case N_take:
            v = o->a;
            o->a = dflt_like(v);
            return v;
        case N_into_inner: return o->a;
        case N_get_mut:
        case N_as_ptr: return ref_slot(&o->a);
        case N_swap:
            r = follow(a[0]);
            v = o->a;
            o->a = r.na->a, r.na->a = v;
            return NILV;
        case N_with_borrow: return call1(a[0], lent(o->a));
        case N_with_borrow_mut: return call1(a[0], ref_slot(&o->a));
        }
        break;
    case R_MUTEX:
    case R_RWLOCK:
        switch (id) {
        case N_lock:
        case N_write: return locked(o, false);
        case N_read: return locked(o, true);
        case N_try_lock:
        case N_try_write: return try_lock(o, false);
        case N_try_read: return try_lock(o, true);
        case N_into_inner: return poison(o, o->a);
        case N_get_mut: return ok(ref_slot(&o->a));
        case N_is_poisoned: return vbool(o->x != 0);
        case N_clear_poison: o->x = 0; return NILV;
        }
        break;
    case R_ONCE:
        switch (id) {
        case N_set:
            if (o->i) return err(a[0]);
            o->a = a[0], o->i = 1;
            return ok_unit();
        case N_get: return opt(o->i, lent(o->a));
        case N_get_mut: return opt(o->i, ref_slot(&o->a));
        case N_get_or_init:
            if (!o->i) v = call0(a[0]), o->a = v, o->i = 1;
            return lent(o->a);
        case N_take:
        case N_into_inner:
            v = opt(o->i, o->a);
            o->i = 0;
            return v;
        }
        break;
    case R_ATOMIC:
        v = atomic_method(o, m, a, n);
        if (v.t != T_TAGS) return v;
        break;
    case R_CONDVAR:
        if (id == N_notify_one || id == N_notify_all) return thr_wake(o, id == N_notify_one ? 1 : 1 << 20), NILV;
        if (id == N_wait || id == N_wait_while || id == N_wait_timeout || id == N_wait_timeout_while) {
            val g = a[0];
            if (g.t != T_REF)
                syntax_error(
                    cur_line(), 1, "mismatched types: expected `MutexGuard<'_, _>`, found `%s`", type_str(type_of(g)));
            struct nat *l = guard_owner(g);
            bool cond = id == N_wait_while || id == N_wait_timeout_while,
                 timed = id == N_wait_timeout || id == N_wait_timeout_while, late = false;
            struct timespec t;
            clock_gettime(CLOCK_MONOTONIC, &t);
            i64 end = timed ? t.tv_sec * 1000000000ll + t.tv_nsec + ns_of(a[1]) : 0;
            val f = cond ? a[timed ? 2 : 1] : NILV;
            while (!cond || truthy(call1(f, ref_slot(&l->a)))) {
                i64 left = -1;
                if (timed) {
                    clock_gettime(CLOCK_MONOTONIC, &t);
                    left = end - (t.tv_sec * 1000000000ll + t.tv_nsec);
                    if (left <= 0) {
                        late = true;
                        break;
                    }
                }
                if (raii) rust_release(g);
                bool woken = thr_block(o, left);
                while (l->i) thr_block(l, -1);
                if (raii) l->i = -1;
                if (!cond) {
                    late = !woken;
                    break;
                }
            }
            if (raii) l->i = 0;
            return poison(l, timed ? pair(g, lib_make("WaitTimeoutResult", 1, vbool(late))) : g);
        }
        if (id == N_build_hasher) return new_nat(R_HASHER, NILV);
        if (id == N_hash_one) return v = new_nat(R_HASHER, NILV), hash_into(a[0], v), vsize(hash_finish(v.na));
        break;
    case R_BARRIER:
        if (id == N_wait) {
            if (++o->j >= o->i) {
                o->j = 0;
                thr_wake(o, 1 << 20);
                return lib_make("BarrierWaitResult", 1, vbool(true));
            }
            thr_block(o, -1);
            return lib_make("BarrierWaitResult", 1, vbool(false));
        }
        break;
    case R_HANDLE:
        if (id == N_join) return join(o);
        if (id == N_is_finished) return vbool(o->i != 0);
        if (id == N_thread)
            return r = new_nat(R_THREAD, NILV), r.na->i = o->j & 0xFFFFFFFF, r.na->b = o->c, r.na->c = self, r;
        break;
    case R_SCOPE:
        if (id == N_spawn) return spawn(a[0], NILV, o);
        break;
    case R_THREAD:
        if (id == N_id) return self;
        if (id == N_name) return opt(o->b.t == T_STR, o->b);
        if (id == N_unpark) return thr_wake(o->c.t == T_NAT ? (void *)&o->c.na->b : (void *)&thr_arg, 1), NILV;
        if (id == N_eq || id == N_ne) return vbool((o->i == follow(a[0]).na->i) == (id == N_eq));
        break;
    case R_SENDER:
        if (id == N_send) return ch_send(o, a[0]);
        if (id == N_try_send) {
            struct nat *q = o->a.na;
            return q->x >= 0 && q->a.a->n >= MAX((u32)q->x, 1) ? err(lib_make("Full", 1, a[0])) : ch_send(o, a[0]);
        }
        break;
    case R_RECEIVER:
        switch (id) {
        case N_recv: return rust_recv(o, &v) ? ok(v) : err(lib_make("RecvError", 0));
        case N_try_recv:
            return ch_pop(o, &v) ? ok(v) : err(lib_enum("TryRecvError", raii && o->j <= 0 ? "Disconnected" : "Empty"));
        case N_recv_timeout: {
            struct timespec t;
            clock_gettime(CLOCK_MONOTONIC, &t);
            i64 end = t.tv_sec * 1000000000ll + t.tv_nsec + ns_of(a[0]);
            while (!ch_pop(o, &v)) {
                clock_gettime(CLOCK_MONOTONIC, &t);
                i64 left = end - (t.tv_sec * 1000000000ll + t.tv_nsec);
                if (raii && o->j <= 0) return err(lib_enum("RecvTimeoutError", "Disconnected"));
                if (left <= 0) return err(lib_enum("RecvTimeoutError", "Timeout"));
                thr_block(o, left);
            }
            return ok(v);
        }
        case N_iter:
        case N_into_iter: return vI(iter_new(I_RECV, self, NILV));
        case N_try_iter: {
            struct arr *l = arr_new(A_LIST, 0, 0);
            r = vA(l);
            while (ch_pop(o, &v)) apush(l, v);
            return vI(iter_new(I_ARR, r, NILV));
        }
        }
        break;
    case R_ENTRY: return entry_method(self, m, a, n, site);
    case R_FMT:
    case R_DEBUGB: return fmt_method(self, m, a, n, site);
    case R_STDIN:
    case R_STDOUT:
    case R_STDERR:
    case R_FILE:
    case R_READER: return file_method(self, m, a, n, site);
    case R_HASHER:
        if (id == N_finish) return vsize(hash_finish(o));
        if (id == N_write) {
            struct str *s = str_arg(a[0]);
            return sip_write(o, s->s, s->len), NILV;
        }
        if (!strncmp(m->s, "write_", 6)) return hash_into(a[0], self), NILV;
        if (id == N_build_hasher) return new_nat(R_HASHER, NILV);
        break;
    case R_PANIC:  // what a panic said: &str or String
        if (id == N_downcast_ref || id == N_downcast || id == N_is) {
            struct rcall *rc = site && site->d ? site->d->p : NULL;
            struct type *t = rc && rc->nga ? here(rc->ga[0]) : NULL;
            v = o->a;
            bool is = t && (t->k == TY_REF ? v.t == T_STR && o->j == 0 : val_is(v, t) && (v.t != T_STR || o->j == 1));
            return id == N_is ? vbool(is) : id == N_downcast ? is ? ok(v) : err(self) : opt(is, v);
        }
        if (id == N_type_id) break;
        return call_method(o->a, m, a, n, site);
    }
    v = num_common(self, m, a, n, site);
    if (v.t != T_TAGS) return v;
    no_method(site, m, self);
}
