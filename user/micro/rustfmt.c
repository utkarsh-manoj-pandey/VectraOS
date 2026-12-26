// SPDX-License-Identifier: GPL-3.0-or-later
// Micro Rust, fourth part: println! and its family, Display and Debug, and the Formatter that the program sees in its
// own fmt().
#include "rust.h"
#include <wctype.h>

bool fmt_bad;
static const struct fspec plain_spec = { .width = -1, .prec = -1 };

val ok_unit(void) {
    static val *o;
    if (!o) o = mem(sizeof *o), *o = ok(NILV);
    return *o;
}

// ---- padding ------------------------------------------------------------------------------------
static int count_chars(const char *s, int n) {
    int k = 0;
    for (int i = 0; i < n; i++) k += (s[i] & 0xC0) != 0x80;
    return k;
}

static void fill_with(struct str *o, u32 c, int n) {
    while (n-- > 0) str_ch(o, c);
}

void fmt_pad(struct str *o, const char *s, int n, const struct fspec *f, char dflt) {
    int w = f ? f->width : -1, k = w > 0 ? count_chars(s, n) : 0;
    if (w <= k) {
        str_add(o, s, n);
        return;
    }
    char al = f->align ? f->align : dflt;
    int pad = w - k, left = al == '>' ? pad : al == '^' ? pad / 2 : 0;
    u32 c = f->fill ? f->fill : ' ';
    fill_with(o, c, left), str_add(o, s, n), fill_with(o, c, pad - left);
}

static void pad_str(struct str *o, const char *s, int n, const struct fspec *f)  // text: the precision cuts it off

{
    if (f && f->prec >= 0) {
        int i = 0, k = 0;
        while (i < n && k < f->prec) {
            i++, k++;
            while (i < n && (s[i] & 0xC0) == 0x80) i++;
        }
        n = i;
    }
    fmt_pad(o, s, n, f, '<');
}

static void pad_number(struct str *o, const char *sign, const char *pre, const char *d, int n, const struct fspec *f) {
    int k = (int)(strlen(sign) + strlen(pre));
    if (f && f->zero && f->width > k + n) {
        str_add(o, sign, (int)strlen(sign)), str_add(o, pre, (int)strlen(pre));
        fill_with(o, '0', f->width - k - n);
        str_add(o, d, n);
        return;
    }
    if (!f || f->width <= k + n) {
        str_add(o, sign, (int)strlen(sign)), str_add(o, pre, (int)strlen(pre)), str_add(o, d, n);
        return;
    }
    struct str *t = str_room(k + n);
    str_add(t, sign, (int)strlen(sign)), str_add(t, pre, (int)strlen(pre)), str_add(t, d, n);
    fmt_pad(o, t->s, (int)t->len, f, '>');
}

// ---- numbers ------------------------------------------------------------------------------------
static int exp_digits(char *o, const char *dig, int n, int e, int prec, char ty)  // d.ddde5

{
    char b[400];
    int k = 0;
    if (prec >= 0 && prec < n - 1) {  // rounded, half to even
        bool up = dig[prec + 1] > '5';
        if (dig[prec + 1] == '5') {
            for (int i = prec + 2; i < n; i++) up |= dig[i] != '0';
            up |= (dig[prec] - '0') & 1;
        }
        memcpy(b, dig, (size_t)prec + 1);
        n = prec + 1;
        int i = prec;
        for (; up && i >= 0; i--) {
            if (b[i] != '9') {
                b[i]++;
                break;
            }
            b[i] = '0';
        }
        if (up && i < 0) memmove(b + 1, b, (size_t)n - 1), b[0] = '1', e++;
        dig = b;
    }
    o[k++] = dig[0];
    if (n > 1 || prec > 0) o[k++] = '.';
    for (int i = 1; i < n; i++) o[k++] = dig[i];
    for (int i = n; i <= prec; i++) o[k++] = '0';
    return k + sprintf(o + k, "%c%d", ty == 'E' ? 'E' : 'e', e);
}

static void fmt_int(struct str *o, val v, const struct fspec *s, int ty) {
    char b[160], *p = b + sizeof b, *e = p;
    bool neg = false;
    unsigned __int128 u;
    if (ty == '?') ty = s ? s->hex : 0;
    bool dec = !ty || ty == 'e' || ty == 'E';
    if (is_big(v)) {
        __int128 x = big_of(v);
        neg = dec && v.na->j == N_i128 && x < 0;
        u = neg ? -(unsigned __int128)x : (unsigned __int128)x;
    } else {
        static const u8 bits[] = {
            [T_I8] = 8, [T_I16] = 16, [T_I32] = 32, [T_I64] = 64, [T_U8] = 8, [T_U16] = 16, [T_U32] = 32, [T_U64] = 64
        };
        int t = v.t == T_INT ? v.i == (i32)v.i ? T_I32 : T_I64 : v.t;
        neg = dec && t != T_U64 && v.i < 0;
        u64 x = neg ? 0 - v.u : v.u;
        if (!dec && t <= T_I64 && bits[t] < 64) x &= (1ull << bits[t]) - 1;
        u = x;
    }
    if (ty == 'x' || ty == 'X' || ty == 'o' || ty == 'b') {
        const char *dig = ty == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
        int sh = ty == 'b' ? 1 : ty == 'o' ? 3 : 4;
        do *--p = dig[u & ((1u << sh) - 1)];
        while (u >>= sh);
        pad_number(o, "", !s->alt ? "" : ty == 'b' ? "0b" : ty == 'o' ? "0o" : "0x", p, (int)(e - p), s);
        return;
    }
    do *--p = (char)('0' + (int)(u % 10));
    while (u /= 10);
    const char *sign = neg ? "-" : s && s->plus ? "+" : "";
    if (ty) {
        char x[500];
        int n = (int)(e - p), ex = n - 1;
        while (n > 1 && p[n - 1] == '0') n--;
        pad_number(o, sign, "", x, exp_digits(x, p, n, ex, MIN(s->prec, 300), (char)ty), s);
        return;
    }
    pad_number(o, sign, "", p, (int)(e - p), s);
}

static void fmt_float(struct str *o, val v, const struct fspec *s, int ty) {
    double d = v.d;
    int prec = s ? s->prec : -1, n, e;
    struct fspec q = s ? *s : plain_spec;
    if (d != d || isinf(d)) {
        q.zero = 0;
        pad_number(o, d != d ? "" : d < 0 ? "-" : q.plus ? "+" : "", "", d != d ? "NaN" : "inf", 3, &q);
        return;
    }
    const char *sign = signbit(d) ? "-" : q.plus ? "+" : "";
    d = fabs(d);
    char dig[40], b[1600], *big = NULL, *p = b;
    if (ty == 'e' || ty == 'E' || (ty == '?' && prec < 0 && ((d != 0 && d < 1e-4) || d >= 1e16))) {
        if (prec > 16) {
            n = snprintf(b, sizeof b, "%.*e", MIN(prec, 1000), d);
            char *x = strchr(b, 'e');
            e = atoi(x + 1), n = (int)(x - b) + sprintf(x, "%c%d", ty == 'E' ? 'E' : 'e', e);
        } else if (prec >= 0) {
            char t[80];
            snprintf(t, sizeof t, "%.*e", prec, d);
            char *x = strchr(t, 'e');
            n = sprintf(b, "%.*s%c%d", (int)(x - t), t, ty == 'E' ? 'E' : 'e', atoi(x + 1));
        } else {
            n = d == 0 ? (dig[0] = '0', e = 0, 1) : shortest(d, v.t == T_F32, dig, &e);
            n = exp_digits(b, dig, n, e, -1, (char)(ty == 'E' ? 'E' : 'e'));
        }
    } else if (prec >= 0) {
        n = snprintf(b, sizeof b, "%.*f", prec, d);
        if (n >= (int)sizeof b) p = big = malloc((size_t)n + 1), snprintf(p, (size_t)n + 1, "%.*f", prec, d);
    } else {
        n = d == 0 ? (dig[0] = '0', e = 0, 1) : shortest(d, v.t == T_F32, dig, &e);
        int k = 0;
        if (e < 0) {
            b[k++] = '0', b[k++] = '.';
            for (int i = -1; i > e; i--) b[k++] = '0';
            memcpy(b + k, dig, (size_t)n), k += n;
        } else {
            for (int i = 0; i <= e; i++) b[k++] = i < n ? dig[i] : '0';
            if (n > e + 1) b[k++] = '.', memcpy(b + k, dig + e + 1, (size_t)(n - e - 1)), k += n - e - 1;
            else if (ty == '?') b[k++] = '.', b[k++] = '0';
        }
        n = k;
    }
    pad_number(o, sign, "", p, n, &q);
    free(big);
}

// ---- text as it stands in a program -------------------------------------------------------------
static void quote_char(struct str *o, u32 c, char q) {
    switch (c) {
    case '\n': str_add(o, "\\n", 2); return;
    case '\r': str_add(o, "\\r", 2); return;
    case '\t': str_add(o, "\\t", 2); return;
    case '\\': str_add(o, "\\\\", 2); return;
    case 0: str_add(o, "\\0", 2); return;
    case '"':
    case '\'':
        if (c == (u32)q) str_add(o, "\\", 1);
        str_ch(o, c);
        return;
    }
    if (c < 32 || (c >= 127 && c < 160) || c == 0xAD || (c >= 0x300 && c < 0x370) || (c >= 0x200B && c < 0x2010) ||
        (c >= 0x2028 && c < 0x202F) || (c >= 0x2060 && c < 0x2070) || (c >= 0xE000 && c < 0xF900) || c == 0xFEFF ||
        (c > 255 && !iswprint((wint_t)c)))
        str_fmt(o, "\\u{%x}", c);
    else str_ch(o, c);
}

void fmt_escape(struct str *o, const char *s, int n, char q) {
    for (const char *p = s, *e = s + n; p < e;) quote_char(o, utf8_get(&p, e), q);
}

// ---- lists, fields, entries: Debug on one line, or with a line for each part --------------------
static void shifted(struct str *o, struct str *t)  // four columns to the right

{
    str_add(o, "    ", 4);
    const char *p = t->s, *e = p + t->len;
    while (p < e) {
        const char *nl = memchr(p, '\n', (size_t)(e - p));
        if (!nl) {
            str_add(o, p, (int)(e - p));
            break;
        }
        str_add(o, p, (int)(nl + 1 - p));
        p = nl + 1;
        if (p < e) str_add(o, "    ", 4);
    }
}

enum { D_STRUCT, D_TUPLE, D_LIST, D_MAP };  // what is being shown

static void part(struct str *o, const struct fspec *s, int kind, int i, const char *name, const val *key, val v) {
    if (s->alt) {
        if (!i)
            str_add(o,
                kind == D_STRUCT      ? " {\n"
                    : kind == D_TUPLE ? "(\n"
                                      : "\n",
                kind == D_STRUCT      ? 3
                    : kind == D_TUPLE ? 2
                                      : 1);
        struct str *t = str_room(40);
        if (name) str_fmt(t, "%s: ", name);
        if (key) fmt_val(t, *key, s), str_add(t, ": ", 2);
        fmt_val(t, v, s);
        str_add(t, ",\n", 2);
        shifted(o, t);
        return;
    }
    if (i) str_add(o, ", ", 2);
    else if (kind == D_STRUCT) str_add(o, " { ", 3);
    else if (kind == D_TUPLE) str_add(o, "(", 1);
    if (name) str_fmt(o, "%s: ", name);
    if (key) fmt_val(o, *key, s), str_add(o, ": ", 2);
    fmt_val(o, v, s);
}

static void parts_end(struct str *o, const struct fspec *s, int kind, int n, const char *close) {
    if (kind == D_STRUCT) str_add(o, !n ? "" : s->alt ? "}" : " }", !n ? 0 : s->alt ? 1 : 2);
    else if (kind == D_TUPLE) str_add(o, ")", n ? 1 : 0);
    else str_add(o, close, (int)strlen(close));
}

static void one_part(struct str *o, const struct fspec *s, const char *type, const char *name, val v) {
    str_add(o, type, (int)strlen(type));
    part(o, s, D_STRUCT, 0, name, NULL, v), parts_end(o, s, D_STRUCT, 1, "");
}

static void debug_obj(struct str *o, val v, const struct fspec *s) {
    struct cls *c = v.in->c;
    const char *name = c->name->s;
    str_add(o, name, (int)strlen(name));
    int kind = RC(c)->shape == 2 ? D_STRUCT : D_TUPLE;
    for (int i = 0; i < c->nf; i++) part(o, s, kind, i, kind == D_STRUCT ? c->f[i].name->s : NULL, NULL, v.in->f[i]);
    parts_end(o, s, kind, c->nf, "");
}

static void debug_iter(struct str *o, val v, const struct fspec *s) {
    struct iter *it = v.it;
    if (it->kind == I_RANGE) {
        if (it->used & 1) fmt_val(o, mk(it->x.t, it->i), s);
        str_add(o, "..", 2);
        if (it->used & 4) str_add(o, "=", 1);
        if (it->used & 2) fmt_val(o, mk(it->x.t, it->n - (it->used & 4 ? 1 : 0)), s);
        return;
    }
    struct arr *l = iter_list(vI(iter_copy(it)));
    str_add(o, "Iter(", 5);
    fmt_val(o, vA(l), s);
    str_add(o, ")", 1);
}

static void debug_nat(struct str *o, val v, const struct fspec *s) {
    struct nat *n = v.na;
    switch (n->type) {
    case R_WEAK: str_add(o, "(Weak)", 6); return;
    case R_CELL: one_part(o, s, "Cell", "value", n->a); return;
    case R_REFCELL:
        if (n->i < 0) str_add(o, "RefCell { value: <borrowed> }", 29);
        else one_part(o, s, "RefCell", "value", n->a);
        return;
    case R_MUTEX:
    case R_RWLOCK:
        str_add(o, n->type == R_MUTEX ? "Mutex" : "RwLock", n->type == R_MUTEX ? 5 : 6);
        part(o, s, D_STRUCT, 0, "data", NULL, n->a), part(o, s, D_STRUCT, 1, "poisoned", NULL, vbool(n->x != 0));
        str_add(o, s->alt ? "    ..\n}" : ", .. }", s->alt ? 8 : 6);
        return;
    case R_ONCE:
        str_add(o, "OnceCell(", 9);
        if (n->i) fmt_val(o, n->a, s);
        else str_add(o, "<uninit>", 8);
        str_add(o, ")", 1);
        return;
    case R_ATOMIC: fmt_val(o, n->a, s); return;
    case R_TYPEID: str_fmt(o, "TypeId(0x%032llx)", (long long)n->i); return;
    case R_INSTANT:
        str_fmt(o, "Instant { tv_sec: %lld, tv_nsec: %lld }", (long long)(n->i / 1000000000),
            (long long)(n->i % 1000000000));
        return;
    case R_THREAD: str_fmt(o, "ThreadId(%lld)", (long long)n->i + 1); return;
    case R_PANIC: str_add(o, "Any { .. }", 10); return;
    case R_FMT: str_add(o, "Formatter", 9); return;
    case R_HASHER: str_add(o, "DefaultHasher", 13); return;
    case R_SENDER: str_add(o, "Sender { .. }", 13); return;
    case R_RECEIVER: str_add(o, "Receiver { .. }", 15); return;
    case R_HANDLE: str_add(o, "JoinHandle { .. }", 17); return;
    }
    str_add(o, "{ .. }", 6);
}

static _Noreturn void cannot(val v, const char *trait) {
    if (strcmp(trait, "Debug"))
        syntax_error(cur_line(), 1, "`%s` doesn't implement `std::fmt::%s`", type_str(type_of(v)), trait);
    syntax_error(cur_line(), 1, "`%s` doesn't implement `Debug`", type_str(type_of(v)));
}

static const char *trait_name(int ty) {
    switch (ty) {
    case '?': return "Debug";
    case 'x': return "LowerHex";
    case 'X': return "UpperHex";
    case 'o': return "Octal";
    case 'b': return "Binary";
    case 'e': return "LowerExp";
    case 'E': return "UpperExp";
    case 'p': return "Pointer";
    }
    return "Display";
}

void fmt_val(struct str *o, val v, const struct fspec *s) {
    int ty = s ? s->ty : 0;
    if (!s) {  // the usual case first
        if (v.t == T_REF) v = follow(v);
        if (v.t == T_STR || v.t == T_CHAR || (IS_INT(v) && v.t != T_CHAR)) {
            to_text(o, v);
            return;
        }
        if (IS_FLT(v)) {
            fmt_float(o, v, s, 0);
            return;
        }
        s = &plain_spec;
    }
    if (ty == 'p') {
        char b[24];
        v = follow(v);
        int n = sprintf(b, "%llx", (unsigned long long)v.u);
        pad_number(o, "", "0x", b, n, s);
        return;
    }
    v = inner(v);
    if ((char *)__builtin_frame_address(0) < c_limit) stack_full();
    switch (v.t) {
    case T_NIL:
        if (ty != '?') cannot(v, trait_name(ty));
        fmt_pad(o, "()", 2, s, '<');
        return;
    case T_BOOL:
        if (ty && ty != '?') cannot(v, trait_name(ty));
        pad_str(o, v.i ? "true" : "false", v.i ? 4 : 5, s);
        return;
    case T_CHAR:
        if (ty == '?') str_add(o, "'", 1), quote_char(o, (u32)v.i, '\''), str_add(o, "'", 1);
        else {
            char b[8];
            pad_str(o, b, utf8_put(b, (u32)v.i), s);
        }
        return;
    case T_STR:
        if (ty == '?') str_add(o, "\"", 1), fmt_escape(o, v.s->s, (int)v.s->len, '"'), str_add(o, "\"", 1);
        else if (ty) cannot(v, trait_name(ty));
        else pad_str(o, v.s->s, (int)v.s->len, s);
        return;
    case T_F32:
    case T_F64:
    case T_FLT:
        if (ty && ty != '?' && ty != 'e' && ty != 'E') cannot(v, trait_name(ty));
        fmt_float(o, v, s, ty);
        return;
    case T_ARR: {
        if (ty != '?') cannot(v, trait_name(ty));
        struct arr *a = v.a;
        bool tup = a->h.flag == A_TUPLE;
        if (!tup) str_add(o, "[", 1);
        for (u32 i = 0; i < a->n; i++) part(o, s, tup ? D_TUPLE : D_LIST, (int)i, NULL, NULL, aget(a, i));
        if (tup && a->n == 1 && !s->alt) str_add(o, ",", 1);
        parts_end(o, s, tup ? D_TUPLE : D_LIST, (int)a->n, "]");
        return;
    }
    case T_MAP: {
        if (ty != '?') cannot(v, trait_name(ty));
        int i = 0;
        str_add(o, "{", 1);
        for (struct ent *e = map_first(v.m); e; e = map_next(v.m, e), i++) {
            if (v.m->set) part(o, s, D_LIST, i, NULL, NULL, e->k);
            else part(o, s, D_MAP, i, NULL, &e->k, e->v);
        }
        str_add(o, "}", 1);
        return;
    }
    case T_IT:
        if (ty == '?') debug_iter(o, v, s);
        else if (v.it->kind == I_CHARS)
            pad_str(o, v.it->src.s->s + v.it->i, (int)(v.it->n - v.it->i), s);  // c.to_uppercase()
        else cannot(v, trait_name(ty));
        return;
    case T_FUN:
        if (ty != '?') cannot(v, trait_name(ty));
        str_fmt(o, "0x%llx", (unsigned long long)v.u);
        return;
    case T_NAT:
        if (is_big(v)) fmt_int(o, v, s, ty);
        else if (ty == '?') debug_nat(o, v, s);
        else if (v.na->type == R_PANIC) fmt_val(o, v.na->a, s);
        else cannot(v, trait_name(ty));
        return;
    case T_OBJ: {
        struct cls *c = v.in->c;
        if (c->super == C_cow) {
            fmt_val(o, v.in->f[0], s);
            return;
        }
        struct func *fn = !ty ? user_fn(c, U_DISPLAY)
            : ty == '?'       ? user_fn(c, U_DEBUG)
                              : trait_method(c, intern(trait_name(ty), (int)strlen(trait_name(ty))), intern("fmt", 3));
        if (fn) {
            val f = fmt_dest(o, s), r = call_func(fn, lent(v), &f, 1, NULL, NULL);
            if (r.t == T_OBJ && r.in->c == C_err) fmt_bad = true;
            return;
        }
        if (ty != '?') {
            if (user_fn(c, U_DEREF)) {
                fmt_val(o, deref(v), s);
                return;
            }
            cannot(v, trait_name(ty));
        }
        if (!derives(c, DV_DEBUG)) cannot(v, "Debug");
        debug_obj(o, v, s);
        return;
    }
    }
    fmt_int(o, v, s, ty);
}

void fmt_run(struct str *o, struct rfmt *r, val *a, int n) {
    (void)n;
    for (int i = 0; i < r->n; i++) {
        struct fpiece *p = &r->p[i];
        if (p->nlit) str_add(o, p->lit, p->nlit);
        if (p->arg < 0) continue;
        struct fspec s = p->s;
        if (p->warg >= 0) s.width = (int)to_i(inner(a[p->warg]));
        if (p->parg >= 0) s.prec = (int)to_i(inner(a[p->parg]));
        bool simple = !s.ty && s.width < 0 && s.prec < 0 && !s.plus && !s.alt && !s.align;
        fmt_val(o, a[p->arg], simple ? NULL : &s);
    }
}

struct str *fmt_str(val v, char ty) {
    struct str *o = str_room(24);
    struct fspec s = { .ty = ty, .width = -1, .prec = -1 };
    fmt_val(o, v, ty ? &s : NULL);
    return o;
}

// ---- the Formatter ------------------------------------------------------------------------------
val fmt_dest(struct str *o, const struct fspec *s)  // a: the text; i, j: the wishes in "{:…}"

{
    struct nat *f = nat_new(R_FMT);
    if (!s) s = &plain_spec;
    f->a = vS(o);
    f->i = (i64)((u64)s->fill | (u64)(u8)s->align << 32 | (u64)(u8)s->ty << 40 | (u64)(u8)s->hex << 48 |
        (u64)s->plus << 56 | (u64)s->alt << 57 | (u64)s->zero << 58);
    f->j = (i64)((u64)(u32)s->width << 32 | (u32)s->prec);
    return vobj(T_NAT, f);
}

static struct fspec spec_of(struct nat *f) {
    u64 i = (u64)f->i;
    return (struct fspec){ .fill = (u32)i,
        .align = (char)(i >> 32),
        .ty = (char)(i >> 40),
        .hex = (char)(i >> 48),
        .plus = i >> 56 & 1,
        .alt = i >> 57 & 1,
        .zero = i >> 58 & 1,
        .width = (int)(f->j >> 32),
        .prec = (int)f->j };
}

val fmt_call(val v, int ty, val f)  // fmt::Display::fmt(&x, f), x.fmt(f)

{
    struct nat *n = inner(f).na;
    struct fspec s = spec_of(n);
    if (ty >= 0) s.ty = (char)ty;
    bool was = fmt_bad;
    fmt_bad = false;
    fmt_val(n->a.s, v, &s);
    bool bad = fmt_bad;
    fmt_bad = was;
    return bad ? err(unit_of(C_fmterr)) : ok_unit();
}

// i: kind, j: parts so far, a: the formatter, b: a key that waits
static val builder(struct nat *f, int kind, const char *close) {
    struct nat *b = nat_new(R_DEBUGB);
    b->a = vobj(T_NAT, f), b->i = kind, b->c = vstr(close), b->b = NOVAL;
    return vobj(T_NAT, b);
}

val fmt_method(val self, struct sym *m, val *a, int n, struct node *site) {
    struct nat *f = inner(self).na;
    val x = n > 0 ? follow(a[0]) : NILV;
    if (f->type == R_FMT) {
        struct str *o = f->a.s;
        struct fspec s = spec_of(f);
        switch (m->id) {
        case N_write_str:
        case N_write_text: str_add(o, inner(x).s->s, (int)inner(x).s->len); return ok_unit();
        case N_write_char: str_ch(o, (u32)x.i); return ok_unit();
        case N_write_fmt: str_add(o, x.s->s, (int)x.s->len); return ok_unit();
        case N_pad: pad_str(o, inner(x).s->s, (int)inner(x).s->len, &s); return ok_unit();
        // the precision was for the number in it
        case N_pad_text:
            s.prec = -1;
            pad_str(o, inner(x).s->s, (int)inner(x).s->len, &s);
            return ok_unit();
        case N_pad_integral: {
            struct str *p = inner(a[1]).s, *d = inner(a[2]).s;
            pad_number(o, !truthy(x) ? "-" : s.plus ? "+" : "", s.alt ? p->s : "", d->s, (int)d->len, &s);
            return ok_unit();
        }
        case N_width: return opt(s.width >= 0, vsize((u64)MAX(s.width, 0)));
        case N_precision: return opt(s.prec >= 0, vsize((u64)MAX(s.prec, 0)));
        case N_fill: return mk(T_CHAR, s.fill ? s.fill : ' ');
        case N_alternate: return vbool(s.alt);
        case N_sign_plus: return vbool(s.plus);
        case N_sign_aware_zero_pad: return vbool(s.zero);
        case N_align:
            return s.align ? some(lib_enum("Alignment",
                                 s.align == '<'       ? "Left"
                                     : s.align == '>' ? "Right"
                                                      : "Center"))
                           : none();
        case N_debug_struct:
        case N_debug_tuple:
            str_add(o, inner(x).s->s, (int)inner(x).s->len);
            return builder(f, m->id == N_debug_struct ? D_STRUCT : D_TUPLE, "");
        case N_debug_list: str_add(o, "[", 1); return builder(f, D_LIST, "]");
        case N_debug_set: str_add(o, "{", 1); return builder(f, D_LIST, "}");
        case N_debug_map: str_add(o, "{", 1); return builder(f, D_MAP, "}");
        case N_by_ref: return self;
        }
        no_method(site, m, self);
    }
    struct nat *d = f->a.na;  // f.debug_struct("X").field("a", &1).finish()
    struct str *o = d->a.s;
    struct fspec s = spec_of(d);
    s.ty = '?';
    switch (m->id) {
    case N_field:
        if (f->i == D_STRUCT) part(o, &s, D_STRUCT, (int)f->j++, inner(x).s->s, NULL, a[1]);
        else part(o, &s, D_TUPLE, (int)f->j++, NULL, NULL, a[0]);
        return self;
    case N_entry:
        if (f->i == D_MAP) part(o, &s, D_MAP, (int)f->j++, NULL, &a[0], a[1]);
        else part(o, &s, D_LIST, (int)f->j++, NULL, NULL, a[0]);
        return self;
    case N_key: f->b = a[0]; return self;
    case N_value:
        part(o, &s, D_MAP, (int)f->j++, NULL, &f->b, a[0]);
        f->b = NOVAL;
        return self;
    case N_entries: {
        val it = iter_of(a[0], 0), y;
        while (iter_next(it.it, &y)) {
            y = follow(y);
            if (f->i == D_MAP) {
                val k = aget(y.a, 0);
                part(o, &s, D_MAP, (int)f->j++, NULL, &k, aget(y.a, 1));
            } else part(o, &s, D_LIST, (int)f->j++, NULL, NULL, y);
        }
        return self;
    }
    case N_finish: parts_end(o, &s, (int)f->i, (int)f->j, f->c.s->s); return ok_unit();
    case N_finish_non_exhaustive:
        if (f->i == D_STRUCT) str_add(o, !f->j ? " { .. }" : s.alt ? "    ..\n}" : ", .. }", !f->j ? 7 : s.alt ? 8 : 6);
        else
            str_add(o, f->j && !s.alt ? ", .." : "..", f->j && !s.alt ? 4 : 2),
                parts_end(o, &s, (int)f->i, 1, f->c.s->s);
        return ok_unit();
    }
    no_method(site, m, self);
}
